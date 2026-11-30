# Guest-side: resume a process suspended with NtSuspendProcess ($Id prepended), optionally stop another ($Kill).
Add-Type 'using System; using System.Runtime.InteropServices; public static class NR { [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h); [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(int a, bool i, int p); }'
if ($Kill) { Stop-Process -Id $Kill -Force -ErrorAction SilentlyContinue; Start-Sleep 2; "stopped $Kill" }
$h = [NR]::OpenProcess(0x0800, $false, [int]$Id)
"resume $Id status=0x{0:X}" -f [NR]::NtResumeProcess($h)
