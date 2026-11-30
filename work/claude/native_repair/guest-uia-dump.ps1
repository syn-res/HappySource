# Guest-side, read only: launcher/game processes, every top-level window's UI Automation tree for the launcher
# (type, name, enabled), and the last native_repair run's JSON outputs.
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]
Get-Process HappyWarsLauncher, HappyWars, steam -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid=$($_.Id) hwnd=$($_.MainWindowHandle) title='$($_.MainWindowTitle)' start=$($_.StartTime)" }
$ids = @(Get-Process HappyWarsLauncher -ErrorAction SilentlyContinue | ForEach-Object Id)
foreach ($w in $A::RootElement.FindAll($T::Children, [Windows.Automation.Condition]::TrueCondition)) {
    if ($ids -notcontains $w.Current.ProcessId) { continue }
    "WINDOW '$($w.Current.Name)' class=$($w.Current.ClassName) offscreen=$($w.Current.IsOffscreen)"
    $w.FindAll($T::Descendants, [Windows.Automation.Condition]::TrueCondition) | Select-Object -First 150 | ForEach-Object {
        "  {0} '{1}' id={2} enabled={3} offscreen={4}" -f ($_.Current.ControlType.ProgrammaticName -replace 'ControlType\.', ''), $_.Current.Name, $_.Current.AutomationId, $_.Current.IsEnabled, $_.Current.IsOffscreen }
}
$last = Get-ChildItem C:\HW\Claude\native_repair -Directory | Sort-Object Name | Select-Object -Last 1
"last run $($last.FullName)"
Get-ChildItem $last.FullName -Filter *.json | ForEach-Object { "$($_.Name): " + (Get-Content $_.FullName -Raw) }
