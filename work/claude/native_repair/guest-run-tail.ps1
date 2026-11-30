# Guest-side: last events of the newest native_repair run, plus Windows Error Reporting / Application log entries for
# HappyWars.exe in the last 15 minutes (read only).
$run = Get-ChildItem C:\HW\Claude\native_repair -Directory -Filter 'run_*' | Sort-Object Name | Select-Object -Last 1
"run=$($run.FullName)"
Get-Content "$($run.FullName)\capture\capture.jsonl" | Where-Object { $_ -notmatch '"kind": "(dll|sample)"' } | Select-Object -Last 12
Get-WinEvent -FilterHashtable @{ LogName = 'Application'; StartTime = (Get-Date).AddMinutes(-15) } -ErrorAction SilentlyContinue |
    Where-Object { $_.Message -match 'HappyWars' } | Select-Object -First 6 | ForEach-Object { "EVENT $($_.TimeCreated) id=$($_.Id) $($_.ProviderName): " + ($_.Message -replace '\s+', ' ').Substring(0, [Math]::Min(600, ($_.Message -replace '\s+', ' ').Length)) }
Get-ChildItem $run.FullName -File | Where-Object { $_.Extension -in '.log', '.txt', '.dmp' } | ForEach-Object { "file $($_.Name) $($_.Length)" }
