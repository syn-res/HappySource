# Elevated, inside the VM: add the MSVC AddressSanitizer component to the installed Build Tools.
$log = 'C:\HW\setup\admin-asan.log'
"start $(Get-Date -Format o)" | Out-File $log
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$p = Start-Process 'C:\HW\setup\vs_buildtools.exe' -ArgumentList @('modify', '--installPath', "`"$vs`"", '--passive', '--wait', '--norestart',
    '--add', 'Microsoft.VisualStudio.Component.VC.ASAN') -Wait -PassThru
"exit $($p.ExitCode) $(Get-Date -Format o)" | Out-File $log -Append
'done' | Out-File 'C:\HW\setup\admin-asan.done'
