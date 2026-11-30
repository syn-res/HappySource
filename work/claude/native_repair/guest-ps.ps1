# Guest-side: game / launcher / steam processes with parent, session and command-line shape (the handoff argument is
# summarized as length + first 8 chars only; it carries a signed session reference).
Get-CimInstance Win32_Process | Where-Object { $_.Name -match 'HappyWars|steam\.exe|python' } | ForEach-Object {
    $c = [string]$_.CommandLine; $args1 = ''
    if ($_.Name -eq 'HappyWars.exe') { $i = $c.LastIndexOf('" '); if ($i -ge 0) { $a = $c.Substring($i + 2); $args1 = "arglen=$($a.Length) head=$($a.Substring(0, [Math]::Min(8, $a.Length)))" } }
    "{0} pid={1} parent={2} session={3} start={4} path={5} {6}" -f $_.Name, $_.ProcessId, $_.ParentProcessId, $_.SessionId, $_.CreationDate, $_.ExecutablePath, $args1
}
