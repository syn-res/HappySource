# Guest-side: DWM cloaked state of the launcher window and the guest's render settings (read only).
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class K { [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int s); }
'@
$p = Get-Process HappyWarsLauncher -ErrorAction SilentlyContinue | Select-Object -First 1
$v = 0; $hr = [K]::DwmGetWindowAttribute($p.MainWindowHandle, 14, [ref]$v, 4)
"cloaked=$v hr=$hr responding=$($p.Responding) threads=$($p.Threads.Count) cpu=$($p.CPU)"
"WPF DisableHWAcceleration=" + (Get-ItemProperty 'HKCU:\Software\Microsoft\Avalon.Graphics' -ErrorAction SilentlyContinue).DisableHWAcceleration
Get-CimInstance Win32_VideoController | ForEach-Object { "gpu=$($_.Name) driver=$($_.DriverVersion)" }
