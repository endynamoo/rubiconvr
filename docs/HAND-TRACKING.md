# A controller the headset does not see

The headset finds a controller with its cameras. When none of them sees it, the position is only guessed from the
controller's motion sensors: it slides away, and jumps back the moment a camera sees the controller again. The direction it
points in stays good. OpenXR calls the position *valid* all that time; only its *tracked* bit goes.

**Why this is here.** Run68, 2026-12-22, 15:20:36 (video 389.5 to 391 s): the pilot fired at one spot, and the gun slid some 40°
of the view to the left and down within 1.2 s, then was back in one frame. Its shots turned by no more than 6° meanwhile. The
pilot: "my hand moves to the left a lot. It's like something's restraining it". The mod asked only for the valid bit.
That a lost controller was the cause is **likely, not proven**: run68 did not record the bit. The trace below does.

**What it does** (`src/xr/HandTrack.h`, before anything else gets the hands):

- Seen: the hand is where the runtime has it.
- Out of sight: 0.12 s as guessed, for a quick swing leaves the picture for a moment and the sensors are good for that long.
  Then the hand stays where it was and goes along with the head. It still turns as the controller does.
- Seen again: eased to its place within 0.15 s.
- A runtime that never says "tracked" is left alone.

`HandsSnapshot` also has `tracked` and `raw`, for a part that wants to know (the holsters behind the shoulders).

`rubiconvr_hands.txt`, next to the game's exe, read twice a second. It is on without the file.

| Word | Default | What |
|---|---|---|
| `hold on` or `off` | on | the above; off: as the headset guesses it |
| `grace <s>` | 0.12 | how long a guess is followed |
| `back <s>` | 0.15 | how long the way back takes |
| `trace` | off | both hands, every headset frame, into `rubiconvr_hand_trace.csv`, up to 64 MB |

The log says each time how long a controller was gone and how far the guess had gone from the held place (`hands: ...`).

Status: 🧪 not tried in the headset yet. `hand_track_selftest` has run68's slide in it.
