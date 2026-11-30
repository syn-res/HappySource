# Inside the VM: optimized build with symbols (RelWithDebInfo) into C:\HW\HappyWars\build\vm-dbg, so crash reports
# carry function names and lines. Syncs the source from the host share first.
$root = 'C:\HW\HappyWars'
robocopy '\\vboxsvr\HappyWars\src' "$root\src" /MIR /XD __pycache__ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$build = "$root\build\vm-dbg"
if (-not (Test-Path "$build\hwrt.vcxproj")) {
    cmd /c "`"$cmake`" -S `"$root\src`" -B `"$build`" -G `"Visual Studio 18 2026`" -A x64 -DCMAKE_SYSTEM_VERSION=10.0.26100.0 > `"$root\build\vm-dbg-configure.log`" 2>&1"
    "configure exit $LASTEXITCODE"
}
$log = "$root\build\vm-dbg-build.log"
$p = Start-Process $cmake -ArgumentList '--build', $build, '--config', 'RelWithDebInfo', '--target', 'hwrt', '--', '/m:3', '/v:minimal', '/nologo' `
    -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
$null = $p.Handle; $p.PriorityClass = 'BelowNormal'; $p.WaitForExit()
Select-String -Path $log -Pattern ' error |hwrt.vcxproj ->' | Select-Object -Last 6 | ForEach-Object { $_.Line.Trim() }
"build exit $($p.ExitCode)"
