# Guest-side: relative mouse input on the interactive desktop (games read raw deltas): $Dx/$Dy per step, $Steps steps,
# $StepMs apart; optional $Click = 'left'|'right' (pressed $ClickMs) after the moves.
if (-not $Steps) { $Steps = 20 }; if (-not $StepMs) { $StepMs = 15 }; if (-not $ClickMs) { $ClickMs = 120 }
Add-Type 'using System; using System.Runtime.InteropServices; public static class MM { [DllImport("user32.dll")] public static extern void mouse_event(uint f, int x, int y, uint d, IntPtr e); }'
for ($i = 0; $i -lt $Steps; $i++) { [MM]::mouse_event(0x0001, [int]$Dx, [int]$Dy, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds $StepMs }
if ($Click -eq 'left') { [MM]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds $ClickMs; [MM]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero) }
if ($Click -eq 'right') { [MM]::mouse_event(0x0008, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds $ClickMs; [MM]::mouse_event(0x0010, 0, 0, 0, [IntPtr]::Zero) }
"mouse dx=$Dx dy=$Dy steps=$Steps click=$Click"
