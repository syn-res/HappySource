# Inside the VM: AddressSanitizer build of hwrt into C:\HW\HappyWars\build\vm-asan (RelWithDebInfo, /fsanitize=address)
# to locate heap corruption. Uses the source already synced by guest-build.ps1.
$root = 'C:\HW\HappyWars'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$asanDll = Get-ChildItem "$vs\VC\Tools\MSVC" -Recurse -Filter 'clang_rt.asan_dynamic-x86_64.dll' -ErrorAction SilentlyContinue | Where-Object FullName -match 'Hostx64\\x64' | Select-Object -First 1
"asan runtime: " + $(if ($asanDll) { $asanDll.FullName } else { 'MISSING' })
$build = "$root\build\vm-asan"
if (-not (Test-Path "$build\hwrt.vcxproj")) {
    cmd /c "`"$cmake`" -S `"$root\src`" -B `"$build`" -G `"Visual Studio 18 2026`" -A x64 -DCMAKE_SYSTEM_VERSION=10.0.26100.0 `"-DCMAKE_CXX_FLAGS=/DWIN32 /D_WINDOWS /EHsc /fsanitize=address /Zi`" `"-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /fsanitize=address /Zi`" > `"$root\build\vm-asan-configure.log`" 2>&1"
    "configure exit $LASTEXITCODE"
}
$log = "$root\build\vm-asan-build.log"
$p = Start-Process $cmake -ArgumentList '--build', $build, '--config', 'RelWithDebInfo', '--target', 'hwrt', '--', '/m:3', '/v:minimal', '/nologo' `
    -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
$null = $p.Handle; $p.PriorityClass = 'BelowNormal'; $p.WaitForExit()
Select-String -Path $log -Pattern ' error |hwrt.vcxproj ->' | Select-Object -Last 6 | ForEach-Object { $_.Line.Trim() }
"build exit $($p.ExitCode)"
if ($asanDll -and (Test-Path "$build\RelWithDebInfo")) { Copy-Item $asanDll.FullName "$build\RelWithDebInfo\" -Force }
