# Guest-side: what game copies exist (read only).
'--- C:\HW\HappyWars'; Get-ChildItem C:\HW\HappyWars | Select-Object Name, Length | Format-Table -AutoSize | Out-String -Width 200
'--- share root files'; Get-ChildItem \vboxsvr\HappyWars -File | Select-Object Name, Length | Format-Table -AutoSize | Out-String -Width 200
'--- codex run_report'; Get-Content C:\HW\Codex\UnpackedExecutor\20261129T034430Z-2affead0\run_report.json -TotalCount 40
