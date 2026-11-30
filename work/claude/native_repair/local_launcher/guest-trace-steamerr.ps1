# Guest-side: arm hwrepair.py in attach mode with exec breakpoints at the two `push 10023` sites ("Be sure you are signed
# in to a Steam account"), start the local launcher (offline), then print the hits with registers and stack chains.
# The debugger detaches at its time limit and never kills the game.
$dst = 'C:\HW\Claude\local'
Get-Process HappyWars, 'HappyWars Local Launcher' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep 2
$cap = 'C:\HW\Claude\localattach\' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Force $cap | Out-Null
Copy-Item '//vboxsvr/HappyWars/work/claude/native_repair/hwrepair.py' $cap -Force
$bps = @(@{ label = 'err10023_a'; rva = '0x2bc155'; type = 'exec'; max_hits = 2; dump = @(@{ reg = 'esp'; off = 0; size = 256 }) },
         @{ label = 'err10023_b'; rva = '0xea00f1'; type = 'exec'; max_hits = 2; dump = @(@{ reg = 'esp'; off = 0; size = 256 }) })
$cfg = @{ exe = "$dst\HappyWars.exe"; attach_name = 'HappyWars.exe'; attach_wait_s = 60; out = (Join-Path $cap 'capture');
          kill_after_s = 45; image_size = 0x3352a00; breakpoints = $bps; poll = @(); sample_at_s = @() }
[IO.File]::WriteAllText((Join-Path $cap 'cfg.json'), ($cfg | ConvertTo-Json -Depth 6))
$dbg = Start-Process 'C:\HW\python\python.exe' -ArgumentList @('-B', (Join-Path $cap 'hwrepair.py'), (Join-Path $cap 'cfg.json')) -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $cap 'stderr.txt')
Start-Sleep 2
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
Start-Process "$dst\HappyWars Local Launcher.exe" -ArgumentList '--no-pause' -WorkingDirectory $dst | Out-Null
$dbg.WaitForExit(80000) | Out-Null
"debugger exit=$($dbg.ExitCode)"
Get-Content (Join-Path $cap 'capture\capture.jsonl') | Where-Object { $_ -notmatch 'kind": "(dll|exception", "code": "0x406d1388)' } | ForEach-Object { $_.Substring(0, [Math]::Min(2500, $_.Length)) }
Get-Content (Join-Path $cap 'stderr.txt') -ErrorAction SilentlyContinue | Select-Object -Last 5
