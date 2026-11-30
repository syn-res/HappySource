# Guest-side: left-click at screen coordinates on the interactive desktop.
# $X and $Y are set by the caller (prepended line); see vclick.sh
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class C { [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, IntPtr e); }
'@
[C]::SetCursorPos($X, $Y) | Out-Null; Start-Sleep -Milliseconds 100
[C]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60; [C]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
"clicked $X,$Y"
