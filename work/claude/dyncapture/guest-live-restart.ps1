# Guest-side: keep the DirectX June 2010 runtime DLLs outside the game folder (the launcher rejects extra files) and
# start the launcher with that folder on PATH for this process tree only. No system or registry change.
$run = 'C:\HW\Claude\live\20261129T111701'
$dx = 'C:\HW\Claude\dxrt'
New-Item -ItemType Directory -Force $dx | Out-Null
Get-Process HappyWarsLauncher -ErrorAction SilentlyContinue | Stop-Process -Confirm:$false
Start-Sleep 1
foreach ($f in 'd3dx9_43.dll', 'X3DAudio1_7.dll', 'XINPUT1_3.dll') {
    $p = Join-Path $run $f
    if (Test-Path $p) { Move-Item -LiteralPath $p -Destination (Join-Path $dx $f) -Force }
    $s = Get-AuthenticodeSignature (Join-Path $dx $f)
    "$f signature=$($s.Status) signer=$($s.SignerCertificate.Subject)"
}
"extra in game folder: " + (@('d3dx9_43.dll', 'X3DAudio1_7.dll', 'XINPUT1_3.dll') | Where-Object { Test-Path (Join-Path $run $_) }).Count
$env:Path = "$dx;$env:Path"
$l = Start-Process (Join-Path $run 'HappyWarsLauncher.exe') -WorkingDirectory $run -PassThru
"launcher pid=$($l.Id)"
