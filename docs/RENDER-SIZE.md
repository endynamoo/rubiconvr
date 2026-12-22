# Render size above the monitor's

Written 2026-12-21 (feat/render-size). **Built and self-tested; not run in the game yet, not seen in the
headset.** Tags as in RE-NOTES: [live] seen in a log, [static] read from the exe's plain sections,
[public] a cited source, [guess] to check live.

## The problem

In the headset (Quest 3 on Virtual Desktop, 2688 x 2880 per eye) the owner, native stereo's left eye:
"Left eye looks super pixelated like I doubt it's 2880p". It isn't:

- The launcher wrote **2688 x 1512** into `GraphicsConfig.xml` (launcher.log 21:45:57, 21:52:29) [live].
- The game made its swap chain at **2560 x 1440** (rubiconvr.log 21:52:30.066, `CreateSwapChain 2560x1440
  format=28 buffers=3 effect=4 windowed=1`) and saved 2560 x 1440 back into the file: every launcher start
  reads `window 2560 x 1440` again [live]. 2560 x 1440 is this PC's monitor.
- So the game caps its resolution to the monitor's. Each eye is the presented 16:9 image drawn over
  ±68.5° x ±55°: 1440 rows for what the headset shows with 2880, about half the vertical density.

Earlier the game took 1280 x 720 from the same file (PRIOR-WORK 2), so values at or below the monitor
are kept; whether a non-listed size *below* the monitor is kept is not known [guess: yes].

## Where the cap is

What the game can ask about the monitor, from the exe's import table [static, `pefile` on
armoredcore6.exe 1.9.0.0, this PC]:

| Source | Imported | Notes |
|---|---|---|
| `dxgi.dll` | `CreateDXGIFactory`, `CreateDXGIFactory1` | everything else is COM: `EnumAdapters` -> `EnumOutputs` -> `IDXGIOutput::GetDesc` (desktop rectangle), `GetDisplayModeList` (the monitor's modes), `FindClosestMatchingMode` |
| `user32.dll` | `GetSystemMetrics`, `GetDesktopWindow`, `GetWindowRect`, `GetClientRect`, `AdjustWindowRect`, `SetWindowPos`, ... | **not** `EnumDisplaySettings(Ex)`, `MonitorFromWindow`, `GetMonitorInfo`, `EnumDisplayMonitors`; none of those names is in the file's strings either (so not taken by `GetProcAddress` from a plain string) |
| `amd_ags_x64.dll` (game folder) | `agsInitialize`, `agsSetDisplayMode`, `agsDeInitialize` | AGS reports each display's resolution on AMD cards; [guess] the game uses it for HDR (`agsSetDisplayMode`), not the size. Not a system DLL: never hooked |

Strings [static, UTF-16 in .rdata]: `Window.WindowScreen.Width/Height`, `Window.FullScreen.*`,
`Window.BorderlessScreen.*`, `Window.OutputMonitorIdx` (the user config), `CS.WIN64.frameBufferW/H`,
`CS.WIN64.isFreeWindowSize`, `CS.WIN64.isFakeFullScreen`, `CS.WIN64.outputMonitorIndex` (debug parameters),
and the debug menu's `CSSystem FrameBuffer` / `CSSystem DispWindow` `width:%d, height:%d`: the engine keeps
a **frame buffer size apart from the window's**, which matches PRIOR-WORK 2 ("back buffers at the game's
resolution setting whatever the window size").

**So the cap is applied when the game validates its settings against the monitor**, from one or more of:
the DXGI output's mode list, the DXGI output's desktop rectangle, `GetSystemMetrics(SM_CXSCREEN/SM_CYSCREEN)`
or the desktop window's rectangle. The exe's code is Arxan-protected and not read, so which one is not
known statically; the build below lies through all four and **logs which ones the game actually asks**,
so the first run names the source. [public] FromSoftware's PC games take resolutions above the monitor
when the driver's VSR/DSR adds larger modes, which points at the mode list (VSR/DSR modes show up in
`GetDisplayModeList`) [guess: not confirmed for AC6's windowed mode; AMD's VSR page says a game's
engine decides whether VSR modes are offered, https://www.amd.com/en/products/graphics/ecosystems/vsr.html].

## Routes, ranked

1. **(a) Advertise the size as the monitor's (built).** The game itself then accepts the configured size,
   so its frame buffer, every internal target and the swap chain follow (the engine sizes them from its
   resolution setting: PRIOR-WORK 2). The UI scales as it does at any other resolution. The stereo
   pipeline copies the presented image and patches constants; a bigger image changes nothing for it.
   Risks: the game may place its window from the lied desktop (harmless: Windows keeps a window within the
   largest track size, and the VR screen doesn't use the window); `ClipCursor` and mouse maths in menus
   [guess, minor]; if the source is AGS (AMD only), the lie doesn't reach it.
2. **(b) Swap chain at our size (built as a test word, `swapchain`).** The buffers are made at our size
   while the window stays. Only useful if the game sizes its targets from the swap chain, which PRIOR-WORK 2
   suggests it doesn't: with the game's frame buffer still 2560 x 1440 the picture would sit in a corner of
   a larger buffer or be stretched, no sharper. Kept as a diagnostic: if (a) is not enough and (b) shows a
   whole picture at the larger size, the game reads the swap chain's size.
3. **(c) The game's internal render scale.** The exe has `Resolution Scaling Config`, `Dynamic Resolution`,
   `Enable Screen Resolution Adaptive`, `Max Resolution Width[pix]` / `Height[pix]` and a TAA upscale
   (FRAMEGEN-RESEARCH) [static]. These are debug parameters; the values live in game memory and would
   need a live search and a data write. They can lower the scene below the output (useful with FSR later),
   but the cap on the *output* is (a)'s problem. Not built.
4. **(d) Borderless window sizing.** The window's size doesn't set the buffers (PRIOR-WORK 2: a window
   shrunk to 873 x 935 kept 1280 x 720 frames). Useless here.

## What is built

| Piece | Where |
|---|---|
| The switch `rubiconvr_render_size.txt` next to the game's exe, its words, the sizes, the mode list, the desktop and metrics maths (pure) | `src/render/RenderSizeMath.h`, `tests/render_size_selftest.cpp` |
| The hooks: dxgi.dll `IDXGIOutput::GetDesc` (7), `GetDisplayModeList` (8), `FindClosestMatchingMode` (9), `IDXGIOutput1::GetDisplayModeList1` (19), `FindClosestMatchingMode1` (20), `IDXGIOutput6::GetDesc1` (27); user32.dll `GetSystemMetrics`, `GetWindowRect` (the desktop window's only). Inline in the system DLLs, through the guard (`HookTarget.h` `AllowedDisplayModule`); each lies only to calls whose return address is in armoredcore6.exe | `src/render/RenderSize.cpp` |
| The swap chain's size, asked vs made, and the `swapchain` word | `src/render/PresentHook.cpp` |
| The scene's size: the largest `D32_FLOAT_S8X24` (format 20) depth view in the NS probe's 10 s line (only with `rubiconvr_ns_probe.txt`) | `src/render/NsProbe.cpp` |
| The launcher: reads the switch; writes the size by its `aspect` (default 16:9 at the eye's height: 5120 x 2880 at 100 %) or its fixed `size`; holds the game suspended until the mod's early hooks report in (`Local\RubiconVR_ready_<pid>`, at most 5 s) | `src/launcher/Launcher.cpp`, `GameResolution.h` (`RenderMode::FullHeight`) |

**user32 is acceptable under the rule.** The rule is "never patch or hook the exe's code; hooks only in
system DLLs". `user32.dll` is a Windows system DLL exactly like `dxgi.dll`; the code changed is Windows',
never the game's; and the Steam overlay inline-hooks user32 functions in every game it runs in. It is a
separate allow-list (`AllowedDisplayModule`) so the render hooks' list stays dxgi + D3D12.

**The order problem.** The game reads its settings early. The mod used to start its hooks on a thread of
its own while the game already ran; now the launcher makes an event before loading the mod, the mod sets it
right after the render size's hooks (with or without the switch), and the launcher resumes the game only
then (5 s at most, logged either way).

The mod's size: the switch's `size W H`, else the window / full-screen / borderless sizes the launcher
wrote into `%APPDATA%\ArmoredCore6\GraphicsConfig.xml`, read before the game reads them. Advertised modes
copy the native mode's refresh rates, format and scan-line order and keep DXGI's sort (width, height,
refresh). The desktop rectangle grows from its top-left; the screen metrics grow to the target (the
frame and work-area ones keep their margin over the screen). Nothing ever shrinks.

## The switch

```
# rubiconvr_render_size.txt, next to armoredcore6.exe. Empty = all defaults.
aspect 16:9          # 16:9 (default, at the eye's height) | eye (the eye's own shape) | width (as before)
# size 3840 2160     # a fixed size for the launcher and the mod
# lies modes desktop metrics   # default all three; "lies none" for a control run
# swapchain          # test: force the swap chain's buffers to the size
# anycaller          # test: lie to every caller, not just the game's code
```

`aspect eye` (2688 x 2880) is the best match for the headset, but the lens the stereo layer draws today
is 16:9 (±68.5° x ±55°): a 0.93 image needs feat/eye-render to draw the lens at the eye's shape and the
projection to match. Until then 16:9 at the eye's height gives the headset's vertical pixel count with
nothing else changed.

## GPU cost, and how FSR fits

- Pixels per pair: 2 x 2560 x 1440 = 7.4 MP today; 2 x 2688 x 2880 = **15.5 MP** (aspect eye);
  2 x 5120 x 2880 = **29.5 MP** (16:9 at full height, 4x today). Native stereo replays the whole frame for
  the second eye, so GPU time per pair roughly doubles a flat frame of the same size.
- [guess] That is too much for 90 pairs/s at full size on an RX 9070 XT (flat 4K, which the game is
  tuned for, is 8.3 MP a frame).
  The way back is **FSR per eye** (`src/upscale/`, UPSCALE.md): the game renders at FSR's render size and
  FSR outputs the eye size. At Quality (1.5x per side) the eye size 2688 x 2880 renders at **1792 x 1920**
  (3.4 MP, 6.9 MP per pair, about today's cost); 5120 x 2880 at Quality would render at 3413 x 1920.
- **How the two sizes relate:** this switch decides the game's *output* (the frame buffer the post chain,
  the HUD and Present use). FSR needs the game's *scene* below that output and its own output at the eye
  size. With FSR wired in place of the game's TAA (UPSCALE.md "Where it goes", option 1), the game's
  resolution here is FSR's **display** size (2688 x 2880) and the scene renders at FSR's render size
  through the game's own scaling (route (c), `Resolution Scaling Config` / the TAA upscale path) or a
  lower game resolution with FSR at the end (option 2). Either way the monitor cap must be gone first for
  the display size to be reachable: this switch.
- Tuning order stays FRAMEGEN-RESEARCH's: ray tracing, then this render size (the launcher's percentage),
  then FSR. Never a frame-rate cap below the headset's.

## The test (untested)

1. Put an empty `rubiconvr_render_size.txt` next to `armoredcore6.exe`; start from the launcher.
2. launcher.log: `render size: ON ...`, `start: scale 100%, the game's resolution 5120x2880 (16:9 at the
   eye's height, render size switch)`, `graphics: 5120x2880 is larger than the main monitor ... the render
   size switch lifts the game's cap`, `start: the mod's early hooks are in after N ms`.
3. rubiconvr.log: `render size: ON ... sizes 5120x2880 (from GraphicsConfig.xml)`, the hooked methods,
   `the monitor is 2560x1440; the game will be told at least 5120x2880`, then one line per lie the game
   triggered (`the game asked for the display modes ...`, `the game asked GetSystemMetrics(0) ...`,
   `the game asked IDXGIOutput::GetDesc ...`), and the key line:
   `render size: CreateSwapChain: the game asked 5120x2880, DXGI was asked 5120x2880, made 5120x2880 (the
   size we want, 5120x2880)` plus the counts of what the game asked (that names the cap's source). With
   `rubiconvr_ns_probe.txt` too: `scene depth (format 20) 5120x2880` in the 10 s lines.
4. In the headset: the **M1 screen first** (it shows the presented image): a much sharper picture, small
   text crisp. Then native stereo's left eye.
5. If the swap chain still says 2560x1440: the counts say which source the game used; if it used none of
   them, the cap is elsewhere (AGS or the exe's own maths): try `anycaller`, then `swapchain` as the test
   of route (b).
