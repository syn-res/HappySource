# Guest-side: force WPF software rendering for this user (VirtualBox WDDM 3D leaves WPF windows blank), close the
# launcher instances started by earlier runs, and start one fresh launcher from the test folder.
# Revert: Remove-ItemProperty 'HKCU:\Software\Microsoft\Avalon.Graphics' -Name DisableHWAcceleration
New-Item -Force 'HKCU:\Software\Microsoft\Avalon.Graphics' | Out-Null
Set-ItemProperty 'HKCU:\Software\Microsoft\Avalon.Graphics' -Name DisableHWAcceleration -Value 1 -Type DWord
Get-Process HappyWarsLauncher -ErrorAction SilentlyContinue | ForEach-Object { "closing launcher pid=$($_.Id)"; $_.CloseMainWindow() | Out-Null; Start-Sleep 2; if (-not $_.HasExited) { $_.Kill() } }
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$run = 'C:\HW\Claude\live\20261129T111701'
$l = Start-Process (Join-Path $run 'HappyWarsLauncher.exe') -WorkingDirectory $run -PassThru
Start-Sleep 8
"launcher pid=$($l.Id) alive=$(-not $l.HasExited)"
