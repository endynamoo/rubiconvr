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

**Menus and the garage stay the theater screen.** DESIGN.md 2: menus are flat UI, no stereo. With the stereo
layer (native stereo), `xrui::Frame(..., split)` is true only while that layer shows the eyes' images
(`ui::SplitWanted(xrstereo::Active(), xrstereo::Live())`, section 5); in menus, the garage and loads no eye pairs
come, the theater screen shows the game's image whole (UI baked in) and the split is off. Without the stereo layer
(M1 only), `on` splits on the flat screen too: that is the test of the layer (the screen without its HUD, the HUD on
its own quad in front of it).

## 3b. The curved HUD (2026-12-22, `feat/vrui-curve`)

The owner, 2026-12-22: "Can we get an agent to work on the UI and curve it out so it's comfortable to look at."

On a flat quad the HUD's edges are further away than its middle and seen at a slant: AC6 keeps its weapons and
ammo in the bottom corners, so the gauges looked at most are the smallest and furthest. On a **cylinder round the
head** every column is the same distance away and faces the eye: looking across the HUD is turning the eyes only,
at one focus distance, and a degree of HUD has the same pixels at the edge as in the middle. It is still **one
layer** a frame (AGENTS.md's rule is against several part-quads, which Genkō retired; one cylinder is one layer).

**How:** `XR_KHR_composition_layer_cylinder` (Khronos OpenXR 1.0, KHR extension, revision 4). At instance
creation (`xr/XrScreen.cpp` TryCreateSession) the runtime's extension list is searched; the extension is enabled
only when it is offered **and** `rubiconvr_vr_ui.txt` says `on` (without the file nothing changes). The log says
which: `xr: the runtime offers XR_KHR_composition_layer_cylinder: enabled for the VR UI's curved HUD` or
`xr: the runtime does not offer ...: the VR UI's HUD stays a flat quad`. Without it (or with `curve off`) the flat
quad of section 3, unchanged except for the tilt.

The layer (`xr/XrUi.cpp`, maths in `ui/HudCurve.h`, hud_curve_selftest) [test]:

| | Default (Quest 3) | Rule and source |
|---|---|---|
| Centre | the follow's turning point: the head's place when placed (eased with walking and height) | the head inside the cylinder: every column at the radius |
| Radius | **1.4 m** (`radius <m>`, 0.5 to 10) | the flat quad's distance (Genkō); Microsoft *Comfort*: hologram zone 1.25 to 5 m, immersive headsets focus at 1.25 to 2.5 m [1] |
| Central angle | **60 deg** = the smaller of 60 deg and the game's UI at 1:1 with the eyes' pixels (`angle <deg>`, 20 to 180) | edges at +-30 deg: the comfortable horizontal turn (Chu, Samsung SDC 2014, as summarised by Alger 2015: 30 deg comfortable, 55 deg most [2][3]); Genkō's tested 60 deg; 1:1 is 121 deg for a 2560 UI on a Quest 3 (never magnified, so on a small UI or a sharp headset it decides) |
| Height | radius x angle / aspect = 0.82 m, 32.8 deg seen from the head | the spec's own formula; aspect = the UI image's (16:9) |
| Tilt | **8 deg down** about the head (`tilt <deg>`, -30 to 30; down positive) | Microsoft *Comfort*, gaze direction: avoid gaze more than 10 deg above the horizon; resting gaze 10 to 20 deg below; optimal region 0 to 35 deg below [1]. Top row +8.4 deg, middle -8, bottom row -24.4 deg; the pitch is about the head, so the HUD still faces the eye |
| Corners | 38.4 deg from straight ahead on the horizon (the bottom corners, with the tilt) | the edges' +-30 deg is what the eyes turn; the corners are under 40 |
| Size | `scale <x>` (0.5 to 2) multiplies the angle (or the flat quad's width) | then held to the headset's view less 5 deg, as the flat quad |
| Its image | **1272 x 716**: angle (rad) x the eyes' 1213 px a tangent in the middle, to 8; never more than the game's 2560 | a cylinder has the same pixels a degree across its width: 21.2 px/deg everywhere, the eyes' density in the middle |
| Pose | centre at the turning point, yaw then pitch; the spec's convention: the cylinder's axis is the pose's +Y, the visible section centred on the pose's -Z [4] [guess until the headset: the log line `xr ui: the HUD is a cylinder layer: centre ...` says what was sent] | |
| Follow | unchanged: the FloatingPanel's (30 deg / 0.5 s, critically damped glide) | Microsoft *Comfort*, heads-up displays: body-locked with a rotation threshold, never 1:1 with the head [1] |
| Blend, filter, colours | as the flat quad (section 3) | |

**Live words.** The layout words (`curve`, `flat`, `radius`, `angle`, `scale`, `tilt`, `size`, `distance`) are
re-read from `rubiconvr_vr_ui.txt` once a second while the HUD shows (only when the file's time changed); the next
UI image is laid out with them (`xr ui: rubiconvr_vr_ui.txt changed: ...`), the swapchain made again only when its
size changes. `curve on|off` switches between the cylinder and the flat quad live (when the runtime has the
cylinder). The split's own words (`on`/`off`/`watch`, `coverage`) still need a restart.

**Known:** the game's reticle is part of the HUD, so with the tilt it sits 8 deg below the eye images' middle (as
the lazy yaw follow already moves it sideways); `tilt 0` puts the HUD's middle back on the horizon. The scale
cannot make the flat quad wider than its 35 deg corner limit (62.8 deg at 16:9).

Sources: [1] Microsoft Learn, *Comfort* (Mixed Reality design), sections "Gaze direction", "Holographic frame
considerations", "Heads-up displays", "Best practices": https://learn.microsoft.com/windows/mixed-reality/design/comfort
. [2] Alex Chu (Samsung), *VR Design: Transitioning from a 2D to a 3D Design Paradigm*, Samsung Developer
Conference 2014 (liveblog: https://roadtovr.com/?p=162791). [3] Mike Alger, *VR Interface Design Pre-Visualisation
Methods* (2015), the comfort zones built on Chu's figures, summarised at
https://www.dummies.com/article/technology/programming-web-design/general-programming-web-design/virtual-reality-design-principles-starting-up-user-attention-and-comfort-zones-256440/
. [4] Khronos, OpenXR 1.0, `XrCompositionLayerCylinderKHR`:
https://registry.khronos.org/OpenXR/specs/1.0/man/html/XrCompositionLayerCylinderKHR.html (pose = the centre of the
view of the cylinder; height = radius x angle / aspectRatio; centralAngle in [0, 2 pi)).

## 4. The switch, the log and the live test

`rubiconvr_vr_ui.txt` next to `armoredcore6.exe` (words, any order): `watch` (the default for an empty file) / `on`
/ `off`; `coverage` / `transmittance`; `size 55`; `distance 1.6` (the flat quad); `curve on|off` (or `flat`),
`radius 1.4`, `angle 60`, `scale 1.0`, `tilt 8` (section 3b; the layout words are read live). Needs the VR screen (not `rubiconvr_flat.txt`).
With native stereo (`rubiconvr_native.txt`) the split runs inside the list mirror's detours; with the probe alone
(`rubiconvr_ns_probe.txt`) its own list hooks go over the probe's (section 5).

Log lines (`rubiconvr.log`):
- `ui: rubiconvr_vr_ui.txt is next to the game: the VR UI is watch|on (alpha read as ...)`
- `ui: ... hooked at ... (D3D12Core.dll)` (3 methods and D3D12CreateDevice; with the probe alone, the 2 list methods)
- with native stereo instead: `ui: native stereo is on: the UI split runs inside the list mirror's OMSetRenderTargets
  and ClearRenderTargetView detours, ...` and, at the swap chain, `ui: the list mirror's OMSetRenderTargets and
  ClearRenderTargetView detours are in: the UI split rides on them` (or `... are NOT hooked: the UI split cannot
  run ...`)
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

## 5. With native stereo (`feat/int-vrui`, merged onto `feat/eye-render`)

Native stereo records every command the game puts in a DIRECT list into a mirror list of ours (render/ListMirror.cpp)
and runs the frame's mirrors again at Present for the right eye (render/NsReplay.cpp). If the split ran in a detour
under the mirror's, the mirror would record the game's own UI target and the right eye's replay would draw the HUD
into the game's U, so the right eye's image would have it baked in. So, by `ui::PlanHooks` (ui/UiPass.h,
ui_pass_selftest):

| Switches | Who calls `OnCreateRtv` | Who calls `RedirectTargets` / `OnClearRtv` |
|---|---|---|
| `rubiconvr_native.txt` (it arms the probe; the mirror is hooked over the probe's list hooks) | the probe's `HkCreateRtv` | **the mirror's detours** (`listmirror::SetTargetHooks`, registered by `uihooks::Start`) |
| `rubiconvr_ns_probe.txt` alone | the probe's `HkCreateRtv` | ui/UiHooks' own list hooks, installed after the probe's (outermost) |
| neither | ui/UiHooks | ui/UiHooks |

1. **The bind** (`render/ListMirror.cpp`, `Fwd<...>::SetTargets`): at every `OMSetRenderTargets` the mirror's detour
   asks the split FIRST (`TargetRedirect`: the count, the first target's and the depth target's descriptors); when it
   redirects, the one handle of ours replaces the game's in the arguments, and only then does the common forward
   run: the bind observer (native stereo's pass counts) sees ours, the game's list gets ours, the mirror records
   ours. One decision per bind, one count in the per-second line.
2. **The clear** (`Fwd<...>::ClearTarget`): the game's clear goes to its list and the mirror, then the split looks at
   it (`ClearObserver`, with the game's list). A UI clear makes the split clear our texture too, through the game's
   list's vtable, so the call comes back through the same detour: the mirror records it (after the game's), and the
   split recognises its own texture and stops there (no loop).
3. **Both eyes UI-free:** the left eye is the game's own frame (its U only cleared, so its composite is the scene);
   the right eye is the replay of the mirrors, which hold the same redirected binds and both clears, so the
   replayed composite reads a cleared U too. The HUD is only ever in our texture.
4. **The replay draws the HUD into our texture a second time, and that is harmless (chosen over skipping the UI
   lists).** At Present (render/PresentHook.cpp) `uisplit::OnPresent` runs BEFORE `nsreplay::OnPresent`: our texture
   is copied into the HUD ring on the present queue before the replay is queued on the same queue, so the copy holds
   the game's own (left eye's) UI pass. The replay then clears our texture and draws the same UI into it again (with
   the right eye's constants, if any UI constants were patched); nothing reads that: the game's next frame clears it
   (the split's clear) and redraws it before the next copy. Our texture stays in `RENDER_TARGET` throughout (the
   copy's own barriers put it back), and the game never names it in a barrier, so the replay's restoring
   transitions leave it alone. The cost is the UI's few draws (1 to 4 small lists) once more on the GPU. Skipping
   the UI lists (`uisplit::IsUiResource` on their binds) would save that, but leaving whole lists out of the replay
   changes which transitions it restores (the UI lists bind the scene's D32S8 too) and needs live evidence first;
   it stays an optimisation for later.
5. **When it splits** (`ui::SplitWanted`, xr/XrScreen.cpp): with the stereo layer set up (`xrstereo::Active`), only
   while it is live (`xrstereo::Live`: eye pairs come, whether or not that headset frame renders, so a frame the
   runtime skips never flips the split); menus, the garage and loads (no pairs: the theater screen) keep the HUD in
   the game's image. Without the stereo layer (M1's screen), always, as on main.
6. **Order at start** (src/loader/AsiMain.cpp): `nsreplay::Start`, `uisplit::Configure` (so the probe's
   `HkCreateRtv` feeds the split from the game's first descriptor), `nsprobe::Start`, then `uihooks::Start` (the plan
   needs the probe's state). With the probe alone, ui/UiHooks' D3D12CreateDevice detour is installed after the
   probe's, so it runs first, calls the probe's (which hooks the device) and then hooks the list methods over the
   probe's; the late path (`RememberPresentQueue`) calls `nsprobe::OnSwapchain` before `uihooks::OnSwapchain`.
7. **Known:** for the first one or two eye pairs after a menu the split was still off, so they may show the HUD
   baked in; the split starts and stops between frames, so a list the game recorded ahead of the Present that flips
   it can draw one frame's UI half into ours and half into U (one frame).

**The live test with native stereo** (started from the launcher, `rubiconvr_native.txt` with `eyes`, the head file
as for the stereo tests): `rubiconvr_vr_ui.txt` = `on`. In the log: the two `ui: native stereo is on ...` / `ui: the
list mirror's ... detours are in` lines; in a mission, `ui: the split is ON: ...` and every 5 s `ui: per second:
~fps presents, ~fps UI clears, 1-4x binds of the UI target (all with a depth-stencil), the same redirected to ours,
~fps UI images copied, 0 skipped; 1 UI target(s) learned; splitting (the eyes get no UI)`; in a menu or the garage,
`ui: the split is off: ...`. In the headset: no HUD in EITHER eye (close one eye, then the other), the HUD once on
its quad at 1.4 m, sharp, not doubled; the monitor shows no HUD while splitting; the native-stereo per-second
lines unchanged from a run without the file (no new skips).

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

- `src/ui/UiPass.h`: the switch's words, the UI clear, the learned targets, the classifier, the probe-line parser;
  who calls the split (`PlanHooks`) and when it runs (`SplitWanted`).
- `src/ui/UiMath.h`: the quad's size from the headset, the colour fit.
- `src/ui/HudCurve.h`: the curved HUD's cylinder (angle, height, tilt, corners, image size) and the layers' poses
  (hud_curve_selftest, with the layout words).
- `src/ui/UiSplit.h/.cpp`: the redirect and the ring; `src/ui/UiHooks.h/.cpp`: its own D3D12 hooks, or (native
  stereo) the adapters the list mirror calls.
- `src/ui/UiConvert.h/.cpp`: the shader (filter + colour fit); `src/xr/XrUi.h/.cpp`: the swapchain, follow, layer.
- Wired in: `src/loader/AsiMain.cpp` (Configure, hooks), `src/render/PresentHook.cpp` (OnPresent before the
  replay, Drain, late hooks), `src/xr/XrScreen.cpp` (Begin, End, Frame with `SplitWanted`, Recentred; two layers),
  `src/render/ListMirror.cpp` (`SetTargetHooks`: the redirect before the mirror records), `src/render/NsProbe.cpp`
  (`HkCreateRtv` calls `OnCreateRtv`), `src/xr/XrStereo.cpp` (`Active`, `Live`).
- `ui_pass_selftest` (the run6 lines, `PlanHooks`, `SplitWanted`), `ui_math_selftest` (sizing, colour fit), `ui_convert_selftest` (the shader on
  the GPU against the maths; SKIP without a GPU).
