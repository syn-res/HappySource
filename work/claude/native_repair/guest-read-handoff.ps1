# Guest-side: copy the live launcher handoff payload to a private native_repair run folder (read only on the parent).
$run = 'C:\HW\Claude\native_repair\handoff_' + (Get-Date -Format 'yyyyMMddTHHmmss')
New-Item -ItemType Directory -Force $run | Out-Null
Copy-Item '\\vboxsvr\HappyWars\work\claude\native_repair\read_handoff.py' $run -Force
$g = Get-CimInstance Win32_Process -Filter "Name='HappyWars.exe'" | Select-Object -First 1
$p = Get-CimInstance Win32_Process -Filter "ProcessId=$($g.ParentProcessId)"
"game pid=$($g.ProcessId) parent pid=$($p.ProcessId) parent name=$($p.Name) parent cmd=$($p.CommandLine)"
[IO.File]::WriteAllText("$run\cmdline.txt", $g.CommandLine)
& C:\HW\python\python.exe -B "$run\read_handoff.py" $p.ProcessId $env:HW_ADDR $env:HW_SIZE "$run\payload.bin" 2>&1 | ForEach-Object { "$_" }
"run=$run"
