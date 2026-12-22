# The energy blade

The owner, 2026-12-22: "the sword we will make a toggle that cost energy over time, super awesome and overpowered, we'll
tune it a little later". What the parts tell each other: `src/blade/BladeTypes.h`.

## The picture

A white-hot beam out of the AC's weapon with a coloured glow, a trail when it is swung and a flash when it comes on, drawn
into both eyes. `src/blade/BladeDraw.cpp` carries values between the threads, `BladeStory.h` decides which blade belongs into
which picture, `BladeMesh.h` and `BladeShaders.h` are the light, `BladePass.cpp` is the Direct3D pass.

**Status: built. The self-test (`blade_draw_selftest`) passes, on the software graphics card. Nothing of it has been seen in
the game yet.**

### Where it is drawn

Where the reload's magazines are (`docs/RELOAD.md`): into each finished eye image at Present, before it is copied to the
headset, with the camera that image was drawn with. Both eyes get it or neither.

- **The right frame.** At 200 m/s the AC moves about 2 m between two frames, so the newest blade would stand up to 3.7 m
  beside the weapon. Each blade is kept in the AC's own space under its game frame, and put into the world with the AC of the
  frame the picture was drawn from. The self-test: under 0.1 mm off. A missed frame is bridged by the camera's travel (4 cm
  off, instead of 1.8 m); after more than three missed frames nothing is drawn.
- **Hidden by what is in front.** By the scene's own depth, found as for the magazines. Whether that depth still holds the
  scene when the frame ends is a [guess] until it is seen live. Where none is found, or with `behind arms`, rounded sticks
  along the AC's upper arms and forearms hide it (their thickness, 0.60 and 0.55 m, is a [guess]).
- **Without a depth** the blade is over everything else: an enemy or a wall in front of it does not cover it, nor do the AC's
  hull, the weapon and the hand. The worst is at the root: the beam's round end shows on top of the weapon instead of coming
  out of it. The sticks take the glow off the forearm, and nothing more. `blade_5_depth_arms_nothing.png` shows all three.

### The light

The glow is the exact sum of the light of a line along each pixel's ray, so it is right from the side, along its length and from
inside. It is added in linear light and laid over the picture as `1 - (1 - picture)(1 - ours)`: nothing gets darker, nothing
is cut off hard at white. A fixed pattern finer than one step of the display keeps the faint glow from showing rings.
The light wavers by 5 % along the blade; its place never does.

### The trail

A ribbon through the last 12 frames at most, gone after 0.12 s, brighter with `Blade::swing`. It is kept **against the AC's
body**, not the world: in the world a boost at 200 m/s would pull it out over 20 m behind the AC and say nothing of the swing.
So an arm at rest leaves none, however fast the AC goes.

### What it costs

Measured on a Radeon RX 9070 XT, the pass alone, without the game; GPU milliseconds for both eyes together:

| An eye | held ahead | swinging, with its trail | two swinging | across the face |
|---|---|---|---|---|
| 2082x1440 | 0.023 | 0.052 | 0.096 | 0.125 |
| 2560x1440 | 0.026 | 0.061 | 0.118 | 0.149 |
| 2944x3216 | 0.056 | 0.149 | 0.308 | 0.379 |

The goal was 0.15. Two blades at once, or one right across the face, are over it at the largest size.

### The words

In `rubiconvr_blade.txt`, beside the other parts' words; each part passes over the others'.

| Words | |
|---|---|
| `colour 2F9BFF` | the glow's colour, RRGGBB |
| `core 1`, `glow 1` | how bright, 0 to 4 |
| `width 0.35` | metres, 0.02 to 3 (the hand's part reads it too) |
| `flicker 0.05` | how much the light wavers, 0 to 0.5 |
| `trail on` / `off` | |
| `test`, `test swing`, `test off` | a blade ahead of the seat, still or slashing, with no weapon, arms or other part |
| `behind depth` / `arms` / `nothing` | what hides it |
| `lag N` | -3 to 3: the AC of N game frames later, to find a frame that does not match |
| `off` | the file is there, nothing is drawn |

### The live test

1. `rubiconvr_blade.txt` with only `test`, native stereo on, in a mission. A blue blade stands ahead, a little left of the
   middle. One blade, not two; the same when either eye is closed; no flicker; it stays there as the head moves. The log:
   `blade: it can be drawn`, then every 5 s `blade: the picture, ... eyes drawn`, with `hidden by the scene's depth`,
   `ONE EYE ONLY 0` and the GPU's time.
2. Walk up to a wall until the blade is in it: the wall should hide it. If it has holes, or is hidden by nothing: try
   `behind arms` and say which was better.
3. `test swing`: the slashes leave a trail that is gone at once; every 8 s it goes in and comes out with a flash.
4. Without `test`, with the hand's part: lit, does it start on the weapon? Boost and turn hard: it must not leave the weapon.
   If it runs ahead or behind: `lag 1`, then `lag -1`.
