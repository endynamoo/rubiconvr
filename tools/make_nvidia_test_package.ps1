# Packs the PRIVATE tester's folder: the mod and its DLSS add-on together, for one tester with an RTX card (docs/DLSS.md). Never for the public: not on
# GitHub, not in a release, not from a workflow. The mod in it is the same as everybody's; what the launcher would fetch lies there already.
#
#   tools\fetch_dlss_sdk.ps1 -Out <sdk>
#   cmake -S . -B build\nvidia -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=<sdk>
#   cmake --build build\nvidia --config Release --target rubiconvr rubiconvr_launcher rubiconvr_dlss
#   tools\make_nvidia_test_package.ps1 -Sdk <sdk> -Out <a new folder> [-Amd <amd_fidelityfx_dx12.dll>] [-Sounds <rubiconvr_sounds.pak>]
#
# -Amd and -Sounds: the two files a release gets from elsewhere (docs/BUILDING.md, docs/RELEASING.md); without them this says so and goes on.
# tools\check_release_files.ps1 -Nvidia checks all of it before the zip is made.
param(
    [Parameter(Mandatory = $true)][string]$Sdk,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Build = '',
    [string]$Amd = '',
    [string]$Sounds = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Build) { $Build = Join-Path $root 'build\nvidia' }
$whole = { param($p) $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p).TrimEnd('\') }
$Sdk = & $whole $Sdk; $Out = & $whole $Out; $Build = & $whole $Build
$files = Join-Path $Out 'files'
$run = { param($script, [string[]]$with) & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot $script) @with | Out-Host; if ($LASTEXITCODE -ne 0) { throw "$script failed" } }

if (Test-Path $Out) { throw "$Out is there already: give a new folder" }
if ("$Out\".StartsWith("$root\", [StringComparison]::OrdinalIgnoreCase) -and "$Out\" -notlike "$root\build\*") { throw "$Out lies in this repository: NVIDIA's files must not" }
if (-not (Test-Path (Join-Path $Build 'bin\rubiconvr_dlss.dll'))) { throw "$Build has no bin\rubiconvr_dlss.dll: build it with -DRUBICONVR_DLSS=ON" }

& $run 'fetch_dlss_sdk.ps1' @('-Out', $Sdk)  # nothing is fetched that is there; every file's hash is checked again
& $run 'make_package.ps1' @('-Stage', '-Build', $Build, '-Out', $Out)
foreach ($one in @(@($Amd, 'amd_fidelityfx_dx12.dll', 'FSR then draws as Standard'), @($Sounds, 'rubiconvr_sounds.pak', 'the reload and the holsters are then silent'))) {
    $to = Join-Path $files $one[1]
    if ($one[0]) { Copy-Item -LiteralPath $one[0] $to }
    elseif (-not (Test-Path $to)) { Write-Output "NOTE: without $($one[1]): $($one[2])" }
}
# The add-on's five files, as in its own zip, laid beside the mod.
$dlss = Join-Path $Out 'dlss'
& $run 'make_dlss_package.ps1' @('-Stage', '-Sdk', $Sdk, '-Build', $Build, '-Out', $dlss)
Copy-Item -Path (Join-Path $dlss 'files\*') -Destination $files -Recurse -Force
# With Windows' line ends, whatever git made of it: it is for people with Notepad.
$note = [IO.File]::ReadAllText((Join-Path $root 'third_party\nvidia-dlss\NVIDIA-TEST-BUILD.txt')) -replace "`r?`n", "`r`n"
[IO.File]::WriteAllText((Join-Path $files 'NVIDIA-TEST-BUILD.txt'), $note, (New-Object Text.UTF8Encoding $false))

& $run 'check_release_files.ps1' @('-Dir', $files, '-Package', '-Nvidia', '-Signature', 'Unsigned')
& $run 'make_package.ps1' @('-Zip', '-Build', $Build, '-Out', $Out)
# A name nobody takes for a release's, and the launcher's Update never looks for.
$zip = @(Get-ChildItem $Out -Filter 'RubiconVR-v*.zip')
if ($zip.Count -ne 1) { throw "one zip was to be made in $Out, not $($zip.Count)" }
$name = $zip[0].BaseName + '-PRIVATE-NVIDIA-TEST.zip'
Rename-Item -LiteralPath $zip[0].FullName $name
$hash = (Get-FileHash -LiteralPath (Join-Path $Out $name) -Algorithm SHA256).Hash.ToLower()
[IO.File]::WriteAllText((Join-Path $Out 'SHA256SUMS.txt'), "$hash  $name`n", (New-Object Text.UTF8Encoding $false))
Write-Output "PRIVATE test build, for the tester only: $(Join-Path $Out $name)  ($([math]::Round((Get-Item (Join-Path $Out $name)).Length / 1MB, 1)) MB, SHA-256 $hash)"
