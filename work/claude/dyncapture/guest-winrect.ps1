# Guest-side: rect, style and layered alpha of every top-level window of a process (read only).
param([string]$Name = 'HappyWarsLauncher')
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class R {
  public struct RECT { public int L, T, Rt, B; }
  public delegate bool P(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(P p, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int i);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetLayeredWindowAttributes(IntPtr h, out uint k, out byte a, out uint f);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  public static List<string> For(uint want) { var o = new List<string>();
    EnumWindows((h, l) => { uint pid; GetWindowThreadProcessId(h, out pid); if (pid != want) return true;
      RECT r; GetWindowRect(h, out r); var t = new StringBuilder(128); var c = new StringBuilder(128);
      GetWindowText(h, t, 128); GetClassName(h, c, 128); uint k, f; byte a = 255; bool lay = GetLayeredWindowAttributes(h, out k, out a, out f);
      o.Add(string.Format("0x{0:X} vis={1} min={2} rect=({3},{4})-({5},{6}) style=0x{7:X8} ex=0x{8:X8} alpha={9} class={10} title={11}",
        h.ToInt64(), IsWindowVisible(h), IsIconic(h), r.L, r.T, r.Rt, r.B, GetWindowLong(h, -16), GetWindowLong(h, -20), lay ? a.ToString() : "-", c, t));
      return true; }, IntPtr.Zero); return o; } }
'@
foreach ($p in Get-Process $Name -ErrorAction SilentlyContinue) { "$($p.Name) pid=$($p.Id)"; [R]::For([uint32]$p.Id) | Where-Object { $_ -match 'vis=True' } }
