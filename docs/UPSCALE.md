# FSR per eye

Written 2026-12-21 (feat/fsr-eyes). **Built and tested offline; not wired into the game yet, not tried in
the headset.** The decisions are DESIGN.md 5d; the research FRAMEGEN-RESEARCH.md.

## What is built

`src/upscale/`, not yet called from the frame:

| Piece | What it does |
|---|---|
| `FfxLoader` | Loads `amd_fidelityfx_dx12.dll` by its full path from beside `rubiconvr.asi` (never a search), reads its version block and Authenticode signer, logs both, resolves `ffxCreateContext`, `ffxDestroyContext`, `ffxConfigure`, `ffxQuery`, `ffxDispatch`. No DLL: `fsr: off: ... is not there`, one line. A DLL that isn't AMD-signed is logged, not refused (swappable on purpose). |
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
