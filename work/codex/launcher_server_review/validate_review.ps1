param()
$ErrorActionPreference = 'Stop'
$reviewRoot = $PSScriptRoot
$projectRoot = [IO.Path]::GetFullPath((Join-Path $reviewRoot '..\..\..'))
$manifest = @(Get-Content -LiteralPath (Join-Path $reviewRoot 'archive_manifest.json') -Raw | ConvertFrom-Json)
$archiveFailures = @()
$sourceFailures = @()
$sourceCount = 0
foreach ($archive in $manifest) {
    if ((Get-FileHash -LiteralPath $archive.archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $archive.sha256) {
        $archiveFailures += $archive.archive
    }
    foreach ($file in $archive.files) {
        $target = Join-Path (Join-Path $reviewRoot 'sources') $file.path
        if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.sha256) {
            $sourceFailures += $file.path
        }
        $sourceCount++
    }
}
$audit = Get-Content -LiteralPath (Join-Path $projectRoot 'docs\EDITABILITY_AUDIT.json') -Raw | ConvertFrom-Json
$originalFailures = @()
foreach ($file in $audit.data_source_manifest) {
    $target = Join-Path $projectRoot $file.path
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.source_sha256) {
        $originalFailures += $file.path
    }
}
foreach ($file in $audit.binary_reference) {
    $target = Join-Path $projectRoot $file.path
    if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.sha256) {
        $originalFailures += $file.path
    }
}
$crosscheck = Get-Content -LiteralPath (Join-Path $reviewRoot 'data_crosscheck.json') -Raw | ConvertFrom-Json
$dataFailures = @()
foreach ($file in $crosscheck.files) {
    if ((Get-FileHash -LiteralPath (Join-Path $projectRoot $file.path) -Algorithm SHA256).Hash.ToLowerInvariant() -ne $file.source_sha256) {
        $dataFailures += $file.path
    }
}
$plainJsonRejected = $false
try { [Convert]::FromBase64String(('{"UserID":"0_example"}').Split('_')[0]) | Out-Null }
catch { $plainJsonRejected = $true }
$findings = Get-Content -LiteralPath (Join-Path $reviewRoot 'source_findings.json') -Raw | ConvertFrom-Json
$report = [ordered]@{
    method = 'Static source review, archive/extraction hashes, BFBR literal cross-check and Base64 precondition check. No archived application/service was run or built.'
    archives_checked = $manifest.Count
    extracted_files_checked = $sourceCount
    archive_hash_failures = $archiveFailures
    extracted_hash_failures = $sourceFailures
    original_data_files_checked = $audit.data_source_manifest.Count
    original_reference_binaries_checked = $audit.binary_reference.Count
    original_hash_failures = $originalFailures
    selected_data_crosschecks = $crosscheck.files.Count
    selected_data_hash_failures = $dataFailures
    selected_data_adler_recoveries = @($crosscheck.files | Where-Object { $_.adler_recovered }).Count
    launcher_plain_json_rejected_by_base64_step = $plainJsonRejected
    implemented_server_operations = $findings.server_implemented_operations
    passed = ($archiveFailures.Count -eq 0 -and $sourceFailures.Count -eq 0 -and $originalFailures.Count -eq 0 -and $dataFailures.Count -eq 0 -and $plainJsonRejected)
}
$report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $reviewRoot 'validation.json') -Encoding utf8
$report | ConvertTo-Json -Depth 5
if (-not $report.passed) { exit 1 }
