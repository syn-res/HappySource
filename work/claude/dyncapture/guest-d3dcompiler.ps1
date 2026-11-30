# Guest-side: fetch Microsoft's DirectX June 2010 redistributable, verify its signature, extract it (no install, no
# admin), and copy the x86 D3DCompiler_43.dll (needed by d3dx9_43!D3DXCompileShader) into C:\HW\Claude\dxrt.
$ErrorActionPreference = 'Stop'
$w = 'C:\HW\Claude\dxredist'
New-Item -ItemType Directory -Force $w, "$w\x" | Out-Null
$exe = Join-Path $w 'directx_Jun2010_redist.exe'
if (-not (Test-Path $exe)) {
    Invoke-WebRequest -UseBasicParsing -Uri 'https://download.microsoft.com/download/8/4/A/84A35BF1-DAFE-4AE8-82AF-AD2AE20B6B14/directx_Jun2010_redist.exe' -OutFile $exe
}
$s = Get-AuthenticodeSignature $exe
"redist signature=$($s.Status) signer=$($s.SignerCertificate.Subject) sha256=$((Get-FileHash $exe).Hash)"
if ($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch 'Microsoft') { throw 'unexpected signature' }
Start-Process $exe -ArgumentList '/Q', "/T:$w\x" -Wait
$cab = Get-ChildItem "$w\x" -Filter '*D3DCompiler_43_x86.cab' | Select-Object -First 1
"cab=$($cab.Name)"
& expand.exe $cab.FullName -F:D3DCompiler_43.dll "$w" | Out-Null
$dll = Join-Path $w 'D3DCompiler_43.dll'
$d = Get-AuthenticodeSignature $dll
$b = [IO.File]::ReadAllBytes($dll); $pe = [BitConverter]::ToInt32($b, 0x3c)
"D3DCompiler_43.dll signature=$($d.Status) signer=$($d.SignerCertificate.Subject) machine=0x{0:X4} size=$($b.Length)" -f [BitConverter]::ToUInt16($b, $pe + 4)
if ($d.Status -ne 'Valid') { throw 'compiler signature invalid' }
Copy-Item $dll 'C:\HW\Claude\dxrt\' -Force
Get-ChildItem C:\HW\Claude\dxrt | Select-Object Name, Length | Format-Table -AutoSize | Out-String
