# Guest-side: start the Rally Point launcher (test folder), press its PLAY button through UI Automation (no screen
# coordinates; the WPF window does not show in screenshots), and suspend the release child the moment it appears
# (before it unpacks and takes the single-instance lock). Its parent Start163.exe keeps the handoff buffer alive.
# Settings: $ListOnly = $true lists the launcher's buttons without pressing anything; $Button (default 'PLAY');
# $NoFreeze = $true leaves the release client running (control runs; status prints -1 for "not suspended").
if (-not $Button) { $Button = 'PLAY' }
$ErrorActionPreference = 'Stop'
$live = 'C:\HW\Claude\live\20261129T111701'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type 'using System; using System.Runtime.InteropServices; public static class NS { [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h); [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(int a, bool i, int p); }'
$env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
$l = Get-Process HappyWarsLauncher -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $l) {
    $l = Start-Process "$live\HappyWarsLauncher.exe" -WorkingDirectory $live -PassThru
    $t = 0; while ($t -lt 60 -and ((Get-Process -Id $l.Id).MainWindowHandle -eq 0)) { Start-Sleep 1; $t++ }
    $l = Get-Process -Id $l.Id
}
"launcher pid=$($l.Id) hwnd=$($l.MainWindowHandle)"
$A = [Windows.Automation.AutomationElement]; $T = [Windows.Automation.TreeScope]
$cond = New-Object Windows.Automation.PropertyCondition($A::ControlTypeProperty, [Windows.Automation.ControlType]::Button)
$btn = $null
foreach ($try in 1..40) {   # the launcher checks files / signs in first; the button appears when it is ready
    $root = $A::FromHandle($l.MainWindowHandle)
    $all = $root.FindAll($T::Descendants, $cond)
    $names = @($all | ForEach-Object { $_.Current.Name + '[' + $_.Current.AutomationId + ']' + $(if ($_.Current.IsEnabled) { '' } else { '(off)' }) })
    $btn = $all | Where-Object { ($_.Current.AutomationId -eq 'PlayButton' -or $_.Current.Name -eq $Button) -and $_.Current.IsEnabled -and -not $_.Current.IsOffscreen } | Select-Object -First 1
    if ($ListOnly -or $btn) { break }
    Start-Sleep 2
}
"buttons: " + ($names -join ', ')
if ($ListOnly) { return }
if (-not $btn) { throw "no enabled '$Button' button" }
$sw = [Diagnostics.Stopwatch]::StartNew(); $hit = $null; $presses = 0; $next = 0
while ($sw.Elapsed.TotalSeconds -lt 75 -and -not $hit) {
    if ($sw.Elapsed.TotalSeconds -ge $next -and $presses -lt 4) {   # the launcher ignores PLAY for a while after a game exits
        $e = $A::FromHandle($l.MainWindowHandle).FindFirst($T::Descendants, (New-Object Windows.Automation.PropertyCondition($A::AutomationIdProperty, 'PlayButton')))
        if ($e -and $e.Current.IsEnabled) { $e.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke(); $presses++; "invoked PLAY #$presses at {0:N1} s" -f $sw.Elapsed.TotalSeconds }
        $next = $sw.Elapsed.TotalSeconds + 15
    }
    if ($NoFreeze) {   # control runs: let the release client run normally
        $p = [Diagnostics.Process]::GetProcessesByName('HappyWars') | Select-Object -First 1
        if ($p) { $hit = $p; $st = -1 }
        if (-not $hit) { Start-Sleep -Milliseconds 50 }
        continue
    }
    foreach ($p in [Diagnostics.Process]::GetProcessesByName('HappyWars')) {
        $h = [NS]::OpenProcess(0x0800 -bor 0x1000, $false, $p.Id)
        if ($h -ne [IntPtr]::Zero) { $st = [NS]::NtSuspendProcess($h); $hit = $p; break }
    }
    if (-not $hit) { Start-Sleep -Milliseconds 2 }
}
if (-not $hit) { throw 'release child did not appear within 75 s' }
$w = Get-CimInstance Win32_Process -Filter "ProcessId=$($hit.Id)"
$par = Get-CimInstance Win32_Process -Filter "ProcessId=$($w.ParentProcessId)"
"release pid=$($hit.Id) suspended status=0x{0:X} at {1:N0} ms after invoke; path=$($w.ExecutablePath) parent=$($par.Name)/$($par.ProcessId) threads=$((Get-Process -Id $hit.Id).Threads.Count) modules=$(@((Get-Process -Id $hit.Id).Modules).Count)" -f $st, $sw.Elapsed.TotalMilliseconds
