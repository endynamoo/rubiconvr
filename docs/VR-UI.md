# The VR UI: the HUD on one flat quad (2026-12-21)

The owner, 2026-12-21: "Can we start working on the VR ui as well". DESIGN.md: M3 "HUD on one flat quad", section 2
"everything else is a theater screen". Genkō's standing rules (Genkō: Fallen Tsushima, `endynamoo/tsushimavr`, MIT,
same author; `origin/test/beta`): **the HUD is ONE flat quad sized from the headset's resolution, and it follows
lazily** (the owner, 2026-12-16: the parts on curved quads were retired); **menu buttons are one word each**.

Tags: **[probe]** the native-stereo probe's log `D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log` (a session of
the title, the garage and a mission; 6 bursts of 3 frames); **[Genkō]** Genkō's docs at `origin/test/beta` (`VR-UI-SINGLE-QUAD.md`,
`VR-UI-WINDOW.md`, `FLOATING-UI.md`, `UI-AUDIT.md`, `HUD-PERIPHERAL-CUES.md`, `GAME-MENU.md`); **[test]** a self-test;
**[guess]** not checked yet.

## 0. The short answer

- **AC6 already draws its UI into a render target of its own** [probe]: one RGBA8 target at the output size,
  cleared to (0, 0, 0, 1) once a frame after the post-processing, drawn by 1 to 4 command lists from the game's UI
  thread (with a D32S8 depth-stencil for the menus' masks), then composited over the scene by a full-screen pass.
  Genkō's game drew its UI straight onto the scene, which is why Genkō needed "after minus before" and heuristics.
- **The split is a redirect** (option a): every bind of that UI target goes to a texture of ours; the game's own UI
  target stays cleared, so its composite is the scene alone (the eye images are UI-free), and the UI is in our
  texture, exact. At Present our texture is copied for the headset, which draws it onto **one flat quad layer**
  above the eyes: 60 deg wide, 1.4 m away, its image at the eyes' own pixel density, with the panels' lazy follow.
- Off by default: `rubiconvr_vr_ui.txt` next to the game (`watch`: find and log only; `on`: split).

## 1. How AC6 draws its HUD and menus

The end of a frame with the scene (run6 burst 3, frame 0) [probe]:

| Step | Pass (the probe's line) | What it is |
|---|---|---|
| Scene | `rt=[RGB10A2, RGBA8, RGBA8_SRGB, RG8, RGBA16F 2560x1440] ds=D32S8` | the G-buffer (5 targets) |
| Light, post | `R11G11B10F 2560x1440` passes, the bloom chain (`RGBA16F 1280x720 ... 40x22`, `R11G11B10F 1280x720 ... 5x3`), exposure (`RG32F 64x64 ... 1x1`, `R16F 1024x1`) | HDR lighting and post |
| Tone map | `p59 rt=[RGB10A2 2560x1440] ds=-`, then `p60 rt=[RGBA8 2560x1440] ds=- draws=1` | the scene's final LDR image (S) |
| **UI clear** | `rt=[RGBA8 2560x1440] ds=D32S8 ... clr=[rt RGBA8 2560x1440 0,0,0,1]`, no draws | **the UI target (U)**, cleared to transparent-black with alpha 1 |
| **UI** | 4 lists recorded on the UI thread: `rt=[RGBA8 2560x1440] ds=D32S8 draws=3+37i`, `1+14i`, `1+24i`, `0+1i` | the HUD's draws into U |
| Composite | `rt=[RGBA8 2560x1440] ds=- draws=1 tab=3` | S and U into the frame's image |
| Back buffer | `rt=[RGBA8 2560x1440] ds=- draws=1 tab=5 bar=1` | to the swap chain |

The title (burst 1) is the same with no scene: one extra (0, 0, 0, 1) clear with the depth cleared too, then the
UI's lists, the composite and the back buffer. Every other burst has exactly one such RGBA8 clear a frame, and 18
to 33 RGBA8 + D32S8 passes from the UI thread per 3 frames [probe].

**Why U is its own target, not S:** the clear comes after S is drawn; if U were S, the clear would wipe the scene.
And the clear's alpha of 1 with black means "nothing drawn, the scene shows through": U's alpha is the scene's
**transmittance** (each "over" draw multiplies it by 1 - a), and the composite is `out = U.rgb + S * U.a` [guess,
from the clear; it is the usual separate-UI-target scheme; the switch's `coverage` word flips it if the live log
says otherwise]. The probe does not record ids or blend states, so `watch` confirms it live (section 4).

**How a pass is recognised** (`src/ui/UiPass.h`, ui_pass_selftest on the lines above) [test]:
- **The UI clear:** a full clear (no rectangles) of an RGBA8-family target at the output size to exactly
  (0, 0, 0, 1). The bloom's (0, 0, 0, 1) clears are RGBA16F 1280x720; the mask's clear is (1, 1, 1, 1).
- **The UI target** is learned by its resource (sticky, at most 4: the game may double-buffer it).
- **A UI pass**, live: one render target and it is a learned UI target (by resource, so lists recorded on several
  threads in any order classify the same). From the probe's log (no ids): after the frame's last UI clear, one
  target of its format and size with a depth-stencil and draws, until the first output-size pass with no depth.
- Not used: the viewport (every full-size pass has the full viewport), the blend state (not recorded), draw order
  alone (the UI lists are recorded on another thread than the clear).

## 2. The split

| Option | How | Verdict |
|---|---|---|
| **(a) redirect** | The UI target's binds go to our own texture of the same size and format; the game's clear is done on both | **Chosen.** Exact colour and alpha (the game's own blends write our texture as they would U); the eyes come free of UI with nothing subtracted; no copy of the scene. Genkō proposed this for its game (VR-UI-WINDOW 2.3) but had to build the transparent target itself; AC6 has one |
| (b) before/after | Copy the image before the UI and after; UI = after - before | Lossy (one difference cannot give colour and alpha: Genkō's wash, tint and card heuristics); not needed |
| (c) HUD off + our own HUD | The game's HUD hidden, ours drawn from game data | Later, for single elements (lock-on, ammo near the hands); needs the bridge's reads |

**The redirect, step by step** (`src/ui/UiSplit.cpp`; hooks `src/ui/UiHooks.cpp`):
1. `Device::CreateRenderTargetView`: which resource (and view format, size) each RTV descriptor names.
2. `List::ClearRenderTargetView` (after the game's own): a UI clear learns the target and makes our texture
   (`RENDER_TARGET`, kept there); while splitting, the same clear is issued on our texture, through the list.
3. `List::OMSetRenderTargets` (before the game's): one target that is a learned UI target -> our texture's RTV.
   The game's depth-stencil stays bound (its masks work as before).
4. Present (before the game's): our texture is copied into a free slot of a 4-slot ring on the present queue (the
   queue the UI lists ran on), with `render/FrameRing.h`'s rules (the game never waits; the XR thread takes the
   newest). The game's U is never touched, so its composite gives the scene alone: the monitor and the eyes have
   no HUD while the split runs.
5. The split runs only while the headset draws the UI layer (refreshed every headset frame, lapses after 0.5 s):
   with the headset off or paused the monitor gets its HUD back. It starts and stops between frames.

## 3. The layer

`src/xr/XrUi.cpp`, numbers in `src/ui/UiMath.h` (ui_math_selftest) [test]:

| | Value (Quest 3: eye 2688 x 2880, 1213 px a tangent) | Rule |
|---|---|---|
| Quads | **one** flat `XrCompositionLayerQuad`, after the projection layer (or M1's screen) | Genkō's owner rule; two layers a frame |
| Width | **60 deg** for the 16:9 UI (`size <deg>` in the switch file, 20 to 90) | Genkō VR-UI-SINGLE-QUAD 4.3: the game's small text about 0.6 deg |
| Height | 36.0 deg (square pixels) | |
| Corners | 33.5 deg out; held to **35 deg** (asked 80: 62.8) | the comfort limit |
| Headset's view | 5 deg inside the narrower eye's half-view | as M1's screen |
| Distance | **1.4 m** (`distance <m>`, 0.5 to 5): 1.62 x 0.91 m | Genkō's; nearer than M1's screen (2.5 m) |
| Its image | **1400 x 788**: 2 tan(30 deg) x 1213, to 8 px; never more than the game's UI (2560) | the eyes' own density: the compositor neither magnifies nor drops pixels |
| Filter | 4 bilinear taps at a quarter output pixel: the 2x2 source block (premultiplied) | ui_convert_selftest |
| Place | in front of the head, middle on the horizon (yaw only), the `FloatingPanel` follow: 30 deg / 0.5 s, critically damped glide, 120 deg/s | docs/FLOATING-PANELS.md; pinned with `rubiconvr_screen_fixed.txt` |
| Blend | `XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT`, premultiplied, an `_SRGB` swapchain | |
| Hidden | no new UI image for 1 s (the split stopped) | |

**The colours.** U holds display-coded (sRGB) premultiplied light `u` and transmittance `T`; the game blends in
display code (`u + S * T`), the compositor in linear light (`L + S * (1 - A)`). No layer texel matches both over
every scene, so it is fitted to be exact over a black and a white scene: `L = lin(u)`,
`A = 1 - (lin(u + T) - lin(u))` (mean of the channels). Empty and opaque texels are exact over anything; grey UI at
any coverage is exact over black and white; soft edges over mid scenes are within about 0.1 a channel (the
textbook unpremultiply-decode-premultiply is off by up to 0.24 at text edges over dark scenes: bold text). The GPU's
output matches the maths to 1/255 (ui_convert_selftest, on this PC's GPU) [test].

**Menus and the garage stay the theater screen.** DESIGN.md 2: menus are flat UI, no stereo. With native stereo,
`xrui::Frame(..., split)` is true only while the eyes show the game; in menus and the garage the theater screen
shows the game's image whole (UI baked in) and the split is off. On main (M1 only), `on` splits on the flat
screen too: that is the test of the layer (the screen without its HUD, the HUD on its own quad in front of it).

## 4. The switch, the log and the live test

`rubiconvr_vr_ui.txt` next to `armoredcore6.exe` (words, any order): `watch` (the default for an empty file) / `on`
/ `off`; `coverage` / `transmittance`; `size 55`; `distance 1.6`. Needs the VR screen (not `rubiconvr_flat.txt`).
With `rubiconvr_ns_probe.txt` on, the split is not hooked (section 5).

Log lines (`rubiconvr.log`):
- `ui: rubiconvr_vr_ui.txt is next to the game: the VR UI is watch|on (alpha read as ...)`
- `ui: ... hooked at ... (D3D12Core.dll)` (3 methods and D3D12CreateDevice)
- `ui: the game's output is 2560x1440: the UI target is looked for at that size`
- `ui: the UI target is resource ...: format 28 (view 28) 2560x1440, cleared to 0,0,0,1 (1 learned)`
- every 5 s: `ui: per second: 60.0 presents, 60.0 UI clears, N binds of the UI target (N with a depth-stencil),
  R redirected to ours, C UI images copied, ...; 1 UI target(s) learned; splitting|watching only`
- `xr ui: the HUD quad 1.62 x 0.91 m at 1.4 m (60.0 x 36.0 deg, corners 33.5 deg out); its image 1400x788 ...`
- `xr ui: the game's UI is on its own quad in the headset`, `xr ui: the HUD is placed 1.4 m in front of the head`

**The live test** (two runs, started from the launcher):
1. `watch`: title, garage, a mission for a minute. Expect 1 UI target learned, one UI clear a frame, 1 to 4 binds a
   frame, every bind with a depth-stencil; the game looks exactly as without the file.
2. `on`: M1's screen shows the game **without** its HUD (also on the monitor), and the HUD floats on its own quad
   about 1.4 m away, in front of the screen, sharp, with see-through edges. Turn 90 deg: both glide back. Check:
   (a) HUD colours and text edges as in the flat game; if the HUD shows as a dark sheet over everything or vanishes,
   the alpha guess is inverted: add `coverage`; (b) the menus and the garage (on the HUD quad in this test);
   (c) no flicker of the HUD on the screen (a missed bind); (d) frame rate unchanged.

## 5. Merging with native stereo (`feat/eye-render`)

Native stereo's files are not touched here. Its D3D12 hooks (the probe's and `ListMirror`'s) already cover the
three methods, so with the probe on `ui/UiHooks.cpp` installs nothing and logs why. At the merge:
1. In the probe's `HkCreateRtv`: call `uisplit::OnCreateRtv(res, desc, h)`.
2. In the **outermost** `OMSetRenderTargets` detour, before the mirror records and before the original:
   `if (uisplit::RedirectTargets(n, rts, dsv, &ours)) { n = 1; rts = &ours; }` and record THOSE arguments into the
   mirror. Likewise `uisplit::OnClearRtv(list, h, color, rects)` after the game's clear (its extra clear goes
   through the list, so the mirror records it). Then the right eye's replay draws the UI into our texture again
   (the same image: harmless) and never into the game's U, so both eyes are UI-free.
3. Or skip the UI lists in the replay (`uisplit::IsUiResource(rt0)` on their binds): drawn once, into our texture.
   An optimisation, not needed for correctness, once (2) is in.
4. In `XrScreen.cpp`: pass `split = (the eyes show the game)` to `xrui::Frame`; the UI layer goes after the
   projection layer (already: `layers[layerCount++] = uiLayer`).
5. Present order: `uisplit::OnPresent` copies our texture before the replay; the replay's UI pass would redraw it
   with the same content, so the order does not matter.

## 6. Our own menu panel (the mod's settings): sketch only

A second `FloatingPanel` (the same follow), opened by the menu button held, only in menus and the garage (never in
play). One flat quad, 40 deg wide at 1.2 m, drawn by the mod (text and buttons rasterised into its swapchain), the
controllers' lasers to point and the trigger to press. **Every button one word** (Genkō's rule, enforced by a
self-test there; the same test here when it is built):

| Row | Buttons |
|---|---|
| Top | **Screen** · **HUD** · **Controls** · **Comfort** · **Back** |
| Screen | **Size** · **Distance** · **Follow** · **Fixed** |
| HUD | **Size** · **Distance** · **Split** (on / off) |
| Comfort | **Turn** (smooth / snap) · **Vignette** · **Height** |

Values change with the thumbstick on the lit button; the switch files stay the source of truth (the panel writes
them), so a setting made in the panel is the same as one made by hand.

## 7. Not known yet, and the risks

- The alpha convention and the composite's formula [guess, section 1]: `watch` then `on`; `coverage` if inverted.
- Whether the UI target is single or double-buffered: the log's "N learned". With two, the copy at Present takes
  the one cleared last; if the game records frame N+1 before Present N this could lag a frame [guess].
- Binds through descriptors copied with `CopyDescriptors*` (not hooked here) would be missed; the per-second
  line's "binds of the UI target" against "UI clears" shows it.
- The cockpit-like world-space markers (lock-on boxes) are part of the UI target, so they are on the flat quad at
  1.4 m, not at the target's depth. Fine for a first build; per-element placement is option (c), later.
- The HUD on the monitor disappears while the split runs (the game's U is empty). Intended in VR.

## Files and tests

- `src/ui/UiPass.h`: the switch's words, the UI clear, the learned targets, the classifier, the probe-line parser.
- `src/ui/UiMath.h`: the quad's size from the headset, the colour fit.
- `src/ui/UiSplit.h/.cpp`: the redirect and the ring; `src/ui/UiHooks.h/.cpp`: its own D3D12 hooks (probe off).
- `src/ui/UiConvert.h/.cpp`: the shader (filter + colour fit); `src/xr/XrUi.h/.cpp`: the swapchain, follow, layer.
- Wired in: `src/loader/AsiMain.cpp` (Configure, hooks), `src/render/PresentHook.cpp` (OnPresent, Drain, late
  hooks), `src/xr/XrScreen.cpp` (Begin, End, Frame, Recentred; two layers).
- `ui_pass_selftest` (the run6 lines), `ui_math_selftest` (sizing, colour fit), `ui_convert_selftest` (the shader on
  the GPU against the maths; SKIP without a GPU).
