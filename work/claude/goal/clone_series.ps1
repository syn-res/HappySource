# Screenshot series of the running Happy Clone window (read-only): COUNT captures INTERVAL seconds apart, named
# PREFIX_00.png ... in work/claude/goal/clone/. Uses clone_capture.ps1 -Screen.
param([string]$Prefix = 'series', [int]$Count = 6, [int]$Interval = 10)
for ($i = 0; $i -lt $Count; $i++) {
    if ($i -gt 0) { Start-Sleep -Seconds $Interval }
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'clone_capture.ps1') -Name ('{0}_{1:D2}' -f $Prefix, $i) -Screen
}
