# Guest-side, read only: Steam process vs ActiveProcess registry, recent lines of Steam's connection / bootstrap logs
# that mention offline mode or login, and whether the account has offline credentials cached.
$ap = Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue
"ActiveProcess: pid=$($ap.pid) ActiveUser=$($ap.ActiveUser) SteamClientDll=$($ap.SteamClientDll)"
Get-Process steam -ErrorAction SilentlyContinue | ForEach-Object { "steam.exe pid=$($_.Id) start=$($_.StartTime)" }
$logs = 'C:\Program Files (x86)\Steam\logs'
foreach ($f in 'connection_log.txt', 'bootstrap_log.txt', 'cloud_log.txt') {
    $p = Join-Path $logs $f
    if (Test-Path $p) { "--- $f (matching tail)"; Get-Content $p -Tail 400 | Where-Object { $_ -match 'offline|Offline|logon|LogOn|Logged|login|ActiveUser|cached|credential' } | Select-Object -Last 15 }
}
$cfg = 'C:\Program Files (x86)\Steam\config\config.vdf'
if (Test-Path $cfg) { "config.vdf has ConnectCache: " + [bool]((Get-Content $cfg -Raw) -match 'ConnectCache') }
"ssfn files: " + @(Get-ChildItem 'C:\Program Files (x86)\Steam' -Filter 'ssfn*' -ErrorAction SilentlyContinue).Count
