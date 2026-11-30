# Guest-side: describe the process ids in $env:HW_PIDS (comma separated): name, parent, path, start time.
foreach ($id in ($env:HW_PIDS -split ',')) {
    $p = Get-CimInstance Win32_Process -Filter "ProcessId=$id"
    if ($p) { "pid=$id name=$($p.Name) parent=$($p.ParentProcessId) start=$($p.CreationDate) path=$($p.ExecutablePath)" } else { "pid=$id not running" }
}
