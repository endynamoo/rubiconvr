# Frame pacing: one game frame for each headset frame

Status: built 2026-12-22 on `feat/pace`, **untested in the headset**. Code: `src/pace/PaceMath.h` (the rule,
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

## Open

- Untested in the headset. If the game's simulation is not tied to its presenting thread (it steps on its own
  120 Hz clock while Present is held), the beat would move inside the game: the `cam:` line would then still
  show about 120 camera writes a second against 72 frames.
- `ahead` adds one to three periods of pose prediction; `ahead off` is the A/B.
