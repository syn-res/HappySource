# Holds keys on the running Happy Clone window (D:\HappyClone) for ordinary play. Only used with the user's go-ahead.
# -Keys "w:1500,a:400,wait:500,space:100" : key:milliseconds held (several keys joined with + are held together,
# e.g. "w+d:800"); wait:MS pauses; click:N/GAP sends N left clicks GAP ms apart. Letters, space, shift, enter, esc, arrows (up down left right).
param([string]$Keys = '')
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CloneHold {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint x, uint y, uint d, UIntPtr e);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    public static void Key(byte vk, bool ext, bool up) {
        keybd_event(vk, (byte)MapVirtualKey(vk, 0), (ext ? 1u : 0u) | (up ? 2u : 0u), UIntPtr.Zero);
    }
}
'@
$p = Get-Process -Name HappyWars -ErrorAction Stop | Where-Object { $_.Path -like 'D:\HappyClone*' } | Select-Object -First 1
if (-not $p -or $p.MainWindowHandle -eq 0) { throw 'Happy Clone window not found' }
[void][CloneHold]::SetForegroundWindow($p.MainWindowHandle)
Start-Sleep -Milliseconds 200
$named = @{ space = @(0x20, $false); shift = @(0x10, $false); enter = @(0x0D, $false); esc = @(0x1B, $false);
            up = @(0x26, $true); down = @(0x28, $true); left = @(0x25, $true); right = @(0x27, $true) }
foreach ($step in ($Keys -split ',')) {
    $step = $step.Trim(); if (-not $step) { continue }
    $name, $ms = $step -split ':'
    if ($name -eq 'wait') { Start-Sleep -Milliseconds ([int]$ms); continue }
    if ($name -eq 'click') {  # click:N,GAP  -> N left clicks GAP ms apart (attack)
        $n, $gap = ($ms -split '/')
        $wr = New-Object CloneHold+RECT
        [void][CloneHold]::GetWindowRect($p.MainWindowHandle, [ref]$wr)
        [void][CloneHold]::SetCursorPos([int](($wr.Left + $wr.Right) / 2), [int](($wr.Top + $wr.Bottom) / 2))
        for ($c = 0; $c -lt [int]$n; $c++) {
            [CloneHold]::mouse_event(2, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 40
            [CloneHold]::mouse_event(4, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds ([int]$gap)
        }
        continue
    }
    $vks = foreach ($n in ($name -split '\+')) {
        if ($named.ContainsKey($n)) { ,$named[$n] } elseif ($n.Length -eq 1) { ,@([byte][char]$n.ToUpper(), $false) } else { throw "unknown key $n" }
    }
    foreach ($v in $vks) { [CloneHold]::Key([byte]$v[0], [bool]$v[1], $false) }
    Start-Sleep -Milliseconds ([int]$ms)
    foreach ($v in $vks) { [CloneHold]::Key([byte]$v[0], [bool]$v[1], $true) }
    Start-Sleep -Milliseconds 40
}
"held $Keys"
