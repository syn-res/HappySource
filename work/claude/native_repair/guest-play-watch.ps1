# Guest-side: invoke the launcher's PLAY button (UI Automation) and log every process created in the next 40 s with
# its parent and exit (diagnostic for a PLAY that starts nothing).
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]
$l = Get-Process HappyWarsLauncher | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
$cond = New-Object Windows.Automation.PropertyCondition($A::AutomationIdProperty, 'PlayButton')
$b = $A::FromHandle($l.MainWindowHandle).FindFirst($T::Descendants, $cond)
if (-not $b) { 'no PlayButton'; return }
"PlayButton name='$($b.Current.Name)' enabled=$($b.Current.IsEnabled) offscreen=$($b.Current.IsOffscreen)"
$before = @{}; Get-CimInstance Win32_Process | ForEach-Object { $before[[int]$_.ProcessId] = 1 }
$b.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke(); 'invoked'
$seen = @{}
foreach ($i in 1..40) {
    Start-Sleep 1
    Get-CimInstance Win32_Process | Where-Object { -not $before.ContainsKey([int]$_.ProcessId) -and -not $seen.ContainsKey([int]$_.ProcessId) } | ForEach-Object {
        $seen[[int]$_.ProcessId] = 1; "t=${i}s new $($_.Name) pid=$($_.ProcessId) parent=$($_.ParentProcessId) path=$($_.ExecutablePath)" }
    if (Get-Process HappyWars -ErrorAction SilentlyContinue) { "t=${i}s HappyWars running"; break }
}
$b2 = $A::FromHandle($l.MainWindowHandle).FindFirst($T::Descendants, $cond)
"after: PlayButton " + $(if ($b2) { "name='$($b2.Current.Name)' enabled=$($b2.Current.IsEnabled)" } else { 'gone' })
