# Guest-side: print the first-chance exception records of the newest native capture run.
$run = Get-ChildItem C:\HW\Claude\native | Sort-Object Name | Select-Object -Last 1
"run=" + $run.FullName
Get-Content (Join-Path $run.FullName 'capture\capture.jsonl') | Where-Object { $_ -match '"kind": "exception"' -and $_ -match '"first": 1' }
