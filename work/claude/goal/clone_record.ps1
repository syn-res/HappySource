# Timed frame recording of the visible Happy Clone window (screen copy only; no process access). Saves JPEG frames
# named <ms since start>.jpg in work/claude/goal/video/<Name>/ for -Seconds, as fast as the copy allows, plus
# frames.csv (index, ms). Used to measure timings (hit intervals, animation lengths) from ordinary play.
param([string]$Name = 'rec', [double]$Seconds = 20, [int]$Quality = 70, [int]$IntervalMs = 0)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CloneRec {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
}
'@
$p = Get-Process -Name HappyWars -ErrorAction Stop | Where-Object { $_.Path -like 'D:\HappyClone*' } | Select-Object -First 1
$r = New-Object CloneRec+RECT
[void][CloneRec]::GetWindowRect($p.MainWindowHandle, [ref]$r)
$w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
$dir = Join-Path $PSScriptRoot "video\$Name"
New-Item -ItemType Directory -Force $dir | Out-Null
$codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq 'image/jpeg' }
$ep = New-Object System.Drawing.Imaging.EncoderParameters 1
$ep.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality), ([long]$Quality)
$bmp = New-Object System.Drawing.Bitmap $w, $h
$g = [System.Drawing.Graphics]::FromImage($bmp)
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$csv = New-Object System.Collections.Generic.List[string]
$csv.Add('index,ms')
$i = 0
while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
    $ms = $sw.ElapsedMilliseconds
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
    $bmp.Save((Join-Path $dir ('{0:D6}.jpg' -f $ms)), $codec, $ep)
    $csv.Add("$i,$ms"); $i++
    if ($IntervalMs -gt 0) { $left = $IntervalMs - ($sw.ElapsedMilliseconds - $ms); if ($left -gt 0) { Start-Sleep -Milliseconds $left } }
}
$g.Dispose(); $bmp.Dispose()
$csv | Set-Content -Encoding utf8 (Join-Path $dir 'frames.csv')
"recorded $i frames in $([math]::Round($sw.Elapsed.TotalSeconds,1)) s ($([math]::Round($i / $sw.Elapsed.TotalSeconds,1)) fps) -> $dir"
