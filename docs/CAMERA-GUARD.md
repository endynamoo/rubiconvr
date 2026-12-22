# The camera guard

2026-12-22. Status: built, self-tested, **not yet seen in the headset**.

## The problem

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

- **Ours:** the scan's exact matcher took view matrices for a camera we wrote (this frame's or one of the last
  few), or a view sits within 5 mm and 0.1 degrees of one.
- **The game's:** more view matrices sit at a value the GAME wrote into a camera slot (the watcher keeps each
  value it saw: `CameraCandidates`, source 1 to 4, and the frame's own in the write log) than at ours. Or the
  place is ours but the only main projections are the game's lens (its FOV as the watcher read it), none ours.
- **Unknown:** neither (menus, loading, a paused scene, a scene's own camera). These go through as before.

Views are counted like for like (V in rows with the last row 0 0 0 1, the shape the scan finds by structure, some
dozens a frame) and the larger count wins. The game's values are only compared, never patched: the right eye's
plan is the same with and without them (self-tested).

### 2. What is done with a frame of the game's camera

Its two eye images are never handed to the headset (`stereo::gameeyes::Withhold`, `GameEyeSource.cpp`
`NewestPair`): the pair before it stays up and the runtime reprojects it for that frame. The flat screen's copy of
the same Present is skipped the same way (`framecopy::Withhold`). The game is never blocked or delayed and the
headset's rate does not change.

Why the verdict is always in time: the worker judges the frame before it signals either of the job's fences, and
the right eye's image (and the flat copy) is queued on the GPU's queue behind the second one. No image of the
frame can be finished, so none can be picked, before the frame is marked.

Never more than 3 in a row (`guard::kMostInARow`): a longer run is not a lost race but a state, and the frames go
through again (counted), so the picture cannot freeze. And never more than an allowance over time (8 at once, one
more every 15 frames: about 8 a second), so a verdict that is wrong every other frame cannot take the picture
apart either.

### 3. The race itself, made shorter (`CamWrite.cpp`)

- **Nothing but the write between seeing the game's value and ours landing.** The pass used to take a lock for
  the timing log, another for the candidates, and wake three other threads (`SetEvent`) BEFORE writing. All of
  that now happens after every camera of the pass is written.
- **The watcher only polls.** Re-reading the four switch files (every 250 ms) and all the log lines were on the
  watcher's thread: 0.1 to 0.3 ms without a look at the cameras, four to five times a second. They are on a
  thread of their own now (`Keeper`).
- **The watcher gives its core away only where a game write is least likely** (`camwrite::MayYield`): 1 to 3 ms
  after the frame's cameras were written, or when the game writes none. Before, once in 4096 polls at any
  moment; when another thread was ready there, a whole time slice went (`CPU 95% of a core` in play).

Not done, on purpose: the slots are already written one by one, each in the pass that sees ITS value change
(a pass is about a microsecond); slots the game does not rewrite keep our last value as they are.

## Which slot the renderer reads

Not known. The new once-a-second line answers it live: bare camera positions in the constants are matched to
1e-6, so when our three slots hold values centimetres apart (moving fast), the line says which slot's value the
frame used; and for a frame of the game's camera, which slot's game value it was.

## Limits

- The verdict needs native stereo's scan (`rubiconvr_native.txt` with `eyes`, a frame with the left eye's
  record). The head camera on the flat screen without `eyes`, and alternate-eye rendering
  (`rubiconvr_stereo.txt`), have no scan: every frame is "unknown" and goes through.
- While the patching is paused (three slow frames) the scan does not run: "not scanned".
- A frame whose main view is not in the constants read counts as unknown.

## Live recipe

`rubiconvr_native.txt` (next to the game, read every 250 ms): the guard is on by default.

- `guard off`: every frame goes through; the verdicts are still counted.
- `guard log`: each frame found drawn with the game's camera is logged, with its distance from ours.

Read in `rubiconvr.log`:

```
native: guard: N frames a second drawn with the game's camera were kept from the headset; frames by verdict: ours A, the game's B (...), unknown C, not scanned D; ...
native: guard: which camera slot the renderer reads: bare camera positions matched our value of slot(s) ...
cam: ... ours 0.00X ms after it (max ...)        <- the gap; 0.006 before this change
cam: ... watcher N polls, CPU P% of a core
```

Expected in play: `ours` close to the frame count, `the game's` about 0.1 a second or fewer, all of them kept.
If `the game's` is 0 over minutes while a flash is still seen, the bad frame's camera is one the watcher never
saw (look at `unknown`, and at `an UNMATCHED view pos` in `native: last frame:`).
