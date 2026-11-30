$ErrorActionPreference = 'Stop'
$task = 'C:\HW\codex-native-20261127'
$share = '\\vboxsvr\HappyWars'
New-Item -ItemType Directory -Force $task | Out-Null
robocopy "$share\src" "$task\src" /E /XD __pycache__ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
if ($LASTEXITCODE -ge 8) { throw "Source copy failed ($LASTEXITCODE)" }
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$ErrorActionPreference = 'Continue' # Windows PowerShell wraps native stderr, including CMake warnings.
& $cmake -S "$task\src" -B "$task\build" -G 'Visual Studio 18 2026' -A x64 -DCMAKE_SYSTEM_VERSION=10.0.26100.0 *> "$task\configure.log"
if ($LASTEXITCODE) { Get-Content "$task\configure.log" -Tail 15; throw 'Configure failed' }
& $cmake --build "$task\build" --config Release --target hwrt -- /m:3 /v:minimal /nologo *> "$task\build.log"
if ($LASTEXITCODE) { Get-Content "$task\build.log" -Tail 25; throw 'Build failed' }
"Built hwrt $( (Get-FileHash "$task\build\Release\hwrt.exe").Hash )"
