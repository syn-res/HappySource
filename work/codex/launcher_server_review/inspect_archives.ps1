param()
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$reviewRoot = [IO.Path]::GetFullPath($PSScriptRoot)
$sourceRoot = Join-Path $reviewRoot 'sources'
[IO.Directory]::CreateDirectory($sourceRoot) | Out-Null
$manifest = @()
foreach ($archiveName in @('happy-wars-launcher-main.zip', 'happy-wars-server-main.zip')) {
    $archivePath = Join-Path 'C:\Users\Perfectsyn\Downloads' $archiveName
    $zip = [IO.Compression.ZipFile]::OpenRead($archivePath)
    try {
        $files = @()
        $expandedBytes = 0L
        $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName.Replace('\', '/')
            if ($name.EndsWith('/')) { continue }
            if ($name.Contains(':') -or $name.StartsWith('/') -or ($name.Split('/') -contains '..')) {
                throw "Unsafe archive path: $name"
            }
            if ($entry.Length -gt 20MB) { throw "Oversize entry: $name" }
            $unixType = ($entry.ExternalAttributes -shr 16) -band 0xF000
            if ($unixType -eq 0xA000) { throw "Archive symlink: $name" }
            $target = [IO.Path]::GetFullPath((Join-Path $sourceRoot $name))
            if (-not $target.StartsWith($sourceRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
                throw "Path escapes private sources directory: $name"
            }
            if (-not $seen.Add($target)) { throw "Duplicate archive path: $name" }
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
            $inputStream = $entry.Open()
            $buffer = [IO.MemoryStream]::new()
            try { $inputStream.CopyTo($buffer); $bytes = $buffer.ToArray() }
            finally { $inputStream.Dispose(); $buffer.Dispose() }
            $sha = [Security.Cryptography.SHA256]::Create()
            try { $hash = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '').ToLowerInvariant() }
            finally { $sha.Dispose() }
            if ([IO.File]::Exists($target)) {
                if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) {
                    throw "Existing extracted file differs; refusing overwrite: $name"
                }
            } else { [IO.File]::WriteAllBytes($target, $bytes) }
            $files += [ordered]@{ path = $name; size = $entry.Length; sha256 = $hash }
            $expandedBytes += $entry.Length
        }
        $manifest += [ordered]@{
            archive = $archivePath
            sha256 = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
            file_count = $files.Count
            expanded_bytes = $expandedBytes
            files = $files
        }
    } finally { $zip.Dispose() }
}
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $reviewRoot 'archive_manifest.json') -Encoding utf8
$manifest | ForEach-Object { [pscustomobject]@{ archive = $_.archive; sha256 = $_.sha256; files = $_.file_count; bytes = $_.expanded_bytes } } | ConvertTo-Json
