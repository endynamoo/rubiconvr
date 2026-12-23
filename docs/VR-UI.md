# The VR UI: the HUD on one flat quad (2026-12-21)

The owner, 2026-12-21: "Can we start working on the VR ui as well". DESIGN.md: M3 "HUD on one flat quad", section 2
"everything else is a theater screen". Genkō's standing rules (Genkō: Fallen Tsushima, `endynamoo/tsushimavr`, MIT,
same author; `origin/test/beta`): **the HUD is ONE flat quad sized from the headset's resolution, and it follows
lazily** (the owner, 2026-12-16: the parts on curved quads were retired); **menu buttons are one word each**.

Tags: **[probe]** the native-stereo probe's log `D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log` (a session of
the title, the garage and a mission; 6 bursts of 3 frames); **[Genkō]** Genkō's docs at `origin/test/beta` (`VR-UI-SINGLE-QUAD.md`,
`VR-UI-WINDOW.md`, `FLOATING-UI.md`, `UI-AUDIT.md`, `HUD-PERIPHERAL-CUES.md`, `GAME-MENU.md`); **[test]** a self-test;
**[guess]** not checked yet; **[live]** the per-second lines and recordings of runs 53 to 55 (2026-12-22,
`D:/RubiconVR-recordings/run53` to `run55`).

**2026-12-22: the split froze the picture in runs 53 to 55.** It took the scene's own image for the UI's. What
happened, the new rule and the safety net: sections 1b, 2b and 2c. The new rule is untested in the headset.

## 0. The short answer

- **AC6 already draws its UI into a render target of its own** [probe]: one RGBA8 target at the output size,
  cleared to (0, 0, 0, 1) once a frame after the post-processing, drawn by 1 to 4 command lists from the game's UI
  thread (with a D32S8 depth-stencil for the menus' masks), then composited over the scene by a full-screen pass.
  Genkō's game drew its UI straight onto the scene, which is why Genkō needed "after minus before" and heuristics.
- **The split is a redirect** (option a): every bind of that UI target goes to a texture of ours; the game's own UI
  target stays cleared, so its composite is the scene alone (the eye images are UI-free), and the UI is in our
  texture, exact. **Which target is the UI's is decided by evidence over many frames** (section 2b): three targets
  get the very same clear. At Present our texture is copied for the headset, which draws it onto **one flat quad layer**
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
UI's lists, the composite and the back buffer. (An earlier version of this page said every other burst has exactly
one such clear a frame. Wrong: with a scene the G-buffer's second target gets it too, section 1b.)

**Why U is its own target, not S:** the clear comes after S is drawn; if U were S, the clear would wipe the scene.
And the clear's alpha of 1 with black means "nothing drawn, the scene shows through": U's alpha is the scene's
**transmittance** (each "over" draw multiplies it by 1 - a), and the composite is `out = U.rgb + S * U.a` [guess,
from the clear; it is the usual separate-UI-target scheme; the switch's `coverage` word flips it if the live log
says otherwise]. The probe does not record ids or blend states, so `watch` confirms it live (section 4).

**How a pass is recognised** (`src/ui/UiPass.h`, ui_pass_selftest on the lines above) [test]:
- **The UI clear:** a full clear (no rectangles) of an RGBA8-family target at the output size to exactly
  (0, 0, 0, 1). It only makes a target a **candidate**. The bloom's (0, 0, 0, 1) clears are RGBA16F 1280x720; the
  mask's clear is (1, 1, 1, 1).
- **The UI target**, live: the one candidate the evidence of the last frames points to (`src/ui/UiJudge.h`,
  section 2b), by resource, so lists recorded on several threads in any order classify the same.
- **A UI pass**, live: one render target, the UI target, with a depth-stencil bound. From the probe's log (no ids): after the frame's last UI clear, one
  target of its format and size with a depth-stencil and draws, until the first output-size pass with no depth.
- Not used: the viewport (every full-size pass has the full viewport), the blend state (not recorded), draw order
  alone (the UI lists are recorded on another thread than the clear), "camera constants" (the UI's own constant
  buffers hold matrices too, and the tone map's draw binds none).

## 1b. Every full-size RGBA8 target of a frame (2026-12-22)

From the bursts of runs 6, 10, 13 and 18 (about 18 frames) [probe] and the per-second lines of runs 53 to 55
[live]. In queue order; the letters are used in `tests/ui_judge_selftest.cpp`, which holds the rows verbatim. The log
has no resource ids: that rows with one letter are one resource is read from their order and purpose.

A frame in play (run6 burst 4, frame 1; the garage is the same with a few passes more or less):

| | Target | Clear | Bound | Draws | Recorded by | Read by |
|---|---|---|---|---|---|---|
| **X** | the G-buffer's second target | **(0, 0, 0, 1), every frame with a scene** | one of 5 targets, D32S8 | the scene (5 to 7 passes) | the workers (4 to 7 threads) | the lighting |
| **S**, at rest | the scene's final image | none in play | alone, D32S8: what every scene list has bound before its own targets | **0** (some compute) | about 12 workers | - |
| **M** | a mask | (1, 1, 1, 1) | alone, D32S8 | 2, then 1 | a worker | the lighting |
| **D** | a full-screen pass (11 tables) | none | alone, **no depth** | 1 | a worker | the post-processing |
| **S**, written | the tone map (`p54`, 1 table, no constant buffer) | none | alone, **no depth** | **1** | a worker | the composite |
| **U** | **the UI target** | **(0, 0, 0, 1), once** | alone, D32S8, always | 1 to 9 passes, up to some 130 draws, with constant buffers | the clear: the main render thread; the draws: the UI's recorder, one thread | the composite |
| **C** | the composite (3 tables: S, U) | none | alone, no depth | 1 | the main render thread | the last pass |
| **B** | the back buffer | none | alone, no depth | 1 | the main render thread | the display |

- **A menu over a stopped game** (run6 burst 2; the pause menu in runs 53 to 55): only U (clear, 6 passes), C and B.
- **The title** (burst 1): **S is cleared to (0, 0, 0, 1)** with the depth, with nothing drawn into it (there is no
  scene, so the composite reads black), then U as always (4 passes), C and B.
- One more full-screen draw now and then is 3840x2160 with no depth (a picture being scaled): not the output's size.

So **three** targets get the UI's clear: U always, X with a scene, S without one. What separates U from the other
two, in every recorded frame:

| | U | S | X |
|---|---|---|---|
| Bound with no depth-stencil | never | once a frame in play (the tone map) | never |
| Bound with other targets | never | never | always |
| Cleared to (0, 0, 0, 1) | once in every frame, scene or not | only without a scene | only with one |
| Drawn into with a depth-stencil | every frame | never | (with others) |
| Recording threads | 2 (3 in the frame where the recorder moves) | about 12 | 4 to 7 |
| Binds a frame [live] | 21 in the pause menu; about as many in play (only the sum with S is known: 104) | about 80 | 5 to 7 |

## 2. The split

| Option | How | Verdict |
|---|---|---|
| **(a) redirect** | The UI target's binds go to our own texture of the same size and format; the game's clear is done on both | **Chosen.** Exact colour and alpha (the game's own blends write our texture as they would U); the eyes come free of UI with nothing subtracted; no copy of the scene. Genkō proposed this for its game (VR-UI-WINDOW 2.3) but had to build the transparent target itself; AC6 has one |
| (b) before/after | Copy the image before the UI and after; UI = after - before | Lossy (one difference cannot give colour and alpha: Genkō's wash, tint and card heuristics); not needed |
| (c) HUD off + our own HUD | The game's HUD hidden, ours drawn from game data | Later, for single elements (lock-on, ammo near the hands); needs the bridge's reads |

**The redirect, step by step** (`src/ui/UiSplit.cpp`; hooks `src/ui/UiHooks.cpp`):
1. `Device::CreateRenderTargetView`: which resource (and view format, size) each RTV descriptor names.
2. `List::ClearRenderTargetView` (after the game's own): a UI clear is evidence (section 2b); of the UI target
   itself it makes our texture (`RENDER_TARGET`, kept there), and while splitting the same clear is issued on our
   texture, through the list.
3. `List::OMSetRenderTargets` (before the game's): every bind is evidence. One target, with a depth-stencil, that is
   the UI target -> our texture's RTV. The game's depth-stencil stays bound (its masks work as before). The draws
   (`DrawInstanced`, `DrawIndexedInstanced`, `ExecuteIndirect`) are only counted.
4. Present (before the game's): our texture is copied into a free slot of a 4-slot ring on the present queue (the
   queue the UI lists ran on), with `render/FrameRing.h`'s rules (the game never waits; the XR thread takes the
   newest). The game's U is never touched, so its composite gives the scene alone: the monitor and the eyes have
   no HUD while the split runs.
5. The split runs only while the headset draws the UI layer (refreshed every headset frame, lapses after 0.5 s):
   with the headset off or paused the monitor gets its HUD back. It starts and stops between frames.

## 2b. Which target is the UI's: the rule (`src/ui/UiJudge.h`, ui_judge_selftest)

A UI clear makes a target a candidate (at most 8 are kept). Every clear, bind and draw of a candidate is counted in
windows of 10 Presents (lists are recorded ahead and on many threads, so no rule needs an order, and a frame's
overlap is one part in ten).

| | Rule | Limit | Seen: U | S, X |
|---|---|---|---|---|
| For | the UI's clear, once a frame | 7 to 13 a window | 10 | S 0 in play, X 10 |
| For | drawn into, alone, with a depth-stencil | 5 or more a window | 150 at the title, about 1300 in play | 0 |
| **Against** | bound as one of several targets | 1 is enough | 0 | X about 60 |
| **Against** | bound with no depth-stencil | 1 is enough | 0 | S 10 |
| **Against** | cleared to another colour | 1 is enough | 0 | - |
| Against | cleared more often | over 15 a window | 10 | - |
| Against | many recording threads | over 5 in a window | 2 or 3 | S about 12 |
| Against | bound very often | over 64 a frame | about 21 | S about 80 |

- **Learned** after 30 frames of "for" with nothing against, and only while exactly **one** candidate is so. Two:
  neither is taken.
- **Let go** at once, inside the very call that shows something against it; it must then be clean for 600 frames.
  Also let go after 20 frames without its clear.
- **When unsure, nothing is redirected:** the HUD stays in the game's image, as without the mod.

**Why it cannot take a scene target.** Two locks, each enough alone:
1. *A bind with no depth-stencil, or with several targets, is never redirected*, whatever was learned: `Bind` says no
   before it looks at what is known. The game writes S with no depth and X with four others, so the scene's writes
   cannot reach our texture, not even in the first frame of a wrong guess.
2. *S and X cannot be learned.* X is refused at its first bind. S at the title has the clear but no draws, so it is
   never clean; in play its first tone map refuses it.

The self-test plays the recorded frames through it: the title, then play, as in run 55 (S is never redirected in 600
frames), and every way the scene's five targets could share memory with each other (3125 ways: no scene bind
redirected, U known in all). What is left: a frame of AC6 that nobody recorded, in which U itself is written with no
depth. Then the HUD goes back into the game's image, and the log says why.

## 2c. The failure of runs 53 to 55, and the safety net

**What was redirected** [live]. The old rule learned a target for good from ONE UI clear. The log's per-second
lines, divided by the presents:

| | UI clears a frame | binds of the learned targets a frame | of these with no depth-stencil |
|---|---|---|---|
| Title (2 learned in the same millisecond) | 2.00 (S, U) | 15 to 16 | 0.00 |
| Garage, play | 2.00 (X, U) | about 104 | **1.00** |
| Pause menu | 1.00 (U) | 21 | 0.00 |

The composite and the back buffer are written with no depth in the title and the pause menu too, and count 0.00
there, so neither was learned. The one bind with no depth that comes only with a scene is the tone map's, `p54`: the
write of S. It went to our texture. S kept the picture from before the split, the composite went on reading S, and
the back buffer showed the same picture while the game ran (run55.mp4, 0 to 8 s: nothing changes but the recording's
own key frames, about one a second, and their refinement). The other 83 binds are the scene lists' resting binds. That S is what the title
taught it is inferred (those logs have no ids); the new `watch` lines name each target.

**The safety net** (`src/ui/SceneWatch.h`, `src/ui/UiLook.cpp`, scene_watch_selftest). While the split runs, every
eighth Present reads nine small patches of the back buffer (64 x 4 each) back from the GPU, without waiting. The
split goes off **for the session** when the patches stay the same while the game draws its scene (binds of three
targets or more with a depth) and the camera the mod wrote moves:

| | The same | For | The camera |
|---|---|---|---|
| Exact | to the last bit | 1.5 s (6 s if all one colour) | turned 2 deg or moved 0.25 |
| Tolerant (a dither or grain over a frozen picture) | each patch's mean within 0.5 of 255, with 8 of contrast between the patches | 4 s | turned 10 deg or moved 2 |

The log then says `ui: *** THE SPLIT IS OFF FOR THIS SESSION: the game's scene stopped reaching the back buffer.
***` and the figures. From the next frame nothing is redirected, and the HUD is in the game's image again. Run 55
as recorded trips it after 1.53 s. It only watches when the mod writes the camera (native stereo): without that there
is nothing to compare the picture with. The pause menu keeps a still picture on purpose and draws no scene, so
it does not count.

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

**The screen of menus, the garage and scenes is bent the same way** since the evening of 2026-12-22 (the owner: "Cut scenes and menus
should be curved as well"): one cylinder layer about the place the head had when the screen was placed, as far and as wide to the eye as
the flat one was (`src/xr/ScreenMath.h` CurveScreen, `screen_math_selftest`). `curve off` flattens both; a runtime without the layer keeps
the flat one. Not seen in a headset yet.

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

## 3c. The reticle on its own layer, locked to the head (2026-12-22, `feat/reticle-layer`)

The owner: "the reticle needs to be on a separate layer and constantly locked to your head ... in real time because we're
aiming with that." In play the one UI image is shown on two layers:

| Layer | Holds | Where |
|---|---|---|
| the reticle's (`src/xr/XrReticle.cpp`) | the reticle, its arcs (ammunition, heat, reload), the lock marks with distance, the enemy's gauges | a quad in the headset's VIEW space: the runtime keeps it before the eyes itself, no head pose of ours in it |
| the panel (3b) | AP, expansion, repair, energy, ammunition lower right, compass, side scales, the radio's lines | as before |

**Which pixel goes where** (`src/ui/ReticleSplit.h`, the same formula in `UiConvert.cpp`'s shader): a share `w` for the
reticle's layer, `1 - w` for the panel. `w` is 1 in `reticle_region`, less the band `reticle_messages` and the hint box `reticle_hints`, and round the
locked enemy; the edges fade over 16 pixels of 1440. By regions, not by draw calls: the UI's 130 or so draws come in a few
lists and nothing we read tells them apart.

**Under lock the game moves the reticle onto the enemy**, anywhere in the image [video, run64, run68]. So a circle of 0.205
image heights goes with it: `UiSplit.cpp` puts the target's point (PlayerIns +0x5F0) through the image's own camera.

**Size and place.** As large as the game drew it (the picture's tangents, 1.597 x 0.898), so a lock mark lies on its enemy; 60 m
away, as the aim dots: from there on the two eyes see it less than a pixel apart from the far scene. The reticle's cross is
2.2 deg above straight ahead, 26 deg across its circle (8.6 deg on the panel).

**When.** In play only: the eyes show the game, no pause known, and three images in a row with the scene drawn. A menu over the game
stops the scene in its own image: after two of those, all of the HUD is on the panel. Both layers come from the same image, so
nothing is there twice or missing.

**The words** (read live):

| Word | |
|---|---|
| `reticle head` / `reticle panel` | its own layer (the default) / all on the panel, as before |
| `reticle_scale 1.0` | 0.2 to 2, about the cross: the aim stays; lock marks lie on their enemies only at 1 |
| `reticle_region 0.06 0 0.94 0.775` | left top right bottom, fractions of the image |
| `reticle_messages 0 0 0.8 0.21` / `off` | the band that stays on the panel: the radio's lines, the task at the left |
| `reticle_hints 0 0.535 0.315 0.743` / `off` | the game's hint box at the left edge, whole on the panel |
| `reticle_follow on` / `off` | the circle round a locked enemy |
| `reticle_distance 60` | metres |

`dump` also writes `rubiconvr_hud_head.png`, the part on the reticle's layer. Log: `xr ui: the reticle is on its own layer,
locked to the head: ...`, `xr ui: the reticle is on the panel again (...)`.

**Cost** [measured, `ui_convert_selftest` on the PC's GPU]: one draw of 2272 x 1126 px, 0.020 ms (the panel's: 0.008). What Virtual
Desktop pays for one more layer is not measured.

**Limits.**
- The reticle is with the head, the enemy with the picture: while the head turns, a lock mark leaves its enemy by the picture's
  delay (after the headset's own correction) and comes back when the head is still.
- The region's edge cuts: a mark of another enemy that crosses it is on the panel beyond it, smaller and elsewhere. A locked
  enemy's circle takes the piece of an instrument it covers along.
- At true size the reticle's arcs reach down to 11.8 deg below straight ahead: they touch the panel's energy bar (10.9 to
  11.9 deg below, `tilt 0`), and cross it when the head looks down. The radio's line (11 to 13 deg up) is inside the circle's
  top. `reticle_scale 0.85` or `tilt 8` parts the bar and the arcs.
- The hint box ("Hold RB: RSW Multi-Lock Attack") and the task ("Reach the catapult") were cut in two at the region's left edge in the
  first mission (run81, the owner: "The hint ui does not render correctly"; `dump`'s pictures show it). Both are whole on the panel now.
  Not seen: a boss's bar.

## 4. The switch, the log and the live test

`rubiconvr_vr_ui.txt` next to `armoredcore6.exe` (words, any order): `watch` (the default for an empty file) / `on`
/ `off`; `coverage` / `transmittance`; `size 55`; `distance 1.6` (the flat quad); `curve on|off` (or `flat`),
`radius 1.4`, `angle 60`, `scale 1.0`, `tilt 8` (section 3b; the layout words are read live); `reticle head|panel` and the
`reticle_...` words (section 3c, live); `dump` (live). Needs the VR screen (not `rubiconvr_flat.txt`).
With native stereo (`rubiconvr_native.txt`) the split runs inside the list mirror's detours; with the probe alone
(`rubiconvr_ns_probe.txt`) its own list hooks go over the probe's (section 5).

**`dump`** (live): every time the file is saved with this word in it, the next frame is written next to the game, on a
thread of its own: `rubiconvr_back.png` (the back buffer: the scene without its HUD while the split runs),
`rubiconvr_hud.png` (our HUD texture's colours) and `rubiconvr_hud_alpha.png` (its alpha as grey: white is nothing
drawn). The log says how much of the HUD texture is drawn into: a HUD is a few percent, a scene all of it. A `dump`
that is already in the file when the game starts waits for the next save. Without the split only the back buffer is
written.

Log lines (`rubiconvr.log`):
- `ui: rubiconvr_vr_ui.txt is next to the game: the VR UI is watch|on (alpha read as ...)`
- `ui: ... hooked at ... (D3D12Core.dll)` (5 methods and D3D12CreateDevice; with the probe alone, the 4 list methods)
- with native stereo instead: `ui: native stereo is on: the UI split runs inside the list mirror's OMSetRenderTargets
  and ClearRenderTargetView detours, ...` and, at the swap chain, `ui: the list mirror's OMSetRenderTargets and
  ClearRenderTargetView detours are in: the UI split rides on them` (or `... are NOT hooked: the UI split cannot
  run ...`)
- `ui: the game's output is 2560x1440: the UI target is looked for at that size`
- `ui: the UI target is resource <id>: 2560x1440, cleared once a frame, drawn into with a depth-stencil, and nothing
  the scene's targets do, for 30 frames`
- `ui: resource <id> (cleared as the UI target is) is the scene's: <why>`: a candidate refused (S, X)
- `ui: resource <id> is NOT taken for the UI target any more: <why>; ...` and `ui: two targets look like the UI's:
  neither is taken`
- every 5 s: `ui: per second: 72.0 presents, 72.0 clears of the UI target, N binds of it, R redirected to ours, C UI
  images copied, 0.0 skipped; splitting|watching only|no UI target known|OFF for the session ...`, then one line a
  candidate: `ui: target <id> IS THE UI: a frame: 1.00 clears, 21.0 binds (0.00 with no depth, 0.00 with other
  targets), 130.0 draws; 2 recording thread(s); clean for 30 of 30 frames`, or `... is not taken (<why>): ...`
- `ui: *** THE SPLIT IS OFF FOR THIS SESSION: ... ***` (section 2c); `ui: dump: ...`
- `xr ui: the HUD quad 1.62 x 0.91 m at 1.4 m (60.0 x 36.0 deg, corners 33.5 deg out); its image 1400x788 ...`
- `xr ui: the game's UI is on its own quad in the headset`, `xr ui: the HUD is placed 1.4 m in front of the head`

**The live test** (started from the launcher; `watch`, `on` and `off` need a restart).

1. **`watch` first.** The title, the garage, a mission for a minute with the head turning, the pause menu, back. The
   game must look as without the file. Then the log. Before `on`, in at least five 5-second blocks in a row in play
   **and** in the pause menu:

   | Line | Must be |
   |---|---|
   | `IS THE UI` | exactly one line a block, the same id throughout |
   | its clears a frame | 0.9 to 1.1 |
   | its binds a frame | 21 in the pause menu; 12 to 45 in play (an estimate) |
   | **with no depth** | **0.00** |
   | **with other targets** | **0.00** |
   | its draws a frame | more than 1 |
   | recording threads | 2 or 3 |
   | clean | `30 of 30` (`600 of 600` if it had been let go) |
   | in play, the scene's targets | listed as `is not taken`: one with about 80 binds and **1.00 with no depth**, one with 1.00 clears and 5 to 7 binds, all of them with other targets |
   | the per-second line | `0.0 redirected to ours`, `watching only` |
   | after `the UI target is resource` | no `NOT taken for the UI target any more`, no `two targets look like the UI's` |

   Any other number: do not go on; send the log.
2. **`on`.** The numbers above still hold, and `redirected to ours` = `binds of it` (21 to 45 times the presents; about
   104 times them is the old failure). Watch the **monitor** while turning the head: the picture must move, with no
   HUD in it. No `THE SPLIT IS OFF FOR THIS SESSION`.
3. **`on dump`**, saved while in play: `rubiconvr_hud.png` holds the HUD only, `rubiconvr_back.png` the scene of that
   moment without a HUD.
4. In the headset: the HUD on its own panel, sharp, with see-through edges. If it is a dark sheet over everything or
   missing, the alpha guess is inverted: add `coverage`. No flicker of the HUD in the eyes (a missed bind); the
   frame rate as before.

## 5. With native stereo (`feat/int-vrui`, merged onto `feat/eye-render`)

Native stereo records every command the game puts in a DIRECT list into a mirror list of ours (render/ListMirror.cpp)
and runs the frame's mirrors again at Present for the right eye (render/NsReplay.cpp). If the split ran in a detour
under the mirror's, the mirror would record the game's own UI target and the right eye's replay would draw the HUD
into the game's U, so the right eye's image would have it baked in. So, by `ui::PlanHooks` (ui/UiPass.h,
ui_pass_selftest):

| Switches | Who calls `OnCreateRtv` | Who calls `RedirectTargets` / `OnClearRtv` / `OnDraw` |
|---|---|---|
| `rubiconvr_native.txt` (it arms the probe; the mirror is hooked over the probe's list hooks) | the probe's `HkCreateRtv` | **the mirror's detours** (`listmirror::SetTargetHooks`, registered by `uihooks::Start`) |
| `rubiconvr_ns_probe.txt` alone | the probe's `HkCreateRtv` | ui/UiHooks' own list hooks, installed after the probe's (outermost) |
| neither | ui/UiHooks | ui/UiHooks |

1. **The bind** (`render/ListMirror.cpp`, `Fwd<...>::SetTargets`): at every `OMSetRenderTargets` the mirror's detour
   asks the split FIRST (`TargetRedirect`: the list, all the targets' and the depth target's descriptors); when it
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
   the UI lists would save that, but leaving whole lists out of the replay
   changes which transitions it restores (the UI lists bind the scene's D32S8 too) and needs live evidence first;
   it stays an optimisation for later.
5. **When it splits** (`ui::SplitWanted`, xr/XrScreen.cpp): with the stereo layer set up (`xrstereo::Active`), only
   while it is live (`xrstereo::Live`: eye pairs come, whether or not that headset frame renders, so a frame the
   runtime skips never flips the split); menus, the garage and loads (no pairs: the theater screen) keep the HUD in
   the game's image. Without the stereo layer (M1's screen), always, as on main. In the pause menu the last eye pair
   stays up only while the split is really running (`uisplit::Splitting`, xr/XrStereo.cpp); if the UI target is not
   known or the safety net has tripped, the theater screen shows the menu.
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
list mirror's ... detours are in` lines; in a mission, `ui: the split is ON: ...` and the numbers of section 4's step 2,
with `splitting (the eyes get no UI)`; in a menu or the garage, `ui: the split is off: ...`. In the headset: no HUD in EITHER eye (close one eye, then the other), the HUD once on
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
- Whether S is what the title taught the old rule [inferred, section 2c]: `watch` shows it by id.
- A double-buffered UI target would show as two candidates with half a clear a frame each, and neither would be
  taken (the HUD stays in the game's image). Runs 53 to 55 speak against it: 1.00 clears a frame in the pause menu.
- Frames nobody recorded (cutscenes, a mission's briefing, the results screen, the assembly's 3D view): if U does
  there what only the scene's targets do elsewhere, it is let go and the log says why. The rule then needs that frame.
- RTVs copied with `CopyDescriptorsSimple` are followed when the probe is armed (native stereo arms it); those copied
  with `CopyDescriptors` (ranges) are not. A bind through one is not seen as a candidate's, so it is not redirected.
- The safety net needs the camera the mod writes: with M1's flat screen alone nothing watches the picture.
- The cockpit-like world-space markers (lock-on boxes) are part of the UI target, so they are on the flat quad at
  1.4 m, not at the target's depth. Fine for a first build; per-element placement is option (c), later.
- The HUD on the monitor disappears while the split runs (the game's U is empty). Intended in VR; the spectator view (section 8) brings it back.

## 8. The spectator view: the window as the pilot sees it (2026-12-23, `feat/spectator`)

The owner: "We need to capture the VR UI so people can see it". A screen recorder films the game's window, and the window had one eye's raw
picture: no display, no reticle, no menus on their curve, the stairs along edges unsmoothed. Those are layers of their own, and only the headset
puts them together. With `on` in `rubiconvr_spectator.txt`, or **Spectator** on the launcher's Graphics page, the window shows what one eye sees. Off as it
ships. **Not seen in a running game yet:** the self-tests below are all there is.

**The way chosen: put together in the mod, at the end of Present, into the window's own picture.**

| | Way | Why, why not |
|---|---|---|
| **(a)** | **we draw it into the back buffer at Present** | every layer's image, place and shape is ours already; whatever records the window gets it, with any headset; on the game's own queue nothing waits |
| (b) | a window of our own | a second swap chain with a clock of its own, a second window to find, to focus and to record; its sound is another program's |
| (c) | the runtime's mirror | Virtual Desktop has its own way, SteamVR another, others none; what it shows, and how wide, is not ours |

**What happens at a Present** (`src/spectator/`): after the split took its copy (section 2) and before the right eye is drawn, the display's image is copied
into a texture of ours; when the eye asked for is finished (magazines, sword and slash are in it by then), its picture too; when every image for the headset
is copied out, one triangle draws the window. For each of the window's pixels the shader follows the ray through the eye to every layer, as the runtime
does: the picture by its direction, a quad as a plane, the display and the menus' screen as a cylinder seen from inside. Order and blending are the
headset's: picture, the guns' lines, reticle, display; premultiplied, in linear light, with the colour fit of section 3.

- **One moment.** A picture is drawn from the head of one headset frame, and the layers of that very frame are put on it (`History`); the display's image is the one
  drawn with it; the guns' lines are worked out again for that picture, by the code the headset's come from (`aim::PlaceMarks`).
- **One Present late.** By then the camera guard has judged the picture: one the headset does not get never flashes in a recording. If one is missing, the
  last stays.
- **Edges.** The game's own smoothing is off and ours runs on the way to the headset, so the window had raw edges. The same pass runs here.
- **The pause menu:** as in the headset: the last picture stands, the menu is on the panel, and the picture's end shows when the head turns away.
- **Trouble:** any failure leaves the game's own picture in the window, and says why, once.

**How wide.** The game draws 116 x 84 degrees for each eye, and an eye sees 94 of them, not in the middle.

| Word | The window shows (Quest 3) |
|---|---|
| `wide` (as it ships) | 90 x 59 degrees, full, straight ahead in its middle, where the reticle is: the most that surely is in the eye's picture on both sides. The display takes 58 % of the width |
| `fov 110` | with `wide`: so many degrees across, up to the picture's 116. More of the world, everything smaller. With `cut` in `rubiconvr_native.txt` (off as it ships) no more than 90: what is further out is not drawn |
| `eye` | all the eye sees, 94 x 84 degrees, black to the left and right |

**All words** (read live, any order; `on` and `off` on a line of their own):

| Word | |
|---|---|
| `on` / `off` | |
| `right` / `left` | whose eye (right) |
| `hud on` / `hud off` | with or without the display, the reticle and the guns' lines (on) |
| `menus screen` / `menus window` | menus and scenes on their curved screen with the dark round it, as the pilot has it; or straight in the window, as without us (screen) |
| `calm on` / `calm off` | the head's small movements evened out for whoever watches, 85 degrees wide then; the headset is not touched (off) |
| `edges on` / `edges off` | (on) |
| `hide 0.7 0 1 0.1` / `hide off` | a part of the menus' picture left black: left, top, right, bottom, fractions of it. For a name one does not want in a stream; where the game writes yours you have to see for yourself |

**What it costs** [measured, `spectator_pass_selftest` on the PC's RX 9070 XT, all layers, 2026-12-23]: at 2560 x 1440 **0.3 ms** of the graphics card a frame in play
(0.05 the two copies, 0.06 the edges, 0.19 the drawing), 0.15 ms in a menu; at 3840 x 2160 0.65 and 0.33. About 0.25 ms of the Present thread. 125 MB of video memory at
2560 x 1440, 280 at 3840 x 2160, freed two seconds after `off`. That is 2 % of a frame at 72 a second on a fast card and more on a small one: off as it ships.

**Recording it.** Anything that films the window has it. OBS: "Window Capture". Its "Game Capture" takes the picture before the game's Present goes on [OBS's source,
`dxgi-capture.cpp`], so perhaps before we have drawn into it; with "Capture third-party overlays" it takes it afterwards [not tried]. The window gets one picture for each of the headset's, 72 a second: film at 72, or at 36, for even motion.

**Not in it:** Virtual Desktop's and the headset's own menus; what the runtime does between two pictures (it moves the last one with the head); the headset's sharpening and
its lens. HDR: the layers are mixed as for an ordinary window, and look too dark or too bright [guess].

**The log.** `spectator: rubiconvr_spectator.txt: on: ...`, `spectator: ready for a window's picture of 2560x1440 ...`, `spectator: the window shows what the right eye sees: 90.0 x 58.7
degrees on 2560x1440; the picture, the display on its curve, the reticle locked to the head` (once for each kind: a menu on its screen, a pause, play); every 5 s how many Presents were drawn, how many were left as the game's and why, and the
cost; `spectator: the window shows the game's own picture: <why>`.

**Tests.** `spectator_selftest`: the words; the views' numbers; the ray against points whose place other parts say (`HudPoint`, `HeadView`, `CurveScreen`), for turned, tilted and moved
heads; a Present in play, in a pause and in a menu. `spectator_live_selftest`: made-up Presents and headset frames through all of it, a picture kept back, the headset off, another window
size, `off`. `spectator_pass_selftest`: eleven made-up scenes on Windows' software device with the debug layer and on the PC's card, each pixel against a slow ray
tracer that shares no formula with the shader (`tests/spectator_reference.h`); the headset's images the same bytes with the view on and off; a GPU that stands still, and nobody waits; the cost.

## Files and tests

- `src/ui/UiPass.h`: the switch's words, the UI clear, the shape of a UI pass, the probe-line parser; who calls the
  split (`PlanHooks`) and when it runs (`SplitWanted`).
- `src/ui/UiJudge.h`: which target is the UI's (section 2b); `src/ui/SceneWatch.h`: the safety net (2c);
  `src/ui/UiLook.h/.cpp`: the back buffer's patches and the `dump`.
- `src/ui/UiMath.h`: the quad's size from the headset, the colour fit.
- `src/ui/HudCurve.h`: the curved HUD's cylinder (angle, height, tilt, corners, image size) and the layers' poses
  (hud_curve_selftest, with the layout words).
- `src/ui/UiSplit.h/.cpp`: the redirect and the ring; `src/ui/UiHooks.h/.cpp`: its own D3D12 hooks, or (native
  stereo) the adapters the list mirror calls.
- `src/ui/UiConvert.h/.cpp`: the shader (filter + colour fit); `src/xr/XrUi.h/.cpp`: the swapchain, follow, layer.
- Wired in: `src/loader/AsiMain.cpp` (Configure, hooks), `src/render/PresentHook.cpp` (OnPresent before the
  replay, Drain, late hooks), `src/xr/XrScreen.cpp` (Begin, End, Frame with `SplitWanted`, Recentred; two layers),
  `src/render/ListMirror.cpp` (`SetTargetHooks`: the redirect before the mirror records), `src/render/NsProbe.cpp`
  (`HkCreateRtv` calls `OnCreateRtv`, `HkCopyDescriptors` calls `OnCopyRtvs`), `src/xr/XrStereo.cpp` (`Active`,
  `Live`, and `Splitting` for the pause menu).
- `ui_judge_selftest` (recorded frames of the title, a menu and play; run 55's failure), `scene_watch_selftest`,
  `ui_pass_selftest` (the run6 lines, `PlanHooks`, `SplitWanted`), `ui_math_selftest` (sizing, colour fit), `ui_convert_selftest` (the shader on
  the GPU against the maths; SKIP without a GPU).
