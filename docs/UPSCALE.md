# FSR per eye

NVIDIA's DLSS in the same place, for private test builds: [DLSS.md](DLSS.md).

Written 2026-12-21 (feat/fsr-eyes); wired into the stereo path 2026-12-22 (feat/int-fsr, below: "In the stereo
path"). **Built and tested offline, not tried in the headset yet.** The decisions are DESIGN.md 5d; the research
FRAMEGEN-RESEARCH.md.

## What is built

`src/upscale/` (the stereo path calls it since 2026-12-22, `fsr` below):

| Piece | What it does |
|---|---|
| `FfxLoader` | Loads `amd_fidelityfx_dx12.dll` by its full path from beside `rubiconvr.asi` (never a search), resolves `ffxCreateContext`, `ffxDestroyContext`, `ffxConfigure`, `ffxQuery`, `ffxDispatch`, and guards every call of them. Whose file it is: below. No DLL: `fsr: off: ... is not beside the mod`, one line. |
| `EyeUpscaler` | Two upscale contexts, one per eye, at the headset's eye size; render size from the preset; asks for AMD's FSR 4 provider by id when the DLL offers one (Genkō's way for frame generation), else the DLL's default; logs each context's provider. `Dispatch(eye, inputs)` records into the caller's command list, never logs or waits. `Resize` / `Destroy` need the GPU idle. |
| `UpscaleMath.h` (pure) | Presets and render sizes (FSR's: display / ratio, truncated; 2688 x 2880 at Quality is 1792 x 1920), the Halton(2,3) jitter and its phase count (8 x ratio², Quality 18), the NDC offset for the eye's projection (2x/w, -2y/h) applied to a column-vector matrix, near/far for reversed-Z infinite (near FLT_MAX, far 0.1, as AMD's sample), the motion-vector scale, the creation flags, each eye's reset and frame-time rules (Genkō's), the FSR 4 pick. |

Ported from Genkō: Fallen Tsushima (MIT, same author, test/beta 088f0ed6b, its own docs/UPSCALE.md "FSR 4 per
eye"): a context per eye (one shared context doubled the picture, bout 244), each context's provider in the
log, the reset rules (an eye's first dispatch, the game's cut, over 250 ms without a dispatch, vectors that
point at the other eye's image) and the frame time (under 1 ms or not a number: the time since that eye's last
dispatch, 1..100 ms). New here: our own contexts (Genkō twinned the game's; AC6 has no FSR), a jump rule (over
25 m or 60 degrees between an eye's dispatches is a cut; assault boost is about 1.2 m a frame).

## Offline result (2026-12-21, `fsr_dispatch_selftest`)

The owner's PC, RX 9070 XT, D3D12 debug layer on, AMD's debug checking on: the DLL (SDK v1.1.4,
1.0.1.41314, valid signature by Advanced Micro Devices) offered **4.1.2 (FSR 4), 3.1.4, 2.3.3**; both contexts
were made as **4.1.2** at 2688 x 2880 from 1792 x 1920; 4 frames x 2 eyes dispatched in AC6's formats (RGBA16F
colour, D32_FLOAT_S8X24 reversed-Z depth, RG16F vectors), code 0 each, no runtime or debug-layer error, each
eye's output its own colour; made again at Performance (1344 x 1440, 32 phases) and dispatched again. So AMD's
driver gives FSR 4 to our own contexts outside any listed game, at least on this driver. **WARP** (no GPU)
offered 3.1.4 and crashed inside `d3d10warp.dll` running it: the test skips without a GPU (and without the
DLL, as on GitHub's machines).

## What FSR needs from AC6, per eye

| Input | From the game | Notes |
|---|---|---|
| Colour, before its TAA | The input of `TempAA.ppo` (NATIVE-STEREO-RESEARCH 3, "TAA"), at the render size | HDR (linear) assumed: the TAA runs before tone mapping [to confirm live with the probe's pass data] |
| Depth | The main view's DSV, `D32_FLOAT_S8X24_UINT`, reversed-Z (NATIVE-STEREO-RESEARCH 1) | Offline-tested in that format; FSR ignores the stencil |
| Motion vectors | `StencilAndMotionVectorPreprocess.ppo`'s output, before `DilateMotionVector.ppo` (FSR dilates itself) | Space and direction to read live; `MotionVectorScale` covers pixels, UV and NDC, either direction (Genkō's game was minus the render size) |
| Jitter | **Ours**: each eye's projection gets `ProjectionJitter(JitterFor(n))`, the same offset goes to the dispatch | The game's own TAA jitter (`TempAA Auto Jitter`, `JitterCount`) must be turned off, or read and passed on unchanged; never both |
| Near, far, FOV | Our eye camera: near 0.1, infinite far, the eye's vertical FOV (StereoMath) | |
| Exposure | Auto exposure until the game's exposure value is found | |
| Reset | The game's cut (`TempAAFirstFrame.ppo` runs), plus the per-eye rules above | |
| Output | One UAV texture per eye at the eye size | Then the game's post chain or the projection layer (below) |

Each eye needs its own history in the game's passes too (NATIVE-STEREO-RESEARCH P7; Genkō B5): the motion
vectors of each eye must point at that eye's last camera.

## Where it goes in native stereo

After each eye's render, at the point where the game runs its TAA, before the eye's image goes to the
projection layer (feat/eye-render's per-eye swapchain images). Two ways, to choose with the probe's pass data:

1. **In place of the TAA (best):** the game has a TAA upscale path (`Enabled TempAA Upscale`, `UpScale Quality`,
   FRAMEGEN-RESEARCH "Its own TAA upscale"), so its post chain can already run at a larger output than the
   render. Dispatch FSR where `TempAA.ppo` would run, into the target the post chain reads.
2. **At the end (fallback):** upscale the finished, tone-mapped image (`FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE`
   or the sRGB dispatch flag), before the HUD (the HUD is its own flat quad). Simpler; post effects then see
   the jitter.

What the stereo pipeline must hand over per eye and frame: the command list (or a queue slot) after the eye's
render, the three input textures and their states, the eye's render size, its jitter index, its camera
(near, FOV, how far it moved/turned since its last frame), whether the game cut, and the output texture. And it
must render each eye at `EyeUpscaler::Render()` instead of the eye size.

## Whose file it is (2026-12-23)

`src/upscale/CheckedDll`, for AMD's file, NVIDIA's and our own DLSS add-on alike. A review of the FSR module we gave to another modder found that our code shared
its faults.

- **The default file must be its maker's**: AMD's valid signature (the signer's whole name), or the SHA-256 of the one we ship. Else `fsr` is off, with the reason. The
  DLL stays swappable on purpose: one that the file names with `dll` is taken whatever it is, and the log says what it is.
- **Nobody swaps it on the way**: it is opened so that nobody can write, rename or delete it (nor its folder), then looked at, then loaded, then let go of.
- **It is that very file**: after loading, the module's file is compared with the one that was looked at. One of the same name from another mod is not used instead.
- **No folder in the log**: only file names, since a path may hold the player's name. Lines of NVIDIA's go through `common/NoPaths.h`.

### When AMD's file throws

AMD's DLL throws a C++ `int` when Direct3D refuses it something (no memory left, a multisampled texture, a lost device), and on a lost device it may read through a null
pointer. Nobody caught that: the game would have ended. Now `common/Guarded.h` is around every call, and what is known to make it throw is asked before: the
device still there, textures of one sample, large enough, at most 16384 a side. Each ends in a code, `spatial` and one line. After an exception the contexts are made
anew when the file changes; after a crash inside, nothing of it is called again in that run. `checked_dll_selftest` does all of it with a stand-in, and
`fsr_dispatch_selftest` takes the memory away from AMD's real file (4.1.2 and the DLL's own 3.1.4): no context, and no crash.

## No stall at the start (2026-12-23)

In run92 the first `fsr` picture held the headset's thread for 2.3 seconds: the contexts took 0.3 s, and the rest went by inside the first picture that AMD's file drew with them.
Offline the contexts alone once took 8.7 s, when the driver had nothing ready for these sizes. DLSS says of itself that making its features takes long, too (the guide, 5.3).

So `src/upscale/MadeAside` makes them on a thread of its own, below the game's in priority, with a first picture for each eye out of empty textures of the real sizes on a queue of its
own. Until then `spatial` draws, at the size it will have after (`upscaling: standard draws, not fsr: it is being made ready ...`), and the game's depth is asked for already.

- Nothing else calls AMD's or NVIDIA's file meanwhile: neither is said to be safe for two threads.
- Another size makes new ones the same way, but not for less than 20 pictures in a row: a cut scene's or a load's few whole pictures are `spatial`'s.
- A session that ends waits a second and a half for the job, no longer; then it is left to end by itself, and nothing new begins before it has.
- Textures of the history and of the game's depth are made without having Windows clear them (0.15 s in run92): each is written before it is read.

**Seen live in run94**, FSR chosen on the launcher's front page: contexts in 0.16 s and the first picture in 2.2 s, both aside; Standard drew meanwhile, and then every pair of the 72 a second
with its history.

In the log: `upscale: FSR is ready: contexts in ... ms, the first picture in ... ms, both aside`, `dlss: ready: ...`. `stereo_upscale_selftest --gpu` measures how long one
picture took its caller while FSR was made: 8 ms at most, with 170 ms of work aside.

## Swappable: the guide to write once tested

Outline only (DESIGN 5d: "Optional: third-party upscalers", unsupported, offline only):
1. What we ship: AMD's signed DLL beside `rubiconvr.asi`; FSR 4 on RX 9000 comes from AMD's driver, nothing
   to install.
2. Swapping it: another FidelityFX-API DLL under the same name, or a tool that intercepts the five calls;
   the log's `fsr:` lines say which DLL and provider ran.
3. What may break: we run two contexts per frame at an unusual size; a flat-game tool may not expect that.
4. Going back: put AMD's DLL back (the launcher's repair will do it, planned).
Third-party tools (OptiScaler is GPL-3.0) are named only; we never ship, link or bundle them.

## Release (plan, M6)

- The release zip bundles `amd_fidelityfx_dx12.dll` from AMD's FidelityFX SDK v1.1.4 (`PrebuiltSignedDLL/`,
  file version 1.0.1.41314, SHA-256 `12A5081257EC95B0B53AD51B4A87FB3C03F97FE0BBB59F9496968F8D50EF93A6`), fetched
  by the release workflow from AMD's GitHub at that tag and checked against the hash; never committed.
- THIRD_PARTY_NOTICES.md gets a "Bundled binary" line with AMD's MIT notice.
- The installer puts it beside `rubiconvr.asi`; an update replaces it only when it still has our hash (a player's
  swap is kept); the uninstaller removes it only when it has our hash.
- Locally the test looks in `%RUBICONVR_FFX_DIR%`, beside the test, then `C:\Apps\_tools\fidelityfx-sdk-1.1.4`.

## Risks

- **VRAM:** two contexts at 2688 x 2880 (AMD's table: about 218 MB each at 4K Quality for FSR 3.1; FSR 4 more).
- **GPU time:** two dispatches per pair; FSR 4 ML is heavier than 3.1. The headset's rate is never lowered: if
  it does not fit, a lower preset, never a cap.
- **The driver's choice:** FSR 4 was offered offline today; a driver update may stop offering it to an
  unlisted game. The log names each context's provider.
- **The game's inputs:** the colour may already be tone-mapped, the vectors dilated or in an unexpected space,
  the game's jitter still on (double jitter): all visible in the probe's data before wiring.
- **Per-eye history in the game's own passes:** FSR's history is per eye, the game's other temporal effects must
  be too, or one eye's ghosts reach the other.
- **Swapped DLLs:** a third-party DLL may lack a provider, refuse two contexts or crash: a refused context is
  logged and FSR turns off (the game keeps its own TAA); a crash is the swapped DLL's, so the guide says how to go back.

## In the stereo path (2026-12-22, feat/int-fsr)

**Why.** The owner, in the headset: "very pixelated". Measured: the game draws 2560 x 1440 (3840 x 2160 with
the render-size switch), one symmetric 16:9 frustum for both eyes. With `fit cover` it covers about 137 x 110
degrees, so the centre gets about 8.8 game pixels per degree where the Quest 3 shows about 21; each eye only
sees about 94 x 99 degrees of it, and the compositor stretched the rest with its own (bilinear) filter.

**What runs now** (behind `rubiconvr_upscale.txt` next to the game; no file or `off`: nothing changes):

1. **Each eye keeps only its own view of the image** (`crop on`, `margin 5`): the part of the game's image
   inside that eye's headset view, widened by the margin on every side (for the compositor's reprojection
   when the head turns), snapped outward to whole pixels. The layer is told exactly that part's angles, with
   the image's own pose: nothing moves or stretches, the rest is simply not sent. Quest 3, fit cover, 2560 x
   1440: the left eye keeps about 1118 x 1207 pixels (margin 0) or 1345 x 1300 (margin 5).
2. **It is drawn at the headset's pixels per degree**: the per-eye size (the runtime's recommended size x
   launcher.ini's scale, or `out WxH`) spans the eye's whole view, so the kept part gets that density: about
   2690 x 2880 at margin 0, 3237 x 3102 at margin 5 (x2.4). Never fewer pixels than the kept part has (EASU
   is no downscaler: 4K with `fit width` is denser than the headset, so it is drawn 1:1 and only sharpened),
   at most 16384 a side, both
   eyes at the larger size, and a size within 1% of the swapchains' keeps theirs (no remake for a last-bit
   wobble in a field of view).
3. **The upscale itself, per eye, on the XR queue** (high priority, `D3D12_COMMAND_QUEUE_PRIORITY_HIGH`),
   in `src/xr/XrStereo.cpp` Frame where the pair used to be copied (`RecordCopy`, still the path when off):
   - `spatial` (the default word): **EASU** (FSR 1's edge-adaptive upscaler) into a 10-bit intermediate
     (half floats for a float image), then **RCAS** (FSR 1's sharpening) straight into the swapchain image;
     with `sharpness 0`, EASU straight in. Our own HLSL (`src/upscale/SpatialShaders.h`) after AMD's FSR 1
     (MIT), compiled at start by the system's `d3dcompiler_47.dll`.
   - `fsr`: **the FidelityFX API DLL's upscaler** (`EyeUpscaler`, two contexts, the FSR 4 provider when AMD's
     driver offers it): the kept part copied out, upscaled into the intermediate (FSR's own RCAS for the
     sharpness), copied into the swapchain image. AMD's signed `amd_fidelityfx_dx12.dll` beside the mod, or the
     file named by `dll`: swappable as design 5d says; we never modify, ship modified or compile in AMD's DLL.
   The swapchain images are written through their own (_SRGB) view; the shaders decode first, so the stored
   bytes are the image's own encoding, as the copy left them.
4. **The log**: the settings when read (and each time the file changes: it is looked at once a second); each
   eye's plan when it changes ("upscale: the left eye keeps ... drawn at ... covering ... deg"); and once a
   second while it runs:
   `upscale: per second: spatial (EASU + RCAS, sharpness 0.50); 45.0 pairs; in 1345x1300 of 2560x1440 -> out
   3237x3102 per eye (x2.41); GPU ms per eye: left 0.350 avg 0.410 max, right ...` (GPU timestamps around each
   eye's whole work on the XR queue).

The headset's frame rate is never lowered or capped, and there is no dynamic resolution: the upscale runs only
when a new pair comes, on the XR queue, at a fixed size.

### The gap: why FSR is single-frame here

The images the stereo path gets are the game's **finished frames** (each Present's back buffer, copied per eye:
`src/xr/GameEyeSource.cpp`), tone-mapped, after the game's own TAA. There is no depth and no motion vectors
for them, and the right eye is our replay of the left's command lists with patched constants: its own depth
exists only inside the replay, and its motion vectors would point at the left eye's last frame (5b item 2).
A temporal upscaler fed that would smear. So:
- `spatial` is the first step (what FSR 1 was made for: a finished, perceptual image);
- `fsr` runs FSR 3.1/4 on its **single-frame path**: every dispatch resets the history, zero vectors, no jitter,
  a zeroed depth (`FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE` and the sRGB dispatch flag for 8/10-bit images), auto
  exposure on (FSR 4.1.2 refuses every dispatch, code 6, with neither auto exposure nor an exposure texture: found
  offline 2026-12-22; a refused eye is drawn by EASU instead and `spatial` takes over, logged). It
  exists to wire the swappable DLL into the real frame and to compare against EASU in the headset; it is not
  FSR's temporal quality.
- **The temporal path** (built 2026-12-23, off by default: [EYE-TEMPORAL.md](EYE-TEMPORAL.md)) needs, per eye: the scene's colour before the game's TAA, the depth (D32_FLOAT_S8X24,
  reversed-Z), the motion vectors (each eye's against its own last frame), our jitter in each eye's projection
  with the game's own jitter off, and a history per eye in the game's temporal passes. That is "Where it goes
  in native stereo", way 1 (in place of `TempAA.ppo`), above, and waits for the replay to hand those over.
- **Where those come in** (2026-12-23): `src/upscale/EyeTemporal.h`, for `fsr` and `dlss` alike ([EYE-TEMPORAL.md](EYE-TEMPORAL.md)). A pair that comes
  without them is drawn as described here.

### What draws

One line in `rubiconvr.log`, whenever what draws has changed for half a second or more; the launcher shows the last one:

    upscaling: standard draws
    upscaling: fsr draws, FSR 4.1.2, Quality
    upscaling: dlss draws, DLAA
    upscaling: standard draws, not dlss: the graphics card is not NVIDIA's (vendor 0x1002)
    upscaling: fsr draws, FSR 4.1.2, Quality, each picture by itself: the game's depth did not come with the images (`temporal probe` says why)

After `upscaling: ` always one of `standard draws`, `fsr draws`, `dlss draws`; then the version and the mode; after the first `: ` of the rest the reason, only
when it is not what was chosen. `standard` is `spatial`. The modes are Native, DLAA, Quality, Balanced and Performance.

| What is chosen | A pair with both eyes' depth, lens and camera | A pair without | Cannot run |
|---|---|---|---|
| `spatial` | edges, EASU, RCAS | the same | the image as it is |
| `fsr` | FSR with each eye's own history, the raw image | FSR by itself, from smoothed edges | `spatial` |
| `dlss` | DLSS with each eye's own history, the raw image, then RCAS | `spatial` | `spatial` |

### The switch file: `rubiconvr_upscale.txt` (next to the game)

One setting a line, `#` comments; read at start, then again whenever it changes. Wrong lines are logged and
change nothing.

| Line | Meaning | Default |
|---|---|---|
| `off` / `spatial` / `fsr` / `dlss` | The mode (the last one wins). `fsr` may be chosen while the game runs: AMD's file is loaded then, on a thread of its own. `dlss` needs the word at the start. Without their file both run `spatial` ([DLSS.md](DLSS.md)) | `off` |
| `fsr_mode auto` / `native` / `quality` / `balanced` / `performance` | With `fsr`: the picture is drawn at most 1, 1.5, 1.7 or 2 times as large as the part the eye keeps, never larger than the headset asks for; `auto`: as large as that is | `auto` |
| `dlaa` | `dlss` with `dlss_mode dlaa`, in one word | |
| `sharpness <0..1>` | RCAS after the upscale; 0 none, 1 the most (stops = 2 - 2 x sharpness, as FSR's API) | 0.5 |
| `history_sharpness <0..1>` | The same, for a picture that `fsr` or `dlss` put together with its history: it has its fine detail already, and full sharpening spoils it | half of `sharpness` |
| `out <w>x<h>` / `out headset` | The size the eye's whole view is drawn at | the headset's per-eye size |
| `crop on` / `crop off` | Keep only the eye's own view (off: the whole image at the headset's density, about 6200 x 3450 for fit cover) | on |
| `margin <0..30>` | Degrees kept around the eye's view, each side | 5 |
| `dll <file.dll>` | `fsr` loads this FidelityFX-API DLL from beside the mod instead of AMD's (at start) | AMD's |
| `edges smaa [<0.02..0.5>]` / `edges off` | Each eye's edges smoothed before the upscale, with `spatial`, and for a picture that `fsr` draws by itself; never for one that goes in with its history ("Smooth edges" below); the number: the smallest step between two pixels that counts as an edge (0.05) | off |
| `calm <0..1>` | With `spatial`: RCAS sharpens strong edges (thin bright lines) less ("The shimmer" below) | 0 |
| `soften <0..1>` | With `spatial`: lines one pixel thin are softened before the upscale | 0 |
| `steady <0..0.95>` | With `spatial`: each eye's image is mixed with its own last ones, turned with the camera | 0 |
| `far <10..1000>` | `steady`: metres; while the camera travels, nearer things keep no history | 100 |
| `depth probe` | Logs what the game does with the scene's depth target (read-only; "Each eye's depth" below) | off |
| `temporal on` / `temporal off` | 🧪 With `fsr` and `dlss`: each eye's own history, from its depth and its own motion vectors ([EYE-TEMPORAL.md](EYE-TEMPORAL.md)) | on with these two |
| `jitter on` / `jitter off` | 🧪 With a history, and the game's Antialiasing DISABLE: the camera moved by a part of a pixel each frame | off |
| `mask on` / `mask off` | 🧪 With a history: marks what has no vector that fits (FSR 4 and DLSS do not use it) | off |
| `temporal probe` | Logs what a frame of the game does, once a second (read-only) | off |
| `dlss_mode`, `dlss_preset`, `dlss_single`, `dlss_flip` | With `dlss`: [DLSS.md](DLSS.md) | `auto`, `K`, `off`, `none` |

### Offline results (2026-12-22)

- `stereo_upscale_math_selftest`: the file's words and errors; the Quest 3 plans (fit cover at 2560 x 1440:
  1118 x 1207 kept, drawn at the headset's 2688 x 2880 within the snap, angles mapping back onto the kept pixels
  exactly; the right eye the left's mirror; the margin; crop off; 4K fit width drawn 1:1); refusals; the held
  size; RCAS's sharpness; the constants (the output's centre samples the kept part's centre).
- `spatial_pass_selftest`, on WARP with the D3D12 debug layer: the shaders compile; a flat colour comes out the
  same bytes through EASU, RCAS and an _SRGB view; a step edge stays inside its colours and never turns back
  under EASU, RCAS sharpens it (50..200 to 41..210); only the kept part is drawn; BGRA keeps red red; a float
  image keeps 2.5; no debug-layer error.
- `fsr_dispatch_selftest`, on the RX 9070 XT with AMD's DLL (SDK 1.1.4) and the debug layer, now also the stereo
  path's shape: two FSR 4.1.2 contexts at 3237 x 3102 from up to 1345 x 1300, RGBA8 non-linear colour, a zeroed
  R32 depth, zeroed vectors, a reset every frame, a 10-bit output: code 0 for every dispatch, each eye's flat colour
  back within 0.2% (0.250 0.501 0.751 for 0.251 0.502 0.753), no runtime or debug-layer error. Without auto
  exposure the same dispatches were refused (code 6) at every size tried: hence auto exposure on.
- Not run: the game, the headset.

### Live test (the owner's recipe)

1. Next to the game, `rubiconvr_upscale.txt` with one line: `spatial`. Start from the launcher with native stereo
   as usual. The log shows "upscale: rubiconvr_upscale.txt: spatial ...", "the spatial shaders ... compiled",
   "upscale: ready on the headset's queue", then the two plan lines and the per-second line.
2. In the headset: sharper edges and text than before; the view no wider or narrower; the image steady when
   turning the head (black wedges at the far edges only on very fast turns: raise `margin`).
3. Live, without restarting: `sharpness 0` / `sharpness 1` (RCAS off / most), `margin 0`, `crop off` (the whole
   image: heavier, for comparison), `off` (back to the old copy). Each save shows in the log within a second.
4. `fsr`: put `fsr` in the file **before** starting the game (the DLL is loaded at start; AMD's
   `amd_fidelityfx_dx12.dll` must be beside `rubiconvr.asi`). The first `fsr` pair makes the two contexts on
   the XR thread (a one-time pause, as when any size changes). The log names each context's provider (4.1.2 is
   FSR 4). Compare with `spatial` live.
5. Note from the per-second line the GPU ms per eye, and from "xr stereo: per second" that the pairs and layers
   per second did not drop.

## The shimmer (2026-12-22, feat/flicker-shimmer)

**Not built, not run, not tried in the headset yet.** Written while the PC was held for the owner's test; the figures
its self-tests print do not exist yet.

**What it is.** The owner's flicker report has several causes; this is only the one of fine detail: thin lines (the
test arena's blue floor grid is the worst) crawl and blink when the view turns. From the code, not measured: the
game's TAA is off in native stereo (so we thought: its file said OFF, which the game takes for HIGH, see "Smooth edges"), so each image is one sample a pixel and a line thinner than a pixel is drawn as
dashes that jump as it moves; the kept part (2082 x 1440 in run61's log, drawn at 3151 x 2161) is then drawn 1.5 times
larger, so a dash is a bright block; and RCAS (at `sharpness 1` in run61) raises its contrast. Nothing afterwards averages over time.

### What was built

All with `spatial` only, all 0 by default, all read live. At 0 the passes, their inputs and the picture are as before
(the shader has one more constant, 0, and a branch on it).

| Word | What it does | What it cannot do |
|---|---|---|
| `calm` | In RCAS: where the five pixels differ much, the sharpening is reduced (by all of it at 1 from half the range) | It only stops making the shimmer worse. No extra pass or texture |
| `soften` | Before EASU: a pixel brighter (or darker) than both its neighbours across is part of a thin line or of a gap in one, and goes towards the 3x3 average. Edges between areas stay | Thin lines get dimmer, up to half at 1. A dash longer than a pixel's gap stays a dash |
| `steady` | A history per eye before EASU: the last result, turned to where each pixel was, limited to the new image's colours round the pixel, mixed in with this share (0.85: about the last 6 images) | See "Honest limits" |

`src/upscale/CalmMath.h` (the maths, and the shader's steps in C++), `CalmShaders.h`, `CalmPass.*`; wired in
`StereoUpscale.cpp`. `soften` and `steady` are one pass over the kept part into a half-float texture; EASU then reads that.
Two such textures per eye, made only when a word asks for them: about 25 MB each at run61's size (100 MB in all).

**Whose camera.** The history is turned by the camera the image was drawn from, the game's (mech) and the head's
together. `Tag::world` (`src/xr/AerTag.h`, from `CamWrite.cpp` NoteNative) is the CSCamera matrix written for that very
frame and travels with its image (`GameEyeSource.cpp`, each slot's tag); the pair is matched by the tag's frame, and a frame
whose constants showed another camera is withheld (docs/CAMERA-GUARD.md). `EyeImage::camera` now carries it out, the
right eye's moved by the tag's `shift` along its right axis. A frame without a native tag has no camera: no history.
A frame the guard could not judge ("unknown") is still shown, so its camera is taken on trust.

**Turning is exact, travel is not.** A turn moves a pixel the same whatever its distance. Travel moves it by travel /
distance, and there is no depth, so nothing is shifted for travel. Instead the pass works out, per pixel, how far a thing
`far` metres away would have shifted, and lowers the history's share from half a pixel, to none at one and a half. So:
standing and turning: full. Boosting straight ahead: full in the middle of the view, less to the sides. Boosting sideways at
1 m a frame: 1.6 pixels at 100 m, so no history at all: today's picture.

**A new start** (counted by reason in the log): no last image, no camera, another image size or format, no image for
250 ms, more than 25 m or 60 degrees between two images. The kept part's corner may move by a pixel; that is in the maths.

**Honest limits.**
- The limit to the new image's colours looks 3 pixels along and across. Where a thin line's gap is longer, the
  new image shows only floor there, so the line's history is thrown away and that part of the shimmer stays.
- Things nearer than `far` while moving, enemies, the AC's own arms (they move against the camera) are looked up in the
  wrong place. The colour limit hides most of it; on busy ground some smear is likely. It needs the headset.
- Near the picture's border a turn brings in new pixels, which start fresh.

### Each eye's depth: not taken, and why

With depth, `steady` could follow travel too. Nothing keeps a depth today. The right eye's lists draw into the same
targets as the left's, so after the replay the texture should hold the right eye's; two copies a frame would be needed,
beside the colour copies (the left's before the replay is submitted, the right's after), each 2560 x 1440
D32_FLOAT_S8X24. Two things must be known first, and the source and the old probe logs (run6, 10, 13, 18) do not say:

1. **Its state at the end of the frame.** A barrier from the wrong state can remove the device. No log holds it.
2. **Whether it is still the scene's.** After the scene, the HUD's passes bind a depth of the same size and format again
   (run6, burst 4: the scene in lists 40-42, then lists 43, 44 and 47). The logs give size and format, not which texture.

So no copy was written. `depth probe` answers both without touching the GPU (`src/render/DepthProbe.*`,
`src/nstereo/DepthTrace.h`; four lines in `NsReplay.cpp`): once a second, each depth texture of the screen's size, the
first and last list that bound it, and the state its first transition came from and its last left it in. It does not
show whether a pass writes the depth or clears it, and it does not look at lists the right eye skips (it logs how many).

### The log

- `upscale: calmer lines: calm 0.50, soften 0.00, steady 0.85 (the travel judged at 100 m)` when the file is read.
- `upscale: per second: spatial (EASU + RCAS, sharpness 1.00, calm 0.50); ...`: its GPU ms per eye include the new pass.
- `upscale: calmer lines: per second: ... history in 88 of 90 eye images; new starts: 0 first, ...; the camera between two
  images: turned ... deg, travelled ... m; GPU ms per eye ...`, only with `soften` or `steady`. History in none of them:
  the reasons say why.
- `upscale: depth probe: ...`, with `depth probe`.

### To run when the PC is free

1. The build, the format check, then `stereo_upscale_math_selftest`, `calm_selftest`, `spatial_pass_selftest`,
   `depth_trace_selftest`. `calm_selftest` prints the flicker and ghosting figures on a made-up floor of thin lines, for
   each word; its limits were set before any run, so a failure there may be the limit or the pass. Put the figures here.
2. `python -I tools/shimmer_measure.py D:\RubiconVR-recordings\run61\run61.mp4 --from 2.5 --to 5 --from 9 --to 41 --sheet
   sheet.png`: look at the sheet, give the arms to `--exclude`, run it again. That is today's figure. The script stops by itself
   while a VR game runs or the PC is held.

### In the headset

Native stereo and `spatial` as usual, in the test arena, looking at the floor grid. One change at a time; each save works
within a second.

1. No new words: stand and turn the head slowly, then turn the AC with the stick, then boost ahead and sideways.
2. `sharpness 0.5` instead of 1, no new words: how much of it is the sharpening.
3. `sharpness 1` and `calm 1`: the lines calmer, small text and panels as sharp as before?
4. `calm 0`, `soften 0.5`: calmer; are the lines too dim?
5. `soften 0`, `steady 0.85`: turning head and AC should be clearly calmer. Look for smears behind the AC's arms, enemies
   and shots, on the ground while boosting, and at the picture's sides on a fast turn. If it smears: `steady 0.7`, `far 200`.
6. The best of them together. Read the GPU ms per eye, and check that pairs and layers a second did not drop.
7. Once, for a minute in a mission: `depth probe`, without `skiplists`; keep the log.

## Smooth edges (2026-12-23, feat/edge-aa)

**Built and self-tested, measured on made-up and on recorded pictures. Not tried in the headset yet, and off as we ship it.**

**Why.** AMD made FSR 1 (`spatial`) for images that are smooth already; on a raw one EASU and RCAS draw the stairs larger and harder. Whether ours
are smooth is the game's setting `Antialiasing`:

- **HIGH**, as we ship it (every run since run80): the game's TAA. `OFF` is HIGH too: the game does not know the word. It mixes each image with its last ones. We draw the right eye with the left's lists, on one history
  for both, so each eye may get some of the other's picture [from the code, not seen].
- **DISABLE** (runs 78 and 79): nothing smooths the edges. The owner after run79: "too jagged".

`edges smaa` works on the one image it is given: nothing of the last frame, nothing of the other eye. It is SMAA 1x (Jimenez and others, 2012; MIT), the
authors' reference shader, unchanged (`third_party/smaa/PROVENANCE.md`). Not FXAA: that blurs small text. Not CMAA2: compute shaders with
buffers of their own, more to get right.

### How it runs

`src/upscale/EdgesPass.*` (GPU), `EdgesMath.h` (the area, the constants), `EdgesShaders.h` (our lines before and after the reference); three
full-screen passes before everything else, for `spatial` and `fsr` alike:

1. **Edges**, by colour, not by brightness: the test arena's blue lines have little of it. From a step of 0.05 (SMAA's "ultra"), because the game is
   dark; the search is that of "high", 32 pixels each way.
2. **Weights**: how much each pixel takes from its neighbour, from the shape of its edge (the reference and its two tables).
3. **Blending**, written again after the reference's: it mixes light, not code values, and our images have no _SRGB view to do that. A pixel without an
   edge goes through as it was. A half-float image is light already; its edges are looked for in its square root.

- **No seam.** The passes work on the kept part and 40 real pixels round it, and the next pass reads the kept part out of that.
- **Its textures** (about 32 MB at 2122 x 1440, one set for both eyes) are made when the word first asks for them.
- **If anything fails**, the image goes its old way and the log says so once, until the file changes.
- **Text.** The HUD is a layer of its own and never comes here. Letters in the world keep 95 to 97% of their contrast; straight strokes stay as they are, slanted
  ones get smoother.
- **It is not for the temporal FSR or DLSS to come:** those want the raw, jittered image. There the word must do nothing.

### What it does, in figures

`edge_tune scene` (tools/edge_tune.cpp, RX 9070 XT): a made-up scene through the mod's own passes, as large as in the headset, against 36 samples a pixel.
Errors of 255. HIGH is **a stand-in** for the game's TAA (two jitter positions, 90% history that follows the camera): a guess at its look.

| While turning 1.5 pixels an image | Stairs | Their flicker | Halo | Thin lines' flicker | Letters' contrast |
|---|---|---|---|---|---|
| DISABLE, `sharpness 1` | 14.1 | 10.0 | 3.3 | 22.8 | 1.00 |
| DISABLE, `sharpness 0.7` | 12.8 | 8.5 | 1.5 | 22.1 | 0.98 |
| DISABLE, `edges smaa`, `sharpness 1` | 9.1 | 6.9 | 2.4 | 20.8 | 0.97 |
| **DISABLE, `edges smaa`, `sharpness 0.7`** | **8.2** | **5.8** | **1.0** | **20.5** | **0.95** |
| ... and `steady 0.5` | 10.7 | 5.4 | 0.6 | 17.4 | 0.90 |
| HIGH, `sharpness 1` (as we ship it) | 10.1 | 7.9 | 0.5 | 19.0 | 0.78 |
| HIGH, `sharpness 0.7` | 10.4 | 8.4 | 0.1 | 19.3 | 0.74 |
| HIGH, `edges smaa`, `sharpness 1` | 10.4 | 8.3 | 0.5 | 20.2 | 0.75 |
| HIGH, `edges smaa`, `sharpness 0.7` | 10.7 | 8.8 | 0.1 | 20.4 | 0.72 |

- **Without the game's TAA** it takes 42% off the stairs and off their flicker, together with `sharpness 0.7`. Turning fast and boosting ahead give the same;
  boosting sideways it is a third off the flicker.
- **On top of the game's TAA it gains nothing**, and `sharpness 1` is right there: the picture is soft. A real eye image taken with HIGH shows the
  same: hardly a difference.
- **What it cannot do:** a line thinner than a pixel stays a row of dashes, since there is nothing between them to follow. The TAA joins them (with the head
  nearly still the thin lines flicker 6.7 with HIGH, 10.0 with DISABLE and `edges smaa`). `steady 0.5` brings that to 7.8, but leaves a trace at what moves with the
  camera, the AC's arms: that is the rise in "Stairs" above.
- `calm` does what a lower `sharpness` does. `soften` dims the letters more (0.90) than it calms the lines (4%).

**What it costs**, alone on the RX 9070 XT, for one eye, 2082 x 1440 drawn at 3151 x 2179: 0.08 to 0.10 ms, on top of 0.25 ms for EASU and RCAS; `steady` another
0.08. While the game runs everything there takes two to three times as long. On a card with a quarter of the speed expect about 0.4 ms an eye [reckoned,
not measured].

### Tests

- `edges_pass_selftest` (WARP, debug layer): flat colours, straight edges and straight thin lines stay as they are; slanted edges come less than half
  as far from the true edge, nothing changes away from them; light is mixed; the kept part is what it is in the whole image, to its border; the four image formats.
- `eye_upscale_selftest`: the whole path (`StereoUpscale.cpp`) with a switch file changed while it runs. Without the word and with `edges off`: byte for byte EASU and RCAS as
  before. `--gpu` with AMD's DLL beside it: `fsr` on the PC's own GPU (FSR 4.1.2 on the RX 9070 XT, no refusal).
- `stereo_upscale_math_selftest`, `launcher_settings_selftest`: the word, the area, the launcher's **Edges**.

### The log

- `upscale: edges: smaa, from a step of 0.050 between two pixels`: the word was read.
- `upscale: edges: smaa runs on each eye's image, 2122x1440 of 2560x1440, before the upscale`: it runs.
- `upscale: per second: ...; of that edges (smaa 0.050) 0.100 avg 0.200 max`: its GPU ms for one eye, part of the figures before it.

### In the headset

`gamesetting Antialiasing` is set at the start of the game, the rest works within a second of saving. In the AC test; first with DISABLE, then with HIGH:

1. `spatial`, `sharpness 1`: the edges of your AC's arms and of the pillars, the floor's lines, the ceiling's grid. Stand, then turn slowly.
2. Add `edges smaa`: the stairs on the arms and pillars should be gone, the far floor lines much as before.
3. `sharpness 0.7`: calmer edges, no bright rim. Are small letters still crisp?
4. Add `steady 0.5`: calmer thin lines. Look for a trace behind the arms while you turn.
