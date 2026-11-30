# Guest-side: write C:\HW\Claude\local\LocalLauncher.ini from $Ini (prepend), end the game / launcher, start the launcher
# again detached and print its log tail and the game process state after 15 s.
$dst = 'C:\HW\Claude\local'
Get-Process HappyWars, 'HappyWars Local Launcher' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep 2
[IO.File]::WriteAllText("$dst\LocalLauncher.ini", $Ini)
"ini: " + ($Ini -replace "`r?`n", ' | ')
Remove-Item "$dst\LocalLauncher.log" -ErrorAction SilentlyContinue
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$p = Start-Process "$dst\HappyWars Local Launcher.exe" -ArgumentList '--no-pause' -WorkingDirectory $dst -PassThru
Start-Sleep 15
Get-Content "$dst\LocalLauncher.log" | Select-String 'payload|running|ERROR|exited'
foreach ($x in Get-Process HappyWars -ErrorAction SilentlyContinue) { "game pid=$($x.Id) title='$($x.MainWindowTitle)' responding=$($x.Responding)" }
