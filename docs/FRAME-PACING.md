# Frame pacing: one game frame for each headset frame

Status: built 2026-12-22 on `feat/pace`, seen live in run61 (below). Code: `src/pace/PaceMath.h` (the rule,
pure, `tests/pace_selftest.cpp`), `src/render/FramePace.cpp` (the hold), the two calls in
`src/render/PresentHook.cpp`, the XR thread's calls in `src/xr/XrScreen.cpp`, the pose's time in
`src/xr/XrStereo.cpp`. Switch: `rubiconvr_pace.txt` next to the game (no file: on).

## What was seen (run49, 2026-12-22, the live log)

- `xr: per second: 72.0 headset frames ... game 120.0 presents`: the game presents 120 times a second (its own
  cap), the headset shows 72.
- `xr eyes: per second: 240.0 presents; images left 120.0 right 120.0; ... 72.0 new pairs; image age
  Present->headset 5.5 ms avg, 9.9 max`: of 120 pairs a second, 72 are shown and 48 never are. Each headset
  frame shows a game frame one or two game steps (8.3 or 16.7 ms) after the last one, in a 3:2 beat. At a
  boost of 60 to 110 m/s one step is 0.5 to 0.9 m: the world jumps back and forth against the head. The
  runtime's reprojection turns the image for the head's rotation; it cannot move the world.
- The owner: the camera "ping-pongs slightly back and forth" when the AC moves, worse each time stereo got
  faster (more game frames, a plainer beat).

## The "two presents a frame"

There is ONE `IDXGISwapChain::Present` per game frame, also in native stereo. The `240.0 presents` in the
`xr eyes` line is `stereo::gameeyes::Submit`'s own counter (`src/xr/GameEyeSource.cpp`): native stereo calls
Submit twice inside the one Present (`src/render/NsReplay.cpp` OnPresent: the left eye's copy before the replay,
the right eye's after it), and each call counts a "present". The right eye is the same frame's command lists
executed again on the present queue; no second Present is made. The pacing therefore counts frames in the
Present hook itself: one outermost Present without `DXGI_PRESENT_TEST` is one frame.

## The rule

The game's Present is held in our hook (dxgi.dll), after the frame's images were queued and the game's own
Present returned, until

    release = pick - lead - frame        (on the grid of the headset's picks, one a period)

- **pick**: when the XR thread takes the newest pair, once a headset frame, right after `xrWaitFrame` and
  `xrBeginFrame`. A phase lock follows these times (an eighth of each pick's error; it starts again after a
  stall or a change of the headset's rate).
- **frame**: measured: from a release to the moment a fence signalled after that frame's last copy on the
  game's present queue is reached (so the GPU's part and the right eye's replay are in it). Running mean and
  spread; eight frames are measured before the first hold.
- **lead**: 1 ms + twice the spread, within 1..3 ms; `lead <ms>` fixes it.

The grid point taken is the one nearest to the last release + one period. A frame that took the game longer than
a headset period on its own is not held at all, so the cap is exactly the headset's rate, never lower, and the
headset's own rate is never touched. Nothing is held without fresh headset frames (no session, flat mode, the XR
thread stalled for 2.5 periods), and no hold is longer than one period + 2 ms.

## The pose's time

The XR thread publishes the head and eye poses once a headset frame; the camera write reads the newest when the
game writes its camera. The image drawn from it reaches the headset some headset frames later (camera write,
draw, render thread, Present, GPU). That number is measured: each pair carries the headset frame of its pose
(`aer::Tag::headFrame`), and the XR thread sees in which headset frame it shows it. While the pacing is locked,
the poses for the game are located for the display time that many periods ahead, so each game frame is drawn
with the pose predicted for the headset frame that shows it; the image is submitted with the pose it was drawn
with, as before. Not locked, or `ahead off`: the current headset frame's time, as before.

## Genkō

Genkō caps the game at the headset's rate in `src/xr/FpsCap.h` and `HeadTracking.cpp` PaceGamePresent (a free
grid at the exact rate, a timer then a spin). Taken from it: the rule (a fixed cap at the headset's rate, never
lower, never dynamic), the timer-then-spin wait (`TimerPart100ns`), and starting the grid again after a hitch
instead of catching up. New here: Genkō did not know when a frame is finished on the GPU, so its grid ran free of
the headset's phase; here a fence measures it and the grid is locked to the XR thread's picks.

## The line

    pace: headset 72.0 Hz; game frames 72.0; held avg 4.81 ms (max 5.60); frame done 1.12/1.58/2.04 ms before
    the submit (min/avg/max); pairs shown once 72.0, repeated 0.0, skipped 0.0 a second; frame time 7.30 ms
    (spread 0.20), lead 1.40 ms, pose 2 headset frame(s) ahead; held on the headset's grid

Every 5 s; every second with `log`. The proof is the last three counts: once = the headset's rate, repeated 0,
skipped 0. Also to check: `cam: 1.0 s, 72 frames` (the game's own clock follows), `xr eyes: ... images left 72.0
right 72.0 ... 72.0 new pairs`.

## Run61 (2026-12-22, 120 Hz): pairs shown twice and never, and `buffer`

Status: written on `feat/flicker-pace`, **not compiled yet, untested in the headset**. Word: `buffer` in `rubiconvr_pace.txt` (off without
it; read again every second, so it can be switched while playing). Code: `src/pace/PaceMath.h` (PickPair,
PlanSteady), `src/render/FramePace.cpp`, `src/xr/GameEyeSource.cpp` (which pair is taken; six slots an eye instead of
four, about 60 MB more video memory at 2560x1440). Test: `tests/pace_replay_selftest.cpp`.

### What was seen (`pace:` lines, 11:37:29 to 11:38:55)

| Seconds in play | game fps | repeated | skipped | done before the submit (avg) |
|---|---|---|---|---|
| all 42 to 11:38:11 | 113.6 | 11.4 | 5.6 | 3.2 ms |
| the 7 at 119 fps and over | 119.6 | 9.1 | 8.7 | 2.1 ms |
| the 18 under 114 fps | 109.4 | 13.4 | 4.0 | 3.8 ms |

Repeats the game's missing frames explain: 120 less its fps. Everything over that has a skip beside it: a pair that
was finished and never shown, next to one shown twice.

### Why

**It is the phase, and the rule "take the newest".** Not the pose or the display time (which pair is shown depends
only on the fence), and nothing is lost between the Present and `xrEndFrame`: all the images were made (`images left
117.0 right 117.0`, no free slot missing, none withheld).
- **The proof is 11:38:34** (a menu, the same path and the same pacing): 120.0 game frames, frame time 8.61 ms with a
  spread of only 0.24, never held, and 28 repeated and 28 skipped; done 0.00/1.61/8.39 ms before the submit. The game
  was as even as it gets; its frames ended within a few tenths of a millisecond of the pick, so each fell just before
  it or just after. Eight seconds later (11:38:42), the same game and the same spread, 0.15/0.82/1.80 ms before: 1 and 1.
  Nothing else has to add to it: when each frame is late for its pick by its own small jitter, with the chance p, a
  second has 120 p (1 - p) skips and as many repeats, 30 at most, and 28 is that worst case. The band where it happens is
  only as wide as the jitter, about 0.4 of the 8.3 ms: a made-up game with run61's spread gives 29.5 skipped and 29.7
  repeated at the worst of 100 phases, and 15 or more in 6 of them `[a hand-made Python copy of the self-test's scene]`.
- **The hold could not move it.** The state in those seconds is `late, released at once`: the hold can only make a
  frame later. AC6's own 120 fps limiter seems to wait from one frame's start to the next `[inferred: a made-up game
  with such a limiter gives run61's counts, one with a fixed grid or none gives half of them]`, so on a 120 Hz headset
  there is never time to catch up: a game that is late stays that late, frame after frame. In play the same happens
  through the frame's own length (6.8 ms of native stereo after the Present and the game's own 6 to 8 before it).
- **In play the frames also end unevenly** (spread 0.4 to 1.7 ms on average, single frames 3 to 6 ms), more than the 1
  to 3 ms of lead. One late frame costs a repeat AND a skip, because the next one ends in the same interval.
- **The hold cost frames of its own.** Late by more than half a period, a frame was held for the next grid point.

### `buffer`

1. **Pairs are shown in order, and one may wait.** Each headset frame takes the oldest finished pair that leaves at
   most one newer one waiting (before: the newest). The time a frame may end in is then two periods wide, not one.
   After the first late frame a pair is waiting, and the next late frames cost nothing. The wait ends by itself at the
   next frame the game misses, which is then not seen either.
2. **A late game is never held.** The game has one slot a period; early, it is held for its slot (the cap at the
   headset's rate, as before); late by less than a period, it is released at once until it is back.
3. **The slots move slowly** (50 us a frame): the grid followed the measured frame time's noise, up to half a
   millisecond from one frame to the next, and the game's own steps with it.
4. **The pose stays predicted.** `ahead` fell back to 0 in every second with under 90 % of the pairs in step and came
   back in the next (0, 2, 0, 3, 0 in run61), and the camera's pose jumped 17 to 25 ms of head movement each time. With
   `buffer` it stays while pairs keep coming, and changes only for a clear majority.

The price: while a pair waits, the picture is up to one headset frame (8.3 ms) older; 3 to 5 ms on average in the model
of play below, the whole 8 in a game with time to spare. The head's rotation is corrected by the runtime as before.

The rules were tried on a made-up game (its limiter, CPU part, both eyes' GPU parts, scan, spikes, the headset
thread's jitter and stalls), a 60 s run or four of 30 s each, in a throw-away Python model:

| Made-up game, 120 Hz | | game fps | repeated | skipped | the pair shown was done |
|---|---|---|---|---|---|
| light (as at 11:37:32) | before | 118.4 | 4.1 | 2.9 | 2.5 ms earlier |
| | `buffer` | 119.1 | 0.7 | 0.2 | 7.2 ms |
| boosting | before | 116.4 | 6.8 | 3.6 | 3.0 ms |
| | `buffer` | 117.7 | 2.1 | 0.2 | 6.2 ms |
| boosting, heavier | before | 114.7 | 7.6 | 2.8 | 3.3 ms |
| | `buffer` | 116.4 | 3.3 | 0.3 | 5.9 ms |
| time to spare, no limiter | before | 119.1 | 2.5 | 2.0 | 2.5 ms |
| | `buffer` | 119.9 | 0.1 | 0.4 | 10.5 ms |

The buffer without the new schedule skips as little but repeats more (3.4 against 2.1 in the boosting case), because
fewer frames are made. `tests/pace_replay_selftest.cpp` is the same game in C++ with the mod's own functions, through
the ring's own slot rules, also at 110 fps, 72 and 90 Hz. Its first run (2026-12-22) failed two checks, both of the made-up
game: 20 phases were too coarse to meet the bad one, and our own part was said to cost game frames, which it does not
(below). Both are corrected; **the corrected test is not built or run yet**.

What it cannot do: a repeat for each frame the game does not make (at 110 fps ten a second), and the headset frames
the XR thread itself loses (`longest xrEndFrame` 8 to 29 ms in run61: one or two a second at the worst).

### The line, and how to read it

`log` and `buffer`: `pace: ... pairs shown once ..., repeated R, skipped S a second; ...; buffer ON: a pair waited for the
next headset frame W times a second, P passed over; the game behind its slot in B frames, M slots missed; the fewest
repeats possible F`. **Good: S 0 to 1, and R no more than 2 above F.** P counts pairs dropped because two were waiting.

### Where the frames under 120 go

**Into single long frames before the game's camera write, not into our part after the Present** `[from the logs' per-second lines:
a correlation, not an A/B in the game]`. Boosting, `total` grows from 4.4 to 6.4-8.9 ms (the scan 0.8 -> 1.5-2.1, the
writes and putting back 0.16 -> 0.67, the right eye's GPU 2.8 -> 3.1-3.5) and the game falls from 120 to 105-118, but the
one is not the reason for the other:

- **Run61's 34 busiest seconds in play:** fps against `total` correlates -0.10, against the scan +0.03, the writes +0.24.
  The seconds at 115 fps and over had the same `total` (6.80 ms) as those at 110 and under (6.75). 11:37:53 made 120.0,
  never held, with a scan of 1.78 and a `total` of 6.0 ms.
- **What differs is the longest frame.** The latest camera write of the second came 15.8 ms after the Present in the
  first kind and 21.0 in the second (in an even second it is 9 at most).
- **1264 seconds with the second eye in runs 49 to 62**, each run against its own mean: a ms of `total` goes with 0.065 ms
  of frame time (standard error 0.011), a ms of the right eye's GPU time with 0.03 to 0.14 (0.05). If the GPU were the
  limit, both would be near 1. The latest camera write alone explains 40 % of it.

Mean game fps, by `total` and by the second's latest camera write (seconds):

| `total` | write by 10-12 ms | 12-15 | 15-20 | 20-30 |
|---|---|---|---|---|
| 5-6 ms | 118.6 (83) | 116.9 (71) | 111.7 (62) | 108.5 (47) |
| 6-7 ms | 118.3 (101) | 117.1 (114) | 113.7 (69) | 107.1 (43) |
| 7-8 ms | 118.3 (73) | 116.2 (152) | 112.4 (85) | 104.1 (64) |
| 8-9 ms | 116.2 (17) | 115.2 (32) | 110.2 (28) | 105.3 (33) |
| under 2.5 (no scene to patch) | 118.7 (96) | 117.8 (95) | 115.9 (122) | 110.9 (104) |

The last row has the same fall with next to nothing of ours after the Present. AC6's own limiter runs from one frame's
start to the next, so the time a long frame takes is never made up; what we can do about it is not to add to it (the old
hold did: `buffer`). What makes the long frames is not known: the game itself, other programs, or our threads and hooks.

So at best, at run61's 112.6 fps while boosting:

| Step | Shorter by | Game fps |
|---|---|---|
| the writes and putting back, with streaming reads | 0.55 ms | +0.2 to 0.5; +1.2 at the outside |
| the scan while the lists are submitted | about 1.2 ms after the Present | none proven, +3 to 5 at the outside |
| the guard after the signal, shorter wake-ups | 0.1 to 0.3 ms | nothing to be seen |

- The scan's own number is higher (0.34 ms a ms), but it is still 0.18 where the left eye is done well after the scan, when
  the GPU cannot be waiting for it. It takes longer when the processor is busy, and so does the game. A scan during the
  submission would run in just the part of the frame where the game needs the processor.
- **One case is open:** seconds in which the worker hardly waited for the left eye (under 0.12 ms; 203 of the 1264,
  1 of run61's 30 while boosting). There a ms of the scan, or of the right eye, goes with 0.9 to 1.05 ms of frame. The slow
  ones among them also have the slowest scan for each byte (2.5 ms a MB against 1.3), so a busy processor explains them
  too. The cost line's `the GPU waited for the scan in N of M frames` says how often it is so: worth another look only if
  N is most of M while the fps are low.

Both steps are parked on `feat/native-speed` (the first written, the second a draft; neither ever compiled). What would
help is finding what makes the long frames: `tests/pace_replay_selftest.cpp`'s boosting game makes 119.8 without them,
with all of our part.

## Open

- `buffer` is untested in the headset. If the game's simulation is not tied to its presenting thread (it steps on its own
  120 Hz clock while Present is held), the beat would move inside the game: the `cam:` line would then still
  show about 120 camera writes a second against 72 frames.
- `ahead` adds one to three periods of pose prediction; `ahead off` is the A/B.
