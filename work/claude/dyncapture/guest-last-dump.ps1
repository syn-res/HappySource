$run = Get-ChildItem C:\HW\Claude\native | Sort-Object Name | Select-Object -Last 1
Get-ChildItem (Join-Path $run.FullName 'capture') -Filter 'mem_after_null_producer_1_esp.bin' | ForEach-Object { [BitConverter]::ToString([IO.File]::ReadAllBytes($_.FullName)) }
