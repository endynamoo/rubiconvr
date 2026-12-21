# Adapted from Genko: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
# tools/check_formats.ps1 at commit 088f0ed6b.
# Checks every Log format against its arguments with MSVC's /analyze (Log.h and the launcher's Log
# mark the format with _Printf_format_string_). In Genko a %s given a number crashed the game.
# Builds the mod and the launcher in build-analyze; exits 1 on a mismatch or a failed build.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $root 'build-analyze'
$log = Join-Path $dir 'analyze.log'
if (-not (Test-Path (Join-Path $dir 'CMakeCache.txt'))) {
    cmake -S $root -B $dir -G "Visual Studio 18 2026" -A x64 | Out-Null
    if ($LASTEXITCODE -ne 0) { Write-Output 'formats: configure failed'; exit 1 }
}
$env:CL = '/analyze'
try {
    cmake --build $dir --config Release --target rubiconvr rubiconvr_launcher -- -m *> $log
    $built = $LASTEXITCODE
} finally {
    Remove-Item Env:CL
}
if ($built -ne 0) {
    Get-Content $log -Tail 30 | ForEach-Object { Write-Output $_ }
    Write-Output 'formats: the analyze build failed'
    exit 1
}
$bad = Select-String -Path $log -Pattern 'warning C(606[3-9]|627[0-4]|6328|6340)' |
    ForEach-Object { $_.Line -replace ' \[.*$', '' } | Sort-Object -Unique
if ($bad) {
    $bad | ForEach-Object { Write-Output $_ }
    Write-Output "$(@($bad).Count) format mismatch(es)"
    exit 1
}
Write-Output 'formats: all log formats match their arguments'
