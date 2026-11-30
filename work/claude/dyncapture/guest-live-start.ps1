# Guest-side: start Steam (saved sign-in), wait for the signed-in user, then start the Rally Point launcher from the
# test folder. PATH = machine + user (user PATH carries C:\HW\Claude\dxrt).
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
if (-not (Get-Process steam -ErrorAction SilentlyContinue)) {
    Set-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -Name ActiveUser -Value 0 -ErrorAction SilentlyContinue
    Start-Process 'C:\Program Files (x86)\Steam\steam.exe'
}
$t = 0
while ($t -lt 150 -and -not ((Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue).ActiveUser -gt 0)) { Start-Sleep 2; $t += 2 }
"steam user=" + (Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess').ActiveUser + " after ${t}s"
$run = 'C:\HW\Claude\live\20261129T111701'
$l = Start-Process (Join-Path $run 'HappyWarsLauncher.exe') -WorkingDirectory $run -PassThru
"launcher pid=$($l.Id)"
