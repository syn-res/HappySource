# Guest-side, read only: HappyWars.exe processes (path, responding, CPU), and Application-log crash events
# (Application Error 1000 / WER 1001) for HappyWars, dwm, GameBar in the last $Minutes (default 30) minutes.
if (-not $Minutes) { $Minutes = 30 }
Get-CimInstance Win32_Process -Filter "Name='HappyWars.exe'" | ForEach-Object {
    $p = Get-Process -Id $_.ProcessId -ErrorAction SilentlyContinue
    "alive pid=$($_.ProcessId) path=$($_.ExecutablePath) responding=$($p.Responding) cpu=$([int]$p.CPU)s ws=$([int]($p.WorkingSet64/1MB))MB start=$($p.StartTime)" }
Get-WinEvent -FilterHashtable @{ LogName = 'Application'; StartTime = (Get-Date).AddMinutes(-$Minutes); Id = 1000, 1001 } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'HappyWars|dwm|GameBar' } | Select-Object -First 8 | ForEach-Object {
        $m = $_.Message -replace '\s+', ' '; "EVENT $($_.TimeCreated) id=$($_.Id): " + $m.Substring(0, [Math]::Min(420, $m.Length)) }
"now=$(Get-Date -Format T)"
