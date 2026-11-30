param()
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archivePath = 'C:\Users\Perfectsyn\Downloads\HappyWarsRecompiled-main.zip'
$destination = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'sources'))
[IO.Directory]::CreateDirectory($destination) | Out-Null
$zip = [IO.Compression.ZipFile]::OpenRead($archivePath)
$files = @()
$totalBytes = 0L
$seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
try {
    foreach ($entry in $zip.Entries) {
        $name = $entry.FullName.Replace('\', '/')
        if ($name.EndsWith('/')) { continue }
        if ($name.Contains(':') -or $name.StartsWith('/') -or ($name.Split('/') -contains '..')) { throw "Unsafe archive path: $name" }
        if ($entry.Length -gt 25MB -or (($entry.ExternalAttributes -shr 16) -band 0xF000) -eq 0xA000) { throw "Oversize or symbolic-link entry: $name" }
        $target = [IO.Path]::GetFullPath((Join-Path $destination $name))
        if (-not $target.StartsWith($destination + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) { throw "Archive path escapes sources: $name" }
        if (-not $seen.Add($target)) { throw "Duplicate archive path: $name" }
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target)) | Out-Null
        $stream = $entry.Open()
        $buffer = [IO.MemoryStream]::new()
        try { $stream.CopyTo($buffer); $bytes = $buffer.ToArray() }
        finally { $stream.Dispose(); $buffer.Dispose() }
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $hash = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '').ToLowerInvariant() }
        finally { $sha.Dispose() }
        if ([IO.File]::Exists($target)) {
            if ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant() -ne $hash) { throw "Existing file differs: $name" }
        } else { [IO.File]::WriteAllBytes($target, $bytes) }
        $files += [ordered]@{ path = $name; bytes = $entry.Length; sha256 = $hash }
        $totalBytes += $entry.Length
    }
} finally { $zip.Dispose() }
$manifest = [ordered]@{ archive = $archivePath; sha256 = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant(); file_count = $files.Count; expanded_bytes = $totalBytes; files = $files }
$manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $PSScriptRoot 'archive_manifest.json') -Encoding utf8
[pscustomobject]@{ sha256 = $manifest.sha256; file_count = $files.Count; expanded_bytes = $totalBytes } | ConvertTo-Json
