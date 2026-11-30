# Happy Clone launcher ("Rally Point") helper: restores its window and captures it (-Shot), or clicks a point given in
# window coordinates (-ClickX/-ClickY). Used only with the user's go-ahead.
param([switch]$Shot, [int]$ClickX = -1, [int]$ClickY = -1)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Launcher {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
}
'@
$p = Get-Process -Name HappyWarsLauncher -ErrorAction Stop | Select-Object -First 1
$h = $p.MainWindowHandle
[void][Launcher]::ShowWindow($h, 9)
[void][Launcher]::SetForegroundWindow($h)
Start-Sleep -Milliseconds 600
$r = New-Object Launcher+RECT
[void][Launcher]::GetWindowRect($h, [ref]$r)
if ($Shot) {
    $w = $r.Right - $r.Left; $hh = $r.Bottom - $r.Top
    $bmp = New-Object System.Drawing.Bitmap $w, $hh
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
    $out = Join-Path $PSScriptRoot 'clone\launcher_window.png'
    $bmp.Save($out); $g.Dispose(); $bmp.Dispose()
    "window at $($r.Left),$($r.Top) size ${w}x$hh -> $out"
}
if ($ClickX -ge 0) {
    [void][Launcher]::SetCursorPos($r.Left + $ClickX, $r.Top + $ClickY)
    Start-Sleep -Milliseconds 150
    [Launcher]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 80
    [Launcher]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero)
    "clicked $ClickX,$ClickY"
}
