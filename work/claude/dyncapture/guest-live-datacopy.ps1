# Guest-side: replace the test folder's Data junction with a private copy so the launcher's REPAIR can bring it to
# the Rally Point release without touching C:\HW\HappyWars\Data. One copy, below-normal priority.
$ErrorActionPreference = 'Stop'
$run = 'C:\HW\Claude\live\20261129T111701'
$d = Join-Path $run 'Data'
$item = Get-Item -LiteralPath $d -Force
if ($item.LinkType -ne 'Junction') { throw "Data is not a junction ($($item.LinkType)); stopping" }
cmd /c rmdir "$d"                       # removes the link only, never the target's files
if (Test-Path -LiteralPath $d) { throw 'junction still present' }
$p = Start-Process robocopy -ArgumentList @('C:\HW\HappyWars\Data', $d, '/E', '/R:1', '/W:1', '/NFL', '/NDL', '/NP', '/MT:2') -PassThru -WindowStyle Hidden
$p.PriorityClass = 'BelowNormal'
$p.WaitForExit()
"robocopy exit=$($p.ExitCode)"
"files=" + @(Get-ChildItem -LiteralPath $d -Recurse -File).Count
"source files=" + @(Get-ChildItem -LiteralPath 'C:\HW\HappyWars\Data' -Recurse -File).Count
