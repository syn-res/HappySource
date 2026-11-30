param()
$ErrorActionPreference = 'Stop'
$manifest = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'archive_manifest.json') -Raw | ConvertFrom-Json
$source = Join-Path $PSScriptRoot 'sources\HappyWarsRecompiled-main'
$project = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$failures = @()
if ((Get-FileHash -LiteralPath $manifest.archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $manifest.sha256) { $failures += 'archive' }
foreach ($file in $manifest.files) {
    $path = Join-Path (Join-Path $PSScriptRoot 'sources') $file.path
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.sha256) { $failures += $file.path }
}
$audit = Get-Content -LiteralPath (Join-Path $project 'docs\EDITABILITY_AUDIT.json') -Raw | ConvertFrom-Json
$originalFailures = @()
foreach ($file in $audit.data_source_manifest) {
    if ((Get-FileHash -LiteralPath (Join-Path $project $file.path) -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.source_sha256) { $originalFailures += $file.path }
}
foreach ($file in $audit.binary_reference) {
    if ((Get-FileHash -LiteralPath (Join-Path $project $file.path) -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.sha256) { $originalFailures += $file.path }
}
$allFiles = @(Get-ChildItem -LiteralPath $source -Recurse -File)
$profile = Get-Content -LiteralPath (Join-Path $source 'ports\tu46\profile.json') -Raw | ConvertFrom-Json
$report = [ordered]@{
    scope = 'Static review and archive/source/original-input integrity only; no archived code, builds, applications or test suites executed'
    archive_sha256 = $manifest.sha256
    source_files_checked = $manifest.file_count
    expanded_bytes = $manifest.expanded_bytes
    source_hash_failures = $failures
    target = 'Xbox 360 PowerPC -> Windows x64 via ReXGlue; separate base and TU46 profiles'
    tu46_profile = $profile
    generated_game_cpp_in_archive = @($allFiles | Where-Object { $_.FullName -match '[\\/]generated[\\/]default[\\/].*\.cpp$' }).Count
    xex_files_in_archive = @($allFiles | Where-Object { $_.Extension -eq '.xex' }).Count
    native_binaries_in_archive = @($allFiles | Where-Object { $_.Extension -in @('.exe', '.dll', '.lib') }).Count
    license_files_in_archive = @($allFiles | Where-Object { $_.Name -match '^(LICENSE|COPYING|NOTICE)(\.|$)' }).Count
    sdk_bundle_in_archive = Test-Path -LiteralPath (Join-Path $source 'tools\sdk')
    original_data_files_checked = $audit.data_source_manifest.Count
    reference_binaries_checked = $audit.binary_reference.Count
    original_hash_failures = $originalFailures
    passed = ($failures.Count -eq 0 -and $originalFailures.Count -eq 0)
}
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'validation.json') -Encoding utf8
$report | ConvertTo-Json -Depth 6
if (-not $report.passed) { exit 1 }
