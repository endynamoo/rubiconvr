# Fetches the few files of NVIDIA's DLSS SDK that a build with RUBICONVR_DLSS=ON needs (docs/DLSS.md), from NVIDIA's own
# repository, and checks the SHA-256 of each:
#
#   tools\fetch_dlss_sdk.ps1 -Out D:\sdk\nvidia-dlss-310.9.16
#   cmake -S . -B build-nvidia -DRUBICONVR_DLSS=ON -DRUBICONVR_DLSS_SDK=D:/sdk/nvidia-dlss-310.9.16
#
# -Out must lie outside this repository: NVIDIA's licence (LICENSE.txt, fetched too) does not let its files become part of an
# open source project, so none of them is ever committed. A file that is there and right is not fetched again; one that is there
# and wrong is reported and left alone. Nothing else is written, and nothing fetched is run.
param([Parameter(Mandatory = $true)][string]$Out)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # Windows PowerShell's progress bar makes a big download many times slower
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$tag = 'v310.9.16'
$from = "https://raw.githubusercontent.com/NVIDIA/DLSS/$tag"
# The release DLL (lib/.../rel): the one in dev/ must not be given to anybody (the DLSS guide, 4.2).
# nvsdk_ngx_s: for the static C runtime, which rubiconvr.asi has; _dbg for the Debug configuration.
$files = [ordered]@{
    'LICENSE.txt'                                  = 'd4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0'
    'include/nvsdk_ngx.h'                          = 'dc38e7467cf415379c9d12ae1b6e4a494c453ed92720fb53e92aecb523e7b848'
    'include/nvsdk_ngx_defs.h'                     = 'ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e'
    'include/nvsdk_ngx_params.h'                   = '943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc'
    'include/nvsdk_ngx_helpers.h'                  = '5bcbadfe7478b802cf6d3aca4dc5ddd7d0889b99726e69c63f9e9bd555f44471'
    'include/nvsdk_ngx_helpers_d3d.h'              = 'ec75224f36ed6580baaf250fa83620405ad81a1d98c2c436654a0c9cf6a6b8ba'
    'include/nvsdk_ngx_helpers_cuda.h'             = 'f2851a76107bdf4fbcb7b261f3c35573c312d8ecb4bc18fb02d9e2cec7705042'
    'lib/Windows_x86_64/x64/nvsdk_ngx_s.lib'       = '7b9a5239c1145af5f645ab472aa066f9ea79db36ac819562312aae69d65f3765'
    'lib/Windows_x86_64/x64/nvsdk_ngx_s_dbg.lib'   = 'd4beb60cfd83468ea1f58ac885c3e826011a1199e358ba159e7fa0604ace290e'
    'lib/Windows_x86_64/rel/nvngx_dlss.dll'        = 'd00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e'
}

$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out).TrimEnd('\')
$repo = (Split-Path -Parent $PSScriptRoot).TrimEnd('\')
for ($up = $Out; $up; $up = Split-Path -Parent $up) {
    if (Test-Path (Join-Path $up '.git')) { throw "$Out lies in a git repository ($up): NVIDIA's files must not be committed. Give a folder outside." }
}
if ("$Out\".StartsWith("$repo\", [StringComparison]::OrdinalIgnoreCase)) { throw "$Out lies in this repository: give a folder outside." }

$fetched = 0
foreach ($name in $files.Keys) {
    $to = Join-Path $Out $name.Replace('/', '\')
    if (Test-Path -LiteralPath $to) {
        $have = (Get-FileHash -LiteralPath $to -Algorithm SHA256).Hash.ToLower()
        if ($have -ne $files[$name]) { throw "$to is there already and is not NVIDIA's $tag file (SHA-256 $have). Move it away and run this again." }
        Write-Output "there    $name"
        continue
    }
    New-Item -ItemType Directory -Force (Split-Path -Parent $to) | Out-Null
    $part = "$to.part"
    Invoke-WebRequest -UseBasicParsing "$from/$name" -OutFile $part
    $got = (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash.ToLower()
    if ($got -ne $files[$name]) {
        Remove-Item -LiteralPath $part
        throw "${name}: the download's SHA-256 is $got, not $($files[$name]): not kept"
    }
    Move-Item -LiteralPath $part $to
    $fetched++
    Write-Output "fetched  $name"
}
$dll = Join-Path $Out 'lib\Windows_x86_64\rel\nvngx_dlss.dll'
$sig = Get-AuthenticodeSignature -LiteralPath $dll
$signer = if ($sig.SignerCertificate) { $sig.SignerCertificate.GetNameInfo('SimpleName', $false) } else { 'nobody' }
if ($sig.Status -ne 'Valid' -or $signer -ne 'NVIDIA Corporation') { throw "nvngx_dlss.dll: signature $($sig.Status), signer $signer" }
Write-Output "DLSS SDK $tag in ${Out}: $($files.Count) files, all as pinned ($fetched fetched now); nvngx_dlss.dll signed by $signer"
Write-Output "Next: cmake -S . -B build-nvidia -DRUBICONVR_DLSS=ON `"-DRUBICONVR_DLSS_SDK=$($Out.Replace('\', '/'))`""
