# Full verification for the hwrt rebuild (Claude [goal-script]): clean build, every test suite, the class matrix,
# the BFBR decoder tests and the corpus verifier, plus the reference binaries against docs/EDITABILITY_AUDIT.json.
# Read-only for originals. Logs go to work/claude/goal/final_*.log.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File work\claude\goal\verify_all.ps1
$ErrorActionPreference = 'Continue'
$Root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
Set-Location $Root
$py = 'C:\Users\Perfectsyn\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
$log = 'work\claude\goal'
$env:HWRT_EXE = "$Root\build\claude-dev\Release\hwrt.exe"
$failed = 0

cmake --build build\claude-dev --config Release --clean-first *> "$log\clean_build.log"
$code = $LASTEXITCODE
$warn = @(Select-String -Path "$log\clean_build.log" -Pattern 'warning C|: error').Count
"clean build exit $code warnings/errors $warn"
if ($code -ne 0 -or $warn -ne 0) { $failed++ }

& $py -B work\claude\goal\run_runtime_tests_dev.py *> "$log\final_runtime.log"
$code = $LASTEXITCODE
$pass = @(Select-String -Path "$log\final_runtime.log" -Pattern '^PASS').Count
$fail = @(Select-String -Path "$log\final_runtime.log" -Pattern '^FAIL').Count
"runtime exit $code PASS $pass FAIL $fail"
if ($code -ne 0) { $failed++ }

& $py -B src\tests\run_script_tests.py *> "$log\final_script.log"
$code = $LASTEXITCODE
"script exit $code " + (Get-Content "$log\final_script.log" | Select-Object -Last 1)
if ($code -ne 0) { $failed++ }

& $py -B src\tests\run_audio_tests.py *> "$log\final_audio.log"
$code = $LASTEXITCODE
"audio exit $code " + (Get-Content "$log\final_audio.log" | Select-Object -Last 1)
if ($code -ne 0) { $failed++ }

& $py -B src\tests\class_matrix.py *> "$log\final_matrix.log"
$code = $LASTEXITCODE
$rows = @(Select-String -Path "$log\final_matrix.log" -Pattern '\| PASS \|$').Count
"class matrix exit $code PASS rows $rows/6"
if ($code -ne 0 -or $rows -ne 6) { $failed++ }

& $py -B -m unittest discover -s tests -p 'test_bfbr_decode.py' *> "$log\final_decoder.log"
$code = $LASTEXITCODE
"decoder exit $code " + (Select-String -Path "$log\final_decoder.log" -Pattern '^Ran |^OK|FAILED' | ForEach-Object { $_.Line }) -join ' '
if ($code -ne 0) { $failed++ }

& $py -B tests\verify_bfbr_corpus.py *> "$log\final_corpus.log"
$code = $LASTEXITCODE
$hashes = Select-String -Path "$log\final_corpus.log" -Pattern '"source_hashes_unchanged": (\d+)' | ForEach-Object { $_.Matches[0].Groups[1].Value }
"corpus exit $code source_hashes_unchanged $hashes"
if ($code -ne 0 -or $hashes -ne '1241') { $failed++ }

$audit = Get-Content docs\EDITABILITY_AUDIT.json -Raw | ConvertFrom-Json
$bad = 0
foreach ($b in $audit.binary_reference) {
    $h = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $Root $b.path)).Hash.ToLower()
    if ($h -ne $b.sha256) { $bad++; "binary CHANGED: $($b.path)" }
}
"reference binaries unchanged: $($audit.binary_reference.Count - $bad)/$($audit.binary_reference.Count)"
if ($bad -ne 0) { $failed++ }

$env:HWRT_EXE = $null
if ($failed -eq 0) { 'VERIFY: ALL PASS' } else { "VERIFY: $failed FAILED" }
exit $failed
