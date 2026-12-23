# The hand of the moment you see it

A picture reaches the eyes some headset frames after the head pose its camera was drawn from. The headset turns the finished
picture to where the head is by then; nothing does that for a hand. So the hand is asked for the moment the picture lights up.

`src/xr/HandLead.h` (pure, `hand_lead_selftest`), used in `src/xr/XrInput.cpp` `LocateHands` and `src/body/Vrik.cpp`
`HandsBesideCamera`.

## The way of a hand into the eye, at 120 Hz (8.3 ms a frame)

| Step | When | Known how |
|---|---|---|
| `xrWaitFrame` returns; `xrSyncActions`, then `LocateHands`, then the head (`LocateAndPublish`), all on the XR thread, once a headset frame | 0 | code |
| That frame's own display time | 17 or 37 ms later; 37 in play | run69/run70 trace, taking the runtime's clock for the performance counter |
| The game writes its camera, just before a Present; the arms are solved at once, on our thread | 0 to 8.3 ms | code; the time before the Present (0.3 ms, median) from the `long:` lines, slow frames only |
| The picture drawn from it is at the second Present after that write | + 8.6 ms | `lag 2` in the code, and the line above |
| Right eye's replay, copies, the wait for the headset's next look, one pair waiting (`buffer`) | + 10.6 ms on average, 7 to 15 | `xr eyes:` lines, run69 |
| It lights up: display time of the headset frame that takes it | together **2.8 headset frames after the hand's own frame**, 2.4 to 3.3 | calculated from the above |

The hands were already taken a whole number of frames ahead, the same as the camera's head pose (`pose N headset frame(s) ahead`
in the `pace:` line). By this calculation the hand's age when it lit up was, second by second of play:

| Frames ahead | run69 | run70 | late by |
|---|---|---|---|
| 3 | 184 s | 49 s | -0.7 ms |
| 2 | 41 s | 6 s | 2.5 to 3.3 ms |
| 0 (the pacing lost its step) | 8 s | 1 s | **23 to 24 ms** |

**So time was not what made the arm feel wrong for most of those runs.** What was wrong with it:

- Without the pacing's lock there was no lead at all: 24 ms late, at 1 m/s 2.4 cm of the hand and 20 cm of the AC's (x8.19).
- The number changed 32 times in run69 and 12 times in run70. Each change moved a moving hand at once: one frame is 7 cm of
  the AC's hand at 1 m/s.
- A solve could take the hands of one headset frame and the head of the one before, or a newer hand than the camera's head.

## What it does now

- **The lead is measured**: a running mean, over 32 pictures, of how many headset frames after its head pose each pair was shown.
  Not rounded, never more than 60 ms, and it does not wait for the pacing to lock. The runtime predicts: `xrLocateSpace` takes a
  time in the future and answers with the runtime's
  [most up-to-date prediction](https://registry.khronos.org/OpenXR/specs/1.0/man/html/xrLocateSpace.html). That Virtual Desktop
  does so shows in the traces, where the number of frames ahead changed while a hand or the head moved (49 samples, noisy): each ms
  more asked for moved the pose on by 0.86 ms of its way (correlation 0.88).
- **One frame more while the arms are written `at pose`** (`late auto`). Such an answer is drawn on the game's next frame, not on the
  camera it was solved for, by VRIK-V1-BUILD.md 12.8 and the code. **Seen in run91's picture** (2026-12-23, docs/VRIK-V1-BUILD.md 15): one frame late, 1.02 times over 286 pictures. Before that: run70's picture cannot tell 0 from 8 ms (a first
  number, 6 to 15 ms, was withdrawn: the points it came from had been chosen with a lag assumed). `late auto` against `late off` in
  the headset decides. The palettes' writer puts each answer on its own frame: nothing added there.
  Before this, the hand was that much later than the table above says.
- **Less while braking**: the lead shrinks with the hand's speed against 25 ms before, place and turn each for itself.
- **Grip and aim get one lead**: the aim is moved as the grip was.
- **Head and hand of one moment**: the head is located in the same call for the same time. The solve takes the hands of the headset
  frame whose head pose the camera has (`DrawnEye::displayTime`) and puts them beside that head.

Not done: asking the runtime from the solve's own thread. OpenXR allows it (only destroying a space needs the caller's own lock), and
it would save the 0 to 8.3 ms since the XR thread asked. It could wait on the runtime's locks, and must be kept off a session
that is ending. The log says how much there is to win (`located ... ms before the solve`).

## What a lead is worth

Replayed from run69 and run70: where the hand would be drawn against where the trace has it L ms later. The stand-in for the
runtime's prediction goes straight on from the last 17 ms. Moving faster than 0.3 m/s, 6440 samples, mean / 95 %:

| L | 17 ms | 25 ms | 33 ms | 42 ms | 50 ms |
|---|---|---|---|---|---|
| no lead, cm | 1.10 / 2.80 | 1.62 / 4.09 | 2.12 / 5.41 | 2.69 / 6.90 | 3.18 / 8.18 |
| lead L, cm | 0.17 / 0.57 | 0.28 / 0.97 | 0.42 / 1.44 | 0.60 / 2.09 | 0.78 / 2.75 |
| lead L, less while braking, cm | 0.16 / 0.55 | 0.26 / 0.89 | 0.38 / 1.35 | 0.55 / 1.95 | 0.72 / 2.49 |
| no lead, deg | 2.54 / 6.92 | 3.67 / 10.1 | 4.75 / 13.0 | 5.91 / 16.3 | 6.90 / 19.0 |
| lead L, deg | 1.16 / 3.61 | 1.90 / 5.96 | 2.72 / 8.53 | 3.68 / 11.4 | 4.56 / 14.0 |
| lead L, less while braking, deg | 1.13 / 3.47 | 1.85 / 5.65 | 2.64 / 8.00 | 3.56 / 10.8 | 4.40 / 13.2 |

While the hand brakes hard (177 samples, L = 25 ms) it runs past by 0.58 cm with the whole lead and 0.21 cm with less of it. In a
sudden stop (33 samples) no lead at all is still the better guess: 0.78 cm off against 1.32.
The trace the replay is judged by is itself the runtime's prediction for its own frame, not a measurement of the hand.

## Words, `rubiconvr_hands.txt` (read twice a second)

| Word | Default | What |
|---|---|---|
| `lead auto`, `lead <ms>`, `lead off` | auto | measured; or so many ms past the headset's own frame, 0 to 60; or as before: the head pose's whole frames and the newest hand |
| `late auto`, `late <ms>`, `late off` | auto | with `lead auto` only: how much later than its camera the arm is drawn; auto: one headset frame `at pose`, else 0; at most 30 ms |
| `brake on` or `off` | on | less lead for a braking hand |

The rest of the words: [HAND-TRACKING.md](HAND-TRACKING.md).

The log, every 5 s: `hands: taken 24.9 ms past the headset's frame (auto: ...)`, and `vrik: hands: located ... ms before the solve ...`.
`trace` has new columns at the end of each row: `display_ns`, the grip at the headset's own frame (`lnx` ...) and the aim the arms get (`lvqx` ...).
`time_ns` is the time asked for, and `head` is now of that same moment; before, it was the headset frame before's.

## Not known

- Whether the runtime's display time is when the light really comes out of a Quest 3 over the air. If all hands look late by the same
  amount, `lead <ms>` finds it: raise it until a quick wave of the hand and the gun turn round together.
- Whether the arms written `at pose` are late by a whole frame every time. The arm trace of the next run tells: what the Hand bone holds
  when the render thread starts, against the answer of that frame (`rubiconvr_arm_trace.txt`).

Status: 🧪 not tried in the headset yet; only the headset can confirm it.
