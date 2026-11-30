# Guest-side, read only: non-DLL events of the newest localattach capture (truncated), stderr, and the game state.
$d = Get-ChildItem C:\HW\Claude\localattach -Directory | Sort-Object Name | Select-Object -Last 1
"capture $($d.FullName)"
Get-Content "$($d.FullName)\capture\capture.jsonl" -ErrorAction SilentlyContinue | Where-Object { $_ -notmatch 'kind": "dll' } | ForEach-Object { $_.Substring(0, [Math]::Min(900, $_.Length)) }
Get-ChildItem $d.FullName -Recurse -File | ForEach-Object { "file $($_.FullName) $($_.Length)" }
Get-Process HappyWars -ErrorAction SilentlyContinue | ForEach-Object { "alive $($_.Id) threads=$($_.Threads.Count)" }
