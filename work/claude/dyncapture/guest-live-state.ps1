# Guest-side: hashes of the test folder's binaries and what REPAIR moved aside (read only).
$run = 'C:\HW\Claude\live\20261129T111701'
foreach ($f in 'HappyWars.exe', 'LauncherDll.dll', 'steam_api.dll', 'sdkencryptedappticket.dll', 'HappyWarsLauncher.exe') {
  $p = Join-Path $run $f; if (Test-Path $p) { "$f " + (Get-FileHash -Algorithm SHA256 $p).Hash.ToLower() } }
$rm = Join-Path $run 'Removed by Rally Point'
"removed files=" + @(Get-ChildItem -LiteralPath $rm -Recurse -File -ErrorAction SilentlyContinue).Count
Get-ChildItem -LiteralPath $run -Directory | Select-Object -ExpandProperty Name
"reference Data files=" + @(Get-ChildItem C:\HW\HappyWars\Data -Recurse -File).Count + " test Data files=" + @(Get-ChildItem (Join-Path $run 'Data') -Recurse -File).Count
