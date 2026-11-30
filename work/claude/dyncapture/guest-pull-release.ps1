# Guest-side: print the release copy's changed json/action, json/stage, json/player files as base64 (read only).
$rel = 'C:\HW\Claude\live\20261129T111701\Data'
foreach ($line in $env:HW_FILES -split ';') { if (-not $line) { continue }
  $p = Join-Path $rel ($line.Replace('/', '\'))
  "FILE`t$line"; [Convert]::ToBase64String([IO.File]::ReadAllBytes($p)); "END" }
