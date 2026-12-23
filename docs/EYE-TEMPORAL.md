# Each eye's own history: what a temporal upscaler needs, and where it comes from

FSR 4 and DLSS turn many small images into one sharp and calm one. For that each eye needs, every frame: the scene's colour,
its depth, where every pixel was in THAT eye's last image, the sub-pixel offset it was drawn with, and a word when to start
again. This page says where each comes from, what is built, and what still has to be seen live.

[static]: read from the game's file or our source. [live]: read from a log or seen. [measured]: offline on this code.
[guess]: neither.

**State (2026-12-23): built and tested offline, off by default, never run in the game.**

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
| Jitter | the camera's own lens shift, written with the camera; told only if the frame's constants show it | built, place of the shift [static] |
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

- The game's camera has a lens shift, right (+0xE4 and four copies) and up (+0x108 and four copies), as a share of the image's height. The
  projection's builder (+0x23A84B0) moves its window by it. [static] It is written with the camera, through the same checked
  writes as the near plane, so culling, the scene and our right eye all follow it by themselves.
- **Never seen live.** So nothing is written unless all ten numbers there are nearly 0 and alike; else it is refused and the log says so.
- The offsets are AMD's sequence, 18 of them for 2082 -> 3151. Both eyes of a frame share one; their histories are separate.
- **What is told is what was drawn**: native stereo's worker reads the offset out of the frame's own projections. If it is not
  the one asked for, none is told. With Antialiasing HIGH the game's TAA adds its own and takes it out again, so none is right.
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

## 4. The words (rubiconvr_upscale.txt)

`temporal on` (with `fsr`), `jitter on`, `mask on`: each off by default, read again when the file changes, off without them.
`temporal probe`: the look of section 7, in any mode. Without `temporal on` no depth is copied and no lens shift is written.

If one eye lacks its depth or its lens was not read, **both** take today's path for that pair: one eye is never sharper than the other.

## 5. The steps, each with a go and a no-go

| Step | Words | Go | No-go |
| --- | --- | --- | --- |
| 1. The look | `temporal probe` | the depth has a state at the end; the lens shift reads 0 "as expected" | state NOT KNOWN: no depth, stop here |
| 2. A history without a jitter | `fsr`, `temporal on` | lines calmer, near things not doubled | trails on the world: vectors wrong; `temporal off` |
| 3. The jitter, Antialiasing DISABLE | + `jitter on` | "written", 0 "drawn with another than asked", lines whole | the picture shakes or blurs: the sign; `jitter off` |
| 4. The game's vectors for what moves | not built | the probe shows RG16F with these settings | they are not made with DISABLE: way B |
| 5. DLSS on the same inputs | `dlss` (feat/dlss) | as 3 | |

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

`rv::upscale::EyeInputs` (upscale/EyeUpscaler.h) is filled in upscale/EyeTemporal.cpp `Fill`: `color`, `depth` (R32_FLOAT, reversed, finite far),
`motionVectors` (RG16F, render pixels, previous minus current, x right, y down, no jitter in them), `reactive` (with `mask on`), `jitter`,
`mvScale` 1, `nearM`, `farM`, `frame.gameReset`. All textures are in `NON_PIXEL_SHADER_RESOURCE`, at the kept part's size or larger (`render` says how
much counts, from the corner). `Fill` sets a descriptor heap of its own: set yours again after it. No field was added or changed.
