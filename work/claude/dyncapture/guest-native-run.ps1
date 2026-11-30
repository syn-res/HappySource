# Guest-side: stage a private copy of the unpacked native client next to Codex's verified asset cache and run it
# under hwcapture2.py with `.reloc` made executable in memory at the entry point. No file of the client changes.
# Inputs: Codex's staged run directory (read only) and the host share (read only).
$ErrorActionPreference = 'Stop'
$src = 'C:\HW\Codex\UnpackedExecutor\20261129T034430Z-2affead0'
$run = 'C:\HW\Claude\native\' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Path $run | Out-Null
Get-ChildItem -LiteralPath $src -File | Where-Object { $_.Extension -in '.exe', '.dll' } |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $run }
$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $run 'HappyWars.exe')).Hash.ToLower()
if ($hash -ne '67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa') { throw "unexpected exe hash $hash" }
$dataTarget = @((Get-Item -LiteralPath (Join-Path $src 'Data')).Target)[0]
if (-not $dataTarget) { throw 'Codex Data junction not found' }
New-Item -ItemType Junction -Path (Join-Path $run 'Data') -Target $dataTarget | Out-Null
Copy-Item -LiteralPath '\\vboxsvr\HappyWars\work\claude\dyncapture\hwcapture2.py' -Destination $run
Copy-Item -LiteralPath '\\vboxsvr\HappyWars\steam_appid.txt' -Destination $run   # the game folder's own file (480), unchanged
$cfg = @{
    exe = (Join-Path $run 'HappyWars.exe'); cwd = $run; out = (Join-Path $run 'capture'); kill_after_s = 90
    image_size = 0x3352a00
    protect_on_entry = @(@{ rva = '0x1000'; size = '0x1385200'; prot = '0x40' }, @{ rva = '0x24CF000'; size = '0xE83A00'; prot = '0x40' }, @{ rva = '0x23C5000'; size = '0x10A000'; prot = '0x40' }, @{ rva = '0x1387000'; size = '0x267600'; prot = '0x40' })
    redirect_entry_rva = '0xC5DA8B'
    sample_at_s = @(20, 50, 80); breakpoints = @(@{ label = 'after_null_producer'; rva = '0x2b02933'; type = 'exec'; max_hits = 3; dump = @(@{ reg = 'esp'; off = -64; size = 128 }) }); poll = @()
}
[IO.File]::WriteAllText((Join-Path $run 'cfg.json'), ($cfg | ConvertTo-Json -Depth 5))
"run=$run hash=$hash data=$dataTarget"
$ErrorActionPreference = 'Continue'
& 'C:\HW\python\python.exe' -B (Join-Path $run 'hwcapture2.py') (Join-Path $run 'cfg.json') 2>&1 | ForEach-Object { "$_" }
"exit=$LASTEXITCODE"
Get-Content (Join-Path $run 'capture\capture.jsonl') | Where-Object { $_ -notmatch '"kind": "dll"' } | Select-Object -First 200
"dll_count=" + @(Get-Content (Join-Path $run 'capture\capture.jsonl') | Where-Object { $_ -match '"kind": "dll"' }).Count
