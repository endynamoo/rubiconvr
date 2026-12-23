# What the graphics card does for each eye, and what it need not

Native stereo draws the frame twice (docs/NATIVE-STEREO-RESEARCH.md). At 120 Hz a frame has 8.3 ms, at 72 Hz 13.9 ms, and the
card's part of that is the left eye, the right eye and the upscaler for both. "Measured" below is read from a log; everything
else is an estimate and says so.

## Measured

| What | Run 77 | Run 78 |
| --- | --- | --- |
| The game's settings | HIGH (it had refused our `OFF`) | CUSTOM; motion blur, depth of field, anti-aliasing DISABLE; reflections, SSAO, water LOW |
| The wait for the right eye, 20 seconds matched by place (within 25 m, the same number of lists) | 5.01 ms | 4.48 ms |
| The upscaler, each eye | 0.29 to 0.36 ms | 0.32 to 0.42 ms |

The settings brought 0.5 ms an eye (median 0.55, from 0.11 to 1.06 ms in a single second). The wait is what the mod's thread
sees, from the left eye's end to the right eye's: the card's work plus the time to wake up. The left eye is not measured by
itself; it runs the same lists, so it is taken to cost about the same.

Run 79 (the same settings, the recording and the scan made fast, docs/PERF-MISSION.md) is the first in which the card matters:
295 seconds of a mission, 81 frames a second in the median second, 72 or more in 73 % of them. The wait for the right eye was
4.26 ms on average (3.8 ms in the light seconds, 4.6 in the heavy ones), and before it the queue waited 1.3 to 1.7 ms for the
left eye to end, which in run 78 it did not.

## `cut`: what an eye never sees is not drawn

The game draws one symmetric 16:9 view. Each eye keeps a part of it (upscale/StereoUpscaleMath.h PlanEye): with `fit width` on a
Quest 3 it is 2082 of 2560 columns, the left ones for the left eye, the right ones for the right. The rest was drawn and
thrown away.

With `cut on` in rubiconvr_native.txt the list mirror (render/ListMirror.cpp) sets the scissors of every pass into a target of
the screen's size within the eye's part plus a border of 48 pixels: in the game's list for the left eye, in its mirror for the
right. `cut N` takes another border. That spares 16.8 % of the pixels of the full-size passes. The gain is an estimate, 0.4 to
0.6 ms an eye (run 79's 4.26 ms, if 60 to 80 % of it is full-size pixel work), until a run with and without it is compared.

Left whole: shadow maps, the half-size chains, the HUD's own texture, clears, compute work, and every list that was not in a
frame of the game's present queue before. It is on only while the game draws our camera, the right eye is replayed and the
headset got a new pair within 500 ms. In a menu, the garage or on the flat screen the images are whole.

What to look for:

- The monitor's picture (and a recording of it) has a strip on the right that is not this frame's left eye.
- Both eyes draw into the same targets, so a pass that reads the whole image (bloom, exposure) finds the other eye's picture in
  the strip. A light at the far edge can differ slightly between the eyes.
- A wedge without picture at an eye's outer edge would mean the border is too small: `cut 128`.

The log says once per change: `native: cut: of 2560x1440 the left eye draws columns 0 to 2130 ...`.

Tested by tests/eye_cut_selftest.cpp: the sums, and the real list mirror on Direct3D's software device.

## `hudonce`: the HUD drawn once

With the VR UI's split on (docs/VR-UI.md) the HUD goes to a texture of its own, which is copied for the headset at the Present.
The replay then drew all of it a second time for nothing. With `hudonce on` a list is left out of the right eye's replay when it
binds the HUD's texture and does nothing else that could matter: no target of the screen's shape or of unknown size, no depth
target alone, no compute work, no copy from texture to texture. One more condition: the resource states must still fit without it
(nstereo/ReplayPlan.h KeepStates), else it runs as before. The gain is an estimate: 0.05 to 0.2 ms of the card, and the HUD's
constant buffers (about 500 a frame in run 77, most of all) no longer gathered and scanned for the right eye.

The log says once a second how many lists were left out and how many had to run again. If it says 0.0, the game mixes the HUD
with other work in its lists and the word does nothing. A HUD that flickers or shows old text would mean a picture of it was
needed after all: `hudonce off`.

## `gputime`: where the time goes

`gputime` in rubiconvr_native.txt times one frame a second: a timestamp of ours between every two of the right eye's lists
(render/ListTimes.cpp). The log then has `native: gputime: the right eye's 80 lists took 4.51 ms: ...` with the sums for the
passes with the scene's depth, the whole-screen passes, the smaller targets and the HUD, and the fourteen longest lists with their
numbers (the ones `lists` and `skiplists` use) and targets. Times are from one list's start to the next one's, so work the card
overlaps is counted once, with the list that ends later. Tested by tests/list_times_selftest.cpp.

## Looked at and not done

- **More lists shared by both eyes.** Shadow maps already are. The next candidates would be the exposure and the bloom, but the
  game records them in one list with the tone mapping, which each eye needs. There is next to no compute work (four dispatches a
  frame in run 6's burst), so no particle or cloth work runs twice.
- **A fit that uses all columns.** Not with the game's own lens: it is symmetric and the left eye is drawn by the game itself.
- **A smaller image and the upscaler.** 2240x1260 instead of 2560x1440 is 23 % fewer pixels, estimated 0.6 to 0.8 ms an eye. The
  upscaler then stretches by 1.73 instead of 1.51: thin lines and distant things get softer. A trade to ask about, not to slip in.
- **Coarser shading at the edges of the view** (variable rate shading). Probably the largest gain left, visible if it reaches too
  far in. Not built.

## The game's own settings

The words the game takes for a quality. Kept in its file after a start: `LOW`, `HIGH`, `DISABLE` (motion blur, depth of field,
anti-aliasing, ray tracing) and, for QualitySetting, `CUSTOM` and `LOW`. `MEDIUM` and `MAX` are in the exe but were not seen
kept. `OFF` is not a quality: the game puts `HIGH` there. (`OFF` is right for VSync.) QualitySetting does not overrule the single
values at a start: the file held LOW next to SSAO HIGH and stayed so.

### The player's own settings

The launcher changes the player's file at every start, so it has to put it back. src/launcher/GraphicsSession.h is the pure
part: a ledger, `graphics-ledger.txt` in %LOCALAPPDATA%\RubiconVR, with each value's name, what the player had and what we
wrote. It is on the disk before the game's file is written, and goes after the put-back is written. Only a value that still
holds our word goes back. One exception: the game makes a resolution larger than the monitor as large as the monitor and
writes that down when it closes, so the ledger keeps the monitor's size too, and that size counts as ours. When: once the
game has closed, at the next start before anything else, and at uninstall. Never while the game runs, which writes the file
itself when it closes. Tested by tests/graphics_session_selftest.cpp.
