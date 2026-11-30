# Guest-side (VM only): put Steam into Offline Mode the way Steam > "Go Offline" does (loginusers.vdf WantsOfflineMode 1,
# SkipOfflineModeWarning 1 for the remembered account), restart Steam and wait for the signed-in user.
# Revert: $Off = '0' (prepend) sets both back to 0.
if (-not $Off) { $Off = '1' }
$lu = 'C:\Program Files (x86)\Steam\config\loginusers.vdf'
Get-Process steam, steamwebhelper -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 3
if (-not (Test-Path "$lu.claude-backup")) { Copy-Item $lu "$lu.claude-backup" }
$t = Get-Content $lu -Raw
$t = $t -replace '("WantsOfflineMode"\s+)"\d"', "`$1`"$Off`"" -replace '("SkipOfflineModeWarning"\s+)"\d"', "`$1`"$Off`""
[IO.File]::WriteAllText($lu, $t)
(Get-Content $lu) | Where-Object { $_ -match 'WantsOfflineMode|SkipOfflineModeWarning' } | ForEach-Object { "  " + $_.Trim() }
Set-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -Name ActiveUser -Value 0 -ErrorAction SilentlyContinue
Start-Process 'C:\Program Files (x86)\Steam\steam.exe'
$i = 0
while ($i -lt 90 -and -not ((Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess').ActiveUser -gt 0)) { Start-Sleep 2; $i += 2 }
"ActiveUser=$((Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess').ActiveUser) after ${i}s"
