# Guest-side: text of the child controls of the HappyWars error dialog (read only).
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices; using System.Collections.Generic;
public static class D {
  public delegate bool P(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(P p, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr w, P p, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, StringBuilder l);
  public static List<string> Run() {
    var r = new List<string>();
    EnumWindows((h, l) => { var t = new StringBuilder(256); GetWindowText(h, t, 256);
      if (t.ToString() == "Happy Wars - Error") {
        EnumChildWindows(h, (c, l2) => { var cls = new StringBuilder(64); GetClassName(c, cls, 64);
          var s = new StringBuilder(4096); SendMessage(c, 0x000D, (IntPtr)4096, s);
          r.Add(cls + ": " + s); return true; }, IntPtr.Zero); }
      return true; }, IntPtr.Zero);
    return r; } }
'@
[D]::Run()
