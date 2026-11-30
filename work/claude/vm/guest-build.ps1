# Inside the HappyWars Rebuild VM: sync the source from the host share (read-only), then build hwrt (Release, x64,
# Visual Studio 18 2026 Build Tools) into C:\HW\HappyWars\build\vm at below-normal priority. Edits are made on the
# host copy; the VM does the compiling and testing.
# Usage (host): Invoke-Guest.ps1 -File work\claude\vm\guest-build.ps1 -TimeoutSec 3600
$share = '\\vboxsvr\HappyWars'; $root = 'C:\HW\HappyWars'
robocopy "$share\src" "$root\src" /MIR /XD __pycache__ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
robocopy "$share\tests" "$root\tests" /MIR /XD __pycache__ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
foreach ($f in 'bfbr_decode.py') { Copy-Item "$share\$f" "$root\$f" -Force }
robocopy "$share\work\claude" "$root\work\claude" *.py *.json /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path $cmake)) { throw "cmake not found under $vs" }
$build = "$root\build\vm"
if (-not (Test-Path "$build\hwrt.vcxproj")) {  # configure (CMake warnings go to stderr; keep only the outcome)
    cmd /c "`"$cmake`" -S `"$root\src`" -B `"$build`" -G `"Visual Studio 18 2026`" -A x64 -DCMAKE_SYSTEM_VERSION=10.0.26100.0 > `"$root\build\vm-configure.log`" 2>&1"
    "configure exit $LASTEXITCODE"
    Get-Content "$root\build\vm-configure.log" | Select-String 'Error|Generating done|Build files' | ForEach-Object { $_.Line }
}
$log = "$root\build\vm-build.log"
$p = Start-Process $cmake -ArgumentList '--build', $build, '--config', 'Release', '--target', 'hwrt', '--', '/m:3', '/v:minimal', '/nologo' `
    -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
$null = $p.Handle  # cache the handle so ExitCode is available after exit
$p.PriorityClass = 'BelowNormal'
$p.WaitForExit()
Select-String -Path $log -Pattern ' error |hwrt.vcxproj ->' | Select-Object -Last 8 | ForEach-Object { $_.Line.Trim() }
"build exit $($p.ExitCode)"
$exe = "$build\Release\hwrt.exe"
if (Test-Path $exe) { "hwrt.exe sha256 " + (Get-FileHash $exe).Hash.ToLower() }
