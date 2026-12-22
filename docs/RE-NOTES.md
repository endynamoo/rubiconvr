# Rubicon Eyes: RE notes, armoredcore6.exe (static, first look)

Date: 2026-12-21. Build: `armoredcore6.exe` **1.9.0.0**, 111 413 272 bytes,
SHA-256 `e003771e5548bca91882c1d7dfe2df3de97cee05c2c989d0c0e34b036ea610d6`.

Rules: read-only look at our own install; the game was not run, nothing in `Game\` was written, no game
code, bytes or assets are copied here. EAC and Arxan are only noted as present, never analysed.

Each fact says how it is known:

- **[static]** read from the file with dumpbin, PowerShell or a read-only Python scan (outside the game folder)
- **[old notes]** from the same author's earlier project (`D:\AC6VR-old\AC6VR\docs`), same build (see 6)
- **[research]** from public sources, see [RESEARCH-AC6.md](RESEARCH-AC6.md)
- **[guess]** inferred, to confirm in a live session

Background: [RESEARCH-AC6.md](RESEARCH-AC6.md) (EAC, loaders, saves, input as known publicly).

---

## 1. Identity

| Item | Value | Known from |
|---|---|---|
| Size | 111 413 272 bytes | [static] |
| SHA-256 | `e003771e…a610d6` (full value in the header) | [static] |
| File / product version | 1.9.0.0 / 1.9.0.0, FromSoftware, Inc. | [static] VersionInfo |
| Description | ARMORED CORE™ VI FIRES OF RUBICON™; ©2023 Bandai Namco / FromSoftware | [static] |
| Module name (export table) | `FNR_win64_MasterLTO_Steam_d3d12.exe` ("FNR" is the internal project name) | [static] |
| PDB path | a `...\FNR\...\dist_win64_d3d12\MasterLTO_Steam\` build, LTCG | [static] debug directory |
| PE timestamp | `0x6822405F` = 2025-05-12 18:39:27 UTC | [static] |
| Machine / format | x64 (`0x8664`), PE32+, linker 14.00 | [static] |
| Subsystem | 2, Windows GUI | [static] |
| Entry point | RVA `0x303D0BC` (first `.text`) | [static] |
| Image base | `0x140000000`, image size `0x6C2FC00` | [static] |
| Authenticode | valid signature, signer FromSoftware (Tokyo) | [static] Get-AuthenticodeSignature |

**Security flags** [static]:

- DllCharacteristics `0x8120`: HIGH_ENTROPY_VA, NX_COMPAT (DEP), TERMINAL_SERVER_AWARE.
- **No DYNAMIC_BASE, and relocations are stripped**: the exe has **no ASLR**, it always loads at
  `0x140000000`. Absolute addresses in the exe are stable from run to run (system DLLs still move).
- **No load configuration directory** (RVA 0, size 0): no CFG table is registered with the loader, and no
  GUARD_CF flag. `.gfids` and `.gehcont` sections exist (compiler output), but without a load config the
  OS does not enforce CFG for the exe. (The old notes read these two sections as "CFG in effect"; the
  load config says otherwise.)
- Compiler features: /GS and /sdl in most objects (debug "feat" record).
- **TLS: yes**, a TLS directory with **1 callback**. [static]
- 560 named exports, almost all Wwise (`AK::`, 327) and Scaleform (209), plus
  `NvOptimusEnablement` and `AmdPowerXpressRequestHighPerformance`. [static]

## 2. Sections

Entropy is Shannon bits per byte over each section's raw data [static]:

| # | Name | Virtual address | Virtual size | Raw size | Flags | Entropy |
|---|---|---|---|---|---|---|
| 1 | `.text` | `0x1000` | `0x3702C00` (55 MB) | same | code, R-X | 6.61 |
| 2 | `.rdata` | `0x3704000` | `0x15A5400` (22.7 MB) | same | R-- | 5.27 |
| 3 | `.data` | `0x4CAA000` | `0x3422D0` | `0x156A00` | RW- | 4.25 |
| 4 | `.pdata` | `0x4FED000` | `0x394400` | same | R-- | 7.18 |
| 5 | `.tls` | `0x5382000` | `0x200` | same | RW- | 4.99 |
| 6 | `.gfids` | `0x5383000` | `0x1800` | same | R-- | 3.98 |
| 7 | `.gehcont` | `0x5385000` | `0x200` | same | R-- | 5.04 |
| 8 | `.rsrc` | `0x5386000` | `0x3FA00` | same | R-- | 7.61 |
| 9 | `.idata` | `0x53C6000` | `0x4A00` | same | **RW-** | 4.78 |
| 10 | **`.text` (second)** | `0x53CB000` | `0x1864C00` (25.6 MB) | same | code, R-X | **7.77** |

What stands out [static], noted without analysis:

- A **second `.text` section**, 25.6 MB, placed after `.rsrc` and `.idata`, with near-random entropy
  (7.77). Normal compiled x64 code sits around 6–6.7 (as section 1 does). This is the shape a protection
  layer leaves; the store page lists **Arxan** [research]. [guess] it holds the anti-tamper layer.
- `.idata` comes after `.rsrc` and is **writable**, and the import table holds **two KERNEL32 entries**
  (`KERNEL32.dll` with the normal set, and a second `KERNEL32.DLL` with six functions: vectored
  exception handlers, thread context, heap walking). [guess] the second set belongs to the same layer.
- `.pdata` at 7.18 is unusually high for unwind data; not looked into.
- `.rsrc` 7.61 is ordinary for compressed icons/images.

## 3. Imports

### Statically imported DLLs (24) [static]

| DLL | Functions | KnownDLL? | Notes |
|---|---|---|---|
| `KERNEL32.dll` | many | yes | plus a second `KERNEL32.DLL` entry (section 2) |
| `USER32.dll` | ~66 | yes | `GetAsyncKeyState`, `GetKeyboardState`, `SendInput`, cursor calls |
| `GDI32.dll`, `ADVAPI32.dll`, `SHELL32.dll`, `ole32.dll`, `OLEAUT32.dll`, `IMM32.dll`, `SHLWAPI.dll`, `SETUPAPI.dll`, `WLDAP32.dll`, `WS2_32.dll` | various | yes | not usable as a proxy |
| **`d3d12.dll`** | ordinal 101 = `D3D12CreateDevice`, ordinal 102 = `D3D12GetDebugInterface`, `D3D12SerializeRootSignature` | no | ordinals resolved against System32's d3d12.dll exports |
| **`dxgi.dll`** | `CreateDXGIFactory`, `CreateDXGIFactory1` | no | **no `CreateDXGIFactory2`** in the import table |
| **`XINPUT9_1_0.dll`** | `XInputGetState`, `XInputSetState` | no | |
| **`DINPUT8.dll`** | `DirectInput8Create` | no | |
| **`WINMM.dll`** | `timeBeginPeriod`, `timeEndPeriod`, `timeGetTime` | no | |
| `WINHTTP.dll` | 14 (incl. WebSocket) | no | |
| `CRYPT32.dll` | 7 (cert store) | no | |
| **`steam_api64.dll`** | 13: `SteamAPI_Init`, `SteamAPI_Shutdown`, `SteamAPI_RestartAppIfNecessary`, `SteamAPI_RunCallbacks`, `SteamAPI_(Un)RegisterCallback`, `SteamAPI_(Un)RegisterCallResult`, `SteamAPI_GetHSteamUser`, `SteamAPI_ReleaseCurrentThreadMemory`, `SteamInternal_ContextInit`, `SteamInternal_CreateInterface`, `SteamInternal_FindOrCreateUserInterface` | (game folder) | interfaces are fetched by version string, not imported by name |
| **`amd_ags_x64.dll`** | `agsInitialize`, `agsSetDisplayMode`, `agsDeInitialize` | (game folder) | |
| `bink2w64.dll` | 23 (`BinkOpen`, ...) | (game folder) | movies, `movie\*.bk2` |
| `oo2core_8_win64.dll` | 6 (`OodleLZ_*`) | (game folder) | archive compression |

KnownDLL status read from this PC's registry
(`HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\KnownDLLs`) [static].

**Not imported:** `version.dll`, `xinput1_3/1_4.dll` (statically), any OpenXR/OpenVR library, any
`RegisterRawInputDevices`/`GetRawInputData` [static; the last two also in old notes].

### Delay-loaded [static]

- `EOSSDK-Win64-Shipping.dll` only: platform, connect/login, reports, logging and the
  `EOS_AntiCheatClient_*` session functions. [guess] being delay-loaded, the game can run without
  ever touching EOS when it starts offline.

### Input: what the file says

- **XInput, two ways.** Static import of `XInputGetState`/`XInputSetState` from `XINPUT9_1_0.dll`
  [static], and strings `XInput1_4.dll`, `XInput1_3.dll`, `XInput9_1_0.dll` and `XInputGetCapabilities`
  (the last is not in the import table) [static]. [guess] the game also loads an XInput DLL at run time
  and takes functions with `GetProcAddress`.
- **DirectInput**: `DirectInput8Create`, the string "Failed to initialize DirectInput", and
  `Ext.UserInput.DirectInputRumble.*` settings [static]. The old project measured that the game asks
  DirectInput only for the system mouse and keyboard, never a joystick [old notes].
- **Steam Input API: yes.** The interface version string **`SteamInput006`** is in the exe [static], and
  the Game folder ships a Steam Input **action manifest** (`steam_input_manifest.vdf`, one action set
  `fnr_controls`, `legacy_set 0`) with per-pad configs for Xbox One, PS4, PS5, Switch Pro, Steam Deck and
  Steam Controller [static]. The action set is a plain XInput-shaped pad: two sticks, two analogue
  triggers, 14 buttons (D-pad, ABXY, Start/Back, shoulders, stick clicks) [static].
- The old project saw the game call `XInputGetCapabilities` once and **never `XInputGetState`** through
  its `xinput9_1_0.dll` proxy [old notes]. [guess] with Steam running, pads reach the game through the
  Steam Input action API (`SteamInput006`), so XInput is only a fallback path. This is the main
  open question for motion controls (section "What this means").
- Keyboard/mouse are polled (`GetAsyncKeyState`, `GetKeyboardState`; no `WM_INPUT`) [static, old notes].

### The monitor's size: what the game can ask [static]

For the resolution cap (docs/RENDER-SIZE.md): the only imports that know the monitor are dxgi's
factories (then `IDXGIOutput::GetDesc` / `GetDisplayModeList` through COM) and user32's
`GetSystemMetrics`, `GetDesktopWindow` + `GetWindowRect`. No `EnumDisplaySettings(Ex)`,
`MonitorFromWindow`, `GetMonitorInfo` or `EnumDisplayMonitors`, as imports or as strings. AGS
(`amd_ags_x64.dll`, game folder) also knows each display's size on AMD cards. Found with `pefile` on the
import directory and a string dump with section addresses (2026-12-21). [live] the game saved 2560 x 1440
(this monitor) over the launcher's 2688 x 1512 and made its swap chain at 2560 x 1440.

## 4. Strings

330 935 ASCII and 37 181 UTF-16 strings of 5+ characters [static]. Selected hits (counts are ASCII / UTF-16):

| Search | Hits | Examples / meaning |
|---|---|---|
| `D3D12` | 33 / 30 | `D3D12_DRED_*` (device-removed diagnostics), `ID3D12PipelineLibrary::LoadPipeline` |
| `DXGI` | 6 / 0 | `CreateDXGIFactory(1)` and texture-format messages |
| `Vulkan` | 0 / 1 | only `SOFTWARE\Khronos\Vulkan\Drivers` (a registry path, [guess] driver probing) |
| `D3D11`, `DLSS`, `nvngx`, `FidelityFX`, `XeSS`, `Streamline` | 0 | **no upscaler** of any brand |
| `FSR` | 84 / 0 | all `FSRMI_*` / `fsrmi v1.44.0`, an unrelated internal module, **not** AMD FSR |
| `Upscale` | 0 / 3 | `Enabled TempAA Upscale`, `Enabled BlendUI Upscale`, `FogVolumeUpscaling` (own TAA upscale) |
| `RayTracing` | 2 / 47 | `raytracing_usage_ao/shadow/reflect`, `RayTracing AO` |
| `HDR` | 0 / 27 | `HDR Enable`, `HDR Display`, `HDRPostProcess` |
| `Fov` | 3 / 24 | `FovY`, `FovH`, `FovV` (leads for the camera, later) |
| `SteamInput` | 1 / 0 | `SteamInput006` |
| `SteamController`, `SteamDeckController` | 0 / 1 each | pad type names |
| `XInput` | 6 / 4 | `XInput1_4.dll`, `XInput1_3.dll`, `XInput9_1_0.dll`, `XInput Controller #0` |
| `DirectInput` | 4 / 6 | see section 3 |
| `Rumble` | 13 / 42 | `PadRumble`, `FD4_Rumble` |
| `Gyro`, `DualSense`, `DualShock`, `RawInput` | 0 | no gyro or PlayStation-specific path in the exe |
| `ArmoredCore6` | 0 / 2 | `%s/ArmoredCore6/`, `%s/ArmoredCore6/%s/` (the `%APPDATA%` save folder [research]) |
| `.sl2` | 0 / 1 | the save extension; `AC60000` itself is not a literal [guess: built from a format] |
| `regulation.bin` | 0 / 1 | `regulation:/regulation.bin` (a virtual mount) |
| `data0:` | 0 / 34 | `data0:/menu`, `data0:/msg`, ... (virtual paths into `Data0.bdt`) |
| `GraphicsConfig` | 0 / 32 | `GraphicsConfig.xml`, `GraphicsConfig_AAQuality`, ... (the settings file) |
| `Offline` | 1 / 3 | `IsOfflineMode`, `CSNetworkFlowStep::STEP_OfflineMode` |
| `VR`, `OpenXR`, `openvr`, `Oculus`, `HMD`, `stereo` | 0 meaningful | `VR` hits are random bytes or `VRAM:`; `Stereo` only as `2ch Stereo` (audio). **No VR or stereo-rendering code path.** |
| `EasyAntiCheat`, `start_protected` | 0 | the exe does not name EAC's files (EAC is reached via EOS) [static] |
| `Software\`, `HKEY` | 0 | no registry config paths in plain text |

## 5. Files beside the exe

| File | Bytes | Version | SHA-256 (first 16) | Known from |
|---|---|---|---|---|
| `armoredcore6.exe` | 111 413 272 | 1.9.0.0 | `E003771E5548BCA9` | [static] |
| `start_protected_game.exe` (EAC start program) | 3 937 008 | none | `41505E16657A08B1` | [static], names only |
| `amd_ags_x64.dll` | 166 912 | 6.1.0.0 (AMD) | `311328F5E06202B8` | [static] |
| `bink2w64.dll` | 420 048 | 2022.05 (RAD) | `59DB3EE4DC7FF3A4` | [static] |
| `oo2core_8_win64.dll` | 962 048 | none | `CBEFECB251694B74` | [static] |
| `steam_api64.dll` | 295 336 | file 06.91.21.57, product 01.00.00.01 (Valve) | `4DF999C0C8CB1258` | [static] |
| `eossdk-win64-shipping.dll` | 18 107 368 | none | `2ED0E52D1A426393` | [static] |
| `eossdk-win64-shipping.so` | 18 107 368 | — | same size as the DLL | [static], names only |
| `regulation.bin` | 861 104 | — | — | [static], not opened |
| `Data0–3.bdt/.bhd` | 19.6, 9.8, 19.5, 1.9 GB | — | — | [static], not opened |
| `steam_input_*.vdf` (6) + `steam_input_manifest.vdf` | 22–26 KB | — | — | [static], see 3 |
| `movie\*.bk2`, `sd\` | — | — | — | names only |

- `EasyAntiCheat\`: `easyanticheat_eos_setup.exe` (960 752), install/uninstall `.bat`s, `settings.json`,
  `certificates\` (`base.bin`, `base.cer`, `runtime.conf`), `licenses\`, 18 localisation `.cfg` [static,
  names and sizes only].
- **No D3D12 Agility SDK folder** (`D3D12\D3D12Core.dll`) and no `D3D12SDKVersion` export: the game uses
  the system's D3D12 runtime [static].
- **No proxy DLL present** in the folder today (no `dinput8.dll`, `dxgi.dll`, `xinput*.dll`, `winmm.dll`):
  the install is clean [static].

## 6. Same build as the old project?

**Yes.** `D:\AC6VR-old\AC6VR\docs\GAME_STRUCTURE.md` records `111413272 bytes sha256
e003771e5548bca91882c1d7dfe2df3de97cee05c2c989d0c0e34b036ea610d6`, entry `0x303d0bc`, image base
`0x140000000`, DllCharacteristics `0x8120`: **identical** to today's file [static + old notes]. The five
side DLLs' SHA-256 prefixes in that file also all match. The old title screen showed `App Ver. 90`,
`Regulation Ver. 1.00.1` [old notes].

So everything the old project measured live on this exe still applies, including the input findings
above. Small differences are method only: the old scan's entropy figures differ (e.g. `.rdata` 4.45 vs
5.27 here, second `.text` 7.99 vs 7.77) because it computed them another way, and it counted 561 exports
(dumpbin lists 560). The old note that `.gfids`/`.gehcont` mean "CFG in effect" is corrected in 1.

---

## What this means

### Loading our DLL

1. **First choice: the launcher starts `armoredcore6.exe` itself** (suspended, inject, resume), with
   `steam_appid.txt`-style app ID handling so `SteamAPI_RestartAppIfNecessary` (imported [static]) does
   not bounce the start through Steam's Play path (which runs EAC) [guess; confirm live].
2. **Fallback proxy: `dinput8.dll`.** Static import, not a KnownDLL, one export to forward
   (`DirectInput8Create`), and the usual FromSoftware modding slot [research]. It must be a **pure
   forwarder**: the old project broke the game's keyboard by wrapping DirectInput interfaces [old notes].
   Catch: other loaders (ModEngine2/Lazy Loader) also use `dinput8.dll`, so detect and chain, or use:
3. **Second fallback: `winmm.dll`** (static import, not a KnownDLL, only 3 functions used, but the
   forwarder must export the full winmm surface). `dxgi.dll` worked for the old project [old notes] but
   puts our loader inside the render path; keep it for capture only if we need it.
   Not usable: `version.dll` (not imported), any KnownDLL (section 3).

### Input route for motion controls (v1 priority)

- The game's pad model is exactly an XInput pad (2 sticks, 2 triggers, 14 buttons) whichever API
  feeds it [static: action manifest]. So our VR mapping layer should output one XInput-shaped state.
- **The open question is which API the game reads while Steam is running.** Evidence points to the
  **Steam Input action API** (`SteamInput006` + action manifest [static]; `XInputGetState` never called
  in the old project [old notes]). Two candidate hooks, both outside the exe:
  - (a) **ISteamInput in `steam_api64.dll` / the Steam client**: answer the game's
    `GetDigitalActionData`/`GetAnalogActionData` (and controller enumeration) for a virtual controller.
    [guess] which calls it makes and in what order: needs a live trace.
  - (b) **XInput**: hook `XInputGetState`/`XInputGetCapabilities` in the system XInput DLLs (both the
    static `xinput9_1_0` and the run-time-loaded one), and turn Steam Input off for the app so the game
    falls back to XInput [guess: that it falls back].
  - Recommendation: build the mapping layer to an XInput state now, then pick (a) or (b) after a
    10-minute live trace (log which of `SteamInput006` calls vs `XInputGetState` fire, Steam Input on
    and off). No virtual gamepad drivers (ViGEm), no key injection as the main path.
- Keyboard/mouse stay polled through `GetAsyncKeyState`/`GetKeyboardState` [static]; fine for debug.

### Where hooks are safe vs risky

- **Safer (outside the exe):** `dxgi.dll` swap chain (`Present`, `ResizeBuffers`), `d3d12.dll` device
  and command-queue vtables (the old project hooked shared D3D12 class vtables successfully
  [old notes]), XInput, `steam_api64.dll`, OpenXR (ours). These are not covered by the exe's
  protection layer [guess: Arxan guards the exe's own code].
- **Risky:** any patch or inline hook **inside `armoredcore6.exe`**, especially the first `.text`
  where game logic lives: Arxan-style integrity checks can crash late and far from the cause
  [research]. Keep in-exe hooks few, signature-found, behind a switch, and tested per patch. The fixed
  image base (no ASLR) makes reading game memory by address easy, but does not make writing code safe.
- Do not touch the TLS callback, the second `.text`, the second KERNEL32 import set, or anything EOS
  anti-cheat related.

### Needs a live session to confirm

1. Which pad API the game polls with Steam running (Steam Input action API vs XInput), and whether
   turning Steam Input off makes it use `XInputGetState`.
2. Which XInput DLL it loads at run time (`1_4`, `1_3` or `9_1_0`).
3. That starting the exe directly (no EAC) works through our launcher with Steam running, and that
   `SteamAPI_RestartAppIfNecessary` does not relaunch through Steam.
4. That `CreateDXGIFactory1` is the factory path and the swap chain is a flip-model one we can hook.
5. Whether in-exe hooks survive (only once one is needed, for the camera).
