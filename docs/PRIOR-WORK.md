# Prior work: AC6-VR (the owner's earlier, abandoned VR project), harvested for Rubicon Eyes

Written 2026-12-21. Source: `D:\AC6VR-old\` (read only). `AC6VR\` is its git repo (7 commits, all dated
2026-11-17, an import of work done 2026-10-28 to 2026-11-04); `Game\AC6VR\` is its installed build, with logs
last written 2026-11-17 17:14. It is the owner's own work (with AI agents), so its findings are ours to use;
outside sources it quotes stay under the clean-room rule in `docs/DESIGN.md` §5.

The old project aimed at a modelled cockpit on a Quest 3 over Virtual Desktop, driven by motion controllers,
with a mono or depth-reprojected image (never true stereo). It reached a working capture path, a headset
session and a menu walk, but never a first-person camera or native stereo.

**Left out on purpose.** The old project also had an EOS proxy, EAC notes, a multiplayer plan with network
messages and relays, and a replay recorder for that plan: Rubicon Eyes is offline only and never touches the
anti-cheat or online layers, so none of that is carried over or summarised here. Its procedural cockpit
(`cockpit.cpp`) is also left out: a cockpit is left to a fork (`docs/DESIGN.md` §2).

Status tags: **[live]** seen in the running game's logs; **[sim]** measured in the game under the old
simulated OpenXR runtime; **[static]** read from the exe without running it; **[doc]** written in the old
docs without log evidence; **[guess]** marked unverified in the old docs.

---

## 1. Game build: the same exe as today

| | Old notes | Today (2026-12-21) |
|---|---|---|
| `Game\armoredcore6.exe` size | 111,413,272 bytes (`docs/GAME_STRUCTURE.md:17`, `docs/mp0_offsets.json`) | 111,413,272 bytes |
| SHA-256 | `e003771e5548bca91882c1d7dfe2df3de97cee05c2c989d0c0e34b036ea610d6` (`GAME_STRUCTURE.md:17`; re-checked `docs/TURNOVER.md` §5, 2026-11-02) | `E003771E5548BCA91882C1D7DFE2DF3DE97CEE05C2C989D0C0E34B036EA610D6` |
| File version | not recorded | 1.9.0.0 (game patch 1.09) |

**The bytes are identical**, so every RVA and file offset the old notes give applies to today's exe as is
(the file's date is new, from the fresh download; the content is not). The old title screen read
`App Ver. 90`, `Regulation Ver. 1.00.1` while offline (`GAME_STRUCTURE.md:151`) [live, from a frame read].
Still: Rubicon Eyes finds addresses by signature (DESIGN §4), so these offsets are starting points, not
constants.

PE facts [static] (`GAME_STRUCTURE.md`, 2026-10-31, `tools/pe_scan.py`): image base `0x140000000`, entry RVA
`0x303d0bc`, internal module name `FNR_win64_MasterLTO_Steam_d3d12.exe`, 561 named exports, control-flow guard
(`.gfids`, `.gehcont`), and **a second `.text` section (25.6 MB at VA `0x53cb000`, entropy 7.99)**, the
highest-entropy region in the file: consistent with packed or protected code (Arxan, per public reports), but
the old notes never name it.

## 2. Game structure

### What the exe imports [static] (`GAME_STRUCTURE.md`, "What it imports")
- 24 DLLs. Relevant: `d3d12.dll` (3), `dxgi.dll` (2), `XINPUT9_1_0.dll` (2: `XInputGetState`,
  `XInputSetState`), `DINPUT8.dll` (1: `DirectInput8Create`), `steam_api64.dll` (13), `amd_ags_x64.dll` (3),
  `bink2w64.dll`, `oo2core_8_win64.dll`. No `RegisterRawInputDevices`/`GetRawInputData`, no `XInputEnable`.
- Keyboard and mouse are polled: `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetCursorPos`,
  `SetCursorPos`, `ClipCursor`.
- Engine: **Dantelion2 / FD4** (string at `0x371b770`, a `w:\fnr\source\library\dantelion2\...` path) with
  **Havok 2019.1** (Havok source paths in `docs/mp0_names.json`). `PLAN.md:12` calls it "Phyre-derived" [doc,
  no evidence given].
- Camera strings: `setcameraemuswingspeedh` (`0x37901d0`) and `setcameraemuswingspeedv` (`0x37903a0`), the
  old notes' proposed anchor for finding the camera (never followed up).
- Input layer strings: `steaminput006` and `dluserinputdevicerumbleinterfacesteam`, plus engine source paths
  `...\core\userinput\fd4basekeyassign.cpp/.h` (`GOALS.md:227-233`): the game asks Steam for ISteamInput v006
  and maps devices to actions through an `FD4BaseKeyAssign` layer.
- 4438 RTTI type descriptors seen, dominated by Havok types; camera and HUD class names were not searched for.

### Renderer [live] (`docs/STATUS.md` "Verified against the running game", `Game\AC6VR\logs\ac6vr.log`)
- D3D12, one DIRECT queue, adapter RX 9070 XT, `maxFeatureLevel=0xb100` (11_1) and shader model 6.0 as the old probe logged them (its probe device, not
  necessarily the game's request).
- **The swap chain is made through the legacy `IDXGIFactory::CreateSwapChain`**, not `CreateSwapChainForHwnd`
  (`STATUS.md:74`; log: `legacy swapchain ... 1280x720 fmt=28 buffers=3 swapeffect=4 windowed=1`, seen in all
  16 runs in `ac6vr.log`). Its first argument is the command queue. `docs/TECH.md` §2 still names
  `CreateSwapChainForHwnd`; the log is right, the doc is stale.
- Back buffers: 3, format 28 (`R8G8B8A8_UNORM`), flip-discard (`swapeffect=4`), windowed.
- **The game keeps its back buffers at its own resolution setting whatever the window size**: shrinking the
  window did not shrink the render (`docs/AMD_NR.md` "Still open": `scale: game window resized to 873x935`
  while frames stayed 1280x720). A render scale has to come from the game's own resolution or a
  `ResizeBuffers` change, not from the window.
- `d3d12.dll` imports `dxgi.dll`, so a `dxgi.dll` proxy is re-entered from `D3D12CreateDevice` (a re-entrancy
  guard was needed). [live]
- **Scene depth is reversed-Z** (near = 1), measured on the garage and a mission replay (`STATUS.md` "The
  depth chain was broken", 2026-10-29): garage texels map to 23-40 m, the combat centre to ~144 m with near
  0.1 / far 2000. Depth DSV format 20 (`D32_FLOAT_S8X24_UINT`) at frame size [live,
  `depth bind: ... 1280x720 fmt=20`].
- **The game rebuilds its scene depth on leaving the title screen** (new textures, old ones freed); the
  depth target must be picked by most recently bound DSV, not by bind count (`STATUS.md:130`) [live].
- **Inside a running mission the captured depth read back empty** (`populated=0`) while the garage populated
  (`GOALS.md` G3; also the last lines of `ac6vr-crash-20028.txt`). Either the mission's depth lives in a
  different target or the heuristic picked the wrong one: open.
- Ray tracing in the garage only (public, see `docs/RESEARCH-AC6.md` §3); not probed by the old project.

### Camera and player AC
- Nothing found at runtime. The old plan was the `LockCamParam` param in `regulation.bin` (`PLAN.md:16`,
  P1/P7) [doc, from public FP-camera mods], blocked by its own rule against writing game files or memory
  (`GOALS.md` G5). Missions render from the third-person camera [live, frame reads].
- The reprojection used an *estimated* camera: FOV, near/far from config, orientation from its own aim
  deltas (`TECH.md` §4) [doc]. No view or projection matrix was ever read from the game.
- `docs/mp0_*.json` (made for the old multiplayer plan; the data itself is generic exe reading) [static]:
  - `mp0_offsets.json`: file offsets of 19 anchor strings (`player`, `mech`, `part`, `character`,
    `transform`, `hkaSkeleton`, `hkaPose`, `hknpBody`, `hknpBodyId`, `entity`, `spawn`, `asset`, ...).
  - `mp0_xrefs.json`: code sites that load those strings: 6 sites for 3 anchors (`spawn` 1, `hkaPose` 2,
    `hkaSkeleton` 3), out of 95,953 string references counted in `.text`.
  - `mp0_layout.json`: instruction walks from those sites; only `hkaSkeleton` gave struct-field candidates
    (21 fields over 72 instructions, e.g. `rbx+0x0`, `rbx+0x8`, `r12+0x18`). No struct was named.
  - `mp0_names.json`: 3,325 names (RTTI and Havok strings) with their offsets; 102 are loaded by code.
  - Value for us: low. They locate Havok skeleton code, a possible start for finding the AC's head bone (M3),
    nothing more.

### HUD [doc/live]
- `Game\AC6VR\config\hud.ini`: six normalised HUD rectangles measured from frame dumps (radar, weapons,
  gauges, objective, left and right strips), with `tools/hud_measure.ps1`, `hud_crop.ps1`, `hud_overlay.ps1`.
  The HUD was cropped out of the final frame, never captured as its own pass.
- `docs/RESEARCH-AC6.md` already notes the debug freecam's whole-HUD hide switch; the old project never found
  a HUD pass.

### Menus and loading states
- **UI vs play was guessed from depth**: a depth buffer empty for 0.8 s meant "menu" (`TURNOVER.md` §3). It
  failed in missions because mission depth read empty, so sorties were classed as menus (`CONTROLLER_MAP.md`
  last section) [live]. Do not reuse.
- Startup sequence seen offline [live, frame reads]: `PRESS ANY BUTTON` -> the online-services dialog -> an
  offline notice -> title menu (`CONTINUE / NEW GAME / SYSTEM / LANGUAGE / LOG IN`, `OFFLINE`) -> garage ->
  SORTIE list -> mission (`GOALS.md` G3).
- AC TEST is a command on the ASSEMBLY parts list (bound to RB), not a menu row (`GOALS.md` G3) [live].

## 3. Stereo, the eyes, FSR and performance

### The VR path that was built (`TECH.md` §3-4, `PLAN.md` §3, `src/vr.cpp`, `src/render_eye.cpp`)
- A `dxgi.dll` proxy forwarding to System32; class-wide (shared) vtable slot patches on the factory, swap
  chain (`Present`, `ResizeBuffers`), queue (`ExecuteCommandLists`), device (`CreateDepthStencilView`,
  `CreateCommittedResource`) and command list (`OMSetRenderTargets`) [live, `slothook:` lines]. **No hook
  inside `armoredcore6.exe`**; the exe stayed byte-identical.
- OpenXR session created lazily from the first `Present`, on the game's own device and queue; `STAGE` space.
- Modes: `mono` (one blit), `mono_dr` (one game frame reprojected into both eyes by depth), `aer` (planned
  alternate-eye, never built: "aer maps to mono_dr; alternating-eye needs engine camera internals",
  `STATUS.md` "Known limitations"). **True stereo was never attempted**: P7 "camera hook" was "High - may
  never land" (`PLAN.md` §6).

### What worked [live unless noted]
- Colour and depth copies of the game frame, under these rules (`STATUS.md` "Root causes", items 1-10):
  - copy swap-chain buffers only on the swap chain's own queue (else `DXGI_ERROR_ACCESS_DENIED`);
  - cross-queue resources pass through `COMMON` between queues;
  - on `ResizeBuffers`, drain both queues and drop every pointer first (else a crash in `amdxc64.dll`);
  - never create probe swap chains (access violation in the AMD driver, device removed);
  - add-ref tracked depth textures so the game cannot free one under a copy.
- A ~19-minute headset run at ~72 fps on Quest 3 through Virtual Desktop (`STATUS.md` "The park moved to
  xrEndFrame", 2026-10-29).
- Symmetric eye images in the sim (identical centroids and brightness, `GOALS.md` G6) [sim].

### What failed, and why
- **Mono view config**: VDXR on Quest 3 offers only stereo; a mono session showed VDXR's own environment
  (`STATUS.md` "The headset showed a skybox", 2026-10-28). Always enumerate view configurations.
- **One image to both eyes looked doubled, not 3D** (owner, 2026-10-29): Virtual Desktop's per-eye frustums
  are asymmetric (eye 0 L=-54 R=40, eye 1 L=-40 R=54, U=44 D=-55, `docs/SIM.md`), so identical images land
  ~30° apart. A flat game frame cannot fuse; real per-eye cameras are needed: the case for M2.
- **Session stalls**: `xrWaitFrame` hung once focus was lost (VD state VISIBLE), and later `xrEndFrame`
  parked for 3-20 s; fixed with a watchdog that calls `xrRequestExitSession` after 1.2 s (wait) or 4 s
  (begin/end/release) (`STATUS.md` 810-871, `src/frame.cpp`). The same `xrEndFrame` park precedes the one
  crash on file (section 5).
- **Two descriptor bugs** read as "draw ran, wrote nothing": `SetDescriptorHeaps` missing before a root
  table, and static SRV descriptors blocking a state change (`TECH.md` §4).

### FSR (`docs/AMD_NR.md`, `src/fsr.cpp`, 2026-10-31) [sim]
- FidelityFX SDK 2.4.0 loaded at runtime from `amd_fidelityfx_loader_dx12.dll` (no link-time symbols):
  providers FSR 4.1.2 / 3.1.6 / 2.3.4; newest picked.
- The upscaler requires depth and motion vectors; with no game motion vectors it was fed zero vectors and
  `reset = true` every frame, i.e. spatial only. Depth flagged inverted.
- Result: 1280x720 -> 1344x1440 per eye, same 72.4 fps and 15 ms eye pass with or without it; first dispatch
  costs ~2.4 s CPU (pipeline build). Shipped off. Frame generation not wired.

### Performance (`docs/PERF.md`, `AMD_NR.md`, logs)
- PERF.md is a budget, not measurements [doc]: 90 Hz target, mono scene at scale 0.65 ~6 ms, etc.
- Measured: the game held 120 fps on the desktop with the proxies installed (`STATUS.md` 1024-1041); 72 fps
  in VR at 1280x720 with all settings LOW (`TURNOVER.md` §2); the old eye pass cost ~15 ms GPU at 72 Hz
  (`AMD_NR.md` table) [sim], too slow for 90 Hz on its own.

## 4. Input

### How the game reads input [live] (`CONTROLLER_MAP.md`, `GOALS.md` G10, `STATUS.md` 982-1100)
- **The game never calls `XInputGetState`**, in menus or in a sortie. The XInput proxy logged only
  `getcaps slot 0 calls 1 flags 0 type standard-gamepad` (`Game\AC6VR\logs\xinput_proxy.log`, every line):
  it asks for capabilities (glyphs) and nothing else.
- **Gamepad input comes from Steam Input** (ISteamInput v006, served by `steamclient64.dll`, which loads in
  every Steam-backed run); the game ships `steam_input_manifest.vdf` and
  `steam_input_for_xboxone_controller.vdf`, described as a pure passthrough (`TURNOVER.md` §4). Steam had no
  saved layout for app 1888160. A pad press in menus worked only when the pad was a real (ViGEm) device that
  Steam saw.
- **DirectInput**: the game creates exactly two devices, `GUID_SysMouse` and `GUID_SysKeyboard`, and polls the
  keyboard's 256-byte state every frame (`syndevice keyboard reads ...` in `dinput_proxy.log`); it never asks
  for a joystick device, and it ignored a game controller served through enumeration.
- **Window messages**: keyboard and mouse messages are retrieved (Enter, arrows, mouse moves, clicks), never
  `WM_INPUT` (`GAME_STRUCTURE.md` item 3, `src/msgprobe.cpp`).
- The game polls its mouse far less often than once per frame, so a per-update mouse delta gets overwritten;
  write accumulated state (`STATUS.md` "Pad clicks", 2026-11-03).

### Which proxy DLLs the game loaded [live]
- `dinput8.dll` and `xinput9_1_0.dll` proxies in `Game\` were both loaded at process start as static imports:
  the mod's first module list (written right after `=== AC6-VR starting`) already shows `XINPUT9_1_0.dll` and
  `DINPUT8.dll`, and the DINPUT8 base there (`0x7FFF04FF0000`) differs from System32's dinput8 that the proxy
  loaded (`real dinput8 00007FFEBA790000`, `dinput_proxy.log` line 1). The game folder had no xinput DLL of
  its own.
- `dxgi.dll` proxy: loaded too (`module: dxgi.dll`), with the Steam overlay (`gameoverlayrenderer64.dll`)
  wrapping above it.
- `DirectInput8Create` was called once per run (`create8 calls 1 version 2048`, `IDirectInput8W`); the proxy
  log shows 16 such starts.

### Controller map (`CONTROLLER_MAP.md`, `PLAN.md` §5, `src/pad.cpp`, `src/input.cpp`)
- OpenXR Touch -> virtual Xbox pad: A/B/X/Y -> A/B/X/Y, grips -> LB/RB (past 0.5), triggers -> LT/RT, sticks
  -> sticks, stick clicks -> L3/R3, left menu -> Start; the right menu button never fires (Virtual Desktop
  reserves it).
- Game actions on that pad, the game's "Type A" read off its Control Assignments screen: left stick move, L3
  assault boost, right stick camera, R3 target assist, LT/RT the arm weapons, LB/RB shoulder weapons, A jump,
  B boost, X quick boost, Y shift control, d-pad the option group (repair, purge, scan), Back the menu.
- Measured in a sortie [sim + ViGEm]: right trigger fired the right arm (`RA 30 -> 29`), right grip boosted
  (EN consumed), left stick moved menu rows. RB did not fire AC TEST in ASSEMBLY (Steam's default mapping).
- Design notes worth keeping: aim from the head by default with the right hand as an option; on UI screens
  the d-pad comes from the stick, because in a sortie the d-pad is the option group.
- Delivery history: injected keys and `SendInput` (removed 2026-11-01), then a served DirectInput keyboard
  for menus, then a ViGEm pad through Virtual Desktop's `VirtualDesktop.GamepadEmulation.dll`. **All three
  are ruled out for Rubicon Eyes** (no ViGEm, no injected input; DESIGN §5 item 7).

## 5. Crashes and protection

- **One crash report on file**: `Game\AC6VR\logs\ac6vr-crash-20028.txt`, written 2026-11-17 17:14 (process
  tick `11268312 ms`), in the sim runtime with the cockpit on and a menu showing:
  - `exception: code=0xc0000005 address=0x00007ffeba796b5b`, `fault module: dinput8.dll`, System32's
    (sim.log: `in C:\Windows\System32\dinput8.dll (offset 0x6b5b)`).
  - Bytes at RIP `48 8b 01 ...` = `mov rax, [rcx]` with `RCX=0000000000000000`: a call through a null
    object, i.e. an interface used after release.
  - Just before: `present: ... fps 34.9` at `11263987.5 ms`, then
    `watchdog: no present for 3172 ms — stuck in stage 'xrEndFrame'` at `11267337.3 ms`.
  - Modules seen on the faulting stack: `armoredcore6.exe`, `ac6vr_sim_runtime.dll`, `dinput8.dll`,
    `gameoverlayrenderer64.dll`, and others. The proxy had replaced the game's keyboard device
    (`serve=6`, `replaced AC6's keyboard device ... with ours`).
  - Reading: most likely the mod's own DirectInput keyboard replacement (a device freed under the game)
    during a frame stall or shutdown; not proven.
- **Earlier crashes, all traced to the mod** (`STATUS.md`): arity-mismatched vtable stubs (`0xc0000409`),
  undersized vtable copies, a padded vtable copy on the mouse device (faults in `DINPUT8.dll` and
  `ntdll.dll`; fixed by patching one slot in place), and a long run of "faults" that were the old crash
  handler reading freed memory itself.
- `sim.log` holds 37 FAULT lines: 36 are `0x406d1388` in `KERNELBASE.dll` (thread-name notifications, not
  crashes) and one is the crash above.
- **Arxan / exe integrity: no evidence either way.** The old project never hooked or patched code inside
  `armoredcore6.exe`, so it could not trip integrity checks, and no log mentions Arxan. The only hint is the
  second high-entropy `.text` section (section 1). The risk in `docs/RESEARCH-AC6.md` §2 stands untested.

## 6. The old roadmap and how far it got (`GOALS.md`, `ROADMAP.md`, `PLAN.md`, `STATUS.md`, `TURNOVER.md`)

- G0 test tooling and G1 input integrity: done (2026-10-30).
- P0 injection + capture + headset session: done; ~19 min at 72 fps in the Quest 3 (2026-10-29).
- G2 get past the startup online dialog to the offline title: done (2026-10-31).
- G3 controller walk title -> garage -> SORTIE -> a running mission: done under the sim (2026-10-31/11-01).
- G4 in-sortie controls: fire and boost shown; move, turn and aim not shown on screen.
- G5 first-person camera and hiding the AC's head: never started (blocked by its own no-memory-write rule).
- G6 one fused image: symmetric in the sim; in the headset it looked doubled, never stereo.
- G7 tank scheme: code only, never driven. G8 FSR: wired, spatial only, shipped off.
- Abandoned after 2026-11-04 (last doc dates); the 2026-11-17 commits import the tree and an online-layer
  stub (excluded).

## 7. Tooling worth knowing

- **Simulated Quest 3 OpenXR runtime** (`AC6VR/tools/sim/sim_runtime.cpp` -> `ac6vr_sim_runtime.dll`,
  manifest `tools/sim/xr_sim_quest3.json`, `docs/SIM.md`): a fake runtime picked via `XR_RUNTIME_JSON`,
  mirroring VD's numbers (1344x1440, 72 Hz, the skewed frustums, frames before SYNCHRONIZED), with an HTTP
  control port (8792) to press controller inputs and read eye images back. The most reusable tool here.
- **Eyes rig** (`tools/eyes/eyes_service.py`, port 8793, `docs/EYESRIG.md`): a watcher that digests screen or
  eye frames at refresh rate (~1 ms per frame) and reports what changed, with a red/dark on-screen dot
  saying when it watches; never sends input.
- **Recorder** (`src/recorder.cpp`): a replay file format for the multiplayer plan; excluded.
- **PE scan** (`tools/pe_scan.py`): read-only import, section, string and RTTI map of the exe, with hashes.
- **`tools/di_probe.cpp`**: creates DirectInput devices outside the game, to tell our proxy's bugs from
  Windows'.
- **`src/msgprobe.cpp`**: a `WH_GETMESSAGE` hook logging which window messages the game retrieves.
- **Depth/HUD tools** (`tools/depth_stats.ps1`, `hud_measure.ps1`, `hud_crop.ps1`, `hud_overlay.ps1`):
  offline readers of frame and depth dumps.
- The old launcher (`tools/launcher/`) only started the exe and waited.

---

## Worth reusing

| For | What | Old path |
|---|---|---|
| All | The exe is byte-identical to today's: old RVAs and string offsets are valid starting points for signatures | `docs/GAME_STRUCTURE.md` |
| M1 screen | Hook the **legacy `CreateSwapChain`** (first arg = queue); 3 buffers, fmt 28, flip-discard | `STATUS.md:74`, `src/hooks.cpp` |
| M1 | D3D12 capture rules: copy on the swap chain's queue, `COMMON` between queues, drain on `ResizeBuffers`, no probe swap chains, add-ref depth | `STATUS.md` "Root causes" 1-10 |
| M1 | Render size follows the game's resolution setting, not the window | `docs/AMD_NR.md` "Still open" |
| M1 | Watchdog that releases a parked `xrWaitFrame`/`xrEndFrame` | `src/frame.cpp`, `STATUS.md` 810-871 |
| M1 | Always enumerate view configs (VD offers stereo only) | `STATUS.md` "skybox" |
| M2 native stereo | Reversed-Z depth; mission depth not found by the "most recent DSV" rule; depth rebuilt after the title | `STATUS.md` 287-333, `GOALS.md` G3 |
| M2 | One image to both eyes looks doubled on VD: the measured frustums show why native stereo is needed | `STATUS.md` 742-761, `docs/SIM.md` |
| M2/M3 | Camera anchor strings `setcameraemuswingspeedh/v`; Havok skeleton load sites for the head bone | `GAME_STRUCTURE.md:106`, `docs/mp0_xrefs.json`, `mp0_layout.json` |
| M2 | FSR runtime loading via the FFX loader; no game motion vectors, so spatial only until we make our own | `src/fsr.cpp`, `AMD_NR.md` |
| M5 motion controls | **Game never polls XInput; pad input comes from Steam Input (v006) and `FD4BaseKeyAssign`**; so an XInput-read hook (RESEARCH §8 rec 7b) will not work; the action layer (7a) is the route | `GOALS.md` G10, `CONTROLLER_MAP.md` |
| M5 | Keyboard read via DirectInput `GUID_SysKeyboard` each frame; mouse polled rarely; no raw input | `dinput_proxy.log`, `GAME_STRUCTURE.md` |
| M5 | Type A action table and the Touch mapping; d-pad split between UI and sortie | `PLAN.md` §5, `src/pad.cpp`, `src/input.cpp` |
| Testing | The simulated OpenXR runtime and its control port | `tools/sim/`, `docs/SIM.md` |
| Testing | `msgprobe`, `di_probe`, `pe_scan` as diagnostics | `src/msgprobe.cpp`, `tools/di_probe.cpp`, `tools/pe_scan.py` |

## Not reusable

| What | Why |
|---|---|
| ViGEm pad, injected keys/clicks, served DirectInput keyboard/mouse devices | Ruled out (DESIGN §5 item 7: no emulated pad); the served devices crashed the game |
| `dxgi.dll` proxy as the loader | Collides with ReShade; DESIGN plans a suspended start or `dinput8.dll` |
| UI-vs-play from an empty depth buffer | Misread missions as menus |
| `mono` / `mono_dr` / reprojection eye pass | Not native stereo; doubled images; ~15 ms GPU |
| Estimated camera from config FOV and aim deltas | Never matched the game; M2 needs the real matrices |
| HUD crop rectangles (`hud.ini`) | Fixed regions of the final frame; DESIGN wants the HUD as its own pass |
| `LockCamParam` edits in `regulation.bin` | Writes a game file; online-save risk |
| The old Steam-launch path (its own program in place of the game's EAC start program) | DESIGN §3/RESEARCH §8 rec 1: never replace that file |
| Online-layer proxy, EAC, multiplayer, network, relay, recorder | Excluded: offline only |
| Procedural cockpit (`cockpit.cpp`, `blender/`) | Out of v1; left to a fork |
| PERF.md budget numbers | Planned, not measured; for mono at 72 Hz |
