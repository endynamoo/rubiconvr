# Frame generation and upscaling for Armored Core VI in VR: research (2026-12-21)

The owner, 2026-12-21: "I set everything to maximum, and I set the ray tracing to maximum, so we can get
an idea of what the actual cost of the native stereo is on our system. If we have to tune anything down,
let's tune down ray tracing, and then let's do some research on how to get some sort of frame generation
hook in, if there isn't one already present or hookable. Since we have the FSR already built in the game,
that means that it's hookable, and we can replace it with something with an MIT license like AMDNR or the
other open source project that does neural rendering, where they just use DLLs to override what's already
there."

Tags as in [NATIVE-STEREO-RESEARCH.md](NATIVE-STEREO-RESEARCH.md): **[static]** our read-only string scan
of `armoredcore6.exe` (Python `-I`, game not run), **[public]** a linked public source in our words,
**[Genkō]** Genkō's docs (MIT, same author: `docs/UPSCALE.md`, `docs/NATIVE-STEREO.md`,
`docs/HEADSET-RESOLUTION.md`), **[guess]** inferred, to measure. Other mods' code was not read: only their
READMEs and licence files.

---

## 0. The short answer

1. **AC6 has no FSR, DLSS or XeSS, and no frame generation.** FSR was in Ghost of Tsushima (Genkō), not
   here. No patch added one. So there is nothing to "override with a DLL": every DLL-swap tool needs the
   game to already call an upscaler. **We bring FSR ourselves** (DESIGN 5d), fed by the game's own TAA
   motion vectors and depth.
2. **Ray tracing in AC6 is garage-only.** "Ray tracing to maximum" costs nothing in missions; turning it
   down only helps in the garage. In missions the first real lever is render size.
3. **Frame generation in VR, ranked:** (a) none until native stereo + FSR per eye hit 90 pairs/s or show
   they can't; (b) the mod's own AMD frame generation **per eye, without AMD's swap chain**, shown through
   our OpenXR loop (Genkō's `fsr_framegen` / `game_fg` path, the only one already made to work in a
   headset); (c) the runtime's own synthesis (Virtual Desktop SSW) as the player's choice, not ours;
   never (d) driver or DLL-override frame generation (AFMF, OptiScaler, ANR), which act on the desktop
   window, not the headset.

---

## 1. What the game has

### Upscalers and frame generation: none [static] + [public]

String scan of `armoredcore6.exe` (111 MB, ASCII and UTF-16, 2026-12-21; confirms RE-NOTES 4):

| Search | Hits | What they are |
|---|---|---|
| `FidelityFX`, `amd_fidelityfx`, `nvngx`, `XeSS`, `libxess`, `Streamline`, `sl.interposer` | 0 | no AMD, NVIDIA or Intel upscaler, no Streamline |
| `FSR` | 97 / 5 | all `FSRMI_*` / `FSRMI Registry Failed…` (an internal module) and one `uebFSR` fragment; **not** AMD FSR |
| `ffx` | 26 / 292 | FromSoftware's own effects (`.ffxbnd`, `FFXID`, `GXFfx…`, `fFxaaAlpha`), not FidelityFX |
| `DLSS` | 1 | `DLssre`, random bytes |
| `FrameGen` | 0 / 1 | `FrameGenerateValue : %.2f`, a debug print of unknown meaning [guess: not interpolation; no API behind it] |
| `AntiLag`, `Reflex` | 0 | no latency SDKs; `nvapi64.dll` is loaded for NvAPI Direct (driver queries) |

The game folder ships `amd_ags_x64.dll`: AMD GPU Services (driver/GPU queries), not FidelityFX.

Public sources agree: TechPowerUp lists no support for DLSS, FSR or XeSS
([TechPowerUp review](https://techpowerup.com/review/armored-core-vi-fires-of-rubicon-benchmark-test-performance-analysis/));
PC Gamer's review notes the game lacks "DLSS or FSR upscaling support"
([PC Gamer](https://www.pcgamer.com/uk/armored-core-6-fires-of-rubicon-review/)); DSOGaming called the
missing upscalers "a bummer" ([DSOGaming](https://www.dsogaming.com/pc-performance-analyses/armored-core-6-pc-performance-analysis/)).
Patch notes 1.02 to 1.09 / 1.08.1 cover balance, fixes and matchmaking; none adds an upscaler or frame
generation ([Bandai Namco 1.09](https://www.bandainamcoent.com/news/armored-core-vi-fires-of-rubicon-patch-notes-v-1-09),
[1.07](https://bandainamcoent.com/news/armored-core-vi-fires-of-rubicon-patch-notes-v-1-07),
[1.05](https://www.bandainamcoent.com/en/news/armored-core-vi-fires-of-rubicon-patch-notes-v-1-05)).
PCGamingWiki's page refused automated reads (HTTP 403); its upscaler row was not checked.

### Its own TAA upscale and a hidden dynamic resolution [static]

No render-scale slider is described publicly (none found in settings guides). The exe has the machinery:
`Enabled TempAA Upscale`, `UpScale Quality`, `Allow HQ UpScale` / `Force HQ UpScale`, `Resolution Scaling
Config`, `Dynamic Resolution` / `Dynamic Resolution Enabled`, `Performance.IsEnableDynamicResolution`,
`MinResolutionChangePeriod`, `ResolutionDivider`, `ToneMapDynamicResolutionVS`. So the TAA can render
below output size and upscale [static]; [guess] it serves the console modes' dynamic resolution. With
`DilateMotionVector`, `StencilAndMotionVectorPreprocess` and two history buffers
(NATIVE-STEREO-RESEARCH 2, 4), that is everything a temporal upscaler and AMD's frame generation take as
input. Two levers follow: the game's window/render size (what Genkō sets per eye), and possibly this
internal scale (a data value, to find live; prior work saw the main pass's viewport change inside a
fixed target).

### Ray tracing: garage only [public] + [static]

- Notebookcheck: "Ray tracing quality, which only applies to the mech garage, is the only thing
  unaffected by the quality presets"
  ([Notebookcheck](https://www.notebookcheck.net/Armored-Core-6-Fires-of-Rubicon-tech-review-Laptop-and-desktop-benchmarks.746725.0.html)).
- Back2Gaming: ray tracing "only in the garage scenes … not available in any combat or test mode"
  ([Back2Gaming](https://www.back2gaming.com/review/armored-core-vi-fires-of-rubicon-pc-performance-review/));
  TechPowerUp says the same; TechSpot's headline: "no ray tracing during missions"
  ([TechSpot](https://www.techspot.com/community/topics/armored-core-vi-has-relatively-light-system-requirements-but-no-ray-tracing-during-missions.281802)).
- The exe: `GraphicsConfig_RaytracingQuality`, `Game.Raytracing.IsRaytracingGarageOnly`, `<Raytracing
  Garage Only`, and passes `RayTracing AO …`, `RayTracing DirLightShadow …`, `raytracing_usage_reflect`
  (ambient occlusion, sun shadows, reflections, each with a denoiser).
- [guess] `IsRaytracingGarageOnly` is a config value; flipping it might light RT in missions. Not
  proposed: it would add cost exactly where native stereo needs headroom.

**What this means for the owner's test:** RT max shows its cost only in the garage. Mission frame times
with RT max equal those with RT off. The garage (small, static scene) is where to try RT off first if it
drops frames.

---

## 2. The DLL-override tools the owner means

"AMDNR" is the old project's name for AMD's FidelityFX SDK 2.x ML features (PRIOR-WORK: `docs/AMD_NR.md`);
"the other open source project that does neural rendering" is most likely **ANR** (Apex Neural Rendering),
which Genkō looked at (HEADSET-RESOLUTION 3). All of these act on a game that already calls an upscaler or
frame generation. AC6 calls none, so none can hook it as is.

| Tool | What it does (from its README / vendor) | Needs from the game | Licence (checked) | Use from an MIT mod |
|---|---|---|---|---|
| **OptiScaler** | Middleware "between a game and its upscaler": intercepts the game's upscaler calls and redirects to a chosen backend; OptiFG is an "experimental way of adding FG to games without native Frame Generation" (DX12 only); HUD ghosting needs its HUDfix; "Do not use this mod with online games" ([README](https://github.com/optiscaler/OptiScaler)) | DLSS2+ / FSR2+ / XeSS in the game; the README does not say where OptiFG gets depth and vectors | **GPL-3.0** (LICENSE file: "GNU GENERAL PUBLIC LICENSE Version 3") | Not linkable or bundled; at most a separate install the player chooses. No VR statement |
| **dlssg-to-fsr3** (Nukem) | "drop-in mod/replacement for games utilizing Nvidia's DLSS-G Frame Generation", runs FSR 3 FG instead; loaded as `version.dll` / `winhttp.dll` / `dbghelp.dll` or a modified `nvngx.dll` ([README](https://github.com/Nukem9/dlssg-to-fsr3)) | DLSS-G in the game | **GPL-3.0** | Not usable (AC6 has no DLSS-G) |
| **ANR** (Apex Compute) | "ANR FG: frame generation. In beta"; SR and RR "Beta soon"; installed through OptiScaler; "Source code: coming soon" ([README](https://github.com/apex-compute/ANR)) | The game's frame-generation option (NVIDIA's) | **None**: no LICENSE file, GitHub API licence null (2026-12-21) | **Cannot ship or copy** (as Genkō concluded) |
| **AMD driver FSR 4 override** (Adrenalin 25.9.1+) | Swaps a game's signed FSR 3.1 DLL for FSR 4 on RDNA 4, DX12 only ([Tom's Hardware](https://www.tomshardware.com/pc-components/gpu-drivers/amd-expands-fsr-4-with-drop-in-support-for-85-games-with-latest-radeon-driver-update-but-you-still-need-an-rdna-4-gpu), [TechRadar](https://www.techradar.com/computing/gpu/amds-fsr-4-upscaling-tech-gives-even-more-pc-games-a-free-image-quality-upgrade-but-you-still-need-a-modern-gpu)) | A signed FSR 3.1 DLL | AMD driver | Applies to **our** FSR if we load AMD's signed DLL; Genkō's log: upscaler upgraded to 4.1.2, frame generation **not** (stayed 3.1, provider 1.1.3) |
| **AMD Fluid Motion Frames (AFMF 2)** | Driver-level interpolation "for all PC games", no integration; RX 6000/7000+; turns on Anti-Lag ([PC Gamer](https://www.pcgamer.com/hardware/graphics-cards/amd-introduces-a-beta-preview-of-fluid-motion-frames-2-with-ai-optimized-enhancements-for-improved-quality-lower-latency-and-better-performance), [Trusted Reviews](https://www.trustedreviews.com/explainer/what-is-amd-fluid-motion-frames-4420405)) | Nothing; works on the window's presents | AMD driver | [guess] Interpolates the desktop mirror only: the headset's images go through OpenXR, not the window. Keep it **off** for VR (it would also pace the game's presents) |

**Licence rule for us** (MIT project): MIT/BSD/Apache code may be compiled in with its notice; AMD's
binary-licence DLLs may ship beside ours with AMD's notice (DESIGN 5d); GPL-3.0 code may not be linked into
or bundled with `rubiconvr.asi` without making the mod GPL [public: GPL-3.0 text]; no-licence projects
(ANR) give no rights at all. So: AMD's SDK yes; OptiScaler, dlssg-to-fsr3, ANR no.

---

## 3. Frame generation options for VR

The common VR problem: AMD's frame generation is built for one window. Its frame-generation swap chain
"can be used as a replacement of the API's swapchain", runs two extra threads, paces presents with a busy
wait, and shows the made frame and then the real one; it advises "the rendered frame rate is slightly below
half the desired output frame rate"
([AMD, FG swap chain](https://gpuopen.com/manuals/fidelityfx_sdk2/techniques/frame-interpolation-swap-chain/)).
In VR the **OpenXR runtime owns presentation**: the headset's timing comes from `xrWaitFrame`, and every
image must carry the head pose it was rendered for. A made frame must therefore be (1) per eye, (2) given
the pose halfway between its two real images, and (3) submitted by our XR loop in a free headset frame.
AMD's swap chain does none of that; AMD's docs never mention VR, stereo or OpenXR.

### 3a. FSR 3.1 frame generation (FidelityFX SDK 1.1.x, MIT source)

- **Licence:** MIT (`LICENSE.txt` at tag v1.1.4: "Permission is hereby granted, free of charge…").
  Compiled in, or AMD's signed DLL loaded (then the driver may upgrade it).
- **Hardware:** any DX12 GPU.
- **Inputs** ([AMD, FG API](https://gpuopen.com/manuals/fsr_sdk/techniques/frame-interpolation-api/)):
  depth and motion vectors (as for the upscaler), camera position/up/right/forward ("It is required to
  specify cameraPosition, cameraUp, cameraRight and cameraForward"), the final colour at display size;
  optional HUD-less colour and a distortion field. FSR 3.0 tied frame generation to FSR's own upscaler;
  3.1 decoupled it so it can follow other upscalers
  ([AMD at GDC 2024](https://community.amd.com/t5/gaming/amd-fsr-3-1-announced-at-gdc-2024-fsr-3-available-and-upcoming/ba-p/674027)).
  A base of about 60 fps before interpolation is advised (as reported by
  [TechSpot](https://www.techspot.com/article/2747-amd-fsr-3-tech/)): in VR that means 45+ real pairs/s
  at 90 Hz is the floor worth trying.
- **Pacing:** its own swap chain proxy, above. Manual dispatch exists but is "highly discouraged", left
  to integrations that cannot dispatch at present; the caller then owns pacing.
- **VR:** usable only by manual dispatch with `FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY`, one
  context per eye, our own texture as output, shown by our XR loop [Genkō]. That is what Genkō built and
  shipped (below).

### 3b. FSR 4 ML frame generation (FidelityFX SDK 2.x, AMD binary licence)

- **Licence:** AMD's binary licence for the prebuilt signed DLLs (redistributable with AMD's notice, no
  reverse engineering; DESIGN 5d). Called through the MIT API headers.
- **Hardware:** FG 4.0.0 needs an RX 9000 (RDNA 4); "On other hardware the AMD FSR API falls back to …
  Frame Generation (Swapchain) 3.1.7" ([AMD](https://gpuopen.com/manuals/fidelityfx_sdk2/techniques/frame-interpolation-swap-chain/)).
- **Inputs:** the same API and inputs as 3.1; the ML model handles the HUD better (OptiScaler's README:
  for FSR4-FG "the ML model handles the HUD").
- **Pacing:** the same swap chain; its new driver-assisted pacing is explicitly not used by
  "Integrations that dispatch frame generation manually and present through their own swapchain" (same
  page), i.e. not by us.
- **VR:** same path as 3a. Genkō asked the DLL for an FSR 4 FG provider (`ffxQuery` versions + override)
  but the driver gave 3.1 (provider 1.1.3) on the owner's RX 9000 [Genkō UPSCALE "first live run"]. With
  SDK 2.x's own loader the 4.0.x provider should be selectable directly [guess, check in the log].

### 3c. The runtime's own frame synthesis

| Runtime | What it does | Source |
|---|---|---|
| Virtual Desktop **SSW** (the owner's Quest 3 + VDXR) | Runs on the headset: when a new frame doesn't arrive, Qualcomm's motion engine extrapolates from the last two frames and their poses; "works with any GPU and doesn't have the PC performance impact of ASW"; can be disabled | [UploadVR](https://uploadvr.com/virtual-desktop-synchronous-spacewarp/), [Qualcomm](https://www.qualcomm.com/developer/blog/2022/09/virtual-boost-vr-rendering-performance-synchronous-space-warp) |
| SteamVR **Motion Smoothing** | Engages when the app drops frames; locks the app to half rate (45 of 90) and extrapolates the rest; Valve recommends apps submit depth, motion vectors and delta poses via `XR_EXT_frame_synthesis` | [Road to VR](https://roadtovr.com/steamvr-motion-smoothing-asw-alex-vlachos/), [Steamworks](https://partner.steamgames.com/doc/steamhardware/steamframe/reprojection) |
| Meta **ASW** (Link) | The compositor forces half rate and synthesises from frame history; AppSW (`XR_FB_space_warp`) takes app motion vectors and depth instead | [Meta ASW](https://developers.meta.com/horizon/blog/asynchronous-spacewarp/), [Meta AppSW](https://developers.meta.com/horizon/blog/introducing-application-spacewarp/) |

**Can the mod rely on it?** Genkō's log answers for VD: while native pairs ran, `xrWaitFrame`'s period went
72 -> 36 Hz within seconds (SSW Automatic), the loop ran at 35.8 fps, and AMD frame generation had no free
headset frame to fill [Genkō UPSCALE "first live run"]. So SSW and our own frame generation **exclude each
other**: one per session.

The owner's rule, both sides plainly:
- **The headset's display rate is never lowered.** Neither option lowers it: with SSW the panel still
  shows 90 Hz, half of them extrapolated on the headset.
- **But SSW does lower the app's rate**: the runtime halves the rate it asks us for, the game renders 45
  real pairs/s, and the other 45 are guesses (extrapolation, with its edge warble and HUD smear). Our own
  frame generation keeps the app at the headset rate (the mod submits every headset frame; made frames
  interpolate between real pairs at a cost of about one headset frame of latency, ~11 ms at 90 Hz).
- So: we never pick SSW in the mod or launcher; it remains a VD setting the player owns. The launcher's
  Before Play should tell players to set SSW **Off** when our frame generation is on, and note that
  Automatic will switch on by itself under load.
- Unknown: whether VDXR exposes `XR_FB_space_warp` or `XR_EXT_frame_synthesis` (no public statement found).
  The mod should log `xrEnumerateInstanceExtensionProperties` once; if one exists, submitting the game's
  motion vectors and depth to the runtime is a cheap later option (the runtime does the warp, we only
  supply better inputs).

### 3d. A reprojected frame made in-mod per eye (Genkō, MIT, same author)

What Genkō tried and learned [Genkō UPSCALE, NATIVE-STEREO, LOD-FLICKER]:
- **Own depth warp** (`feat/vr-framegen`): built, not merged; the owner wanted "the FSR4 frame gen because
  we want vectors from the game, not interpolation".
- **`fsr_framegen`**: one AMD FG context per eye through the game's own `amd_fidelityfx_dx12.dll`, no swap
  chain, inputs copied per eye at each FSR-per-eye dispatch (depth, vectors, jitter, MV scale, near/far,
  FOV), camera from the camera hook; the made frame shown first with the pose halfway between pairs, then
  the real pair; at 36 pairs on 72 Hz it goes made, real. Needs FSR per eye under native stereo.
- **`game_fg`** (Ghost's own FG, verified in the headset at 90 Hz, v0.3.4): the game's context for the
  left eye, a twin for the right; the game's proxy kept in passthrough; generation recorded per eye.
- **Pitfalls:** (1) one context fed L, R, L, R mixes the eyes; (2) frame IDs must count per eye, or AMD
  sees a jump, resets, and the "made" frame is a copy that steps back and forth; (3) overlays drawn by the
  mod and the player's own shadow ping-ponged and needed holds from the newer real image; (4) made frames
  amplify distant sub-pixel flicker (A/B switch `real_only`); (5) the game's frame generation must be held
  in passthrough in VR, or each present counts as a game frame and the eyes mix.

For AC6 this is directly reusable as design (our code, MIT): the inputs exist (TAA vectors + depth), and
there is no game FG to hold off, which removes pitfall 5.

---

## 4. Cost and tuning

### Public numbers (4K, Maximum preset; RT is garage-only, so these are mission costs)

Notebookcheck medians: RTX 4090 119.6 fps (the 120 cap), RTX 4080 Super 110.2, RTX 4080 106.8, RX 7900
XTX 103.1, RX 7900 XT 84.7, RX 6950 XT 78.6
([Notebookcheck](https://www.notebookcheck.net/Armored-Core-6-Fires-of-Rubicon-tech-review-Laptop-and-desktop-benchmarks.746725.0.html)).
No measured RX 9070 XT result was found (only a calculator site's model, not used). TechPowerUp notes
the game reaches about 200 fps uncapped before the CPU limits (search summary of its review).

### What native stereo implies [guess, to measure]

- Two eyes at 2688 x 2880 = 15.5 MP a pair, **1.87x** the pixels of 4K (8.3 MP).
- If the cost scales with pixels and the GPU sits between the 7900 XT and XTX (~85-105 fps at 4K max),
  full-size pairs would run at about **45-55 pairs/s**: half of 90 Hz.
- FSR Quality per eye (1792 x 1920, 0.44x the pixels) makes a pair ~0.83x of 4K: about **100-125
  pairs/s** pixel-wise, i.e. 90 Hz is plausible **without** frame generation if the second draw step's
  CPU cost and the per-view fixed passes (shadows fitted once per pair) allow it.
- Genkō, a heavier game, ran 26-34 real frames per eye at 90 Hz [Genkō NATIVE-STEREO]; do not assume AC6
  behaves the same, measure.

### The measurement the owner's test should give

Per pair, from our D3D12 hook: GPU time of each eye's render (timestamp queries around the main pass to
the TAA output), CPU time of the second draw step, real pairs/s, and `xrWaitFrame`'s period (to catch the
runtime halving us). Four runs of 2 minutes: garage RT max / RT off, a mission at max / at FSR Quality.

### Tuning order (the owner's: ray tracing first, then render scale, then the upscaler)

1. **Ray tracing:** only matters in the garage. If the garage misses 90 pairs, RT Low/Off there. In
   missions skip to step 2.
2. **Render scale:** the per-eye render size (the game's resolution, or its internal `Resolution Scaling`
   if it can be driven), stepped down until pairs reach 90/s.
3. **The upscaler:** FSR per eye takes the lowered size back to 2688 x 2880: FSR 4 ML on RX 9000, FSR 3.1
   elsewhere (DESIGN 5d); Quality first, Balanced only if needed.
4. **Then, only if 2-3 can't reach 90 pairs at acceptable sharpness:** our frame generation per eye (3d),
   with SSW off.
5. [guess] If a mission setting other than RT stands out in the GPU times (volumetrics, shadows, GI),
   ask the owner before adding it to the order.

---

## 5. Recommendation for M2+

| Rank | What | When | Licence |
|---|---|---|---|
| 1 | **FSR upscaling per eye** from AC6's TAA motion vectors and depth (DESIGN 5d, NATIVE-STEREO P7): AMD's signed SDK 2.x DLLs (FSR 4 ML on RX 9000, 3.1 fall-back) | M2, with native stereo; it is the main cost lever | AMD binary DLLs + notice; MIT headers |
| 2 | **Measure** the four runs above; set the launcher's default size per GPU from them | Right after native stereo's first pairs | ours |
| 3 | **Our frame generation per eye**: one AMD FG context per eye, no swap chain (`NO_SWAPCHAIN_CONTEXT_NOTIFY`), per-eye frame IDs, halfway pose, made-then-real pacing, holds for mod overlays; FSR 4 FG provider on RX 9000 else 3.1 | Only if rank 1 can't reach 90 pairs; opt-in and 🧪 until the owner tests it | Same as 1 (or 3.1 source compiled in, MIT) |
| 4 | **Runtime inputs**: if VDXR or SteamVR offers `XR_EXT_frame_synthesis` / `XR_FB_space_warp`, submit our depth + vectors so their synthesis looks better when it engages | After 3; log the extensions now | OpenXR (Khronos), ours |
| — | **Left to the runtime:** SSW / Motion Smoothing / ASW stay the player's setting; the launcher explains the trade-off and that they exclude rank 3 | Always | — |
| ✗ | **Avoid:** OptiScaler, dlssg-to-fsr3 (GPL-3.0; nothing to hook), ANR (no licence; needs a game FG), AFMF (desktop window only), the swap-chain proxy in VR, any made frame that mixes eyes or ignores the head pose, turning on RT in missions | — | — |

Open for the owner: whether to try SSW Off vs Automatic on the first native-stereo run (it decides whether
the runtime halves us); and whether step 5 of the tuning order is welcome.
