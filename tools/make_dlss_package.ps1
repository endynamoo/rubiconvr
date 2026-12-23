# Packs the DLSS add-on, the one part of the mod that is not in its download because NVIDIA's software is in it (docs/DLSS.md "The add-on"):
#
#   tools\fetch_dlss_sdk.ps1 -Out <sdk>
#   cmake -S . -B build\nvidia -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=<sdk>
#   cmake --build build\nvidia --config Release --target rubiconvr_dlss
#   tools\make_dlss_package.ps1 -Sdk <sdk> -Build build\nvidia -Out <a new folder> [-Version x.y.z] [-Signature Unsigned]
#
# Makes <Out>\files with exactly the five files the launcher expects (src/launcher/InstallFiles.h kDlssFiles), checks them
# (tools\check_release_files.ps1 -Addon), and packs <Out>\RubiconVR-v<version>-DLSS.zip. The version is the add-on's own; with -Version it must be that
# one. -Stage and -Zip do one half each, so that rubiconvr_dlss.dll can be signed between them. Nothing here goes into the mod's own zip.
param(
    [string]$Sdk = '',
    [string]$Build = '',
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Version = '',
    [ValidateSet('Any', 'Signed', 'Unsigned')][string]$Signature = 'Any',
    [string]$Publisher = '',
    [switch]$Stage,
    [switch]$Zip
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Stage -and -not $Zip) { $Stage = $true; $Zip = $true }
if (-not $Build) { $Build = Join-Path $root 'build\nvidia' }
$whole = { param($p) $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($p).TrimEnd('\') }
$Out = & $whole $Out; $Build = & $whole $Build
if ("$Out\".StartsWith("$root\", [StringComparison]::OrdinalIgnoreCase) -and "$Out\" -notlike "$root\build\*") { throw "$Out lies in this repository: NVIDIA's files must not" }
$files = Join-Path $Out 'files'

if ($Stage) {
    if (-not $Sdk) { throw 'Give the folder of tools\fetch_dlss_sdk.ps1 as -Sdk' }
    $Sdk = & $whole $Sdk
    if (Test-Path $files) { throw "$files is there already: give a new folder" }
    New-Item -ItemType Directory -Force (Join-Path $files 'licences') | Out-Null
    Copy-Item -LiteralPath (Join-Path $Build 'bin\rubiconvr_dlss.dll') $files
    Copy-Item -LiteralPath (Join-Path $Sdk 'lib\Windows_x86_64\rel\nvngx_dlss.dll') $files
    Copy-Item -LiteralPath (Join-Path $Sdk 'LICENSE.txt') (Join-Path $files 'licences\NVIDIA-DLSS-SDK.txt')
    # Ours with Windows' line ends, whatever git made of them: they are for people with Notepad.
    foreach ($t in @(@('DLSS-README.txt', 'DLSS-README.txt'), @('THIRD_PARTY.txt', 'licences\NVIDIA-DLSS-third-party.txt'))) {
        $text = [IO.File]::ReadAllText((Join-Path $root "third_party\nvidia-dlss\$($t[0])")) -replace "`r?`n", "`r`n"
        [IO.File]::WriteAllText((Join-Path $files $t[1]), $text, (New-Object Text.UTF8Encoding $false))
    }
}

if ($Zip) {
    $check = '-Dir', $files, '-Addon', '-Signature', $Signature
    if ($Version) { $check += '-Version', $Version }
    if ($Publisher) { $check += '-Publisher', $Publisher }
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'check_release_files.ps1') @check | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'the add-on is not as it should be' }
    $own = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $files 'rubiconvr_dlss.dll')).FileVersion
    $zipFile = Join-Path $Out "RubiconVR-v$own-DLSS.zip"
    if (Test-Path $zipFile) { throw "$zipFile is there already" }
    # By hand, as in make_package.ps1: names with forward slashes.
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::Open($zipFile, 'Create')
    try {
        foreach ($f in Get-ChildItem $files -Recurse -File | Sort-Object FullName) {
            $entry = $f.FullName.Substring($files.Length + 1).Replace('\', '/')
            $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $entry, 'Optimal')
        }
    } finally { $archive.Dispose() }
    Write-Output "DLSS add-on: $zipFile  ($([math]::Round((Get-Item $zipFile).Length / 1MB, 1)) MB)"
    Write-Output "$((Get-FileHash $zipFile -Algorithm SHA256).Hash.ToLower())  $(Split-Path -Leaf $zipFile)"
}
