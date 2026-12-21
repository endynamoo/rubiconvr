# Runs every build\bin\*_selftest.exe, one at a time, each one's output into build\selftests\<name>.log
# and to the console. Exits 1 when any test fails or does not finish within -TimeoutSeconds.
# Each program is waited for by its own handle (WaitForExit), never Start-Process -Wait: that waits
# for every leftover child process too and polls about once a second (Genko's CI, 2026-12-21:
# 57 to 22 minutes). Usage: tools\run_selftests.ps1 [-Bin build\bin] [-TimeoutSeconds 300]
param(
    [string]$Bin = '',
    [int]$TimeoutSeconds = 300
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Bin) { $Bin = Join-Path $root 'build\bin' }
$logs = Join-Path $root 'build\selftests'
New-Item -ItemType Directory -Force -Path $logs | Out-Null

$tests = @(Get-ChildItem -Path $Bin -Filter '*_selftest.exe' -File | Sort-Object Name)
if ($tests.Count -eq 0) {
    Write-Output "No *_selftest.exe in $Bin"
    exit 1
}
$failed = @()
foreach ($test in $tests) {
    $name = $test.BaseName
    $out = Join-Path $logs "$name.log"
    $err = Join-Path $logs "$name.log.err"
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process -FilePath $test.FullName -WorkingDirectory $root -NoNewWindow -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $null = $p.Handle  # keeps the process handle, so ExitCode is readable after it exits
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        try { $p.Kill() } catch {}
        $code = 'timeout'
    } else {
        $p.WaitForExit()
        $code = $p.ExitCode
    }
    $watch.Stop()
    Get-Content $out, $err -ErrorAction SilentlyContinue | ForEach-Object { Write-Output "  $_" }
    $seconds = [math]::Round($watch.Elapsed.TotalSeconds, 1)
    if ($code -ne 0) {
        $failed += $name
        Write-Output "FAIL $name (exit $code, $seconds s)"
    } else {
        Write-Output "ok   $name ($seconds s)"
    }
}
Write-Output "$($tests.Count) self-test(s), $($failed.Count) failed"
if ($failed.Count) {
    Write-Output "Failed: $($failed -join ', ')"
    exit 1
}
