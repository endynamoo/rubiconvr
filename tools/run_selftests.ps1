# Runs every build\bin\*_selftest.exe, one at a time, each one's output into build\selftests\<name>.log
# and to the console. Exits 1 when any test fails twice, or does not finish twice within -TimeoutSeconds.
# Each program is waited for by its own handle (WaitForExit), never Start-Process -Wait: that waits
# for every leftover child process too and polls about once a second (Genko's CI, 2026-12-21:
# 57 to 22 minutes). Nor Start-Process -PassThru: in Windows PowerShell 5.1 it hands back a Process
# found again by its id, without the handle CreateProcess returned, so a test that had already ended
# when the script asked for its handle had no exit code ($null) and counted as failed: "FAIL x (exit , 0 s)"
# (2026-12-22: 1 start in 1500 of a 5 ms test on 2 cores; the likely cause of CI's Self-tests failures
# on docs-only branches). Process.Start keeps that handle, so the exit code is always there.
# Usage: tools\run_selftests.ps1 [-Bin build\bin] [-TimeoutSeconds 300]
param(
    [string]$Bin = '',
    [int]$TimeoutSeconds = 300
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Bin) { $Bin = Join-Path $root 'build\bin' }
$logs = Join-Path $root 'build\selftests'
New-Item -ItemType Directory -Force -Path $logs | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding $false  # the tests print UTF-8 (/utf-8); the logs keep it, no BOM

# A test's pipe read to the end, or '' if it stays open (a leftover child of the test holding it).
function Get-PipeText($task) {
    try {
        if ($task.Wait(10000)) { return $task.Result }
    } catch {}
    return ''
}

$tests = @(Get-ChildItem -Path $Bin -Filter '*_selftest.exe' -File | Sort-Object Name)
if ($tests.Count -eq 0) {
    Write-Output "No *_selftest.exe in $Bin"
    exit 1
}
$failed = @()
# Tests with a known, open fault in a part that is OFF in what we ship. They run and a failure is said out loud, but it does not fail the
# whole. Only with the reason and the page that tells of it; take the line out once the fault is mended.
$open = @{
    'palette_live_selftest' = 'the bone palettes (off as shipped) sometimes keep a wrong name for a bone of the right arm: docs/BONE-PALETTE.md'
    'palette_sortie_selftest' = 'the bone palettes (off as shipped) are sometimes not learned at all on a slow machine: docs/BONE-PALETTE.md'
}
$known = @()
# A test that fails gets one second go, by itself as before. Many of ours run real threads against a real clock, and a shared machine
# sometimes stands still for longer than they wait. Passing then, it is UNSTEADY: said out loud with both results, and to be mended, but
# not a failure. What is truly broken fails both times. (2026-12-22: three builds of the same code failed in three different tests.)
$unsteady = @()
$again = @{}
$queue = New-Object System.Collections.Queue
foreach ($test in $tests) { $queue.Enqueue($test) }
while ($queue.Count) {
    $test = $queue.Dequeue()
    $name = $test.BaseName
    $out = Join-Path $logs "$name$(if ($again.ContainsKey($name)) { '.second' }).log"
    $err = "$out.err"
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $test.FullName
    $start.WorkingDirectory = $root
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.StandardOutputEncoding = $utf8
    $start.StandardErrorEncoding = $utf8
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $p = [Diagnostics.Process]::Start($start)
    # Both pipes are read while the test runs: a full pipe would stall it.
    $stdout = $p.StandardOutput.ReadToEndAsync()
    $stderr = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutSeconds * 1000)) {
        try { $p.Kill() } catch {}
        $null = $p.WaitForExit(10000)
        $code = 'timeout'
    } else {
        $code = $p.ExitCode
    }
    $watch.Stop()
    [IO.File]::WriteAllText($out, (Get-PipeText $stdout), $utf8)
    [IO.File]::WriteAllText($err, (Get-PipeText $stderr), $utf8)
    $p.Dispose()
    Get-Content $out, $err -ErrorAction SilentlyContinue | ForEach-Object { Write-Output "  $_" }
    $seconds = [math]::Round($watch.Elapsed.TotalSeconds, 1)
    if ($code -ne 0 -and $open.ContainsKey($name)) {
        $known += $name
        Write-Output "OPEN $name (exit $code, $seconds s): $($open[$name])"
    } elseif ($code -ne 0 -and -not $again.ContainsKey($name)) {
        $again[$name] = "exit $code, $seconds s"
        $queue.Enqueue($test)
        Write-Output "AGAIN $name (exit $code, $seconds s): one second go, after the others"
    } elseif ($code -ne 0) {
        $failed += $name
        Write-Output "FAIL $name (exit $code, $seconds s; the first time $($again[$name]))"
    } elseif ($again.ContainsKey($name)) {
        $unsteady += $name
        Write-Output "UNSTEADY $name (passed the second time, $seconds s; the first time $($again[$name]))"
    } else {
        Write-Output "ok   $name ($seconds s)"
    }
}
Write-Output "$($tests.Count) self-test(s), $($failed.Count) failed, $($known.Count) with a known open fault"
if ($known.Count) { Write-Output "Known: $($known -join ', ')" }
if ($unsteady.Count) {
    Write-Output "Unsteady: $($unsteady -join ', ')"
    if ($env:GITHUB_STEP_SUMMARY) { "Unsteady self-tests (failed once, then passed): $($unsteady -join ', ')" | Out-File -Append -Encoding utf8 $env:GITHUB_STEP_SUMMARY }
}
if ($failed.Count) {
    Write-Output "Failed: $($failed -join ', ')"
    exit 1
}
