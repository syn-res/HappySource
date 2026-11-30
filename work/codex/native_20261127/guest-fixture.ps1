$ErrorActionPreference = 'Stop'
$task = 'C:\HW\codex-native-20261127'
$share = '\\vboxsvr\HappyWars\work\codex\native_20261127\fixture'
robocopy $share "$task\fixture" /E /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Fixture copy failed ($LASTEXITCODE)" }
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ErrorActionPreference = 'Continue'
& $cmake -S "$task\fixture" -B "$task\fixture-build" -G 'Visual Studio 18 2026' -A x64 -DCMAKE_SYSTEM_VERSION=10.0.26100.0 *> "$task\fixture-configure.log"
if ($LASTEXITCODE) { Get-Content "$task\fixture-configure.log" -Tail 20; throw 'Fixture configure failed' }
& $cmake --build "$task\fixture-build" --config Release -- /m:2 /v:minimal /nologo *> "$task\fixture-build.log"
if ($LASTEXITCODE) { Get-Content "$task\fixture-build.log" -Tail 24; throw 'Fixture build failed' }
& "$task\fixture-build\Release\check_gameplay.exe"
if ($LASTEXITCODE) { throw "Gameplay fixture failed ($LASTEXITCODE)" }
