<#
.SYNOPSIS
  Detached start / status / flag-stop for the controller-qualification recorders.
  Operational only: nothing this script writes is capture evidence.

.DESCRIPTION
  Thin Windows PowerShell 5.1 wrapper over cq_lifecycle.py (same folder), which
  holds all logic so it is unit-tested. Per recorder it uses, next to -Out:
    <Out>.pid.json        launch record: pid, process creation time, command line,
                          output/stop/heartbeat paths, job/breakaway diagnostics
    <Out>.heartbeat.json  heartbeat written by the recorder itself (about 1 s)
    <Out>.console.txt     the recorder's stdout/stderr (prompts, errors)
  All of them, the output and the stop flag must not exist before start.

  start   launches the recorder with CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP
          (its own hidden console and process group, so the caller's console
          Ctrl+C/Ctrl+Break/close events do not reach it) and requests
          CREATE_BREAKAWAY_FROM_JOB when the caller is in a job object (falls
          back if the job refuses). The launcher then exits, so the recorder is
          no longer a descendant in the caller's process tree. LIMITATION: a job
          with KILL_ON_JOB_CLOSE that does not allow breakaway still contains
          the recorder and terminates it when the job closes; that kill cannot
          be caught and shows as VANISHED. The token, session and desktop are
          inherited: a sandboxed caller still yields a sandboxed recorder.
  status  RUNNING | STALLED | VANISHED | COMPLETED (+ EXITED, UNKNOWN); see
          tools/controller_qualification/README.md. COMPLETED is not a verdict.
  stop    creates the recorder's existing stop flag, waits up to -TimeoutS for
          the process to exit and reports its exit code. It never kills.

  Exit code: 0 = RUNNING after start / every recorder RUNNING or COMPLETED with
  exit 0 / clean stop; 2 = any other status; 1 = usage or precondition error.

.EXAMPLE
  .\cq_launch.ps1 start -Recorder mcu -Out D:\v\t-mcu.raw -StopFile D:\v\t-mcu.flag -DurationS 1800 -Serial <exact-serial> -RecorderPython <IDF-python.exe>
.EXAMPLE
  .\cq_launch.ps1 start -Recorder host -Out D:\v\t-host.log -StopFile D:\v\t-host.flag -DurationS 1800 -Device '<exact-path>'
.EXAMPLE
  .\cq_launch.ps1 status -Out D:\v\t-mcu.raw, D:\v\t-host.log
.EXAMPLE
  .\cq_launch.ps1 stop -Out D:\v\t-mcu.raw
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [ValidateSet('start', 'status', 'stop')]
    [string]$Verb,
    [ValidateSet('mcu', 'host', 'dummy')]
    [string]$Recorder,
    [string[]]$Out,
    [string]$StopFile,
    [int]$DurationS = 0,
    [string]$Serial,
    [double]$AwaitReenumerationS = -1,
    [string]$Device,
    [string]$Exe,
    [string]$RecorderPython,
    [string]$Dir,
    [double]$TimeoutS = 30,
    [double]$StartWaitS = 10,
    [switch]$Json,
    [string]$LauncherPython = 'python'
)
$ErrorActionPreference = 'Stop'
$inv = [System.Globalization.CultureInfo]::InvariantCulture
$lifecycle = Join-Path $PSScriptRoot 'cq_lifecycle.py'
$a = @($lifecycle, $Verb)

switch ($Verb) {
    'start' {
        if (-not $Recorder -or -not $Out -or $Out.Count -ne 1 -or -not $StopFile -or $DurationS -le 0) {
            Write-Host 'start needs -Recorder, one -Out, -StopFile and -DurationS > 0'
            exit 1
        }
        $a += @('--recorder', $Recorder, '--out', $Out[0], '--stop-file', $StopFile,
                '--duration-s', $DurationS.ToString($inv), '--start-wait-s', $StartWaitS.ToString($inv))
        if ($Serial) { $a += @('--serial', $Serial) }
        if ($AwaitReenumerationS -ge 0) { $a += @('--await-reenumeration-s', $AwaitReenumerationS.ToString($inv)) }
        if ($Device) { $a += @('--device', $Device) }
        if ($Exe) { $a += @('--exe', $Exe) }
        if ($RecorderPython) { $a += @('--python', $RecorderPython) }
    }
    'status' {
        if (-not $Out -and -not $Dir) {
            Write-Host 'status needs -Out <path[,path...]> or -Dir <directory>'
            exit 1
        }
        foreach ($o in $Out) { $a += @('--out', $o) }
        if ($Dir) { $a += @('--dir', $Dir) }
        if ($Json) { $a += '--json' }
    }
    'stop' {
        if (-not $Out -or $Out.Count -ne 1) {
            Write-Host 'stop needs exactly one -Out'
            exit 1
        }
        $a += @('--out', $Out[0], '--timeout-s', $TimeoutS.ToString($inv))
    }
}

& $LauncherPython @a
exit $LASTEXITCODE
