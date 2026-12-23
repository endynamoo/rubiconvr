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

## The headset's rate is measured (run80, 2026-12-22)

The rule below needs the headset's period. Until run80 it was the runtime's word (`xrWaitFrame`'s `predictedDisplayPeriod`), and that can
be wrong: in run79 and run80 the headset ran at 72 Hz (72.0 pairs shown a second, none twice, in 400 and 150 seconds) while the
runtime said 8.33 ms, 120 Hz, in every frame. The game was paced to 120, 48 pictures a second were thrown away in the 3:2 beat of
run49, and the head's and hands' poses were predicted for the wrong moment. The owner: "Flicker is back".

`src/pace/HeadsetRate.h` measures it: `xrWaitFrame` lets the XR thread go once for each frame the headset takes, so the time from one
return to the next is the period. The last 72 of them, the middle one, the mean of those near it; a usual rate (60, 72, 80, 90, 120, 144, 165)
within 1.5 % is taken exactly. It is known about a second after the session begins, before the game's title, and a change in the
middle of a game is followed in about as long. The runtime's word stands until then, when the two agree within 3 %, when there
is no clean beat, and when only every second or third claimed frame comes (a runtime that halves the rate under load: following that down would
keep it there). `src/xr/XrScreen.cpp` puts the measured period in the place of the runtime's right after `xrWaitFrame`, so the grid, the
head's pose and the hands' all have it. In the log: `xr: the headset runs at 72.0 Hz (MEASURED from its frames; the runtime says 120.0)`.
Test: `headset_rate_selftest`. In the headset: run81 (2026-12-22): measured 72.0 Hz, the game at 72.0 frames a second for the whole of a mission.
The number in the game's own settings (120) is only its ceiling and stays as it is: a second limiter at 72 would beat against ours.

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

Status: built, and seen in the headset once (run63, 2026-12-22: below). Word: `buffer` in `rubiconvr_pace.txt` (off without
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
(below). Both are corrected; the corrected test passes (2026-12-22).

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
hold did: `buffer`). What makes the long frames is not known: the game itself, other programs, or our threads and hooks. One suspect is ours: the
signals native stereo holds (Run63, below).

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

## Run63 (2026-12-22): `buffer` in the headset, and what still skips

`[the log: turbo_ok.log]` In play from 12:36:50 to 12:37:06 (17 s): 1967 game frames, 115.7 a second; **52 skipped, 3.1 a
second, of which the pair rule passed over 1**. The `pace:` and the `xr eyes:` line cover the same second, so the rest can be
split: 20 frames never got a pair (game frames less eye images), 32 pairs were made and not shown (images less new pairs).

- **The 32 are the camera guard's** (`native: guard: N frames a second were kept from the headset`: 29 to 32 in that time,
  its second begins half a second earlier): drawn from another camera, kept back on purpose. 9 of them, at 12:36:51 and :52,
  were drawn from a camera 0.00 to 0.01 m from the right one: kept back for nothing the eye would see, if the angle was as
  near (the line does not say it).
- **The 20 had no right eye** (`native: per second: ... skipped:`): 19 for `a signal the game could see before the replay`, 3
  for `a list without a mirror` (its own seconds, half a second off: 22 in all).
- Each such frame is one pair skipped AND one shown twice. No pacing rule can help: there is nothing to show.
- 12:37:08, 10 skipped, 9 passed over: the XR thread was away (xrEndFrame 31 ms), those headset frames were lost.
- 12:36:47 to :49 is not play yet, and **our hold was at 60 fps there**: xrWaitFrame's period was 16.7 ms from 12:36:47.7 to
  12:36:49.1, after the first long frames, and the hold follows the headset's period (9.7 ms on average). The headset took 60
  images a second then, so no more could be shown; the game itself ran slower for it.

The line now says it by itself: `...; not our rule's: K pairs kept back (the camera guard), N frames without a right eye`.

**A held signal costs more than a right eye.** Native stereo keeps back the signals the game sends after its lists until the
right eye is drawn. If the game waits for one, it stands still until StallWatch lets it go: `native: the game waits for a held
signal`, 22 to 39 between 12:36:50.4 and 12:37:06.3: **17 times in 16 s, 7 to 14 ms each in the ten lines there are** (that time
also has the 5 to 11 ms the game is quiet in a good frame). In 9 of the 10 seconds with such a line the latest camera write
came 13 to 24 ms after the Present; in the 7 seconds without one, 11 to 23 ms (not every wait gets a line). Whether the waits
ARE the long frames this log cannot say: it has no single frames. That is what `long` is for.

## Long frames: `long`

Status: built, its self-tests pass, **untested in the game**. `long` in `rubiconvr_pace.txt`: a log
line for each game frame over 11 ms (`long 18` for a 72 Hz headset: a third over its period), 8 a second at most, and one for
each second that had any. Read again every second; only pipelines ("shaders") are counted from the start of the game or not at
all, because their hooks go in when the game makes its device. Code: `src/pace/LongFrame.h` (the rule),
`src/render/LongFrameLive.cpp` (the stamps, the lines), `src/render/ShaderWatch.cpp`; tests: `tests/long_frame_selftest.cpp`
(the rule) and `tests/long_frame_live_selftest.cpp` (the stamps and the lines with real threads, without the game).

    long: a frame of 21.5 ms (usually 8.3), ended 40 ms ago: the game's camera write, late by 13.1 ms; at ms: our work done 0.5,
    Present back 0.6, hold over 0.6, first list 2.0, render thread 5.0, camera 21.1, next Present 21.5; the game waited 12.8 ms
    for a signal WE hold; ran: the presenting thread 3.1 of 21.5 ms, the render thread 6.0 of 21.4 ms; page faults 212, read
    4.1 MB, shaders not counted

    long: 1.0 s, 114 frames, 5 over 11.0 ms, together 30 ms too long (3.6 frames); late: our hold 2, the game's camera write 3;
    with a wait for a signal WE hold 1, for the GPU 0, a shader made 1, many page faults 0, files read 5; the worst: 16.3 ms
    (our hold), 15.3 ms (our hold), 14.3 ms (the game's camera write); stamping 3.2 us a frame

(Both from the self-test's made-up frames.) How to read it:

- **The part** is where the time went: the moment that came later than usual by more than all before it. `the game's camera
  write` is the game between the render thread's first list and its camera, `our own work in the Present` the copies and
  the right eye's lists, `our hold` the pacing.
- **`waited N ms for a signal WE hold`**: ours, whatever the part. If N is most of what the frame was late, native stereo's
  held signals make the long frames.
- **`ran X of Y ms`**: near Y, the thread was computing (or reading a fence in a loop). Far below, it was waiting for something, or had
  no processor.
- `(3.6 frames)` is what the second lost: the frames under 120 it explains.
- **A beat of a third of a second is made by the log itself when every frame is long.** It writes the first 8 long frames of a second: at 40
  frames a second under an 11 ms limit that is one lump a second, and a lump of 0.2 s in 1.0045 s folds at 0.335 s with a share of 0.55
  (runs 77 and 78, the mission). Fold every frame (the arm trace), against its neighbours: at chance there; run75's real beat of 0.327 s
  gives 0.83.
- Page faults are all kinds (new memory too, not only the disk); a pipeline counts in the frame it was finished in, on
  whichever thread.
- The camera and list moments are there only while the mod writes the camera; in menus and loads only the Present's parts are.

`first list` is new. The `cam:` line's `main +0.4 ms` is not the game's: the first list from another thread than the render
thread is OUR replay's, submitted in the Present, so it says nothing about the main thread. (In the held second above
the render thread and the camera moved by the 9.7 ms of the hold; `main` stayed at 0.36.)

Off, it is one load at each of its places. On, the presenting thread asks Windows for three counts a frame: about 4 us
in the self-test's small process, not measured in the game; the second's line says what it took.

## Our spinning threads

Status: built, tested offline (`cam_timing_selftest`), **untested in the headset**. Two threads of ours look all the time, a core each:
the camera watcher (`src/render/CamWrite.cpp`, ours over the game's camera within a microsecond) and the pose thread
(`src/body/Vrik.cpp`, the arms back over the game's animation).

- **The watcher rests** from 1 ms after a frame's camera write until half of the shortest of the last 120 frames, 8 ms at most
  (`src/camwrite/CamTiming.h`, WriteRest). Run76 and run77's own gaps between two camera writes played through the rule (20,025, from the
  arm trace; its time is taken after the arms are solved, a little unevener than the write): shortest 3.2 ms in the arena and
  11.7 ms in the mission; none came inside a rest or in the ms after one. It would have rested 20 % of the time in the arena, 25 % in
  the mission. Only in stereo, where it writes over a game write and nothing else. `rest off` in `rubiconvr_native.txt` or
  `rubiconvr_stereo.txt`: it spins as before. The `cam:` line: `CPU 78% of a core, rests until 4.2 ms after a write (...)`.
- **A write that is overdue** (run79, 2026-12-22; mended, **untested in the headset**). Frames of 98 to 103 ms, about one a second. The
  watcher spins at the highest priority, and gave its core away only when no camera had been written for 100.0 ms: a thread of the game's
  that is ready on that core and that the next write needs waited that long. In run79's log, of the 210 gaps between two camera writes over
  60 ms, 11 were 90 to 100.4 ms and 159 were 100.5 to 103.9. The briefing had them too, with no signal held. That the game has such a thread is
  inferred from this edge, not seen. Real threads show the effect: one bound to the watcher's core in every 10th frame of 8 ms made
  101 to 105 ms each time, and 16 to 20 ms with the mend. Now the watcher naps, half a ms asked for and about one got, after its rest
  (up to three quarters of the shortest frame) and from the moment a write is overdue: 1.5 times the usual frame, 30 ms at most, also with
  `rest off`. The log: `cam: slow: 101.7 ms from one camera write of the game's to the next (...)` for each gap over 50 ms, with what the
  watcher did, its core, and whose window is in front; in the `cam:` line `3 writes overdue (over 12.6 ms), 2 of them within 2 ms of the
  watcher giving its core away`: that second number is the proof, or its absence.
- **The watcher keeps to processors the game ties nothing to** (runs 80 and 81, 2026-12-22). The naps above let the game's own camera
  through: a frame's camera write that fell into a nap was seen a millisecond late, and frames were drawn from the chase camera (60 in
  run80 and 48 in the first minutes of run81, against 2 in run74). The cause of both the hitch and this: the game ties 39 of its 169 threads to
  processors of their own, all of them among 0 to 6 of 16, none to 7 to 15 [live, run81, by `GetThreadGroupAffinity`]. A thread of ours
  that never sleeps, on one of those, holds up a thread that can run nowhere else. In the running game the watcher was moved to
  processors 8 to 15 at 20:08:38: 3.4 frames a second drawn from the game's camera before, 0.0 after; writes overdue 3.5 a second before, 0.0 to 0.2
  after; no gap over 50 ms in the mission that followed. Now it chooses by itself (`src/camwrite/OwnCores.h`: whole cores first
  that no other thread is tied to, looked at every 5 s), and there it naps only when no write came for 250 ms (until 2026-12-23: three frames, 42 ms; the game's
  camera came through three times in runs 82 to 85, each at the end of a hitch of 44 to 108 ms, docs/CAMERA-GUARD.md "Run 87"; **untested in the headset**). `owncores off` in
  `rubiconvr_native.txt`: as before. Where no processor is free it stays as before by itself. The build that does this by itself is
  **untested in the headset**; the move by hand is what run81 shows.
- **The pose thread cannot**, as far as is known: the game takes the bones back 3 to 5 times a frame, and the counts between the hook points show
  no quiet part. Its line now says when, by the ms after the camera write (`vrik: at pose: ... by the ms after the game's camera write: 0:52
  3:7`): a part that stays empty through a mission is where it could rest. Until then it only takes less from its neighbour: pauses
  between two looks. A made-up worker on the same core ran at 64 to 65 % of its speed beside the old loop, at 78 to 79 % beside this one (three runs; other runs
  had the old one up to 76 %). With
  nothing of ours in the pose it sleeps.
- MWAITX (a wait for a cache line) was measured too: no better than the old loop.

Files and log text are off the threads a frame waits for (untested in the headset): native stereo's worker, between whose jobs the
graphics queue waits, read its switch file four times a second and wrote the second's lines; the arms' solving thread did the same, and held
the pose lock while it formatted. Both have a `Keeper` thread for that now (`src/render/NsReplay.cpp`, `src/body/Vrik.cpp`), and the pose
lock is held for copies only. The log says `vrik: this second's look for the log kept the pose thread waiting for N us` when it is a new
most and over 100 us; `probe` in `rubiconvr_vrik.txt` makes it long.

## Open

- `buffer` is untested in the headset. If the game's simulation is not tied to its presenting thread (it steps on its own
  120 Hz clock while Present is held), the beat would move inside the game: the `cam:` line would then still
  show about 120 camera writes a second against 72 frames.
- `ahead` adds one to three periods of pose prediction; `ahead off` is the A/B.
