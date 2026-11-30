$run = Get-ChildItem C:\HW\Claude\native | Sort-Object Name | Select-Object -Last 1
Get-Content (Join-Path $run.FullName 'capture\capture.jsonl') | Where-Object { $_ -match '"kind": "dll"' }
