$ErrorActionPreference = 'Stop'
$task = 'C:\HW\codex-native-20261127'
$env:HWRT_EXE = "$task\build\Release\hwrt.exe"
$env:LOCALAPPDATA = "$task\profile"
New-Item -ItemType Directory -Force $env:LOCALAPPDATA | Out-Null
Set-Location 'C:\HW\HappyWars'
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
"Testing $( (Get-FileHash $env:HWRT_EXE).Hash )"
& 'C:\HW\python\python.exe' -u -B src/tests/run_runtime_tests.py attack_combo guard_reduces back_attacks sylph_inherits charge_attack hit_kind rebirth_default respawn_at_owned forced_respawn select_screen_tower_choice select_screen_on_live_death ui_end_to_end_skirmish_flow_sseab
if ($LASTEXITCODE) { throw "Runtime tests failed ($LASTEXITCODE)" }
