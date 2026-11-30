# Read-only screenshot of the running Happy Clone window (D:\HappyClone, the identical 1.70 build) for visual
# reference. Uses PrintWindow on the game's main window; does not attach to, inject into or modify the process.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File clone_capture.ps1 [-Name label]
param([string]$Name = (Get-Date -Format 'yyyyMMdd_HHmmss'), [switch]$Screen)
# -Screen copies the window's rectangle from the desktop instead (works when PrintWindow returns a blank D3D
# surface; the window must be visible and not covered).
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CloneWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
}
'@
$p = Get-Process -Name HappyWars -ErrorAction Stop | Where-Object { $_.Path -like 'D:\HappyClone*' } | Select-Object -First 1
if (-not $p -or $p.MainWindowHandle -eq 0) { throw 'Happy Clone window not found' }
$h = $p.MainWindowHandle
$r = New-Object CloneWin+RECT
[void][CloneWin]::GetWindowRect($h, [ref]$r)
$w = $r.Right - $r.Left; $hgt = $r.Bottom - $r.Top
$bmp = New-Object System.Drawing.Bitmap $w, $hgt
$g = [System.Drawing.Graphics]::FromImage($bmp)
if ($Screen) {
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
    $ok = 'screen'
} else {
    $dc = $g.GetHdc()
    $ok = [CloneWin]::PrintWindow($h, $dc, 2)  # PW_RENDERFULLCONTENT (needed for DirectX surfaces)
    $g.ReleaseHdc($dc)
}
$g.Dispose()
$dir = Join-Path $PSScriptRoot 'clone'
New-Item -ItemType Directory -Force $dir | Out-Null
$out = Join-Path $dir "$Name.png"
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
"captured $out (${w}x$hgt, PrintWindow=$ok, title '$($p.MainWindowTitle)')"
