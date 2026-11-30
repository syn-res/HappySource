# Guest-side: hex of every mem_*.bin in the newest attach capture.
$d = Get-ChildItem C:\HW\Claude\liveattach | Sort-Object Name | Select-Object -Last 1
Get-ChildItem (Join-Path $d.FullName 'capture') -Filter 'mem_*.bin' | ForEach-Object { $_.Name + ' ' + (([IO.File]::ReadAllBytes($_.FullName) | ForEach-Object { $_.ToString('x2') }) -join '') }
