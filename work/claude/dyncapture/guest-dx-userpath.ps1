# Guest-side: put the DirectX June 2010 runtime folder on the RetroniumTest user's PATH (HKCU, no admin), then
# restart Steam so games it starts inherit it. Steam signs back in by itself ("Remember me").
$dx = 'C:\HW\Claude\dxrt'
Get-Process HappyWars -ErrorAction SilentlyContinue | Stop-Process -Confirm:$false
$cur = [Environment]::GetEnvironmentVariable('Path', 'User')
if (($cur -split ';') -notcontains $dx) { [Environment]::SetEnvironmentVariable('Path', ((@($cur, $dx) | Where-Object { $_ }) -join ';'), 'User') }
"user PATH=" + [Environment]::GetEnvironmentVariable('Path', 'User')
$steam = (Get-Process steam -ErrorAction SilentlyContinue | Select-Object -First 1).Path
if (-not $steam) { $steam = 'C:\Program Files (x86)\Steam\steam.exe' }
& $steam -shutdown
$t = 0; while ((Get-Process steam -ErrorAction SilentlyContinue) -and $t -lt 60) { Start-Sleep 1; $t++ }
"steam stopped after ${t}s"
# start Steam with the refreshed environment (user + machine PATH)
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
Start-Process $steam
"steam restarted"
