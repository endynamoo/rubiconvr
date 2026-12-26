# The checker's own test: takes the built files, spoils a copy in one way at a time, and expects
# tools\check_release_files.ps1 to say so. Usage: tools\check_release_files_test.ps1 [-Bin build\bin]
# Leave it to GitHub: a copy full of noise looks like malware to a virus scanner, and it says so on the PC it runs on (2026-12-26).
param([string]$Bin = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Bin) { $Bin = Join-Path $root 'build\bin' }
$check = Join-Path $PSScriptRoot 'check_release_files.ps1'
$work = Join-Path ([IO.Path]::GetTempPath()) ('rv-check-' + [guid]::NewGuid().ToString('N'))
$script:bad = 0

function Test-Case([string]$name, [string]$expect, [scriptblock]$spoil, [string[]]$more = @()) {
    $dir = Join-Path $work ($name -replace '\W+', '-')
    New-Item -ItemType Directory $dir | Out-Null
    Copy-Item (Join-Path $Bin 'RubiconVR.exe'), (Join-Path $Bin 'rubiconvr.asi') $dir
    & $spoil $dir
    $out = & powershell -NoProfile -ExecutionPolicy Bypass -File $check -Dir $dir @more
    $code = $LASTEXITCODE
    $hits = @($out | Where-Object { $_ -like 'FAIL*' })
    $ok = if ($expect) { $code -eq 1 -and @($hits | Where-Object { $_ -match $expect }).Count -gt 0 } else { $code -eq 0 -and $hits.Count -eq 0 }
    Write-Output "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $name"
    if (-not $ok) { $script:bad++; $hits | ForEach-Object { Write-Output "       $_" } }
}
function Edit-Bytes([string]$file, [scriptblock]$edit) {
    $b = [IO.File]::ReadAllBytes($file)
    $nt = [BitConverter]::ToInt32($b, 0x3c)
    $b = & $edit $b $nt
    [IO.File]::WriteAllBytes($file, $b)
}

try {
    New-Item -ItemType Directory $work | Out-Null
    Test-Case 'as built' '' { }
    Test-Case 'as built, a package' '' { } @('-Package')
    Test-Case 'code that can be written' 'writable and executable' { param($d)
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) $b[$nt + 24 + [BitConverter]::ToUInt16($b, $nt + 20) + 39] = $b[$nt + 24 + [BitConverter]::ToUInt16($b, $nt + 20) + 39] -bor 0x80; , $b } }
    Test-Case 'data that can run' 'data never runs as code' { param($d)
        Edit-Bytes "$d\RubiconVR.exe" { param($b, $nt) $b[$nt + 24 + 71] = $b[$nt + 24 + 71] -band 0xfe; , $b } }
    Test-Case 'a renamed section' 'unknown: UPX0' { param($d)
        Edit-Bytes "$d\RubiconVR.exe" { param($b, $nt) $at = $nt + 24 + [BitConverter]::ToUInt16($b, $nt + 20); [Text.Encoding]::ASCII.GetBytes("UPX0`0`0`0`0").CopyTo($b, $at); , $b } }
    Test-Case 'packed code' 'plain code, not packed' { param($d)
        # Nine tenths of the code, whatever its size: 1.5 MB were too little once the mod had grown (2026-12-26).
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) $at = $nt + 24 + [BitConverter]::ToUInt16($b, $nt + 20)
            $noise = New-Object byte[] ([int]([BitConverter]::ToUInt32($b, $at + 16) * 0.9)); (New-Object Random 1).NextBytes($noise)
            $noise.CopyTo($b, [int][BitConverter]::ToUInt32($b, $at + 20)); , $b } }
    Test-Case 'one byte changed after the build' 'checksum' { param($d)
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) $b[0x2000] = $b[0x2000] -bxor 1; , $b } }
    Test-Case 'something attached, with a path of the build machine' 'paths of the machine' { param($d)
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) , ($b + [Text.Encoding]::ASCII.GetBytes('C:\Users\somebody\source\mod.cpp')) } }
    Test-Case 'something attached' 'attached behind' { param($d)
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) , ($b + (New-Object byte[] 64)) } }
    Test-Case 'a name in it' 'name of a person' { param($d)
        Edit-Bytes "$d\RubiconVR.exe" { param($b, $nt) , ($b + [Text.Encoding]::Unicode.GetBytes(' Testname ')) } } @('-Private', 'testname')
    Test-Case 'another version' 'wanted 9\.8\.7' { } @('-Version', '9.8.7')
    Test-Case 'said to be signed' 'signed: NotSigned' { } @('-Signature', 'Signed')
    Test-Case 'a file too many' 'nothing else is in it: helper\.exe' { param($d) Copy-Item "$d\RubiconVR.exe" "$d\helper.exe" } @('-Package')
    Test-Case 'not the DLL AMD made' 'exactly the file its maker published' { param($d) Copy-Item "$d\rubiconvr.asi" "$d\amd_fidelityfx_dx12.dll" }
    Test-Case 'a DLL called NVIDIA''s in a public package' 'nothing else is in it: nvngx_dlss\.dll' { param($d) Copy-Item "$d\rubiconvr.asi" "$d\nvngx_dlss.dll" } @('-Package')
    Test-Case 'a mod with NVIDIA''s code built in' 'nothing of NVIDIA''s built in' { param($d)
        Edit-Bytes "$d\rubiconvr.asi" { param($b, $nt) , ($b + [Text.Encoding]::ASCII.GetBytes('e65db519-ef34-4103-bd25-b3ee2e2b0cce')) } }
    Test-Case 'a mod without the add-on said to be the tester''s folder' 'rubiconvr_dlss\.dll: is there' { } @('-Nvidia')
    Test-Case 'NVIDIA''s licence in a public package' 'nothing else is in it: licences.NVIDIA-DLSS-SDK\.txt' { param($d) $null = New-Item -ItemType Directory "$d\licences"; [IO.File]::WriteAllText("$d\licences\NVIDIA-DLSS-SDK.txt", 'x') } @('-Package')
    Test-Case 'not the DLL NVIDIA made' 'exactly the file its maker published' { param($d) Copy-Item "$d\rubiconvr.asi" "$d\nvngx_dlss.dll" } @('-Nvidia')
    Test-Case 'not the sounds written down' 'exactly the recorded sounds' { param($d) [IO.File]::WriteAllBytes("$d\rubiconvr_sounds.pak", (New-Object byte[] 100)) } @('-Package')
    Test-Case 'a sound beside the pack' 'nothing else is in it: home\.wav' { param($d) [IO.File]::WriteAllBytes("$d\home.wav", (New-Object byte[] 100)) } @('-Package')
    # A repository of its own: the sounds the mod makes may be in it; no other, added or lying there, and no pack even where it is ignored.
    foreach ($c in @(@('its own sounds', '', 'docs/reload-sounds/seated_light_1.wav', $false),
                     @('a recording added', 'no recorded sound.*C_home\.wav', 'docs/C_home.wav', $true),
                     @('a recording not added yet', 'no recorded sound.*C_home\.wav', 'tools/C_home.wav', $false),
                     @('a recording among its own sounds', 'no recorded sound.*C_home\.wav', 'docs/reload-sounds/C_home.wav', $true),
                     @('a pack added by force', 'no recorded sound.*rubiconvr_sounds\.pak', 'build/bin/rubiconvr_sounds.pak', $true))) {
        $repo = Join-Path $work ('repo-' + ($c[0] -replace '\W+', '-'))
        $file = Join-Path $repo $c[2]
        New-Item -ItemType Directory (Split-Path -Parent $file) | Out-Null
        [IO.File]::WriteAllText((Join-Path $repo '.gitignore'), "*.pak`n")
        [IO.File]::WriteAllBytes($file, (New-Object byte[] 100))
        & git -C $repo init -q
        if ($c[3]) { & git -C $repo add -f $c[2] }
        Test-Case "a repository with $($c[0])" $c[1] { } @('-Repo', $repo)
    }
    Test-Case 'a file missing' 'is there' { param($d) Remove-Item "$d\rubiconvr.asi" }
} finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work }  # made above, by this run
}
Write-Output $(if ($script:bad) { "$($script:bad) case(s) failed" } else { 'All cases as expected' })
exit $(if ($script:bad) { 1 } else { 0 })
