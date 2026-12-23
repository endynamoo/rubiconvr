# Building Rubicon Eyes yourself

Written down from a fresh clone in an empty folder, on 2026-12-22. You do not need the game to build the mod or to run its tests.

## What you need

| | Which | Notes |
|---|---|---|
| Windows | 10 or 11, 64-bit | |
| Visual Studio 2026 | any edition, Community is free | with the workload **Desktop development with C++**, which brings the compiler and the Windows SDK |
| CMake | **4.2 or later** | older ones do not know Visual Studio 2026. Visual Studio brings one of its own: open *Developer PowerShell for VS* and `cmake` is there. |
| Git | any recent one | |
| The internet | the first time only | the first `cmake` line gets the OpenXR loader's source from GitHub, by its exact commit |
| Disk | about 500 MB | the clone, and a full build |

No submodules and no package manager. Python is not needed for the mod; a few of the tools use it.

## Build it

In PowerShell:

```powershell
git clone https://github.com/endynamoo/rubiconvr.git
cd rubiconvr
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release --target rubiconvr rubiconvr_launcher -- -m
```

That makes the two programs, in `build\bin`:

| File | What it is |
|---|---|
| `RubiconVR.exe` | the launcher |
| `rubiconvr.asi` | the mod, a Windows DLL |

`-m` uses every core of your PC. To go on using the PC meanwhile, write `-m:2`.

## Test it

The tests are more than a hundred small programs. Build everything, then run them all:

```powershell
cmake --build build --config Release -- -m
powershell -ExecutionPolicy Bypass -File tools\run_selftests.ps1
```

Building everything took six minutes here with only two compilers at work. Then one line comes for each test, and the last line counts them: `0 failed`.
Each test's own output is in `build\selftests`. Some of them measure time: if one fails while the PC is busy, run it again by itself
(`build\bin\<its name>.exe`).

**Windows Defender may take `guarded_host_selftest.exe` for a trojan.** It did on our own PC (`Trojan:Win32/Bearfoos.A!ml`; the `!ml` means a guess by machine
learning), and then it took the `rubiconvr.asi` from the same build as well. This test copies itself into a new folder in Temp, loads the mod there and makes
a wrong call on purpose, to prove that Windows' own guard stops it. We understand why that looks bad to a scanner. Please don't switch your
protection off for it. Leave the file blocked and do without that one test; the first step above does not build it.

Two more checks, which GitHub runs for every pull request as well:

```powershell
powershell -ExecutionPolicy Bypass -File tools\check_formats.ps1
powershell -ExecutionPolicy Bypass -File tools\check_release_files.ps1
```

The first builds the mod and the launcher a second time, in `build-analyze`, with the compiler's analysis on, and finds log lines that do not match their
values. The second looks at the two finished files: are they built and labelled as [TRUST.md](TRUST.md) says?

## Play it

The launcher takes the mod from beside itself, so `build\bin` can be used as it is:

```powershell
.\build\bin\RubiconVR.exe --dry-run | Out-Host
```

says what it would do and starts nothing; `--start` in its place starts the game. The rest is in [INSTALL.md](INSTALL.md#by-hand).

A build of your own reads and writes the same files beside the game as a release does. If you have both, use one at a time.

## What is not in the repository

**The recorded sounds** (`rubiconvr_sounds.pak`). They are made from recordings whose licence lets them ship inside the finished mod but not lie in public code
([README](../README.md#sound-credits)). Your build works without them. It is silent where they belong: the magazine going in, the rack, the holsters. The
game's own sounds go on, and `rubiconvr.log` says once that the file is not there. To hear them, copy `rubiconvr_sounds.pak` from a
[release](https://github.com/endynamoo/rubiconvr/releases) into `build\bin`; please do not commit it or pass it on by itself.

**AMD's upscaler** (`amd_fidelityfx_dx12.dll`). Releases have it; it is AMD's own file, signed by them, and nothing here is built from it. Without it only the
`fsr` upscaler is off. To get the very same file:

```powershell
Invoke-WebRequest -UseBasicParsing https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/raw/c6efa6bf7f2027b3ec94f28578bb5965eabb9e55/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll -OutFile build\bin\amd_fidelityfx_dx12.dll
```

With it there, `check_release_files.ps1` above also checks that it is the file AMD published.

**NVIDIA's DLSS.** Not needed: it is an add-on of its own, `rubiconvr_dlss.dll`, and the mod is the same with and without it. How to build it: [DLSS.md](DLSS.md#build-it).

**Anything of the game.** No models, textures, sounds or code of it are here, and none may come in ([AGENTS.md](../AGENTS.md)).

## Make the zip

```powershell
powershell -ExecutionPolicy Bypass -File tools\make_package.ps1 -Stage -Zip
```

puts `RubiconVR-v<version>.zip` and `SHA256SUMS.txt` into `build\package`. The version comes from the newest tag, and is 0.0.1 as long as there is none;
`-DRUBICONVR_VERSION=1.2.3` in the first `cmake` line sets it. It stops if `build\package\files` is there already: move the old one away first.

Yours will not have the same checksum as ours: another compiler version is enough to change it. How releases are made: [RELEASING.md](RELEASING.md).

## When it does not build

- **`Could not create named generator Visual Studio 18 2026`**: that `cmake` is older than 4.2. `cmake --version` says which one you have.
- **`running scripts is disabled on this system`**: keep the `-ExecutionPolicy Bypass` in the commands above. It counts for that one command only.
- **The first `cmake` line stops at OpenXR**: it could not reach GitHub, or `git` is not on the path.

Want to send us a change? The rules are in [AGENTS.md](../AGENTS.md).
