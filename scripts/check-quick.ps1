<#
.SYNOPSIS
  Quick software-only check runner (task 0.3). No hardware, serial port, flashing,
  ESP-IDF or CCS target build is touched.
.NOTES
  Deliberately excludes scripts/verify_batch23.py (writes ~1.2 MB per run); run it
  only when protocol code changes. Exit code 0 only if every check passes, else 1.
  Per-check output is written to a log folder under the process TEMP (overwritten
  each run); output of failing checks is tailed to the console.
#>
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root

$checks = @(
    @{ Name = 'unittest tests';              Cmd = 'python -m unittest discover -s tests' },
    @{ Name = 'unittest controller_qual';    Cmd = 'python -m unittest discover -s tests/controller_qualification' },
    @{ Name = 'moduleate selftest';          Cmd = 'python -m host.moduleate selftest' },
    @{ Name = 'native-build';                Cmd = 'scripts\native-build.bat' },
    @{ Name = 'controller-native';           Cmd = 'scripts\controller-native-build.bat' },
    @{ Name = 'controller-adapters';         Cmd = 'scripts\controller-adapters-build.bat' },
    @{ Name = 'input-integration';           Cmd = 'scripts\input-integration-native-build.bat' },
    @{ Name = 'joystick-acquisition';        Cmd = 'scripts\joystick-acquisition-native-build.bat' },
    @{ Name = 'controller-runtime';          Cmd = 'scripts\controller-runtime-native-build.bat' },
    @{ Name = 'controller-motion-runtime';   Cmd = 'scripts\controller-motion-runtime-native-build.bat' },
    @{ Name = 'controller-ble-runtime';      Cmd = 'scripts\controller-ble-runtime-native-build.bat' },
    @{ Name = 'controller-settings';         Cmd = 'scripts\controller-settings-native-build.bat' },
    @{ Name = 'controller-qualification';    Cmd = 'scripts\controller-qualification-native-build.bat' }
)
# Deliberately NOT included: scripts\controller-qualification-host-build.bat and
# scripts\controller-qualification-host-stop-build.bat. They overwrite
# build\cq_rawinput*\cq_rawinput.exe, the recorder binaries whose hashes are cited
# by trial manifests. On 14 Nov 2026 an earlier version of this script rebuilt both
# and replaced the 22 Oct trial binaries. Build those only on purpose.

$logDir = Join-Path ([System.IO.Path]::GetTempPath()) 'check-quick-logs'
if (-not (Test-Path -LiteralPath $logDir)) { New-Item -ItemType Directory -Path $logDir | Out-Null }

$results = @()
$i = 0
foreach ($c in $checks) {
    $i++
    $log = Join-Path $logDir ('{0:D2}.log' -f $i)
    Write-Host ("[{0}/{1}] {2}: {3}" -f $i, $checks.Count, $c.Name, $c.Cmd)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    # cmd handles the stderr merge, so PowerShell 5.1 never sees error records.
    $p = Start-Process -FilePath $env:ComSpec `
        -ArgumentList ('/d /c "{0} > "{1}" 2>&1 < nul"' -f $c.Cmd, $log) `
        -WorkingDirectory $root -NoNewWindow -PassThru
    # Not -Wait: that also waits for detached grandchildren such as the MSVC
    # telemetry helper vctip.exe, which can outlive the build by minutes.
    $null = $p.Handle   # cache the handle so ExitCode is readable after exit
    $p.WaitForExit()
    $sw.Stop()
    $code = $p.ExitCode
    $results += [pscustomobject]@{
        Name     = $c.Name
        ExitCode = $code
        Result   = $(if ($code -eq 0) { 'PASS' } else { 'FAIL' })
        Seconds  = [math]::Round($sw.Elapsed.TotalSeconds, 1)
        Log      = $log
    }
}

Write-Host ''
$results | Format-Table Name, ExitCode, Result, Seconds -AutoSize | Out-String -Width 200 | Write-Host

$failed = @($results | Where-Object { $_.Result -ne 'PASS' })
foreach ($f in $failed) {
    Write-Host ("--- FAIL: {0} (last 25 lines of {1}) ---" -f $f.Name, $f.Log)
    if (Test-Path -LiteralPath $f.Log) { Get-Content -LiteralPath $f.Log -Tail 25 | Write-Host }
}
Write-Host ("{0} of {1} checks passed. Logs: {2}" -f ($results.Count - $failed.Count), $results.Count, $logDir)
if ($failed.Count -eq 0) { exit 0 } else { exit 1 }
