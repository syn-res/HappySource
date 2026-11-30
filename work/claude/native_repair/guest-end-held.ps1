# Guest-side: end held/suspended HappyWars.exe processes (release children frozen for a handoff, finished candidates),
# then report what is left. The launcher's Start163.exe frees its handoff buffer when its child exits.
Get-CimInstance Win32_Process -Filter "Name='HappyWars.exe'" | ForEach-Object { "ending pid=$($_.ProcessId) $($_.ExecutablePath)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep 3
Get-Process HappyWarsLauncher, HappyWars, Start163, steam -ErrorAction SilentlyContinue | ForEach-Object { "$($_.ProcessName) pid=$($_.Id) hwnd=$($_.MainWindowHandle)" }
Add-Type 'using System; using System.Runtime.InteropServices; public static class Q { [DllImport("user32.dll")] public static extern bool EnumDisplaySettings(string d, int m, byte[] dm); }'
"screen=" + ((Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution)" }) -join ',')
"dwm=" + [bool](Get-Process dwm -ErrorAction SilentlyContinue)
