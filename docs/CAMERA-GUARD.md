# The camera guard

2026-12-23. Status: in the release v0.1.0-rc1. Its verdict was wrong in bare pictures, and that made the whole-picture flashes the owner saw
in runs 86 and 87 (next section). The new verdict is built and self-tested, **untested in the headset**.

## Run 87 (2026-12-23): the guard made the flashes itself

The owner, in the AC test: "whole flashes", in both eyes alike; in run85 (missions, the same build) none. The log had 1 to 42 frames a second "drawn
from an older camera of ours": most shown with the pose of the frame before, 0.4 to 2 a second kept back as "more than one frame old".

**Those frames were drawn from their own camera.** Four ways to see it, each on its own:

| What | Says |
|---|---|
| No write was late [log] | in those seconds every frame has its three camera writes (`72 in time of 72, late 0, no write 0`, none overdue), ours 0.001 ms after the game's |
| The recordings [seen] | a frame of the camera before is a short step of the world, then a long one. In the moving seconds of runs 86 and 87 about 135 such pairs should be there (half of the frames are recorded); 5 are, of any cause. The flash team's second look found the same for the kept ones |
| The log's sample of one whole frame a second [log] | about 7 of run86's 49 should be "older" ones; all 49 hold this frame's own position in their main block (chance 0.0003) |
| It goes with how much is in the picture [log, runs 61 to 87] | under 200 camera values a frame: 4800 of 61000 frames "older" (8 %); over 400: 100 of 169000 (0.06 %), in every build |

**Why the count was wrong.** The larger number of values won. A good frame always holds older ones too: last frame's matrices, for the game's
anti-aliasing and motion vectors, and left-over bytes. Run81's per-frame lines (10826 good frames): older ones = 145 + 0.06 x this frame's, whatever is in the
picture. A mission has 1000 to 2500 values of its own. The AC test's bare halls have 160 of both kinds together: near a tie [the split there is
inferred: runs 86 and 87 logged no single frames; the new log line shows it].

**What it did to the picture** [read in the code; the turning measured by the flash team]: such a pair got the pose of the frame BEFORE. The runtime turns a picture from the pose it carries to where the head is, so the whole picture, both
eyes alike, stood off by what the head had turned in one frame (13.9 ms): for that one frame. Turning the head at 100 degrees a second that is 1.4 degrees, 30 pixels of the headset. By the turning in the recordings: flashes over half a degree 250 a
minute in run86 ("flickering"), 40 in run87 ("fewer"), 0 in run85 (none). A recording of the game's window never shows it.

**"More than one frame old" was the wrong camera's age.** It was the age of the camera with the most LEFT-OVER whole views (those the exact matcher had not taken): one stale view of a camera
six frames old named the whole frame. Never two frames: the last two or three frames' cameras are all matched exactly.

**And it let real ones through.** A frame of another camera holds NOTHING of this frame's: run81's 36 frames of the game's own camera have 0 to 2 values of ours beside 557 to 4538 of the game's. 16 more frames there have
0 to 8 of ours, the game's 45 degree lens in half or more of the main projections, and only last frame's matrices: the game's camera with a value the watcher never saw. They were called "older", and since that day such a frame was SHOWN.

### What changed

- **The verdict** (`guard::Judge`): a frame is another camera's only when there is less than one value of this frame's beside eight of the other's. Otherwise it is this frame's, unless its lens is the game's, or a NEWER camera of ours has more
  values (nothing in a good frame can be from later). Only older values, and fewer than half of what good frames hold of their own: "a camera nobody saw", kept back like the game's. Under 16 left-overs: no scene, unknown.
- **The age** comes from all values, exact ones too, by the frame their camera was written in (`MostValuesAt`).
- **A frame really of another camera of ours** is shown with that one's pose only when the AC has hardly moved (10 cm). The pose says where the head was; it cannot say that the AC has gone on. Travelling, such a picture has the AC's arms one frame's travel
  ahead of the eyes, and the world stands still for a frame just as when the pair before it stays up: so that pair stays up. [inferred: the only such frame on record is a log sample of run56, no picture]
- **The pause menu's last matrices** (170 values 11, 13, 15 ... frames old, run81 20:14:45) are no drawn scene (`SceneDrawn`): the last pair stays up from the first such frame, not three at a time.
- **The watcher no longer naps in a hitch.** The three real frames of the game's camera since it has processors of its own (run84 21:28:03; run85 23:28:31, 23:29:28) each end a gap of 44 to 108 ms, and it napped from 42 ms on. There it now looks on for
  250 ms ([FRAME-PACING.md](FRAME-PACING.md), "Our spinning threads").

| Replayed: the 10931 per-frame lines of run81 (`cam_guard_selftest --log`) | as it was | now |
|---|---|---|
| this frame's | 10826 | 10829, none of the good ones lost |
| an older one of ours | 68 | 0 |
| the game's | 36 | 82: the 36, 17 by its lens, 29 with only old matrices (most of them the pause menu's) |
| unknown (under 16 left-overs) | 0 | 19 |
| 20000 made-up frames of a bare picture (88 of its own, 72 older) | 1241 called older | 0 |

### In the headset: one minute

The AC test, the release's defaults, no test files. Walk along a bare wall and past the ceiling, look around quickly for 30 s; then stand still and look around for 15 s. In `rubiconvr.log`:

- `native: guard: a good frame held X values of its own camera and Y of older ones; N of M good frames had more of the older ones`: N is what used to flash. Expected: 1 to 40 a second, and X near Y there.
- `native: guard: 0 frames a second were kept`, `an older one of ours 0`, `shown with the pose ...: 0` in nearly every second.
- Each frame still called another camera's has a line of its own with its counts (`native: guard: frame ... was drawn with`). With 0 values of this frame's it is right; with more than a few the rule is wrong again.
- To compare while playing: `eyes` and the other shipped words plus `guard count` in `rubiconvr_native.txt` brings the old verdict back, and with it the flashes.

## Runs 80 and 81: a flash after each of the game's frames, and good frames kept back

Two things showed as flicker once a frame of the game's camera came through (why it did: [FRAME-PACING.md](FRAME-PACING.md), "Our spinning
threads"). Both are mended and self-tested, **untested in the headset**.

- **Its lens stayed for the next pairs.** The lens of the eyes is measured from the frame. Measured from one of the game's camera it went
  onto the pairs after it, and the eyes' pictures changed size there and back (3151x2161, 2560x1440): 73 times in run80, 1 to 3 times in runs 74 to 79.
  A frame judged the game's no longer gives a lens.
- **Good frames were kept back.** (Read wrongly: they were this frame's own, "Run 87" above.) The game's camera write comes about 0.5 ms before the next Present; now and then it slips over it, and the
  frame is drawn from the camera of ours before. The picture is right, only its label is a frame off. Up to 7.3 a second were withheld in
  run81. Now such a pair is shown with the pose of the camera it was really drawn from (`CanRelabel`, up to 3 frames back, only when the
  record of that camera is there and the right eye was patched from the same). `guard drop` keeps them back as before. The line
  counts them: `shown with the pose of the camera of ours they were drawn from: N`.

## What runs 53 to 58 showed: the guard withheld good frames

Runs 56 and 57 (moving, the wide scan): 11 and 19 frames a second "drawn with the game's camera", up to 33 in a
second. Run58 (only what the lists bind, NATIVE-STEREO-RESEARCH 8u): 3.6 a second over the 41 seconds of play. The
write was not losing a race that often. Three things made the verdict wrong:

1. **"The game's value" was mostly ours.** The game writes its three slots as a chain, within about 0.1 ms: slot 3
   from its chase camera, slot 1 as a copy of slot 3, slot 0 as a copy of slot 1. We overwrite each a microsecond
   after it changes, so what it copies onward is OUR value. Run53's trace (`cam_trace_1.csv`, 1429 Presents): slot
   3's value was the chase camera 871 times of 871 (27 m away in the median); slot 1's was bit for bit what we had
   just put in slot 3 852 times; slot 0's what we had put in slot 1 1404 times. In 14 of 1427 slot 0 did get
   something else: the only path by which the chase camera itself can reach the picture. In none of runs 55 to 58 did
   a "game's" frame match slot 3 alone, the one slot whose value is always the game's.
2. **The wide scan read the next frame's memory.** Pages of an earlier frame, already free, held older cameras (8u).
   Without them the count fell from 19 a second to 3.6.
3. **Only whole views were compared.** A frame holds 5 to 50 of those, and 145 to 320 matrices and positions in all.
   Six left-over views outvoted five good ones.

**Was the picture wrong in those frames? As far as the logs can say, no.** Run58's 149 "game's" frames (of 4347):

- A frame drawn whole from a camera that is none of our last six has nothing for the right eye to patch. Frames with
  nothing patched: 23, exactly the 23 "unknown" ones of the last second. Among the 149: none.
- Had those frames held nothing of our cameras, the average number of matches per frame would drop in the seconds with
  many of them. It rises: positions a frame by +5.1 +- 1.0 times their share (a drop would be -1), three-row views +4.3 +- 0.7,
  camera worlds +1.7 +- 0.8. The verdict came up where MORE constants were bound, not where ours were missing.
- 21 of 21 last-frame samples at speed have the camera positions at this frame's value.

So the guard dropped good frames, and each one repeats the pair before it: at 85 m/s the world stands still for a
frame and then jumps 1.4 m. That is a flicker of its own (how much of what the owner saw was this one, only a run
with the corrected verdict can say).

**Real ones exist, but few.** One sample of run56 (10:56:52) and one of run51 were wholly of the camera of the frame
before (0 view-projections of this frame's, 32 of the other; 1.0 m behind): 2 in about 200 samples at speed, so about
1 % of frames, 0.1 to 3.5 % with so few samples. The old verdict could call such a frame "ours" (it took any of our
last cameras for this frame's). The new one names it.

### What changed

- A value the game writes that is bit for bit one of ours is its copy of ours, not the game's (`AddCandidate`).
- Every camera value knows the frame it was written in: this frame's, ours of a newer or an older frame, the game's
  own (`guard::WhenOf`; the three slots of one frame are one; within 2 cm and 0.05 degrees is the same place).
- The verdict counts everything: matrices of every kind and positions. Only when another camera's whole views
  outnumber this frame's is that camera counted in full too (`CountCamera`, on the worker, a few frames a second); an
  ordinary frame pays nothing.
- When only the wider look (8u's fallback) found a camera, there is no verdict: that memory may be another frame's.

A frame withheld is now one whose constants are mostly another camera's. Nothing is redrawn.

### Why no frame is redrawn

Drawing the left eye again from the mirrored lists means submitting each mirror twice in one Present. D3D12 forbids
it while the first run is on the GPU: "The runtime will drop the call and remove the device if the command queue
fence indicates that a previous execution of any of the command lists has not yet completed"
([ExecuteCommandLists](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandqueue-executecommandlists)).
It would take a second mirror of every list in every frame (1.4 ms of the recording threads' time each), or the
Present waiting for the GPU. If the next run shows more than about one real frame a second, the way without either is
to correct the constants BEFORE the GPU draws them: when the game submits a frame's lists its constants are written,
and the camera the image will be tagged with is known already (the record of two Presents back), so a frame of
another camera can have its values moved to ours in place, with no second replay. Its cost is a look at each
submission on the game's own thread, which is why it waits for the numbers.

Writing into the rig or the chase camera (so that the game's own next value would equal ours) is dropped: the chase
camera's value is hardly ever what is drawn, and the lock-on and the aim read the same rig.

## The problem, as first seen

The head camera overwrites the game's camera object (CSCamera's perspective cameras) from our watcher thread,
right after the game writes its own value (`src/render/CamWrite.cpp`). The renderer reads that object on its
own clock. When its read falls between the game's write and ours, the whole frame is drawn from the game's
third-person camera with the game's 45 degree lens: one frame of another picture in the headset ("flicker",
"the camera loses stability", also standing still).

What the logs of runs 45 to 49 say (D:\RubiconVR-recordings, `cam:` lines, once a second):

| Fact | Where |
|---|---|
| In play the game writes three of the four slots every frame (0, 1 and 3; slot 2 is another, fixed camera) | `cam: ... in 115 frames (345 writes)`; `ns: cam (* moved in the last second)` |
| The three slots are written at different moments of the frame, not in one burst | `cam: frame 0 after the switch: game +8.514..+8.534 (2)`; our values in the three slots differ by centimetres at speed (each is stepped ahead by the AC's velocity to its own write time) |
| The game's write comes anywhere in the frame: on average 7.7 ms after Present, from 0.1 to 17 ms | `game writes at +7.69 ms after Present (0.57..11.48)` |
| The watcher's own counters do not see a lost race | `in time 100.0%: overwritten 0, late 0` (it checks at the render thread's first command lists, when ours is long in place) |
| How often the game's value sat in a slot when the game thread submitted its first command lists of a frame (a moment not tied to the camera write) | `at main ours 116/120`; per run below |

| Run | Frames a second | Game writes a frame | Ours after the game's (mean) | The game's value seen at that moment | `gap x game writes a second` |
|---|---|---|---|---|---|
| 45 | 103 | 1.41 | 5.6 microseconds | 0.26 a second | 0.08 a second |
| 46 | 79 | 1.79 | 5.4 microseconds | 0.35 | 0.06 |
| 47 (waits up to 1 ms) | 102 | 1.50 | 63 microseconds | 2.9 | 1.0 |
| 48 (waits) | 110 | 1.53 | 158 microseconds | 11.5 | 2.9 |
| 49 (waits) | 117 | 1.33 | 62 microseconds | 4.0 | 1.1 |

Both the last two columns and the recordings' analysis (0.1 to 0.2 bad frames a second without the wait, about 4
with it) rise and fall with the gap, by about the same factor. That fits one model: **the renderer's read is not
tied to the game's write; it falls at a moment that is random against it**, and a frame is bad when the read
lands inside a gap. Then the bad frames a second are about `gap x game writes a second` (the last column; the
game's value is seen about 3.5 times as often as that at the game thread's first lists, in every run alike, so
that moment is not quite random). Two things follow:

1. The race cannot be won from a polling thread: a shorter gap means fewer bad frames, never none.
2. Every microsecond between seeing the game's value and writing ours counts, and so does every moment the
   watcher is not looking (those never show in `ours N ms after it`, which is measured from when it LOOKED).

Not known from the logs: which of the three slots the renderer reads (see "Which slot" below).

## What is built

### 1. The verdict (pure: `src/nstereo/CamGuard.h`, `tests/cam_guard_selftest.cpp`)

Native stereo (`eyes`) already reads every frame's constants at Present to make the right eye
(`src/nstereo/EyeScan.h`). The same pass now also answers: was this frame drawn with our camera?

- **This frame's:** the constants hold matrices and positions of the camera we wrote in the frame the image is tagged with (exact, or a view
  within 5 mm and 0.1 degrees), at least one beside every eight of another camera ("Run 87" above).
- **An older / a newer one of ours:** next to none of this frame's, and the most are of a camera we wrote in another frame.
- **The game's:** next to none of this frame's, and the most are of a value the game itself wrote (never its copies of ours); or of nobody's we
  know, with only last frame's matrices left. Or the main projections have the game's lens (its FOV as the watcher read it).
- **Unknown:** none (menus, loading, a paused scene, a scene's own camera). These go through as before.

The other cameras are only compared, never patched: the right eye's plan is the same with and without them
(self-tested, bit for bit).

### 2. What is done with a frame of another camera

Its two eye images are never handed to the headset (`stereo::gameeyes::Withhold`, `GameEyeSource.cpp`
`NewestPair`): the pair before it stays up and the runtime reprojects it for that frame. The flat screen's copy of
the same Present is skipped the same way (`framecopy::Withhold`). The game is never blocked or delayed and the
headset's rate does not change.

Why the verdict is always in time: the worker judges the frame before it signals either of the job's fences, and
the right eye's image (and the flat copy) is queued on the GPU's queue behind the second one. No image of the
frame can be finished, so none can be picked, before the frame is marked.

Never more than 3 in a row (`guard::kMostInARow`): a longer run is not a lost race but a state, and the frames go
through again (counted), so the picture cannot freeze. And never more than an allowance over time (30 at once, one
more every 3 frames: about 40 a second), so a verdict that is wrong every other frame cannot take the picture
apart either.

### 3. The race itself, made shorter (`CamWrite.cpp`)

- **Nothing but the write between seeing the game's value and ours landing.** The pass used to take a lock for
  the timing log, another for the candidates, and wake three other threads (`SetEvent`) BEFORE writing. All of
  that now happens after every camera of the pass is written.
- **The watcher only polls.** Re-reading the four switch files (every 250 ms) and all the log lines were on the
  watcher's thread: 0.1 to 0.3 ms without a look at the cameras, four to five times a second. They are on a
  thread of their own now (`Keeper`).
- **The watcher gives its core away only where a game write is least likely** (`camwrite::MayYield`): 1 to 3 ms
  after the frame's cameras were written, and in naps of about a millisecond once the next write is overdue (1.5 times the usual
  frame, 30 ms at most; until run79 a flat 100 ms: docs/FRAME-PACING.md, "Our spinning threads"). While it naps, the Present and the
  render thread's first list look at the cameras in its place. Before, once in 4096 polls at any
  moment; when another thread was ready there, a whole time slice went (`CPU 95% of a core` in play).

Not done, on purpose: the slots are already written one by one, each in the pass that sees ITS value change
(a pass is about a microsecond); slots the game does not rewrite keep our last value as they are.

## Which slot the renderer reads

Slot 0, mostly: bare camera positions in the constants are matched to 1e-6, so when our three slots hold values
millimetres apart (moving fast), the once-a-second line says which slot's value the frame used. Run58, 11:09:05:
slot 0 5790 times, slot 3 659 times, the rest slots that held the same value.

## Limits

- The verdict needs native stereo's scan (`rubiconvr_native.txt` with `eyes`, a frame with the left eye's
  record). The head camera on the flat screen without `eyes`, and alternate-eye rendering
  (`rubiconvr_stereo.txt`), have no scan: every frame is "unknown" and goes through.
- While the patching is paused (three slow frames) the scan does not run: "not scanned".
- A frame whose main view is not in the constants read counts as unknown.

## Live recipe

`rubiconvr_native.txt` (next to the game, read every 250 ms): the guard is on by default.

- `guard off`: every frame goes through; the verdicts are still counted.
- `guard log`: each frame found drawn from another camera is logged, with its counts and its distance from ours; and
  each frame the whole views alone would have misjudged.
- `guard drop`: a frame of another camera of ours is always kept back. `guard count`: the verdict as it was until 2026-12-23, to compare.

Read in `rubiconvr.log`:

```
native: guard: N frames a second were kept from the headset; frames by the camera they were drawn from: this frame's A, an older one of ours B (one frame old ...), a newer one of ours C, the game's own D (...), unknown E, not scanned F; ...
native: guard: good frames with some values of another camera in them ...; frames the whole views alone would have called another camera's, though ours by everything counted: X of Y counted; ...
native: guard: which camera slot the renderer reads: bare camera positions matched our value of slot(s) ...
cam: ... ours 0.00X ms after it (max ...)        <- the gap; 0.006 before this change
cam: ... watcher N polls, CPU P% of a core
```

Expected in play at speed: `this frame's` close to the frame count; X about what `the game's` was in run58 (3 to 4 a
second); B + C + D about one a second or fewer, all of them kept.

- B + C + D above one a second: those frames are really drawn from another camera. The first line says which; correct
  them at the submission (above). B: the renderer read before the game's write. C: the image is tagged a frame too old
  (`lag`). D: the chase camera came down the chain.
- X near 0 and B + C + D near 3: the evidence above was read wrongly, and the frames were bad after all.
- Everything near 0 while a flicker is still seen: it is not the camera of whole frames. Look at `good frames with some
  values of another camera`: `only through an older one` are left-over descriptors (harmless); many `through a
  descriptor of this frame` mean something in the scene is really drawn from another frame's camera.
- `unknown` in play: the camera is one the watcher never saw (`an UNMATCHED view pos` in `native: last frame:`).
