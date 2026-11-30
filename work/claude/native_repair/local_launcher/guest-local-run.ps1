# Guest-side: stage the offline local-launcher folder C:\HW\Claude\local (candidate by hash, LauncherDll / Steam DLLs /
# txt from the launcher test folder, Data junction to its release Data, the local launcher), run its --check, then start
# it detached (it keeps running with the game). $Mode = 'check' runs only the check. No Rally Point, no Start163.
if (-not $Mode) { $Mode = 'run' }
$ErrorActionPreference = 'Stop'
$live = 'C:\HW\Claude\live\20261129T111701'
$dst = 'C:\HW\Claude\local'
Get-Process HappyWars, 'HappyWars Local Launcher' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $dst | Out-Null
Copy-Item '//vboxsvr/HappyWars/work/claude/native_repair/candidates/HappyWars.fixedbase.exe' "$dst\HappyWars.exe" -Force
Copy-Item '//vboxsvr/HappyWars/work/claude/native_repair/local_launcher/HappyWars Local Launcher.exe' $dst -Force
New-Item -ItemType Directory -Force (Join-Path $dst 'offline') | Out-Null
Copy-Item '//vboxsvr/HappyWars/work/claude/native_repair/local_launcher/offline/winhttp.dll' (Join-Path $dst 'offline\winhttp.dll') -Force
Get-ChildItem $live -File | Where-Object { $_.Extension -in '.dll', '.txt' } | Copy-Item -Destination $dst -Force
if (-not (Test-Path "$dst\Data")) { New-Item -ItemType Junction -Path "$dst\Data" -Target "$live\Data" | Out-Null }
Remove-Item "$dst\LocalLauncher.log", "$dst\LauncherDll.Event.log" -ErrorAction SilentlyContinue
Get-ChildItem $dst -File | ForEach-Object { "  {0} {1}" -f $_.Name, (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower() }
"network adapters up: " + ((Get-NetAdapter | Where-Object Status -eq 'Up' | ForEach-Object Name) -join ', ')
"internet reachable: " + (Test-NetConnection -ComputerName 1.1.1.1 -Port 443 -InformationLevel Quiet -WarningAction SilentlyContinue)
"steam running: " + [bool](Get-Process steam -ErrorAction SilentlyContinue)
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$ErrorActionPreference = 'Continue'
& "$dst\HappyWars Local Launcher.exe" --check --no-pause | ForEach-Object { "check> $_" }
if ($Mode -eq 'check') { return }
$p = Start-Process "$dst\HappyWars Local Launcher.exe" -ArgumentList '--no-pause' -WorkingDirectory $dst -PassThru
Start-Sleep 12
"launcher pid=$($p.Id) alive=$(-not $p.HasExited)"
Get-Content "$dst\LocalLauncher.log" | Select-Object -Last 14
$g = Get-Process HappyWars -ErrorAction SilentlyContinue
foreach ($x in $g) { "game pid=$($x.Id) path=$($x.Path) title='$($x.MainWindowTitle)' responding=$($x.Responding)" }
