# A controller the headset does not see

The headset finds a controller with its cameras. When none of them sees it, the position is only guessed from the
controller's motion sensors, or stands still, and jumps to the real place the moment a camera sees the controller again. OpenXR
calls the position *valid* all that time; only its *tracked* bit goes.

**What it does** (`src/xr/HandTrack.h`, before anything else gets the hands):

- The hand is where the runtime has it, seen or not. A guess that moves with the hand is better than a hand that stands still.
- Seen again: the jump, less what the hand's own movement explains, is eased away within 0.15 s, on top of that movement.
- A runtime that never says "tracked" is left alone.

**What the runs showed.**

- Run68, 2026-12-22, 15:20:36: the gun slid some 40° of the view to the left and down within 1.2 s, then was back in one frame. That
  a lost controller was the cause is **likely, not proven**: run68 did not record the bit.
- Run69, the whole run, and run70, all its play: the bit was **never** gone. The hold had nothing to do there.
- Run70, 15:46:06 to 15:46:07.33, the one long time without it (the other: 0.18 s): the headset had just come back to life (head and
  hands had stood still, to the last digit, since 15:45:11, but for a few single changes). For 1.13 s the runtime gave the left hand the very same place
  **and turn**, then the real ones: 57 cm away, turned far round. The freeze was the runtime's. Our hold only carried the hand
  up to 11 cm along with the head meanwhile, which made the jump 67 cm. No word here can show a movement the headset does not report.

`HandsSnapshot` also has `tracked` and `raw`, for a part that wants to know (the holsters behind the shoulders).

`rubiconvr_hands.txt`, next to the game's exe, read twice a second.

| Word | Default | What |
|---|---|---|
| `lead`, `late`, `brake` | auto, auto, on | [HAND-LEAD.md](HAND-LEAD.md) |
| `hold on` or `off` | off | on: out of sight a hand goes on as guessed for `grace`, then stays where it was and goes along with the head |
| `grace <s>` | 0.12 | with `hold on`: how long a guess is followed |
| `back <s>` | 0.15 | how long the way back takes |
| `stick_dpad on` or `off` | on | in play the right stick up is a repair kit, down a scan ([BUTTONS.md](BUTTONS.md)) |
| `trace` | off | both hands, every headset frame, into `rubiconvr_hand_trace.csv`, up to 64 MB |

The log says how long a controller was gone and how far it came back from where the headset had guessed it (`hands: ...`).

Status: 🧪 not tried in the headset yet. (`hold off` was set in run70 at 15:48:26, but both controllers lay still from then on.) `hand_track_selftest` has
run68's slide and run70's wake-up in it.
