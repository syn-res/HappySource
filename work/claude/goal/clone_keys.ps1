# Sends key presses to the running Happy Clone window (D:\HappyClone) for reference navigation. Only used with the
# user's go-ahead (it takes keyboard focus). Keys: enter esc up down left right x y space, or wait:MS.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File clone_keys.ps1 -Keys "enter,wait:2000,down,enter"
param([string]$Keys = '', [int]$Gap = 350)
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class CloneKeys {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    public static void Press(byte vk, bool extended) {
        byte sc = (byte)MapVirtualKey(vk, 0);
        uint ext = extended ? 1u : 0u;
        keybd_event(vk, sc, ext, UIntPtr.Zero);
        System.Threading.Thread.Sleep(60);
        keybd_event(vk, sc, ext | 2u, UIntPtr.Zero);
    }
}
'@
$p = Get-Process -Name HappyWars -ErrorAction Stop | Where-Object { $_.Path -like 'D:\HappyClone*' } | Select-Object -First 1
if (-not $p -or $p.MainWindowHandle -eq 0) { throw 'Happy Clone window not found' }
[void][CloneKeys]::ShowWindow($p.MainWindowHandle, 9)
[void][CloneKeys]::SetForegroundWindow($p.MainWindowHandle)
Start-Sleep -Milliseconds 400
$map = @{ enter = @(0x0D, $false); esc = @(0x1B, $false); up = @(0x26, $true); down = @(0x28, $true);
          left = @(0x25, $true); right = @(0x27, $true); x = @(0x58, $false); y = @(0x59, $false); space = @(0x20, $false);
          pgup = @(0x21, $true); pgdn = @(0x22, $true) }
foreach ($k in ($Keys -split ',')) {
    $k = $k.Trim()
    if (-not $k) { continue }
    if ($k -like 'wait:*') { Start-Sleep -Milliseconds ([int]$k.Substring(5)); continue }
    $e = $map[$k]
    if (-not $e) { throw "unknown key $k" }
    [CloneKeys]::Press([byte]$e[0], [bool]$e[1])
    Start-Sleep -Milliseconds $Gap
}
"sent $Keys"
