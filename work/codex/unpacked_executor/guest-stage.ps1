param(
    [string]$RunDirectory,
    [string]$HostRunShare,
    [string]$RecoveryShare,
    [string]$DatasetId
)
$ErrorActionPreference = 'Stop'
$cache = Join-Path 'C:\HW\Codex\UnpackedExecutor\assets' $DatasetId
if ($DatasetId -notmatch '^[0-9a-f]{64}$') { throw 'Invalid dataset manifest digest.' }
if ([System.IO.Path]::GetDirectoryName($RunDirectory) -ne 'C:\HW\Codex\UnpackedExecutor') {
    throw 'Run path must be directly below the executor root.'
}
New-Item -ItemType Directory -Path $RunDirectory | Out-Null
Copy-Item -Path (Join-Path $HostRunShare 'inputs\*') -Destination $RunDirectory
$verified = Join-Path $cache 'verified.json'
New-Item -ItemType Directory -Path $cache -Force | Out-Null
if (-not (Test-Path -LiteralPath $verified)) {
    $free = (Get-PSDrive C).Free
    if ($free -lt 5200000000) { throw 'Guest has insufficient free disk space for the decoded Data cache.' }
    & robocopy.exe (Join-Path $RecoveryShare 'Data') (Join-Path $cache 'Data') /E /NFL /NDL /NJH /NJS /NP /R:1 /W:1
    if ($LASTEXITCODE -ge 8) { throw "Asset copy failed with robocopy exit $LASTEXITCODE" }
    Copy-Item -LiteralPath (Join-Path $RecoveryShare 'manifest.json') -Destination (Join-Path $cache 'manifest.json')
}
$verifyScript = @'
import hashlib, json, sys
from pathlib import Path
cache=Path(sys.argv[1])
expected=sys.argv[2]
manifest=cache/"manifest.json"
assert hashlib.sha256(manifest.read_bytes()).hexdigest()==expected, "Manifest hash mismatch"
rows=json.loads(manifest.read_bytes())["entries"]
root=cache/"Data"
for row in rows:
    p=root/row["path"]
    with p.open("rb") as f:
        actual=hashlib.file_digest(f,"sha256").hexdigest()
    assert p.stat().st_size==row["output_bytes"] and actual==row["output_sha256"], row["path"]
assert len(rows)==1241
(cache/"verified.json").write_text(json.dumps({"files":len(rows),"manifest_sha256":expected}))
print("Guest verified 1241 recovered asset hashes")
'@
$verifyPath = Join-Path $RunDirectory 'verify_assets.py'
$verifyScript | Set-Content -LiteralPath $verifyPath -Encoding UTF8
& 'C:\HW\python\python.exe' -B $verifyPath $cache $DatasetId
if ($LASTEXITCODE -ne 0) { throw 'Guest asset verification failed.' }
New-Item -ItemType Junction -Path (Join-Path $RunDirectory 'Data') -Target (Join-Path $cache 'Data') | Out-Null
'Staged native executable and verified Data junction.'
