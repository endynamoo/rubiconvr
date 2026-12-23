# Each eye's own history: what a temporal upscaler needs, and where it comes from

FSR 4 and DLSS turn many small images into one sharp and calm one. For that each eye needs, every frame: the scene's colour,
its depth, where every pixel was in THAT eye's last image, the sub-pixel offset it was drawn with, and a word when to start
again. This page says where each comes from, what is built, and what still has to be seen live.

[static]: read from the game's file or our source. [live]: read from a log or seen. [measured]: offline on this code.
[guess]: neither.

**State (2026-12-23): `fsr` with each eye's own history flew in run92 and is good: 72 of 72 pairs a second with their history, none failed, 1.7 to 2.1 ms an eye, 72 pictures a
second throughout; far lines "better" than what ships, and nothing that bothers in quick turns, boosts and shots. The depth is there as section 2 b says. `jitter on` was given up by itself after 1.3 s: the frames were
drawn with another offset than the one asked for. That was a fault of ours, mended since (section 2 c), not flown again yet. `dlss` takes the same inputs and has never run. What ships is
`spatial`.
The game's Antialiasing ships as DISABLE since the edges of our own (`edges smaa`), so section 1 describes HIGH, which a player may still set.**

## 1. The game's own TAA with two eyes (Antialiasing HIGH, as we ship)

**The left eye blends the picture the RIGHT eye wrote last frame. The right eye blends its own.** [static, from the order below;
not yet seen live: the probe in section 7 shows it]

What the TAA does, from its code (the pass at +0x23E8FF0, its setup at +0x23E7AB0):

| Pair | Format | What |
| --- | --- | --- |
| `TempAA Copy Buff[0]`, `[1]` (object +0xF0, +0xF8) | R11G11B10F | The blended colour: the history |
| `Motion Vector[0]`, `[1]` (+0x100, +0x108) | RG16F | The widened vectors, now and last time |
| the stencil masks (+0x110, +0x118) | R8_UINT | What each pixel was, now and last time |

- One index (+0x120) serves all three pairs. The pass reads `[1 - index]`, writes `[index]`, copies `[index]` back into the
  scene's colour, and turns the index over **while it records**. [static]
- Our right eye is the same recorded lists again, so both eyes of frame N read the same three textures and write the same three.
  [static] Their formats and the order of the passes are in run 10's probe (list 6: `[R8_UINT, RG16F]`, then two R11G11B10F). [live]
- So after frame N `[index]` holds the right eye's result: it ran last. Frame N+1 reads it for both.

**What that looks like** [guess]: the left eye never builds up a history of its own. It gets one share of a picture taken an eye's
distance to the side, limited to the colours round each pixel: near things softer or doubled, far ones almost right. It is
different in the two eyes, so it does not explain run 86's flashes, which were the same in both.

**The right eye's motion passes use its own last camera.** Every view-projection in the frame's constants that belongs to one of
our last six cameras is moved by the eye distance, this frame's and earlier ones alike (nstereo/EyeScan.h). [static] In run 85,
with Antialiasing HIGH, 5 to 11 a frame belonged to earlier cameras while moving. [live] That those are the motion passes' is a
[guess]. One matrix is missed: the TAA's own product of last and this view-projection (parameter block +0xC0, its
`EnableReproj` way), which matches no camera. It is wrong for the right eye by (1 - R) times the eye distance, R being the turn between two
frames: at 100 degrees a second about 1 cm in the game's scale, a pixel at 10 m. Not worth a patch.

### Giving each eye its own

Two sets of our own textures, L and R, and four copies a frame, all on the game's queue at Present, where we already copy:

1. The left eye's lists have run: `[index]` -> L.
2. Before the replay: R -> `[1 - index]` (what the right eye wrote a frame ago; the left has read this texture and is done with it).
3. After the replay: `[index]` -> R.
4. Then: L -> `[index]`, for the left eye of the next frame.

- **Which texture is which**: the target of the first R11G11B10F pass after the `[R8_UINT, RG16F]` pass, each frame. The two
  take turns. [static; nstereo/FrameStory.h finds them]
- **Their states**: `[index]` from the frame's own transitions, as for the depth. `[1 - index]` may have none in this frame, so
  its state is the last one seen in the frame before; without one, nothing is copied. The replay begins with our
  transitions back to the frame's first states, so the copies of step 2 go before those, in the same list.
- **Memory**: 2 x 33 MB at 2560x1440 for all three pairs, 2 x 15 MB for the colour alone.
- **Time**: four copies of the colour. One took 0.026 ms, the vectors 0.018, the stencil 0.017 on an RX 9000 card [measured], but from
  an empty texture, which the card keeps compressed. By memory traffic alone (30 MB a copy) allow twice that: 0.1 to 0.2 ms a
  frame for the colour, 0.3 to 0.5 for all three [guess].
- **Start with the colour alone.** The other two only decide how much of the history counts.

**A cheap way to see whether the history is at fault**: the TAA object has a byte `has history` (+0x130). At 0 the setup counts
from one again and takes the game's own `SingleFrameAA` path (`TempAAFirstFrame.ppo`), which reads no history. [static] It would
need a way to that object through src/bridge, which is not found yet.

### What else remembers the last frame

| What | Evidence | With the settings we ship |
| --- | --- | --- |
| Motion blur | its own passes | off [live] |
| Depth of field (`TemporalFeedbackWeight`) | [static] | off [live] |
| SSAO (`PrevFrame Strengh`, `Depth Aware`, `Depth Reject Rate`) | [static] | LOW: whether that way still uses it is open |
| Volumetric fog (`VolumetricFog DirLight EnableReproj`, `InjectingReprojEnabled`) | [static] | LOW: open |
| The sun's shadow volume (`GXViewSpaceShadowVolume_...Reproj`) | [static] | open |
| The bloom's bright parts (`ToneMap_BrightPassTemporalPS.ppo`) | [static] | open |
| Auto exposure | [static] a value carried from frame to frame | both eyes drive it: it may adapt twice as fast. Hardly a picture fault |

All that take turns between two textures have the same fault and the same cure. The probe names every texture that is written in
every second frame, with its size, format and state.

## 2. The design

Everything is taken **after** the game is done with an eye, at Present, and worked out on the headset's own queue. The game's
threads and its queue do two copies more than today.

| Input | Where from | State |
| --- | --- | --- |
| Colour | the eye's finished image, which we copy already; the HUD is not in it (the VR UI's split) | built |
| Depth | the scene's depth target, copied beside the image, left before the replay and right after it | built |
| Vectors | a compute pass of ours: the depth, this image's camera and the same eye's last one | built |
| Jitter | the camera's own lens shift, written with the camera; told only if the frame's constants show it | built; mended after run92 |
| Planes | the frame's own projection: near 1 m, far 10 km [live] | built |
| Exposure | the upscaler's own (auto) | as today |
| Start again | first image, no camera, another size, a gap, a jump of 25 m or 60 degrees, no depth, the same frame twice | built |

### a. Motion vectors: three ways compared

| Way | Standing world | Enemies, shots | Your own arms | Needs |
| --- | --- | --- | --- | --- |
| **A. Ours from depth and cameras, Antialiasing DISABLE** (built) | exact | no vector: as today or a little worse | handled: near pixels are also tried as part of the AC, and the way the last image agrees with is taken | nothing unknown but the jitter's place |
| B. The game's own vectors, Antialiasing HIGH | exact | exact | exact, if VRIK's arms are in them [guess] | the picture before the TAA, or the TAA held at its single-frame path (section 1); the meaning of its RG16F values |
| C. A for the world, B's texture for what moves | exact | exact | exact | as B, but an error in B's part harms only what moves |

**A now, C next.** A has no unknown that can harm the game. C adds the one thing A cannot have.

- **Enemies without vectors** [measured, FSR 4.1.2]: no better than today's `fsr` (error 4.56 against 4.44, flicker the same),
  still better than `spatial` (5.05). With true vectors 3.06, and a third less flicker. So C is worth a third, on what moves.
- **The mask does nothing with FSR 4.1.2** [measured]: a mask that marks every pixel gives the same picture. It is built for other
  upscalers (`mask on`), and is off.
- **Shots and effects** have no depth of their own [guess] and take the vector of what is behind them: a short trail.

### b. Copying colour and depth safely

- **Left**: at Present before the replay is submitted. **Right**: after the replay's lists. Both exactly where the images are copied
  today (render/NsReplay.cpp, xr/GameEyeSource.cpp).
- **The state** is never assumed. It is the last transition of the depth in the lists that just ran. No transition: no copy.
  Magazines have been drawn against the same depth under the same rule since run 70, both eyes, with no device removed. [live]
- **Only the depth's plane** is moved and copied (D32 S8 into R32), so the stencil's state does not matter. Allowed and exact on
  WARP and on a real card, debug layer silent. [measured]
- The HUD's passes have a depth target of the same size of their own or bind the scene's; either way the depth at Present still
  hides magazines correctly. [live]
- **Refused**: another size than the image, more than one sample, an unknown format (logged once).
- **Cost**: one copy an eye, at least 0.02 ms [measured as in section 1]; 15 MB a slot, 117 MB for the two rings' eight, 177 with `buffer`.

### c. The jitter

- The game's camera has a lens shift, right (+0xE4 and four copies) and up (+0x108 and four copies), as a share of the image's height. It is written with the
  camera, through the same checked writes as the near plane, so culling, the scene and our right eye all follow it by themselves.
- **Its way to the picture** [static, 1.9.0.0]: slot 0, all six lens values, into the scene's own camera (+0x151EC1D, copied by +0x6BFE50); that one into the renderer's view
  (+0x12904D0: the shift lands at the view's +0x98 and +0x9C); the view to the render thread (+0x2466FB0), whose projections are made by +0x23A7790: the window by
  +0x23A84B0, which moves it by the shift, and then the game's own sub-pixel offset, in pixels, from the view's +0x74 and +0x78, if a byte at +0x4F71D85 says so.
- **What went wrong in run92**: the game copies its slots from one another in every frame, 3 into 1 and 1 into 0. So what we found in slots 1 and 0 was mostly our own shift, copied, and we
  took it for the game's and added ours to it: two or three jitters in the frame drawn. [static, and by our own code; the log did not say what was drawn with.] That the shift does arrive
  is [live]: right after it was given up, 3 pairs were still drawn with an offset, which the game does not make with DISABLE. Now a value of ours is known in whichever slot it stands, and the log says what was
  asked for and what was drawn.
- **The game's own way**, the view's +0x74 and +0x78, is what Antialiasing HIGH feeds: two offsets by turns, (0, -0.167) and (-0.25, +0.167) px [live, in the flat game]. Who writes them was not found. It is not
  needed as long as the lens shift does it.
- Nothing is written unless all ten numbers there are nearly 0 and alike; else it is refused and the log says so.
- The offsets are Halton (2, 3), 18 of them for 2082 -> 3151, for DLAA 16 (NVIDIA's guide wants at least that, AMD's rule would give 8). Both
  eyes of a frame share one; their histories are separate.
- **What is told is what was drawn**: native stereo's worker reads the offset out of the frame's own projections. If it is the one
  asked for, a neighbour frame's (a frame drawn from the camera before), or one with a sign turned (which way the lens shift goes is only
  [static]), it is told as it was drawn. Any other is not ours, and none is told: with Antialiasing HIGH the game's TAA adds its own and
  takes it out again.
- **It is asked for only while it is of use**: after 30 pairs in a row with all inputs, and no longer when one comes without. Else `spatial`
  or a single-frame picture would show it as shaking. When 90 pairs in a row are not drawn with it, or its place is no lens shift, it is
  given up until the file changes, the history goes on, and the log says so.
- What else reads those matrices sees at most half a pixel; the right eye's patch allows 0.02 (ours: 0.0004). [static]
- **Without a jitter** a history still helps [measured]: standing, the flicker falls by 27 % and the error by 9 %; turning, 31 and 27 %. With it
  33 and 31 %; turning about the same, since the turning does the jitter's work.
- The same two numbers could make each eye's view off its axis, as the headset's is: about 17 % of the pixels are drawn for nothing today.

### d. Exposure and the point before the tone map

The image at Present is after the tone map, 8 or 10 bits. Both upscalers take that (as a perceptual image), with a loss in bright, thin things. The
scene before the tone map is R11G11B10F, and the exposure ends in one RG32F pixel. [live, run 10] To take it from there we would
have to run the game's tone map after our upscaler, for each eye: not worth it before the rest is proven.

### e. The cost at 72 frames a second

| Each eye, 2082x1440 -> 3151x2161, an RX 9000 card | ms |
| --- | --- |
| Today, `spatial` | 0.69 to 0.71 [live, run 85] |
| Vectors, mask and kept depth | 0.08 [measured] |
| FSR 4.1.2, with a history or without | 1.45 to 1.57 [measured] |

About 1.8 ms a frame more than `spatial`, no more than today's `fsr`. A frame has 13.9 ms. Run 85 showed 72 pairs a second, so this card has the
room [guess: 1.8 ms more has not been run]. A card half as fast would pay about twice that [guess]; there the game's image has to get smaller with it. The
headset's rate is never lowered. Memory: 120 MB for both eyes' textures, the ring's depths, and FSR's own.

## 3. The offline proof

`eye_temporal_proof` (tests/, a tool): a ray-traced scene with thin floor lines, rails, cables, window rows and a fence, a moving enemy and a gun fixed to the
AC, drawn as the game draws an eye, one sample a pixel, and put through the mod's own code. Compared with 16 samples for each
output pixel. Steps of 255, 44 images a case. The scene has **no TAA of the game's**, so "ships" here is `spatial` on a raw image:
the real one is calmer and softer than that.

| The world | Standing: error | flicker | Turning 40 deg/s: error | flicker | Boost 80 m/s: error | flicker |
| --- | --- | --- | --- | --- | --- | --- |
| `spatial` | 2.77 | 0.84 | 2.70 | 4.36 | 2.68 | 4.30 |
| `fsr`, one image at a time (today) | 2.26 | 0.86 | 2.16 | 3.53 | 2.18 | 3.64 |
| + history | 2.06 | 0.63 | 1.58 | 2.43 | 1.94 | 2.99 |
| **+ history + jitter** | **1.56** | **0.58** | **1.54** | **2.41** | **1.94** | **3.06** |
| jitter told the wrong way round | 3.10 | 0.75 | 2.57 | 3.91 | 3.22 | 4.85 |
| true vectors for everything | 1.56 | 0.57 | 1.54 | 2.41 | 1.94 | 3.06 |

- Against today's `fsr`: a third less error and flicker standing, 29 and 32 % turning, 11 and 16 % boosting.
- Our world vectors are as good as true ones: the same figures.
- A jitter with the wrong sign is worse than anything else. It is the first thing to check live.

### The same through the real path

`eye_path_proof` (tests/, a tool): both eyes of the same scene through `upscale/StereoUpscale.cpp` itself, with its switch file, its plans, its edges
and its history, for a Quest 3's lens. RX 9070 XT, FSR 4.1.2, 2082 x 1440 -> 3152 x 2166, 44 images of each eye, the world only (error | flicker in
steps of 255). The first figures with `sharpness 1`, as it ships; a picture with its history is then sharpened by half of it (below).

| `sharpness 1` | Standing | Turning 40 deg/s | Boost 80 m/s | GPU, an eye |
| --- | --- | --- | --- | --- |
| `spatial` with `edges smaa` (what ships) | 4.28 , 1.51 | 4.35 , 6.56 | 4.11 , 6.36 | 0.4 ms |
| `fsr`, `temporal off` | 5.05 , 1.88 | 5.11 , 7.04 | 4.76 , 6.81 | 1.6 ms |
| **`fsr`** | **3.07 , 1.01** | **2.51 , 3.43** | **2.44 , 3.72** | **1.7 ms** |
| `fsr`, `jitter on` | 2.35 , 0.97 | 2.39 , 3.31 | 2.44 , 3.80 | 1.7 ms |

The same with the same sharpening for all, 0.5: `spatial` 3.17 , 1.27 standing and 3.22 , 5.09 turning, `fsr` with `temporal off` 3.20 , 1.40 and 3.25 , 5.01, `fsr`
3.07 , 1.01 and 2.51 , 3.43, with the jitter 2.34 , 0.95 and 2.39 , 3.31. So a history takes away a quarter to a third of the flicker, and in motion a quarter of the
error; the jitter takes another quarter of the error off a view that stands still, and next to nothing in motion.

- **Sharpening**: full RCAS spoils a picture with a history (standing 5.41 , 1.32, with the jitter 4.30 , 1.27: no better than what ships). So it gets half of `sharpness`, or
  what `history_sharpness` says. Whether that looks sharp enough beside `spatial` at 1, only the headset can tell.
- **The two histories do not mix**: the left eye's picture is as near to itself with the right eye in another place altogether (0.62 apart) as with both runs the same
  (0.62). That much AMD's file changes by itself from about the fifteenth image on: colour, depth and vectors that go in are the same to the bit.
- **Enemies** (no vectors of their own): 5.61 , 9.89 against 6.40 , 11.15 for what ships, at `sharpness 1`; with the same sharpening a little worse (5.61 against 5.05).


## 4. The words (rubiconvr_upscale.txt)

`fsr` and `dlss` bring each eye's own history with them; one word is enough. `temporal off` takes it away again: `fsr` then draws each picture by
itself, `dlss` leaves the picture to `spatial`. `jitter on` and `mask on` are off by default. All are read again when the file changes, and off without
the file. `temporal probe`: the look of section 7, in any mode. With `spatial` no depth is copied and no lens shift is written.

If one eye lacks its depth, its lens or its camera, **both** go without a history for that pair: one eye is never sharper than the other. `fsr`
then takes the two pictures by themselves, `dlss` leaves them to `spatial`, both with `edges smaa` if it is on; the next pair starts both histories
again. A picture that goes in with its history is never smoothed first: the edges would come out another way in every frame, and that is just what
the history is to put together. What draws is said in the log when it changes for half a second or more ([UPSCALE.md](UPSCALE.md#what-draws)).

## 5. The steps, each with a go and a no-go

The game's Antialiasing stays as it ships (DISABLE) in all of them.

| Step | Words | Go | No-go |
| --- | --- | --- | --- |
| 1. The look | `temporal probe` | the depth has a state at the end; the lens shift reads 0 "as expected" | state NOT KNOWN: no depth, stop here |
| 2. A history without a jitter | `fsr` | `upscaling: fsr draws, FSR 4.1.2, Quality`; lines calmer, near things not doubled | `each picture by itself: ...` says what is missing. Trails on the world: vectors wrong; `temporal off` |
| 3. The jitter (given up in run92; mended since) | + `jitter on` | "our lens shift: written", "NOT as asked 0"; lines whole | "given up": not drawn with it. The picture shakes or blurs: `jitter off` |
| 4. The game's vectors for what moves | not built | the probe shows RG16F with these settings | they are not made with DISABLE: way B |
| 5. DLSS on the same inputs | `dlss`, on an NVIDIA card | as 3 | |

After a go in step 3, `kJitterByItself` in `src/upscale/StereoUpscaleMath.h` makes both words bring the jitter too.

## 6. Risks

- **The device** is lost only by a wrong state. There is one place that depends on the game's (the depth), under the rule above.
- **Antialiasing.** With HIGH the image has been through the game's TAA, with the left eye's fault of section 1 in it. Step 2 can run
  so; step 3 needs DISABLE. Alone that setting was "too jagged"; the history has to make up for it.
- **Relabelled frames** (the camera guard) take the other record's camera and AC, so their vectors stay right. [static]
- **`cut`** leaves the part outside the kept one undrawn: nothing of it is read.
- **A repeated or skipped frame**: the vectors span whatever lies between the two images used, so a skip costs nothing.

## 7. The one-minute look

1. In `rubiconvr_upscale.txt` add a line `temporal probe`. Nothing else changes.
2. Start a mission. Stand still 10 seconds, turn 10 seconds, boost 20 seconds, shoot at something 10 seconds.
3. Take the line out. In rubiconvr.log read the lines with `temporal probe:`

| Line | Answers |
| --- | --- |
| `the scene's depth ... leaves it in` | Step 1's go, both eyes |
| `last into the scene`, `first of the HUD` | Whether the image at Present is the bare scene |
| `motion vectors:` | Whether the game makes them with these settings (way C) |
| `the game's TAA: ... wrote history` | The history textures; "0 times the same" confirms section 1 |
| `textures take turns` | Every other memory of the last frame that both eyes share, with format and state |
| `sub-pixel offset this second` | Whether the game jitters by itself: more than one, up to 0.5 px |
| `the camera's lens shift reads` | "as expected": `jitter on` may be tried |
| `the frame's passes, in order` | Every 15 seconds: tone map, exposure, the whole order |

It makes no Direct3D call but asking a texture its size. Off, it costs one read of a flag per pass.

## 8. For whoever feeds another upscaler

`upscale/EyeTemporal.h` is the one place. Before the pair: `Prepare(device, render, format, phases, idle)` (or `Rest` when something else draws).
While it is recorded: `Pair` once (both eyes or none, `Missing` says why not), then for each eye the kept part copied into `Colour(eye)` and `Fill`, which
fills `rv::upscale::EyeInputs` (upscale/EyeUpscaler.h): `color`, `depth` (R32_FLOAT, reversed, finite far), `motionVectors` (RG16F, render pixels,
previous minus current, x right, y down, no jitter in them), `reactive` (with `mask on`), `jitter`, `mvScale` 1, `nearM`, `farM`, `frame.gameReset`. All
textures are in `NON_PIXEL_SHADER_RESOURCE`, at the kept part's size or larger (`render` says how much counts, from the corner). `Fill` sets a
descriptor heap of its own: set yours again after it. FSR and DLSS both take exactly this.
