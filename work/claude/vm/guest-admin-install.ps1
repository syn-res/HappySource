# Runs once, elevated, inside the HappyWars Rebuild VM: installs Visual Studio 2026 Build Tools (MSVC v145, Windows
# SDK 10.0.26100, CMake), matching the host build (build/claude-dev: Visual Studio 18 2026, v145, SDK 26100).
$log = 'C:\HW\setup\admin.log'
"start $(Get-Date -Format o)" | Out-File $log
$vsArgs = @('--passive', '--wait', '--norestart', '--nocache',
    '--add', 'Microsoft.VisualStudio.Workload.VCTools',
    '--add', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
    '--add', 'Microsoft.VisualStudio.Component.Windows11SDK.26100',
    '--add', 'Microsoft.VisualStudio.Component.VC.CMake.Project')
$p = Start-Process 'C:\HW\setup\vs_buildtools.exe' -ArgumentList $vsArgs -Wait -PassThru
"vs_buildtools exit $($p.ExitCode) $(Get-Date -Format o)" | Out-File $log -Append
'done' | Out-File 'C:\HW\setup\admin.done'
