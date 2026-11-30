# Guest-side, read only: Steam sign-in state (ActiveUser, offline flag, remembered account) and Steam's visible windows.
$ap = Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue
"ActiveUser=$($ap.ActiveUser) pid=$($ap.pid)"
$s = Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue
"AutoLoginUser set=$([bool]$s.AutoLoginUser) RememberPassword=$($s.RememberPassword) Offline=$($s.Offline)"
$lu = 'C:\Program Files (x86)\Steam\config\loginusers.vdf'
if (Test-Path $lu) { (Get-Content $lu -Raw) -split "`n" | Where-Object { $_ -match 'RememberPassword|WantsOfflineMode|SkipOfflineModeWarning|AllowAutoLogin|MostRecent' } | ForEach-Object { "  " + $_.Trim() } }
Get-Process steam, steamwebhelper -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowTitle } | ForEach-Object { "window: $($_.ProcessName) '$($_.MainWindowTitle)'" }
