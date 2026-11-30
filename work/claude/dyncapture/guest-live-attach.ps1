# Guest-side: arm hwcapture2 in attach mode for the launcher-started HappyWars.exe (it waits for the process, attaches,
# logs first-chance exceptions with registers and the stack chain, detaches at the time limit; never kills).
$run = 'C:\HW\Claude\live\20261129T111701'
$cap = 'C:\HW\Claude\liveattach\' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Force $cap | Out-Null
Copy-Item '\\vboxsvr\HappyWars\work\claude\dyncapture\hwcapture2.py' $cap -Force
$cfg = @{ exe = (Join-Path $run 'HappyWars.exe'); attach_name = 'HappyWars.exe'; attach_wait_s = 600; out = (Join-Path $cap 'capture');
          kill_after_s = 900; image_size = 0x3352a00; breakpoints = @(@{ label = 'decl_fail'; rva = '0x106a59f'; type = 'exec'; max_hits = 3; dump = @() }, @{ label = 'loop2_fail'; rva = '0x106a5d6'; type = 'exec'; max_hits = 3; dump = @() }, @{ label = 'loop3_fail'; rva = '0x106a61c'; type = 'exec'; max_hits = 3; dump = @() }, @{ label = 'check_A530_ret'; rva = '0x106b0d3'; type = 'exec'; max_hits = 3; dump = @() }); poll = @(); sample_at_s = @() }
[IO.File]::WriteAllText((Join-Path $cap 'cfg.json'), ($cfg | ConvertTo-Json -Depth 5))
$p = Start-Process 'C:\HW\python\python.exe' -ArgumentList @('-B', (Join-Path $cap 'hwcapture2.py'), (Join-Path $cap 'cfg.json')) -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $cap 'stderr.txt')
"armed pid=$($p.Id) out=$cap"
