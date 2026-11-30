# Guest-side: run the unpacked native candidate with the live launcher handoff.
# Precondition: the Rally Point launcher has started the release client (C:\HW\Claude\live\...\HappyWars.exe) through
# Start163.exe, which keeps the handoff buffer alive while that child lives (LauncherDll HW_CreateProcess).
# Steps: read the release child's handoff arguments (never printed), suspend the release child (buffer stays alive, no
# second active instance), stage the candidate (hash-checked) beside the release DLLs with a Data junction to the test
# folder's release Data, and run it under hwrepair.py with the in-memory recipe (sections RWX at entry, entry -> C5DA8B).
# No file of the client changes. Settings (prepend to the script): $Secs (default 60), $Suspend (default $true),
# $Detach (default $true: leave the candidate running at the limit), $DetachEntry (default $true: detach right after
# the entry recipe, so the protector's int 2Dh probes see no debugger), $Expect (candidate sha256).
if (-not $Secs) { $Secs = 60 }; if ($null -eq $Suspend) { $Suspend = $true }; if ($null -eq $Detach) { $Detach = $true }; if ($null -eq $DetachEntry) { $DetachEntry = $true }
if (-not $Expect) { $Expect = '67a11d91c0a9fbdd3aceb49c76ddbb6dfc10462560926d0d1820e9a40f6160fa' }
$ErrorActionPreference = 'Stop'
$live = 'C:\HW\Claude\live\20261129T111701'
$candSrc = if ($CandSrc) { $CandSrc } else { 'C:\HW\Codex\UnpackedExecutor\20261129T034430Z-2affead0\HappyWars.exe' }   # $CandSrc: explicit candidate path
$g = Get-CimInstance Win32_Process -Filter "Name='HappyWars.exe'" | Where-Object {
    $_.ExecutablePath -like "$live\*" -or (Get-CimInstance Win32_Process -Filter "ProcessId=$($_.ParentProcessId)").Name -eq 'Start163.exe' } | Select-Object -First 1
if (-not $g) { throw 'no launcher-started release client running' }
$par = Get-CimInstance Win32_Process -Filter "ProcessId=$($g.ParentProcessId)"
if (-not $par) { throw "handoff parent $($g.ParentProcessId) is gone" }
$c = [string]$g.CommandLine; $i = $c.LastIndexOf('" '); $args1 = $c.Substring($i + 2).Trim()
"release pid=$($g.ProcessId) parent=$($par.Name)/$($par.ProcessId) handoff arglen=$($args1.Length)"
if ($Suspend) {
    Add-Type 'using System; using System.Runtime.InteropServices; public static class NS { [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h); [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(int a, bool i, int p); }'
    $h = [NS]::OpenProcess(0x0800, $false, [int]$g.ProcessId)   # PROCESS_SUSPEND_RESUME
    "release suspended status=0x{0:X}" -f [NS]::NtSuspendProcess($h)
}
$run = 'C:\HW\Claude\native_repair\run_' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Force $run | Out-Null
Copy-Item -LiteralPath $candSrc -Destination "$run\HappyWars.exe"
$hash = (Get-FileHash -Algorithm SHA256 "$run\HappyWars.exe").Hash.ToLower()
if ($hash -ne $Expect) { throw "unexpected candidate hash $hash" }
Get-ChildItem -LiteralPath $live -File | Where-Object { $_.Name -ne 'HappyWars.exe' -and $_.Extension -in '.dll', '.txt', '.ini', '.cfg' } |
    ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $run }
New-Item -ItemType Junction -Path "$run\Data" -Target "$live\Data" | Out-Null
Copy-Item '\\vboxsvr\HappyWars\work\claude\native_repair\hwrepair.py' $run
$cfg = @{
    exe = "$run\HappyWars.exe"; cwd = $run; args = $args1; out = "$run\capture"; kill_after_s = $Secs; detach_at_limit = [bool]$Detach; detach_after_entry = [bool]$DetachEntry
    image_size = 0x3352a00
    protect_on_entry = @(@{ rva = '0x1000'; size = '0x1385200'; prot = '0x40' }, @{ rva = '0x24CF000'; size = '0xE83A00'; prot = '0x40' }, @{ rva = '0x23C5000'; size = '0x10A000'; prot = '0x40' }, @{ rva = '0x1387000'; size = '0x267600'; prot = '0x40' }, @{ rva = '0x2357000'; size = '0x200'; prot = '0x40' })
    redirect_entry_rva = '0xC5DA8B'
    sample_at_s = @([int]($Secs * 0.5), [int]($Secs - 3)); breakpoints = @($Bps | Where-Object { $_ }); poll = @()   # $Bps: optional hwrepair breakpoint list
}
[IO.File]::WriteAllText("$run\cfg.json", ($cfg | ConvertTo-Json -Depth 5))
"run=$run candidate=$hash files=" + ((Get-ChildItem $run -File | ForEach-Object Name) -join ',')
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$ErrorActionPreference = 'Continue'
& 'C:\HW\python\python.exe' -B "$run\hwrepair.py" "$run\cfg.json" 2>&1 | ForEach-Object { "$_" }
"exit=$LASTEXITCODE"
$log = Get-Content "$run\capture\capture.jsonl"
Start-Sleep 5
$log = Get-Content "$run\capture\capture.jsonl"
$log | Where-Object { $_ -notmatch '"kind": "dll"' } | Select-Object -First 80
"dll_count=" + @($log | Where-Object { $_ -match '"kind": "dll"' }).Count
$cp = Get-Process HappyWars -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$run\*" }
if ($cp) { "candidate alive pid=$($cp.Id) title='$($cp.MainWindowTitle)' responding=$($cp.Responding)" } else { 'candidate not running' }
