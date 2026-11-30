# Guest-side: session and top-level windows of the running HappyWars process (read only).
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class W {
  public delegate bool P(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(P p, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  public static List<string> For(uint want) {
    var r = new List<string>();
    EnumWindows((h, l) => { uint pid; GetWindowThreadProcessId(h, out pid);
      if (pid == want) { var t = new StringBuilder(256); var c = new StringBuilder(256);
        GetWindowText(h, t, 256); GetClassName(h, c, 256);
        r.Add(string.Format("hwnd=0x{0:X} visible={1} class={2} title={3}", h.ToInt64(), IsWindowVisible(h), c, t)); }
      return true; }, IntPtr.Zero);
    return r; } }
'@
"this script session=" + (Get-Process -Id $PID).SessionId
"explorer session=" + ((Get-Process explorer -ErrorAction SilentlyContinue | Select-Object -First 1).SessionId)
"steam session=" + ((Get-Process steam -ErrorAction SilentlyContinue | Select-Object -First 1).SessionId)
foreach ($p in Get-Process HappyWars -ErrorAction SilentlyContinue) {
  "HappyWars pid=$($p.Id) session=$($p.SessionId) mainwindow='$($p.MainWindowTitle)'"
  [W]::For([uint32]$p.Id)
}
