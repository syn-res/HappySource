# Guest-side: download Valve's official Steam installer and report its Authenticode signature (nothing is run).
New-Item -ItemType Directory -Force C:\HW\Claude\steam | Out-Null
$f = 'C:\HW\Claude\steam\SteamSetup.exe'
Invoke-WebRequest -UseBasicParsing -Uri 'https://cdn.cloudflare.steamstatic.com/client/installer/SteamSetup.exe' -OutFile $f
$s = Get-AuthenticodeSignature $f
"status=" + $s.Status
"signer=" + $s.SignerCertificate.Subject
"sha256=" + (Get-FileHash $f).Hash
"bytes=" + (Get-Item $f).Length
