# Guest-side: print the newest attach capture (exceptions, samples, stderr).
$d = Get-ChildItem C:\HW\Claude\liveattach | Sort-Object Name | Select-Object -Last 1
"dir=" + $d.FullName
Get-Content (Join-Path $d.FullName 'stderr.txt') -ErrorAction SilentlyContinue
Get-Content (Join-Path $d.FullName 'capture\capture.jsonl') -ErrorAction SilentlyContinue | Where-Object { $_ -notmatch '"kind": "dll"' } | Select-Object -First 60
"dlls=" + @(Get-Content (Join-Path $d.FullName 'capture\capture.jsonl') -ErrorAction SilentlyContinue | Where-Object { $_ -match '"kind": "dll"' }).Count
