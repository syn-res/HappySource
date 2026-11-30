# Guest-side: restore and bring a process's main window to the front (arg via $env:HW_PROC, default HappyWarsLauncher).
param([string]$Name = 'HappyWarsLauncher')
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class F { [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h); }
'@
$p = Get-Process $Name -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $p) { "no window for $Name"; return }
[F]::ShowWindow($p.MainWindowHandle, 9) | Out-Null; [F]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
"front: $($p.Name) '$($p.MainWindowTitle)'"
