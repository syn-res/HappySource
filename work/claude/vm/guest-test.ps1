# Inside the HappyWars Rebuild VM: run runtime-suite slices (or a name filter) at below-normal priority against the
# VM-built hwrt. Logs go to C:\HW\logs and a summary line per slice is printed.
# Usage (host): Invoke-Guest.ps1 -File work\claude\vm\guest-test.ps1   (edit $Slices / $Filter below or set env)
$root = 'C:\HW\HappyWars'; $py = 'C:\HW\python\python.exe'
$env:HWRT_EXE = if ($env:HW_GUEST_EXE) { $env:HW_GUEST_EXE } else { "$root\build\vm\Release\hwrt.exe" }
$slices = if ($env:HW_SLICES) { $env:HW_SLICES -split ',' } else { 1..4 | ForEach-Object { "$_/4" } }
New-Item -ItemType Directory -Force C:\HW\logs | Out-Null
Set-Location $root
foreach ($s in $slices) {
    $tag = $s -replace '[/ ]', '_'
    $log = "C:\HW\logs\suite_$tag.log"
    $argv = @('-B', 'src\tests\run_runtime_tests.py') + $(if ($s -match '^\d+/\d+$') { @('--part', $s) } else { $s -split ' ' })
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process $py -ArgumentList $argv -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $null = $p.Handle
    $p.PriorityClass = 'BelowNormal'
    $p.WaitForExit()
    $pass = @(Select-String -Path $log -Pattern '^PASS').Count
    $fail = @(Select-String -Path $log -Pattern '^FAIL')
    "slice ${s}: $pass PASS, $($fail.Count) FAIL, exit $($p.ExitCode), $([int]$sw.Elapsed.TotalSeconds) s"
    $fail | ForEach-Object { '  ' + $_.Line.Substring(0, [Math]::Min(200, $_.Line.Length)) }
}
