param(
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 30,
    [switch]$RuntimeSmoke
)
$python = 'C:\Users\Perfectsyn\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
$arguments = @('-B', (Join-Path $PSScriptRoot 'run.py'), '--timeout', [string]$TimeoutSeconds)
if ($RuntimeSmoke) { $arguments += '--runtime-smoke' }
& $python @arguments
exit $LASTEXITCODE
