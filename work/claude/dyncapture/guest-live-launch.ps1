# Guest-side: stage a separate test copy of the installed client and start it through the real launcher
# (user-approved 2026-11-29: live revival sign-in with the user's Steam account). No debugger on this run.
# Sources stay untouched: binaries are copied; Data is a junction to the VM copy (hash-checked afterwards).
$ErrorActionPreference = 'Stop'
$src = 'C:\HW\HappyWars'
$codex = 'C:\HW\Codex\UnpackedExecutor\20261129T034430Z-2affead0'
$run = 'C:\HW\Claude\live\' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Path $run | Out-Null
foreach ($f in 'HappyWars.exe', 'HappyWarsLauncher.exe', 'LauncherDll.dll', 'sdkencryptedappticket.dll', 'steam_api.dll', 'steam_appid.txt') {
    Copy-Item -LiteralPath (Join-Path $src $f) -Destination $run
}
foreach ($f in 'd3dx9_43.dll', 'X3DAudio1_7.dll', 'XINPUT1_3.dll') { Copy-Item -LiteralPath (Join-Path $codex $f) -Destination $run }
foreach ($d in 'de', 'en', 'es', 'fr', 'it', 'ja-JP', 'ko', 'zh-Hant', 'win64') {
    if (Test-Path (Join-Path $src $d)) { Copy-Item -LiteralPath (Join-Path $src $d) -Destination $run -Recurse }
}
New-Item -ItemType Junction -Path (Join-Path $run 'Data') -Target (Join-Path $src 'Data') | Out-Null
$want = @{ 'HappyWars.exe' = '16b942d1a060fc374040e2a79c904e54dab47dd77f4607d04ab3d3689f50c18c';
           'LauncherDll.dll' = '2ac67f24a3606f6195622ee21b7c125183e805edb451341f6229e869810356d0' }
foreach ($k in $want.Keys) {
    $h = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $run $k)).Hash.ToLower()
    if ($h -ne $want[$k]) { throw "$k hash $h differs from the reference" }
    "$k ok"
}
"HappyWarsLauncher.exe sha256=" + (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $run 'HappyWarsLauncher.exe')).Hash.ToLower()
$p = Start-Process -FilePath (Join-Path $run 'HappyWarsLauncher.exe') -WorkingDirectory $run -PassThru
"run=$run launcher pid=$($p.Id)"
