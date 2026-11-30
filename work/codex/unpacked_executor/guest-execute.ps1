param(
    [Parameter(Mandatory = $true)]
    [string]$RequestPath
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$runRoot = 'C:\HW\Codex\UnpackedExecutor'
$requestFile = [System.IO.Path]::GetFullPath($RequestPath)
$runDirectory = [System.IO.Path]::GetDirectoryName($requestFile)
if ([System.IO.Path]::GetDirectoryName($runDirectory) -ne $runRoot) {
    throw "The request must be in a run directory directly below $runRoot."
}
if ((Get-Item -LiteralPath $runDirectory).Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
    throw 'The run directory must be a regular directory.'
}
$reportPath = Join-Path $runDirectory 'run_report.json'
if (Test-Path -LiteralPath $reportPath) {
    throw 'This run already has a report. Stage a new run directory.'
}

if (-not ('UnpackedExecutorJob' -as [type])) {
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
public sealed class UnpackedExecutorJob : IDisposable {
    [StructLayout(LayoutKind.Sequential)] struct IO_COUNTERS {
        public ulong ReadOperationCount, WriteOperationCount, OtherOperationCount;
        public ulong ReadTransferCount, WriteTransferCount, OtherTransferCount;
    }
    [StructLayout(LayoutKind.Sequential)] struct BASIC_LIMITS {
        public long PerProcessUserTimeLimit, PerJobUserTimeLimit;
        public uint LimitFlags;
        public UIntPtr MinimumWorkingSetSize, MaximumWorkingSetSize;
        public uint ActiveProcessLimit;
        public UIntPtr Affinity;
        public uint PriorityClass, SchedulingClass;
    }
    [StructLayout(LayoutKind.Sequential)] struct EXTENDED_LIMITS {
        public BASIC_LIMITS BasicLimitInformation;
        public IO_COUNTERS IoInfo;
        public UIntPtr ProcessMemoryLimit, JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed;
    }
    [StructLayout(LayoutKind.Sequential)] public struct Rect {
        public int Left, Top, Right, Bottom;
    }
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern IntPtr CreateJobObject(IntPtr attributes, string name);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool SetInformationJobObject(IntPtr job, int infoClass, ref EXTENDED_LIMITS info, uint size);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool CloseHandle(IntPtr handle);
    [DllImport("user32.dll", SetLastError=true)]
    public static extern bool GetWindowRect(IntPtr window, out Rect rect);
    IntPtr handle;
    public UnpackedExecutorJob() {
        handle = CreateJobObject(IntPtr.Zero, null);
        if (handle == IntPtr.Zero) throw new Win32Exception();
        var limits = new EXTENDED_LIMITS();
        limits.BasicLimitInformation.LimitFlags = 0x2000; // Kill this job's processes on close.
        if (!SetInformationJobObject(handle, 9, ref limits, (uint)Marshal.SizeOf(limits))) {
            int error = Marshal.GetLastWin32Error(); Dispose(); throw new Win32Exception(error);
        }
    }
    public void Attach(IntPtr process) {
        if (!AssignProcessToJobObject(handle, process)) throw new Win32Exception();
    }
    public void Dispose() {
        if (handle != IntPtr.Zero) { CloseHandle(handle); handle = IntPtr.Zero; }
    }
}
'@
}

function Quote-NativeArgument([string]$Value) {
    $escaped = [regex]::Replace($Value, '(\\*)"', {
        param($match)
        $match.Groups[1].Value + $match.Groups[1].Value + '\"'
    })
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Get-ExitHex([int]$Code) {
    return '0x{0:X8}' -f ([int64]$Code -band 4294967295)
}

function Save-WindowCapture([IntPtr]$Window, [string]$Path) {
    Add-Type -AssemblyName System.Drawing
    $rect = New-Object UnpackedExecutorJob+Rect
    if (-not [UnpackedExecutorJob]::GetWindowRect($Window, [ref]$rect)) {
        throw 'The window rectangle could not be read.'
    }
    $width = $rect.Right - $rect.Left
    $height = $rect.Bottom - $rect.Top
    if ($width -le 0 -or $height -le 0 -or $width -gt 10000 -or $height -gt 10000) {
        throw 'The observed window has no capturable screen rectangle.'
    }
    $bitmap = New-Object System.Drawing.Bitmap($width, $height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
        $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $bitmap.Dispose()
    }
}

$startedAt = [DateTime]::UtcNow
$report = [ordered]@{
    schema_version = 1
    started_at_utc = $startedAt.ToString('o')
    request_path = $requestFile
    run_directory = $runDirectory
    target = $null
    data_root = $null
    executor_session_id = [System.Diagnostics.Process]::GetCurrentProcess().SessionId
    executor_user_interactive = [Environment]::UserInteractive
    signed_in_user = $null
    session_query_error = $null
    observation_scope = 'Process survival and visible windows record startup activity. Playability requires scene and input validation.'
    attempt_result = 'preflight_failed'
    phase = 'preflight'
    executable = $null
    executable_sha256 = $null
    arguments = @()
    process_id = $null
    process_session_id = $null
    exit_code = $null
    exit_code_hex = $null
    timed_out = $false
    window_observed = $false
    window_observations = @()
    screenshot_path = $null
    screenshot_error = $null
    job_attached = $false
    job_error = $null
    cleanup = $null
    stdout_path = Join-Path $runDirectory 'stdout.log'
    stderr_path = Join-Path $runDirectory 'stderr.log'
    launch_error = $null
    launch_hresult = $null
    launch_hresult_hex = $null
    exception_chain = @()
    native_error_code = $null
    cleanup_error = $null
    application_events = @()
    event_log_error = $null
}
$process = $null
$job = $null
$jobAttached = $false
$exitStatus = 1
try {
    $request = Get-Content -LiteralPath $requestFile -Raw | ConvertFrom-Json
    if ($request.schema_version -ne 1) { throw 'Unsupported request schema_version.' }
    $executable = [System.IO.Path]::GetFullPath([string]$request.executable)
    $workingDirectory = [System.IO.Path]::GetFullPath([string]$request.working_directory)
    if ([System.IO.Path]::GetDirectoryName($executable) -ne $runDirectory -or $workingDirectory -ne $runDirectory) {
        throw 'The executable and working directory must be in this staged run.'
    }
    if ((Get-Item -LiteralPath $executable).Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        throw 'The staged executable must be a regular file.'
    }
    if ([System.IO.Path]::GetExtension($executable) -ne '.exe') { throw 'Expected a staged .exe file.' }
    $digest = (Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash.ToLowerInvariant()
    if ([string]$request.expected_sha256 -notmatch '^[0-9a-fA-F]{64}$' -or $digest -ne $request.expected_sha256) {
        throw 'The staged executable SHA-256 differs from the request.'
    }
    $timeoutSeconds = [int]$request.timeout_seconds
    if ($timeoutSeconds -lt 1 -or $timeoutSeconds -gt 600) { throw 'timeout_seconds must be between 1 and 600.' }
    $pollMilliseconds = 250
    if ($request.poll_interval_ms) { $pollMilliseconds = [int]$request.poll_interval_ms }
    if ($pollMilliseconds -lt 50 -or $pollMilliseconds -gt 5000) { throw 'poll_interval_ms must be between 50 and 5000.' }
    $arguments = @($request.arguments | ForEach-Object { [string]$_ })
    $report.executable = $executable
    $report.target = [string]$request.target
    $report.data_root = [string]$request.data_root
    $report.executable_sha256 = $digest
    $report.arguments = $arguments
    $report.timeout_seconds = $timeoutSeconds
    $report.staged_data = Test-Path -LiteralPath (Join-Path $runDirectory 'Data')
    try {
        $report.signed_in_user = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).UserName
    } catch {
        $report.session_query_error = $_.Exception.Message
    }

    # Each job owns only this attempted launch and the descendants Windows assigns to it.
    $job = New-Object UnpackedExecutorJob
    $startOptions = @{
        FilePath = $executable
        WorkingDirectory = $workingDirectory
        PassThru = $true
        RedirectStandardOutput = $report.stdout_path
        RedirectStandardError = $report.stderr_path
    }
    if ($arguments.Count -gt 0) {
        $startOptions.ArgumentList = (($arguments | ForEach-Object { Quote-NativeArgument $_ }) -join ' ')
    }
    $report.phase = 'launch'
    $process = Start-Process @startOptions
    $null = $process.Handle
    $report.process_id = $process.Id
    $report.process_session_id = $process.SessionId
    $report.attempt_result = 'launched'
    $report.phase = 'observe'
    try {
        if (-not $process.HasExited) {
            $job.Attach($process.Handle)
            $jobAttached = $true
            $report.job_attached = $true
        }
    } catch {
        $report.job_error = $_.Exception.Message
    }
    $watch = [System.Diagnostics.Stopwatch]::StartNew()
    $lastWindow = ''
    while ($watch.Elapsed.TotalSeconds -lt $timeoutSeconds) {
        $process.Refresh()
        if ($process.HasExited) { break }
        $window = $process.MainWindowHandle
        $title = $process.MainWindowTitle
        $windowState = [string]$window + '|' + $title
        if ($window -ne [IntPtr]::Zero -and $windowState -ne $lastWindow) {
            $report.window_observed = $true
            $report.window_observations += [ordered]@{
                seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 3)
                handle = $window.ToInt64()
                title = $title
            }
            $lastWindow = $windowState
        }
        if ($window -ne [IntPtr]::Zero -and $request.screenshot -and -not $report.screenshot_path -and -not $report.screenshot_error) {
            try {
                $capture = Join-Path $runDirectory 'window.png'
                Save-WindowCapture $window $capture
                $report.screenshot_path = $capture
            } catch {
                $report.screenshot_error = $_.Exception.Message
            }
        }
        Start-Sleep -Milliseconds $pollMilliseconds
    }
    $process.Refresh()
    if ($process.HasExited) {
        $process.WaitForExit()
        $report.exit_code = $process.ExitCode
        $report.exit_code_hex = Get-ExitHex $process.ExitCode
        $report.attempt_result = 'exited'
    } else {
        $report.timed_out = $true
        $report.attempt_result = 'observation_timeout'
    }
    $exitStatus = 0
} catch {
    $report.launch_error = $_.Exception.Message
    $report.launch_hresult = $_.Exception.HResult
    $report.launch_hresult_hex = Get-ExitHex $_.Exception.HResult
    $errorException = $_.Exception
    while ($errorException) {
        $report.exception_chain += [ordered]@{
            type = $errorException.GetType().FullName
            message = $errorException.Message
            hresult = $errorException.HResult
            hresult_hex = Get-ExitHex $errorException.HResult
        }
        if ($errorException -is [System.ComponentModel.Win32Exception]) {
            $report.native_error_code = $errorException.NativeErrorCode
        }
        $errorException = $errorException.InnerException
    }
    if ($process) { $report.attempt_result = 'executor_error_after_launch' }
    elseif ($report.phase -eq 'launch') { $report.attempt_result = 'launch_error' }
    else { $report.attempt_result = 'preflight_failed' }
} finally {
    try {
    if ($job) {
        $job.Dispose()
        if ($jobAttached) { $report.cleanup = 'Closed the launch job and ended any remaining assigned descendants.' }
    }
    if ($process) {
        $process.Refresh()
        if (-not $process.HasExited) {
            # A job assignment can fail when a process is already exiting or the parent job rejects it.
            & "$env:SystemRoot\System32\taskkill.exe" /PID $process.Id /T /F 2>&1 | Out-Null
            $report.cleanup = 'Terminated the spawned process tree with taskkill.'
            [void]$process.WaitForExit(5000)
        }
        $process.Refresh()
        if ($report.timed_out -and $process.HasExited) {
            $report.cleanup_exit_code = $process.ExitCode
            $report.cleanup_exit_code_hex = Get-ExitHex $process.ExitCode
        }
        $process.Dispose()
    }
    } catch {
        $report.cleanup_error = $_.Exception.Message
    }
    try {
        $exeName = [System.IO.Path]::GetFileName([string]$report.executable)
        if ($exeName) {
            $events = @(Get-WinEvent -FilterHashtable @{
                LogName = 'Application'; Id = @(1000, 1001); StartTime = $startedAt.ToLocalTime()
            } -MaxEvents 100 -ErrorAction Stop)
            $report.application_events = @($events | Where-Object {
                $_.Message -and $_.Message.IndexOf($exeName, [StringComparison]::OrdinalIgnoreCase) -ge 0
            } | ForEach-Object {
                [ordered]@{ time_created = $_.TimeCreated.ToUniversalTime().ToString('o');
                    id = $_.Id; provider = $_.ProviderName; message = $_.Message }
            })
        }
    } catch {
        $report.event_log_error = $_.Exception.Message
    }
    $report.finished_at_utc = [DateTime]::UtcNow.ToString('o')
    $report | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $reportPath -Encoding UTF8
}
Get-Content -LiteralPath $reportPath -Raw
exit $exitStatus
