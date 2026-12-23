# Puts together what players download. Two steps, so that signing fits between them (.github/workflows/release.yml):
#
#   tools\make_package.ps1 -Stage             our two files, the recorded sounds if they are there, the texts and the licences into build\package\files
#   (sign build\package\files; or not)
#   tools\make_package.ps1 -Zip               FILES.txt (what is in it, each file's SHA-256 and signature), then
#                                             build\package\RubiconVR-v<version>.zip and SHA256SUMS.txt beside it
#
# SHA256SUMS.txt has a second line for the DLSS add-on (docs/DLSS.md), which is a file of its own in the same release: of RubiconVR-v<version>-DLSS.zip where it
# lies in build\package, else the line that a SHA256SUMS.txt already there has for it. The launcher takes DLSS only with that line.
# The version is RubiconVR.exe's own; with -Version it must be that one.
# Nothing is signed after zipping, and nothing is changed after signing.
param(
    [switch]$Stage,
    [switch]$Zip,
    [string]$Version = '',
    [string]$Build = '',
    [string]$Out = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Build) { $Build = Join-Path $root 'build' }
if (-not $Out) { $Out = Join-Path $root 'build\package' }
# Whole paths: the names in the package are cut from them.
$Build = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Build)
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$files = Join-Path $Out 'files'
$utf8 = New-Object Text.UTF8Encoding $false

if ($Stage) {
    if (Test-Path $files) { throw "$files is there already: remove it, or give another -Out" }
    $licences = Join-Path $files 'licences'
    New-Item -ItemType Directory -Force $licences | Out-Null
    Copy-Item (Join-Path $Build 'bin\RubiconVR.exe'), (Join-Path $Build 'bin\rubiconvr.asi') $files
    # The recorded sounds, where they have been made (never on GitHub: docs/RELEASING.md).
    $sounds = Join-Path $Build 'bin\rubiconvr_sounds.pak'
    if (Test-Path $sounds) { Copy-Item $sounds $files } else { Write-Output 'NOTE: no rubiconvr_sounds.pak: this package is without the recorded sounds (docs/RELEASING.md)' }
    Copy-Item (Join-Path $root 'LICENSE') (Join-Path $files 'LICENSE.txt')
    Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.md'), (Join-Path $root 'docs\TRUST.md') $files
    # The licence of everything built into our files, and AMD's.
    $cache = Get-Content (Join-Path $Build 'CMakeCache.txt') | Select-String '^openxr_SOURCE_DIR:STATIC=(.+)$'
    if (-not $cache) { throw "No OpenXR source folder in $Build\CMakeCache.txt" }
    $openxr = $cache.Matches[0].Groups[1].Value
    Copy-Item (Join-Path $openxr 'LICENSE') (Join-Path $licences 'OpenXR-loader.txt')
    Copy-Item (Join-Path $openxr 'src\external\jsoncpp\LICENSE') (Join-Path $licences 'JsonCpp.txt')
    Copy-Item (Join-Path $root 'externals\safetyhook\LICENSE') (Join-Path $licences 'safetyhook.txt')
    Copy-Item (Join-Path $root 'third_party\fidelityfx\LICENSE.txt') (Join-Path $licences 'FidelityFX.txt')
    Copy-Item (Join-Path $root 'third_party\smaa\LICENSE.txt') (Join-Path $licences 'SMAA.txt')
    # Zydis and Zycore carry theirs at the head of the vendored source.
    $zydis = [IO.File]::ReadAllText((Join-Path $root 'externals\safetyhook\Zydis.h'))
    $heads = [regex]::Matches($zydis, '(?s)/\*{20,}\s*(Zyan (?:Disassembler|Core) Library.*?SOFTWARE\.)\s*\*{20,}/')
    $texts = @($heads | ForEach-Object { $_.Groups[1].Value -replace '(?m)^ \* ?', '' } | Select-Object -Unique)
    if ($texts.Count -lt 2) { throw 'The licences of Zydis and Zycore were not found in Zydis.h' }
    [IO.File]::WriteAllText((Join-Path $licences 'Zydis.txt'), ($texts -join "`r`n`r`n"), $utf8)
    Write-Output "Staged in ${files}:"
    Get-ChildItem $files -Recurse -File | ForEach-Object { Write-Output "  $($_.FullName.Substring($files.Length + 1))  $($_.Length)" }
}

if ($Zip) {
    $own = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $files 'RubiconVR.exe')).FileVersion
    if ($Version -and $Version -ne $own) { throw "RubiconVR.exe is version $own, not $Version" }
    $Version = $own
    $zipFile = Join-Path $Out "RubiconVR-v$Version.zip"
    if (Test-Path $zipFile) { throw "$zipFile is there already" }
    $list = Join-Path $files 'FILES.txt'
    if (Test-Path $list) { Remove-Item $list }
    $lines = @("Rubicon Eyes $Version (https://github.com/endynamoo/rubiconvr): every file in this download.", 'How to check them: TRUST.md.', '')
    foreach ($f in Get-ChildItem $files -Recurse -File | Sort-Object FullName) {
        $lines += $f.FullName.Substring($files.Length + 1)
        $lines += "    SHA-256   $((Get-FileHash $f.FullName -Algorithm SHA256).Hash.ToLower())"
        if ('.exe', '.dll', '.asi' -contains $f.Extension) {
            $v = [Diagnostics.FileVersionInfo]::GetVersionInfo($f.FullName)
            $sig = Get-AuthenticodeSignature $f.FullName
            $lines += "    what      $($v.FileDescription), $($v.FileVersion), $($v.CompanyName)"
            $lines += "    signature $(if ($sig.Status -eq 'Valid') { 'signed by ' + $sig.SignerCertificate.GetNameInfo('SimpleName', $false) } elseif ($sig.Status -eq 'NotSigned') { 'UNSIGNED' } else { "$($sig.Status)" })"
        }
    }
    [IO.File]::WriteAllText($list, ($lines -join "`r`n") + "`r`n", $utf8)
    # By hand: Windows PowerShell's Compress-Archive writes folders with backslashes, which not every unzipper reads.
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::Open($zipFile, 'Create')
    try {
        foreach ($f in Get-ChildItem $files -Recurse -File | Sort-Object FullName) {
            $entry = $f.FullName.Substring($files.Length + 1).Replace('\', '/')
            $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $entry, 'Optimal')
        }
    } finally { $archive.Dispose() }
    $sum = "$((Get-FileHash $zipFile -Algorithm SHA256).Hash.ToLower())  $(Split-Path -Leaf $zipFile)`n"
    $sums = Join-Path $Out 'SHA256SUMS.txt'
    $dlss = "RubiconVR-v$Version-DLSS.zip"
    $theirs = ''
    if (Test-Path (Join-Path $Out $dlss)) { $theirs = "$((Get-FileHash (Join-Path $Out $dlss) -Algorithm SHA256).Hash.ToLower())  $dlss" }
    elseif (Test-Path $sums) { $theirs = @(Get-Content $sums | Where-Object { $_ -match "^[0-9a-f]{64}  $([regex]::Escape($dlss))$" })[0] }
    if ($theirs) { $sum += "$theirs`n" } else { Write-Output "NOTE: no $dlss here and no line for it: SHA256SUMS.txt is without the DLSS add-on" }
    [IO.File]::WriteAllText($sums, $sum, $utf8)
    Write-Output ($lines -join "`n")
    Write-Output "Package: $zipFile"
    Write-Output $sum
}
