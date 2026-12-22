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
