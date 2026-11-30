$ErrorActionPreference = 'Stop'
$packagePath = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$expectedPath = 'C:\Users\Perfectsyn\Downloads\Happy Wars\work\codex\data_recovery_20261128'
if ($packagePath -ne $expectedPath) {
    throw 'Recovery directory differs from the expected target.'
}
$logPath = Join-Path $PSScriptRoot 'access_repair.log'
& icacls.exe (Join-Path $packagePath 'BRES-members') /reset /T /C 2>&1 | Out-File -LiteralPath $logPath -Encoding utf8
if ($LASTEXITCODE -ne 0) { throw 'Some archive permissions could not be reset. See access_repair.log.' }
& icacls.exe (Join-Path $packagePath 'archive_manifest.json') /reset 2>&1 | Out-File -LiteralPath $logPath -Append -Encoding utf8
if ($LASTEXITCODE -ne 0) { throw 'Archive index permissions could not be reset. See access_repair.log.' }
Add-Content -LiteralPath $logPath -Value 'Completed permission inheritance reset.'
