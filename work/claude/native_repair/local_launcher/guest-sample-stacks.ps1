# Guest-side: attach hwcapture2 to the running HappyWars.exe, sample every thread's registers and stack chain once
# (t=1 s), detach (never kills). Prints the samples for threads whose stack holds image return addresses.
$cap = 'C:\HW\Claude\localattach\' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Force $cap | Out-Null
Copy-Item '//vboxsvr/HappyWars/work/claude/dyncapture/hwcapture2.py' $cap -Force
$cfg = @{ exe = 'C:\HW\Claude\local\HappyWars.exe'; attach_name = 'HappyWars.exe'; attach_wait_s = 10; out = (Join-Path $cap 'capture');
          kill_after_s = 4; image_size = 0x3352a00; breakpoints = @(); poll = @(); sample_at_s = @(1) }
[IO.File]::WriteAllText((Join-Path $cap 'cfg.json'), ($cfg | ConvertTo-Json -Depth 5))
& 'C:\HW\python\python.exe' -B (Join-Path $cap 'hwcapture2.py') (Join-Path $cap 'cfg.json') 2>&1 | Select-Object -Last 3
Get-Content (Join-Path $cap 'capture\capture.jsonl') | Where-Object { $_ -match '"kind": "sample"' -and $_ -match '0x1[0-3][0-9a-f]{6}' } | ForEach-Object { $_.Substring(0, [Math]::Min(1800, $_.Length)) }
