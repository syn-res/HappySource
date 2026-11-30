# Guest-side: start the launcher from the test folder (PATH incl. dxrt), then report its process/window for 20 s.
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$run = 'C:\HW\Claude\live\20261129T111701'
$l = Start-Process (Join-Path $run 'HappyWarsLauncher.exe') -WorkingDirectory $run -PassThru
"launcher pid=$($l.Id) session=$((Get-Process -Id $l.Id).SessionId)"
foreach ($i in 1..10) {
    Start-Sleep 2
    $p = Get-Process -Id $l.Id -ErrorAction SilentlyContinue
    if (-not $p) { "t=$($i*2)s exited code=$($l.ExitCode)"; break }
    "t=$($i*2)s alive title='$($p.MainWindowTitle)' hwnd=$($p.MainWindowHandle)"
}
Get-Process | Where-Object { $_.MainWindowHandle -ne 0 } | ForEach-Object { "$($_.ProcessName) '$($_.MainWindowTitle)'" }
