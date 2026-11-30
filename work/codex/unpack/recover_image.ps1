param(
    [string]$Python = 'C:\Users\Perfectsyn\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
)
$ErrorActionPreference = 'Stop'
$analysisRoot = $PSScriptRoot
$projectRoot = (Resolve-Path -LiteralPath (Join-Path $analysisRoot '..\..\..')).Path
$originalExe = Join-Path $projectRoot 'HappyWars.exe'
$expectedHash = '16b942d1a060fc374040e2a79c904e54dab47dd77f4607d04ab3d3689f50c18c'
if ((Get-FileHash -LiteralPath $originalExe -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expectedHash) {
    throw 'Unsupported executable hash; this recovery is specific to the verified PC 1.70 image.'
}
$nativeSource = Join-Path $analysisRoot 'native'
$nativeBuild = Join-Path $nativeSource 'build'
$nativeOutput = Join-Path $nativeSource 'output'
& cmake -S $nativeSource -B $nativeBuild -G 'Visual Studio 18 2026' -A Win32
if ($LASTEXITCODE -ne 0) { throw 'Recovery helper configuration failed.' }
& cmake --build $nativeBuild --config Release
if ($LASTEXITCODE -ne 0) { throw 'Recovery helper build failed.' }
[System.IO.Directory]::CreateDirectory($nativeOutput) | Out-Null
& (Join-Path $nativeBuild 'Release\hw_decode_image.exe') $originalExe $nativeOutput |
    Tee-Object -FilePath (Join-Path $nativeSource 'run.log')
if ($LASTEXITCODE -ne 0) { throw 'Startup recovery failed; do not treat partial output as recovered code.' }
& $Python -B -X utf8 (Join-Path $analysisRoot 'analyze_recovered.py')
if ($LASTEXITCODE -ne 0) { throw 'Independent code signature verification failed.' }
& $Python -B -X utf8 (Join-Path $analysisRoot 'recover_script_constants.py')
if ($LASTEXITCODE -ne 0) { throw 'Literal constant extraction failed.' }
Copy-Item -LiteralPath (Join-Path $nativeOutput 'HappyWars.native-analysis.exe') -Destination (Join-Path $analysisRoot 'HappyWars.analysis.pe')
& $Python -B -X utf8 (Join-Path $analysisRoot 'verify_originals.py')
if ($LASTEXITCODE -ne 0) { throw 'Original input integrity verification failed.' }
Write-Output 'Verified analysis image: work/codex/unpack/HappyWars.analysis.pe'
Write-Output 'This image is for static reverse engineering, not launching as the game.'
