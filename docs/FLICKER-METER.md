# The flicker meter

Flicker was guessed from a desktop recording of one eye, at about 55 of the headset's 120 frames a second; the right eye,
the one the mod draws itself, was not recorded at all. The meter looks at every new pair of eye images as it goes to the
headset, both eyes, and says once a second how many flickered, where, in which eye, and what the mod knows about those
frames.

## Switching it on

`rubiconvr_flicker.txt` next to the game's exe, read live (it may be made, changed and deleted while playing). Without the
file nothing is measured; a thread looks for it twice a second.

| Word | What it does |
| --- | --- |
| `on` | measures, and logs each second |
| `snap [n]` | the same, and keeps pictures of the worst frames: at most one each 15 seconds and `n` a run (10) |
| `list` | a line of its own for each frame that flickered (at most 10 a second) |
| `level <2..60>` | how far outside its surroundings in time a colour must be, of 255 (6); lower finds fainter flicker |
| `tiles <1..64>` | how many of an eye's 256 tiles must flicker for the frame to count (2) |
| `jumps [1..50]` | measures, and also finds whole-picture jumps of this many tenths of a degree or more (5); see "Whole flashes" |
| `off` | off, whatever else is there |

The swapchains should be made with the file already there: they are then asked for as readable. When it comes later the
meter reads them all the same (Direct3D 12 allows it for any colour image); if a headset's runtime should mind, start the
game with the file.

## Reading the log

Two lines a second in `rubiconvr.log`:

```
flicker: 1s: 118 pairs judged (0 not read in time), FLICKER in 9: left eye only 0, right eye only 7, both 2; NO KNOWN CAUSE 5 (beside a
  repeated pair 1, beside a skipped frame 0); another camera 1, the arm write 3, the right eye's constants 0, signals let go early 0, the
  HUD 0; where: bottom right 6, the middle 3; only brighter (a shot, a spark) 1, over a quarter of the picture 1, while flying 2
flicker: 1s: the whole picture's brightness jumped for one frame 0 times (at most +0.0 of 255); LEFT AND RIGHT DIFFER for good in 6 of 256
  tiles (left 6), the right 24 levels darker; pairs shown again 2; game frames never shown 3 (kept back 1, no right eye 2); the meter's own
  cost a pair: GPU 0.041 ms (at most 0.072), XR thread 18 us (at most 60), its own thread 0.31 ms (at most 0.80)
```

(Made-up numbers, to show the form.)

- **NO KNOWN CAUSE** is the line to look at: a frame that looked wrong although nothing the mod keeps an eye on was
  different in it. The pictures go to those first.
- **left / right eye only**: the right eye is the mod's own replay; what flickers there alone is the replay's.
- A **cause** is named only when the mod's note is as odd as the frame: there in this one and in neither neighbour, or the
  other way round. A note every frame has says nothing.
- The arms: **the arm write** is only known when the bone palettes write them (`rubiconvr_palette.txt`). With the VRIK
  body's `at pose` alone the mod does not know in which frame the game's own arm pose won the race. Such a frame is found
  all the same: both eyes, where the arms are, no known cause.
- A repeated pair or a skipped game frame beside a flickering one is said, but is no cause by itself: it makes the motion
  uneven (the pacing's business), it does not put a wrong picture up.
- **LEFT AND RIGHT DIFFER for good**: tiles that for most of the last second had colours the other eye does not have
  anywhere within what the distance between the eyes explains: a light, a shadow or an object missing in one of them.
- **only brighter**: a muzzle flash or an explosion is a real one-frame event. Counted, with the least claim to a picture.

The pictures: `rubiconvr_flicker\` next to the log, for example
`143501-250_f123456_right-eye-only_no-known-cause.png`: the pair before, the pair itself and the pair after from left to
right, the left eye above the right one, at a quarter of the size, with red lines round the tiles found. They show the
game: they stay on the player's own PC and never go into the repository.

## What counts

`src/flicker/FlickerMath.h`, without Windows or D3D. Each eye is 80 x 80 cells (every pixel of the image counts once) and
16 x 16 tiles. For the middle one of three pairs in a row, a cell flickers when its colour is outside the range of its
place in the pair before and in the pair after, on the same side, while those two agree (A-B-A; a turn or a flight is
A-B-C). Its place is turned by the camera's own turn between the pairs, which the mod knows; the range then reaches one
cell each way, more the further the camera travelled (up to four: near things move more, and how near they are is not
known). While the camera turns the cell must also stick out at its own place in the picture, for what turns with the
camera (the AC's arms). A tile flickers when three in ten of its cells do, so a spark or a thin line does not.

What this cannot see: anything smaller than about 5 x 5 cells (a sixteenth of the view, 6 degrees), flicker slower than
one frame (A-B-B-A), fine shimmer along edges, and faint flicker while flying fast, where the ranges are wide.

## What the mod notes about a frame

`src/flicker/FrameNotes.h`, by the frame's number (the camera tag's, the same in both eyes' images). Written only while the
meter is on: at the Present (how the arms' palettes went, the game's signals let go early, no right eye, the HUD still in
the picture) and by native stereo's worker before the frame's images can be picked (the camera guard's verdict, kept back,
the right eye's constants not patched or partly left alone). A frame for which no camera of ours was written, so that
it carries an earlier one's, counts with the cameras.

## How it stays out of the way

- The XR thread adds four small draws, two copies and two timestamps to the end of its own list for a new pair
  (`src/flicker/FlickerGpu.h`). It makes nothing, waits for nothing and writes nothing.
- The meter's own thread, at low priority, makes the GPU objects, reads the results when the headset's fence says they are
  there, judges and logs. When it is late a pair is not measured (`not read in time`).
- With `snap` the last 16 pairs are kept on the graphics card at a quarter size (about 60 MB for 2700 x 2900 an eye). The
  three of a find are fetched over a copy queue of their own; the file is written by another low-priority thread.

## Without the headset

`flicker_selftest` (made-up pictures), `flicker_gpu_selftest` (the GPU's part and the whole meter on WARP), and
`flicker_offline`, the same judgement on a recording's frames from a pipe (`tools/flicker_offline.cpp`).

On run61's recording (one eye, no camera known), against the first script, which compared 16 x 11 tiles without looking at
the neighbourhood: standing nearly still 11 frames of 137 flicker (the script: 22), among them all 8 the script gave 15
tiles or more; the arms jumping to the game's pose for a frame is what they show. The two larger ones only the script
counted are the floor's grid moving a little, no arm. Boosting, 9 to 20 s: 189 of 572 (263), 28 to 42 s: 213 of 697 (239),
again with every one the script gave 10 tiles or more. Without the camera a boost still counts sparks and passing lights:
88 frames of each are only brighter. In the mod the camera is known.

## 2026-12-23: whole flashes (runs 85, 86 and 87)

The owner, in the AC test: "whole flashes", in both eyes alike. Many in run86, "fewer" in run87, none in run85 (missions). Marked here: **[seen]** in the
recording, **[log]**, **[static]** read in the source, **[guess]**.

### What a recording is, and is not

- It is the game's own window: the LEFT eye, as the game presented it, before the camera guard, the relabelling, the right eye, the upscaler and the headset [seen].
- It holds 36 pictures a second, every second game frame: `max_framerate=60` on 72 pictures a second takes one in two. The "45 to 60 % repeated frames" were made by reading
  it at a steady 60; in play no recorded picture is a repeat (run85: 42 a second, unevenly).
- So a fault of one frame in the game's picture is in it with a chance of one half, and what happens after the Present never is: a wrong pose, a pair kept back, the right
  eye, another lens for a pair.
- Clock: log time = the start file's + the video's own time + 0.22 s (+-0.03), from the picture's turning against the logged camera, in runs 86 and 87.

### The kinds found

| Kind | run86 (48 s of play) | run87 (30 s) | run85 (135 s) | How it is known |
| --- | --- | --- | --- | --- |
| 1. A good picture shown with another frame's pose: both eyes turned for one frame | about 210 a minute over 0.5 degrees, 100 over 1 | 30 and 9 | 0 | the guard's count [log] times the picture's turning a frame [seen]: worked out. Live in run88: with `guard off` the owner's jittering was gone |
| 2. A good pair kept back: the one before stays, the next moves twice as far | 22 | 15 | 2 | [log]; that they were good: [seen] |
| 3. The AC's body (arms, guns, a shoulder weapon) turned round the pilot for one picture | 2 | 0 | 1, one more likely | [seen]: run86 156.317 and 157.400 s, run85 100.800 (92.700) |
| 4. One picture from one to three frames back, then forward again | 5: 37.600, 37.850, 38.100, 40.600, 40.850 s | 0 (nor in run88) | cannot be told | [seen]; only while the pilot turns with the stick, which run87 and run88 have none of |
| 5. A pair with the game's narrow lens | 0 | 0 | 1 (23:29:27.43) | [log] |

Kinds 3 and 4: about twice as many happened as were recorded. Not faults: muzzle flashes and shots, the red wall at the arena's edge, the game's own blur when a boost
begins and ends (on or off from one picture to the next: run87 27.40, 28.03 to 28.05, 32.03 s).

**Kind 1 follows the owner's words; nothing else in the logs does.** xrEndFrame's longest waits, the pace and the upscaler's plan are the same in all three runs or worse in run85.

### Why

1. The guard calls a good frame "one frame older" when few of this frame's camera values are in the constants (bare walls; F1's count over 29 runs, docs/CAMERA-GUARD.md), and
   gives it the pose of the frame before. The pictures are even all the same: over the two parts of run86's play that hold its worst seconds (21 to 42 of 72 frames "older"), 3 steps of 380 were uneven [seen + log].
2. `CountOther` names the camera by the LEFT-OVER whole views, so one stale view of a camera six frames back made the pair "more than two frames old", too old to relabel, and it was
   dropped [static]. In 25 seconds with such a pair no picture jumps back, though a picture six frames old, put in on purpose, stands out in 84 % of the places tried [seen].
3. (Met since: docs/VRIK-V1-BUILD.md 15, untested in the headset.) The arms' answer is written `at pose` one frame late on the body the game has turned meanwhile (docs/VRIK-V1-BUILD.md 12.8, body/Vrik.cpp). In both cases of run86 the AC's own facing snapped
   (-123 to 145 degrees and back, a step to the side) and our counter-turn of the torso went from -4.6 to +86.4 degrees [log].
4. The body lock's view base was a frame old four times a second, when its thread asked the disk for its switch files first (docs/CAMERA-PATH.md, "the view's base"). It is not in the pose the headset gets,
   so the headset cannot put it right [seen + log + static]. Mended the same day, untested in the headset.

The test files of run86 against what ships: `log` and `long` (pace), `watch` (director, reload's sounds), `enemies` (sword), `hold off` (hands), a facing file, `grab reach`, a blade file that says off. By their
parsers none of them changes the picture [static]; whether the extra logging shifts the timing is not measured. The builds differ in tests, the launcher and `common/Switches.h` only. What fits is where the pilot was: past bare
walls all of run86 and half of run87; from 10:48:12 on, run87 flies with the arena and the guns in view, and has almost none [log].

### `jumps`: the meter for it

The cells above cannot find kind 1: every part of a good picture has its own colour a cell further on. With `jumps` each eye's picture is laid over the one before it, turned by what the two POSES
say, and what is left is measured in six zones (`src/flicker/JumpMath.h`). One line more a second:

```
flicker: jumps: 1s: 72 pairs judged (0 too plain to tell); THERE AND BACK for one pair in 9 (both eyes 9, left only 0, right only 0), at most 1.10 deg; of them with (or beside one with)
  another frame's pose 9, drawn from another camera 0, beside a pair kept back 0, NO KNOWN CAUSE 0; jumped and stayed 0 (at most 0.00 deg); the pair before shown again 1 times, the world
  then moving 0.80 deg at once; the part of the view shown changed 0 times; a pair's usual turn 0.60 deg, the world's own step 0.40 deg
```

(Made-up numbers.) With `list` each has its own line, with `snap` its three pairs are kept as a picture (`..._whole-picture-jumped.png`). A change of the eye images' size has a line too.

- Of wrong poses that come thick (a third of all pairs) it finds about three in ten: two in a row are no "there and back". At one in twelve it finds all.
- A plain wall in all zones is said to be too plain. A turn too slow to see (under the threshold a frame) is not counted.
- The meter now judges with the camera of the pose a pair is SHOWN with. Before, it took the frame's own, so a relabelled pair looked right to it.
- Cost, only with the file there: GPU 0.056 ms a pair at 3151 x 2161 an eye on the owner's RX 9070 XT (`flicker_gpu_selftest cost`), the same as without `jumps`; its own low-priority thread 1 to 1.6 ms a pair.
- **Self-tested (`jump_selftest`, and the whole meter on WARP); untested in the headset.**
