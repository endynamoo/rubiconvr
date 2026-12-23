# Checks the files we ship: are they plainly what they say they are (docs/TRUST.md)? Reads them only; needs no
# tools beyond Windows PowerShell. Exits 1 when a check fails.
#
#   tools\check_release_files.ps1                                  the built files in build\bin
#   tools\check_release_files.ps1 -Dir <folder> -Package           a package: nothing else may be in it
#   ... -Version 0.1.0        that version in every file of ours
#   ... -Signature Signed -Publisher "SignPath Foundation"         signed, by them, with a time stamp
#   ... -Signature Unsigned   none of ours signed (a build without a certificate says so)
#   ... -Private name,name    words that must not be in the files (this machine's user and computer name always)
#   ... -Repo <folder>        whose files are looked through for sounds that may not be public (this repository)
#   ... -Addon                the DLSS add-on alone, its five files (docs/DLSS.md "The add-on"), with -Version and -Signature as above
#   ... -Nvidia               the private tester's folder: the mod and the add-on's files together, and the note for the tester. Without one of
#                             these two anything of NVIDIA's fails: it must not get into the mod's own download
#
# A new DLL or a new sensitive Windows call in our files fails here until it is written down in $ours below, with why.
param(
    [string]$Dir = '',
    [switch]$Package,
    [string]$Version = '',
    [ValidateSet('Any', 'Signed', 'Unsigned')][string]$Signature = 'Any',
    [string]$Publisher = '',
    [string[]]$Private = @(),
    [string]$Repo = '',
    [switch]$Addon,
    [switch]$Nvidia
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Dir) { $Dir = Join-Path $root 'build\bin' }
$Dir = (Resolve-Path $Dir).Path
if (-not $Repo) { $Repo = $root }

# --- What we ship -----------------------------------------------------------------------------
$product = 'Rubicon Eyes (RubiconVR)'
$company = 'Rubicon Eyes'
$ours = [ordered]@{
    'RubiconVR.exe' = @{
        Dll = $false; Icon = $true; Cet = $true
        Net = 'winhttp, to read this project''s releases on GitHub when the player asks'
        Imports = 'shell32', 'ole32', 'advapi32', 'user32', 'gdi32', 'd2d1', 'dwrite', 'dwmapi', 'kernel32', 'version', 'winhttp', 'wevtapi', 'dxgi'  # wevtapi: Windows' own entry of a crash; dxgi: which graphics card (src/launcher/CardWin.cpp)
        Calls = @{
            CreateProcessW           = 'starts the game; the watcher beside it (a second RubiconVR.exe), and the Report page after a crash'
            ResumeThread             = 'lets the game run once the mod is loaded'
            TerminateProcess         = 'closes the game it started if the mod did not load (and the C runtime)'
            VirtualAllocEx           = 'room for the path of rubiconvr.asi in the game it started'
            WriteProcessMemory       = 'writes that path (nothing else)'
            CreateRemoteThread       = 'has that game call LoadLibraryW on the path'
            VirtualFreeEx            = 'takes the room back'
            CreateToolhelp32Snapshot = 'is the game, Steam or the anti-cheat running; is the mod loaded'
            Process32FirstW          = 'the same'
            Process32NextW           = 'the same'
            Module32FirstW           = 'the same'
            Module32NextW            = 'the same'
            ShellExecuteW            = 'its buttons open the log, a folder or our page on GitHub'
            OpenProcess              = 'after an install or an update: waits until the old launcher has ended (nothing else); the watcher waits for the game to end and reads its exit code (no access to its memory)'
            OpenProcessToken         = 'the OpenXR loader: is it run as administrator'
            GetProcAddress           = 'LoadLibraryW; the OpenXR loader and the C runtime'
            LoadLibraryW             = 'the OpenXR loader: the headset''s runtime'
            LoadLibraryExW           = 'the same, and the C runtime; reads the game''s version as data, for a report'
            VirtualProtect           = 'the C runtime'
            IsDebuggerPresent        = 'the C runtime''s crash handler (our code never asks)'
        }
    }
    'rubiconvr.asi' = @{
        Dll = $true; Icon = $false; Cet = $false
        Imports = 'version', 'd3d12', 'dxgi', 'wintrust', 'crypt32', 'advapi32', 'kernel32', 'user32', 'ntdll', 'winmm', 'ole32', 'avrt'
        Calls = @{
            VirtualProtect            = 'hooks in Windows'' and Steam''s DLLs (never the game''s exe)'
            VirtualAlloc              = 'the hooks'' trampolines'
            SuspendThread             = 'threads stand still while a hook is put in'
            ResumeThread              = 'and go on'
            GetThreadContext          = 'is a thread inside the code being hooked'
            OpenThread                = 'the start-up watch; which processors the game ties its threads to'
            CreateToolhelp32Snapshot  = 'the game''s threads, to see which processors they are tied to (our camera watcher keeps off those)'
            Thread32First             = 'the same'
            Thread32Next              = 'the same'
            NtGetNextThread           = 'the list of our own process''s threads, for the hooks'
            TerminateProcess          = 'the C runtime'
            OpenProcessToken          = 'the OpenXR loader: is it run as administrator'
            GetProcAddress            = 'finds the functions to hook; the OpenXR loader and the C runtime'
            LoadLibraryW              = 'the OpenXR loader: the headset''s runtime'
            LoadLibraryExW            = 'Windows'' own DLLs from System32, AMD''s from beside the mod'
            IsDebuggerPresent         = 'the C runtime''s crash handler (our code never asks)'
        }
    }
}
# The DLSS add-on: ours too, and the only file of ours with NVIDIA's code in it (their static NGX library).
$addonFile = [ordered]@{
    'rubiconvr_dlss.dll' = @{
        Dll = $true; Icon = $false; Cet = $false; Nvidia = $true
        Imports = 'kernel32', 'user32', 'advapi32'
        Calls = @{
            LoadLibraryW      = 'NVIDIA''s library: its own part of their driver'
            LoadLibraryExW    = 'the same, and the C runtime'
            GetProcAddress    = 'the same'
            VirtualProtect    = 'the C runtime'
            TerminateProcess  = 'the C runtime'
            IsDebuggerPresent = 'the C runtime''s crash handler (our code never asks)'
        }
    }
}
if ($Addon) { $ours = $addonFile } elseif ($Nvidia) { $ours['rubiconvr_dlss.dll'] = $addonFile['rubiconvr_dlss.dll'] }
# Made by others, shipped as they made it: their hash and their signature.
$theirs = @{
    'amd_fidelityfx_dx12.dll' = @{
        Signer = 'Advanced Micro Devices'
        Sha256 = '12A5081257EC95B0B53AD51B4A87FB3C03F97FE0BBB59F9496968F8D50EF93A6'
    }
}
# With the add-on: NVIDIA's DLL, its licence as they wrote it, the notices they ask for, and what we say about it.
$nvidiaMark = 'e65db519-ef34-4103-bd25-b3ee2e2b0cce'  # our project id in src/upscale/DlssNgx.cpp: that code is only in the add-on
$nvidiaFiles = [ordered]@{
    'nvngx_dlss.dll'                          = 'D00B5B0AB29C3CA101B70C3A5ECB3A01B7EF33766A3383A28A18623083E6123E'
    'licences\NVIDIA-DLSS-SDK.txt'            = 'D4216E39EBEF5F9B50A6712EBB37BEEB5379862A67733A9999C651F21592AAF0'
    'licences\NVIDIA-DLSS-third-party.txt'    = ''
    'DLSS-README.txt'                         = ''
}
if ($Nvidia) { $nvidiaFiles['NVIDIA-TEST-BUILD.txt'] = '' }
if ($Addon) { $theirs = @{} }
if ($Nvidia -or $Addon) { $theirs['nvngx_dlss.dll'] = @{ Signer = 'NVIDIA Corporation'; Sha256 = $nvidiaFiles['nvngx_dlss.dll'] } }
# The recorded sounds (docs/RELOAD.md), made on the maintainer's PC by tools/make_sound_pack.py, which prints this hash. By the
# licence of the recordings they may go out in a release, never into the repository. Without the pack the mod is silent there, and nothing else.
$sounds = @{ Name = 'rubiconvr_sounds.pak'; Sha256 = 'ABBE9CA5DE8EF94918A4036F91AED9AEB7A8BB3622433849582BBDFC43184560' }
$texts = 'LICENSE.txt', 'THIRD_PARTY_NOTICES.md', 'TRUST.md', 'FILES.txt', 'licences'

# Calls that scanners weigh. Any of these in our imports must be in a file's Calls above.
$watched = @(
    'CreateRemoteThread', 'CreateRemoteThreadEx', 'WriteProcessMemory', 'ReadProcessMemory', 'VirtualAllocEx', 'VirtualFreeEx',
    'VirtualProtect', 'VirtualProtectEx', 'VirtualAlloc', 'VirtualAlloc2', 'OpenProcess', 'OpenThread', 'OpenProcessToken',
    'SuspendThread', 'ResumeThread', 'GetThreadContext', 'SetThreadContext', 'QueueUserAPC', 'TerminateProcess',
    'CreateProcessA', 'CreateProcessW', 'CreateProcessAsUserW', 'WinExec', 'ShellExecuteA', 'ShellExecuteW', 'ShellExecuteExW',
    'CreateToolhelp32Snapshot', 'Process32FirstW', 'Process32NextW', 'Module32FirstW', 'Module32NextW', 'Thread32First',
    'SetWindowsHookExA', 'SetWindowsHookExW', 'SendInput', 'keybd_event', 'mouse_event', 'GetAsyncKeyState', 'RegisterRawInputDevices',
    'GetProcAddress', 'LoadLibraryA', 'LoadLibraryW', 'LoadLibraryExA', 'LoadLibraryExW', 'AdjustTokenPrivileges',
    'IsDebuggerPresent', 'CheckRemoteDebuggerPresent', 'AddVectoredExceptionHandler', 'RegSetValueExW', 'RegSetValueExA',
    'RegCreateKeyExW', 'RegDeleteKeyW', 'RegDeleteValueW', 'CreateServiceW', 'StartServiceW', 'DeviceIoControl', 'BitBlt',
    'CryptEncrypt', 'BCryptEncrypt', 'MiniDumpWriteDump'
)
$sections = '.text', '.rdata', '.data', '.pdata', '.fptable', '.rsrc', '.reloc', '_RDATA', '.tls', '.gfids', '.00cfg'  # what MSVC makes

# --- Reading ----------------------------------------------------------------------------------
if (-not ('RvFileMath' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
public static class RvFileMath {
    // Bits per byte, 0 to 8: machine code is about 6, packed or encrypted data nearly 8.
    public static double Entropy(byte[] b, int at, int n) {
        if (n <= 0) return 0;
        var c = new long[256];
        for (int i = at; i < at + n; i++) c[b[i]]++;
        double e = 0;
        foreach (long k in c) if (k > 0) { double p = (double)k / n; e -= p * Math.Log(p, 2); }
        return e;
    }
    // The header's checksum, as the linker and signtool make it (the field itself counts as 0).
    public static uint Checksum(byte[] b, int field) {
        ulong s = 0;
        for (int i = 0; i < b.Length; i += 2) {
            uint w = (i >= field && i < field + 4) ? 0u : (uint)(b[i] | (i + 1 < b.Length ? b[i + 1] << 8 : 0));
            s += w; s = (s & 0xffff) + (s >> 16);
        }
        s = (s & 0xffff) + (s >> 16);
        return (uint)(s + (ulong)b.Length);
    }
}
'@
}
$script:failed = 0
function Write-Check([bool]$ok, [string]$file, [string]$what) {
    if ($ok) { Write-Output "ok    ${file}: $what" } else { $script:failed++; Write-Output "FAIL  ${file}: $what" }
}
function Write-Note([string]$file, [string]$what) { Write-Output "note  ${file}: $what" }

function Read-Pe([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    $nt = [BitConverter]::ToInt32($b, 0x3c)
    if ([BitConverter]::ToUInt32($b, $nt) -ne 0x4550) { throw "$path is not a PE file" }
    $opt = $nt + 24
    $pe = @{
        Bytes = $b; Machine = [BitConverter]::ToUInt16($b, $nt + 4); Characteristics = [BitConverter]::ToUInt16($b, $nt + 22)
        Magic = [BitConverter]::ToUInt16($b, $opt); ChecksumAt = $opt + 64; Checksum = [BitConverter]::ToUInt32($b, $opt + 64)
        DllFlags = [BitConverter]::ToUInt16($b, $opt + 70); Sections = @(); Dirs = @()
    }
    for ($i = 0; $i -lt 16; $i++) {
        $pe.Dirs += , @([BitConverter]::ToInt32($b, $opt + 112 + 8 * $i), [BitConverter]::ToInt32($b, $opt + 116 + 8 * $i))
    }
    $at = $opt + [BitConverter]::ToUInt16($b, $nt + 20)
    for ($i = 0; $i -lt [BitConverter]::ToUInt16($b, $nt + 6); $i++, ($at += 40)) {
        $pe.Sections += @{
            Name = [Text.Encoding]::ASCII.GetString($b, $at, 8).TrimEnd([char]0)
            Size = [BitConverter]::ToInt32($b, $at + 8); Rva = [BitConverter]::ToInt32($b, $at + 12)
            RawSize = [BitConverter]::ToInt32($b, $at + 16); Raw = [BitConverter]::ToInt32($b, $at + 20)
            Flags = [BitConverter]::ToUInt32($b, $at + 36)
        }
    }
    return $pe
}
function Get-Offset($pe, [int]$rva) {
    foreach ($s in $pe.Sections) {
        if ($rva -ge $s.Rva -and $rva -lt $s.Rva + [Math]::Max($s.Size, $s.RawSize)) { return $rva - $s.Rva + $s.Raw }
    }
    return -1
}
function Get-Ascii($pe, [int]$at) {
    $end = [Array]::IndexOf($pe.Bytes, [byte]0, $at)
    return [Text.Encoding]::ASCII.GetString($pe.Bytes, $at, $end - $at)
}
# DLL name -> the functions named in the import table (normal and delayed).
function Get-Imports($pe) {
    $out = [ordered]@{}
    foreach ($table in @(@(1, 20, 12, 0), @(13, 32, 4, 16))) {  # directory, entry size, name's field, names' field
        $dir = $pe.Dirs[$table[0]]
        if (-not $dir[0]) { continue }
        for ($e = Get-Offset $pe $dir[0]; ; $e += $table[1]) {
            $nameRva = [BitConverter]::ToInt32($pe.Bytes, $e + $table[2])
            if (-not $nameRva) { break }
            $names = @()
            $thunks = [BitConverter]::ToInt32($pe.Bytes, $e + $table[3])
            if (-not $thunks -and $table[0] -eq 1) { $thunks = [BitConverter]::ToInt32($pe.Bytes, $e + 16) }
            for ($t = Get-Offset $pe $thunks; ; $t += 8) {
                $v = [BitConverter]::ToInt64($pe.Bytes, $t)
                if ($v -eq 0) { break }
                if ($v -gt 0) { $names += Get-Ascii $pe ((Get-Offset $pe ([int]$v)) + 2) }
            }
            $out[(Get-Ascii $pe (Get-Offset $pe $nameRva))] = $names
        }
    }
    return $out
}
# Resource type -> the bytes of its first entry.
function Get-Resources($pe) {
    $out = @{}
    if (-not $pe.Dirs[2][0]) { return $out }
    $base = Get-Offset $pe $pe.Dirs[2][0]
    $b = $pe.Bytes
    $first = { param($dir) $base + ([BitConverter]::ToInt32($b, $dir + 20) -band 0x7fffffff) }
    $count = [BitConverter]::ToUInt16($b, $base + 12) + [BitConverter]::ToUInt16($b, $base + 14)
    for ($i = 0; $i -lt $count; $i++) {
        $e = $base + 16 + 8 * $i
        $leaf = & $first (& $first ($base + ([BitConverter]::ToInt32($b, $e + 4) -band 0x7fffffff)))
        $size = [BitConverter]::ToInt32($b, $leaf + 4)
        $data = New-Object byte[] $size
        [Array]::Copy($b, (Get-Offset $pe ([BitConverter]::ToInt32($b, $leaf))), $data, 0, $size)
        $out[[BitConverter]::ToInt32($b, $e)] = $data
    }
    return $out
}

# --- One of our files -------------------------------------------------------------------------
function Test-OurFile([string]$name, $want) {
    $path = Join-Path $Dir $name
    $pe = Read-Pe $path
    $b = $pe.Bytes

    # The header, the sections.
    Write-Check ($pe.Machine -eq 0x8664 -and $pe.Magic -eq 0x20b) $name '64-bit'
    Write-Check ([bool]($pe.Characteristics -band 0x2000) -eq $want.Dll) $name $(if ($want.Dll) { 'is a DLL' } else { 'is a program' })
    $both = @($pe.Sections | Where-Object { ($_.Flags -band 0x20000000) -and ($_.Flags -band 2147483648) })
    Write-Check ($both.Count -eq 0) $name "no section is writable and executable$(if ($both) { ': ' + ($both.Name -join ', ') })"
    $odd = @($pe.Sections | Where-Object { $sections -notcontains $_.Name })
    Write-Check ($odd.Count -eq 0) $name "sections as the compiler makes them: $(($pe.Sections.Name) -join ' ')$(if ($odd) { '; unknown: ' + ($odd.Name -join ', ') })"
    foreach ($s in $pe.Sections) {
        if ($s.Flags -band 0x20000000) {
            $e = [RvFileMath]::Entropy($b, $s.Raw, $s.RawSize)
            Write-Check ($e -lt 7.2 -and $s.RawSize -ge $s.Size) $name ('{0} is plain code, not packed ({1:0.00} bits per byte)' -f $s.Name, $e)
        }
    }
    $end = ($pe.Sections | ForEach-Object { $_.Raw + $_.RawSize } | Measure-Object -Maximum).Maximum
    $cert = $pe.Dirs[4]
    $tail = if ($cert[0]) { $cert[0] - $end } else { $b.Length - $end }
    Write-Check ($tail -ge 0 -and $tail -lt 8) $name 'nothing is attached behind the program'
    Write-Check ($pe.Checksum -eq [RvFileMath]::Checksum($b, $pe.ChecksumAt)) $name 'the header''s checksum is right'

    # The guards.
    foreach ($g in @(@(0x20, 'high entropy addresses'), @(0x40, 'random base address'), @(0x100, 'data never runs as code'), @(0x4000, 'Control Flow Guard'))) {
        Write-Check ([bool]($pe.DllFlags -band $g[0])) $name $g[1]
    }
    $config = if ($pe.Dirs[10][0]) { Get-Offset $pe $pe.Dirs[10][0] } else { -1 }
    $loadFlags = if ($config -gt 0) { [BitConverter]::ToUInt16($b, $config + 78) } else { 0 }
    Write-Check ($loadFlags -eq 0x800) $name 'Windows'' DLLs come from System32 only'
    $guarded = if ($config -gt 0) { [BitConverter]::ToInt64($b, $config + 136) } else { 0 }
    Write-Check ($guarded -gt 0 -and [BitConverter]::ToInt64($b, $config + 88) -ne 0) $name "stack cookie, and $guarded functions on the guard's list"

    # The debug directory: a hash for a time, no path of a build machine, the shadow stack's mark.
    $repro = $false; $cet = $false; $pdb = ''
    for ($e = 0; $e -lt $pe.Dirs[6][1]; $e += 28) {
        $at = (Get-Offset $pe $pe.Dirs[6][0]) + $e
        $raw = [BitConverter]::ToInt32($b, $at + 24)
        switch ([BitConverter]::ToInt32($b, $at + 12)) {
            2 { $pdb = Get-Ascii $pe ($raw + 24) }
            16 { $repro = $true }
            20 { $cet = [bool]([BitConverter]::ToInt32($b, $raw) -band 1) }
        }
    }
    Write-Check $repro $name 'reproducible: a hash instead of the build''s time'
    Write-Check ($pdb -notmatch '[\\/]') $name "no folder in the symbol file's name$(if ($pdb) { " ($pdb)" })"
    Write-Check ($cet -eq $want.Cet) $name $(if ($want.Cet) { 'made for the hardware shadow stack' } else { 'not marked for the hardware shadow stack (its hooks do not allow it)' })

    # Who made it and what it is.
    $v = [Diagnostics.FileVersionInfo]::GetVersionInfo($path)
    Write-Check ($v.CompanyName -eq $company -and $v.ProductName -eq $product) $name "product `"$($v.ProductName)`", company `"$($v.CompanyName)`""
    Write-Check ($v.OriginalFilename -eq $name) $name "original file name `"$($v.OriginalFilename)`""
    Write-Check ([bool]($v.FileDescription -and $v.LegalCopyright -and $v.Comments -match 'https://github\.com/')) $name "`"$($v.FileDescription)`", `"$($v.LegalCopyright)`", `"$($v.Comments)`""
    $numbers = '{0}.{1}.{2}' -f $v.FileMajorPart, $v.FileMinorPart, $v.FileBuildPart
    if ($v.FilePrivatePart) { $numbers += "-rc$($v.FilePrivatePart)" }  # a release candidate
    $right = $v.FileVersion -eq $v.ProductVersion -and $v.FileVersion -eq $numbers -and (-not $Version -or $v.FileVersion -eq $Version)
    Write-Check $right $name "version $($v.FileVersion)$(if ($Version) { " (wanted $Version)" })"
    $res = Get-Resources $pe
    if ($want.Icon) { Write-Check ($res.ContainsKey(14)) $name 'has an icon' }
    if (-not $want.Dll) {
        $m = if ($res.ContainsKey(24)) { [Text.Encoding]::UTF8.GetString($res[24]) } else { '' }
        Write-Check ($m -match 'level="asInvoker"' -and $m -match 'uiAccess="false"') $name 'manifest: runs as the user, never as administrator'
        Write-Check ($m -match 'longPathAware[^>]*>true<' -and $m -match '8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a') $name 'manifest: long paths, Windows 10 and 11'
    }

    # What it asks of Windows.
    $imports = Get-Imports $pe
    $new = @($imports.Keys | Where-Object { $want.Imports -notcontains ($_ -replace '\.dll$', '').ToLower() })
    Write-Check ($new.Count -eq 0) $name "uses only the DLLs written down here$(if ($new) { '; new: ' + ($new -join ', ') }) $(if ($want.Net) { "(for the network: $($want.Net))" } else { '(none for the network)' })"
    $calls = @($imports.Values | ForEach-Object { $_ } | Where-Object { $watched -contains $_ } | Sort-Object -Unique)
    $unknown = @($calls | Where-Object { -not $want.Calls.ContainsKey($_) })
    Write-Check ($unknown.Count -eq 0) $name "every sensitive call is written down here$(if ($unknown) { '; new: ' + ($unknown -join ', ') })"
    foreach ($c in $calls) { if ($want.Calls.ContainsKey($c)) { Write-Note $name "$c - $($want.Calls[$c])" } }

    # Text in the file: nothing of the build machine or its user.
    $latin = [Text.Encoding]::GetEncoding(28591).GetString($b)
    $wide0 = [Text.Encoding]::Unicode.GetString($b)
    $wide1 = [Text.Encoding]::Unicode.GetString($b, 1, $b.Length - 1)
    $paths = @()
    foreach ($text in $latin, $wide0, $wide1) {
        foreach ($m in [regex]::Matches($text, '(?i)(?<![a-z0-9])[a-z]:[\\/](?=[\w .-]+[\\/])[\x20-\x7e]{4,120}|[\\/]Users[\\/][\x20-\x7e]{2,80}|[\x20-\x7e]{0,80}\.worktrees[\x20-\x7e]{0,40}')) { $paths += $m.Value }
    }
    # NVIDIA's static library names the source files of its own build.
    if ($want.Nvidia) { $paths = @($paths | Where-Object { $_ -notlike 'C:/dvs/p4/build/sw/devrel/libdev/NGX/*' }) }
    Write-Check ($paths.Count -eq 0) $name "no paths of the machine it was built on$(if ($paths) { ': ' + (($paths | Select-Object -Unique -First 3) -join ' | ') })"
    $words = @(@($Private) + $env:USERNAME + $env:COMPUTERNAME | Where-Object { $_ -and $_.Length -ge 4 } | Select-Object -Unique)
    $found = @($words | Where-Object { $w = '(?i)(?<![a-z0-9])' + [regex]::Escape($_) + '(?![a-z0-9])'; $latin -match $w -or $wide0 -match $w -or $wide1 -match $w })
    Write-Check ($found.Count -eq 0) $name "no name of a person or a machine ($($words.Count) words looked for, $($found.Count) found)"  # never prints them

    # NVIDIA's code: only in the add-on. Theirs is known by our project id, which only that code has, and by the names of their functions.
    $has = $latin.Contains($nvidiaMark)
    if ($want.Nvidia) {
        Write-Check $has $name 'the add-on with NVIDIA NGX in it (RUBICONVR_DLSS=ON)'
        Write-Check ($latin.Contains('rubiconvr_dlss_table')) $name 'has the one function the mod asks for'
        Write-Check ($v.Comments -match 'This software contains source code provided by NVIDIA Corporation\.') $name 'carries the notice NVIDIA asks for'
    } else { Write-Check (-not $has -and $latin -notmatch 'NVSDK_NGX_|C:/dvs/p4/') $name 'nothing of NVIDIA''s built in' }

    # The signature.
    $sig = Get-AuthenticodeSignature $path
    $signer = if ($sig.SignerCertificate) { $sig.SignerCertificate.GetNameInfo('SimpleName', $false) } else { '' }
    if ($Signature -eq 'Signed') {
        Write-Check ($sig.Status -eq 'Valid') $name "signed$(if ($signer) { " by $signer" }): $($sig.Status)"
        Write-Check ($null -ne $sig.TimeStamperCertificate) $name 'the signature has a time stamp (it outlives the certificate)'
        if ($Publisher) { Write-Check ($signer -eq $Publisher) $name "the publisher is $Publisher" }
    } elseif ($Signature -eq 'Unsigned') {
        Write-Check ($sig.Status -eq 'NotSigned') $name "UNSIGNED, as said ($($sig.Status))"
    } else {
        Write-Check ($sig.Status -eq 'Valid' -or $sig.Status -eq 'NotSigned') $name $(if ($signer) { "signed by ${signer}: $($sig.Status)" } else { 'UNSIGNED (docs/SIGNING.md)' })
    }
}

# --- All of them ------------------------------------------------------------------------------
Write-Output "Checking $Dir"
foreach ($name in $ours.Keys) {
    if (Test-Path (Join-Path $Dir $name)) { Test-OurFile $name $ours[$name] } else { Write-Check $false $name 'is there' }
}
foreach ($name in $theirs.Keys) {
    $path = Join-Path $Dir $name
    if (-not (Test-Path $path)) { Write-Note $name 'not in this folder (its maker''s, added when a package is made)'; continue }
    $sig = Get-AuthenticodeSignature $path
    $signer = if ($sig.SignerCertificate) { $sig.SignerCertificate.GetNameInfo('SimpleName', $false) } else { '' }
    Write-Check ((Get-FileHash $path -Algorithm SHA256).Hash -eq $theirs[$name].Sha256) $name 'exactly the file its maker published'
    Write-Check ($sig.Status -eq 'Valid' -and $signer -eq $theirs[$name].Signer) $name "signed by its maker: $signer ($($sig.Status))"
}
$pack = Join-Path $Dir $sounds.Name
if ($Addon) {}
elseif (Test-Path $pack) {
    Write-Check ((Get-FileHash $pack -Algorithm SHA256).Hash -eq $sounds.Sha256) $sounds.Name 'exactly the recorded sounds written down here'
} else { Write-Note $sounds.Name 'NOT in this folder: the reload and the holsters are without their recorded sounds (docs/RELEASING.md)' }

# The launcher tells the player by the same hash whether the sounds are whole.
$header = Join-Path $Repo 'src\launcher\InstallFiles.h'
if (Test-Path $header) {
    Write-Check ((Get-Content $header -Raw) -match ('(?i)kSoundsSha256 = "' + $sounds.Sha256 + '"')) 'repository' 'the launcher knows the same recorded sounds (kSoundsSha256)'
}

# The repository: every file git has, or would take. The sounds the mod makes itself are ours to show (iai_*: made by Genko's
# IaiSynth.h, to compare with).
if (Get-Command git -ErrorAction SilentlyContinue) {
    $all = @(& git -C $Repo -c core.quotepath=off ls-files --cached --others --exclude-standard)
    if ($LASTEXITCODE -eq 0 -and $all.Count) {
        $loud = @($all | Where-Object { $_ -match '\.(pak|wav|w64|bwf|aif|aiff|flac|ogg|opus|mp3|m4a|wma|wem|bnk|fsb)$' -and
                    $_ -cnotmatch '^docs/reload-sounds/([a-z_]+_(light|medium|heavy)_[1-9]|iai_cut|iai_draw)\.wav$' })
        Write-Check ($loud.Count -eq 0) 'repository' "no recorded sound and no pack in it$(if ($loud) { ': ' + (($loud | Select-Object -First 5) -join ', ') })"
    } else { Write-Note 'repository' 'not looked through for sounds: it is no git folder' }
} else { Write-Note 'repository' 'not looked through for sounds: there is no git here' }
if ($Package -or $Addon) {
    $known = @($ours.Keys) + @($theirs.Keys)
    if ($Addon) { $known += 'licences' } else { $known += @($sounds.Name) + $texts }
    if ($Nvidia -or $Addon) {
        $known += @($nvidiaFiles.Keys | Where-Object { $_ -notlike '*\*' })
        foreach ($name in $nvidiaFiles.Keys) {
            $path = Join-Path $Dir $name
            $there = Test-Path $path
            Write-Check ($there -and (-not $nvidiaFiles[$name] -or (Get-FileHash $path -Algorithm SHA256).Hash -eq $nvidiaFiles[$name])) 'package' "$name is there$(if ($nvidiaFiles[$name]) { ', as NVIDIA published it' })"
        }
    }
    $extra = @(Get-ChildItem $Dir -Force | Where-Object { $known -notcontains $_.Name })
    $extra += @(Get-ChildItem $Dir -Force -Recurse -File | Where-Object { $_.Directory.FullName -ne $Dir -and $_.Extension -ne '.txt' })
    # The launcher takes an add-on of exactly these files (src/launcher/InstallFiles.h); and a public package has none of them, licences included.
    $deep = @(Get-ChildItem $Dir -Force -Recurse -File | Where-Object { $_.Directory.FullName -ne $Dir } | ForEach-Object { $_.FullName.Substring($Dir.TrimEnd('\').Length + 1) })
    if ($Addon) { $extra += @($deep | Where-Object { $nvidiaFiles.Keys -notcontains $_ } | ForEach-Object { [pscustomobject]@{ Name = $_ } }) }
    elseif (-not $Nvidia) { $extra += @($deep | Where-Object { $_ -match 'NVIDIA|DLSS' } | ForEach-Object { [pscustomobject]@{ Name = $_ } }) }
    Write-Check ($extra.Count -eq 0) 'package' "nothing else is in it$(if ($extra) { ': ' + ($extra.Name -join ', ') })"
}
Write-Output $(if ($script:failed) { "$($script:failed) check(s) failed" } else { 'All checks passed' })
exit $(if ($script:failed) { 1 } else { 0 })
