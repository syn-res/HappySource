# Guest-side: screenshot of the interactive desktop, saved in the guest, then copied to the host share
# (work/claude/vm/shots/guest.png).
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$b = [System.Windows.Forms.SystemInformation]::VirtualScreen
$bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
$bmp.Save('C:\HW\Claude\guest.png', [System.Drawing.Imaging.ImageFormat]::Png)
# the share is read-only from the guest: return a half-size JPEG as base64 between markers
$small = New-Object System.Drawing.Bitmap $bmp, ([int]($b.Width / 2)), ([int]($b.Height / 2))
$ms = New-Object System.IO.MemoryStream
$small.Save($ms, [System.Drawing.Imaging.ImageFormat]::Jpeg)
'B64START'; [Convert]::ToBase64String($ms.ToArray()); 'B64END'
