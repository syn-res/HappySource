# Runs a PowerShell script inside the "HappyWars Rebuild" VM through VirtualBox guest control (no window, no
# foreground rights). The script is passed base64-encoded so quoting survives; its errors come back as plain text.
# Credentials come from the Retronium lab's password file and are never printed.
# Usage: Invoke-Guest.ps1 -Script '...' [-TimeoutSec 600]   or   Invoke-Guest.ps1 -File script.ps1
param([string]$Script, [string]$File, [int]$TimeoutSec = 600, [string]$Vm = 'HappyWars Rebuild')
$vbm = 'C:\Program Files\Oracle\VirtualBox\VBoxManage.exe'
$pw = Join-Path $env:LOCALAPPDATA 'RetroniumTest\Guest password.txt'
if ($File) { $Script = Get-Content -Raw $File }
if (-not $Script) { throw 'no script' }
$wrapped = "`$ProgressPreference='SilentlyContinue'`n[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12`n" +
           "& {`n$Script`n} 2>&1 | ForEach-Object { if (`$_ -is [System.Management.Automation.ErrorRecord]) { 'ERROR: ' + `$_.ToString() } else { `$_ } } | Out-String -Width 220 -Stream"
$enc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($wrapped))
& $vbm guestcontrol $Vm run --username RetroniumTest --passwordfile $pw --timeout ($TimeoutSec * 1000) `
    --exe 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe' -- powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand $enc 2>&1 |
    ForEach-Object { "$_" } | Where-Object { $_ -notmatch '^#< CLIXML|^<Objs' }
exit $LASTEXITCODE
