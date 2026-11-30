# Guest-side (VM only, this user, reversible): turn off the Xbox Game Bar / Game DVR overlay, which hooks Direct3D games
# and crashed inside VBoxDX.dll together with the game (2026-11-29 15:35:51), then restart the guest so the graphics stack
# (dwm.exe stopped after a crash loop) comes back. Prints the previous values for the revert.
# Revert: set the same values back (printed below as "old").
$items = @(
    @{ k = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\GameDVR'; n = 'AppCaptureEnabled' },
    @{ k = 'HKCU:\System\GameConfigStore'; n = 'GameDVR_Enabled' },
    @{ k = 'HKCU:\Software\Microsoft\GameBar'; n = 'UseNexusForGameBarEnabled' },
    @{ k = 'HKCU:\Software\Microsoft\GameBar'; n = 'ShowStartupPanel' }
)
foreach ($i in $items) {
    if (-not (Test-Path $i.k)) { New-Item -Force $i.k | Out-Null }
    $old = (Get-ItemProperty $i.k -Name $i.n -ErrorAction SilentlyContinue).($i.n)
    Set-ItemProperty $i.k -Name $i.n -Value 0 -Type DWord
    "$($i.k)\$($i.n): old=$old new=0"
}
if ($Restart) { 'restarting guest in 5 s'; shutdown.exe /r /t 5 /c "Restore graphics stack (HappyWars native repair tests)" }
