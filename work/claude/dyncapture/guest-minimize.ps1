# Guest-side: minimize a process's main window (it keeps running).
param([string]$Name = 'steamwebhelper')
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class M { [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c); }
'@
Get-Process $Name -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | ForEach-Object { [M]::ShowWindow($_.MainWindowHandle, 6) | Out-Null; "minimized $($_.Name) '$($_.MainWindowTitle)'" }
