# Guest-side: report the foreground window's process, optionally bring $Proc's window forward (AttachThreadInput +
# SetForegroundWindow), then send $Keys (comma-separated virtual-key codes, e.g. '0x0D') with keybd_event, each held
# $HoldMs (default 120 ms), $GapMs apart (default 400 ms).
if (-not $HoldMs) { $HoldMs = 120 }; if (-not $GapMs) { $GapMs = 400 }
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class KB {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool f);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, IntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
}
'@
function Get-Fg { $p = 0; $t = [KB]::GetWindowThreadProcessId([KB]::GetForegroundWindow(), [ref]$p); "foreground pid=$p tid=$t" }
Get-Fg
if ($Proc) {
    $w = Get-Process $Proc -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if ($w) {
        $fp = 0; $ft = [KB]::GetWindowThreadProcessId([KB]::GetForegroundWindow(), [ref]$fp)
        $me = [KB]::GetCurrentThreadId()
        [void][KB]::AttachThreadInput($me, $ft, $true)
        [void][KB]::BringWindowToTop($w.MainWindowHandle); $ok = [KB]::SetForegroundWindow($w.MainWindowHandle)
        [void][KB]::AttachThreadInput($me, $ft, $false)
        "set foreground $($w.Id) ok=$ok"; Start-Sleep -Milliseconds 300; Get-Fg
    }
}
foreach ($k in ($Keys -split ',' | Where-Object { $_ })) {
    $vk = [byte][Convert]::ToInt32($k.Trim(), 16); $sc = [byte][KB]::MapVirtualKey($vk, 0)
    [KB]::keybd_event($vk, $sc, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds $HoldMs
    [KB]::keybd_event($vk, $sc, 2, [IntPtr]::Zero); Start-Sleep -Milliseconds $GapMs
    "key 0x{0:X2}" -f $vk
}
