# Steering the assault boost with your head

Look up in the assault boost and the AC should climb, look down and it should dive, look level and it flies level. Off
without its file: `rubiconvr_boost_steer.txt` beside the game's exe, read live. **Not tried in the headset yet.**

Marks: [live] seen in a run's log, [static] read in the exe on disk (1.9.0.0), [guess] neither.

## 1. What was wrong

- [live, run66] The game's own camera rests at -1.0 degrees in play and eases to 0 in an assault boost, whatever the head
  does. The view is ours: it keeps only the camera's left and right (`camwrite::HeadCamera`), so looking up never tilts it.
- [live, run66, 14:08:43 to 46] Assault boost at 160 to 206 m/s with the view 27 to 47 degrees up and the game's camera at
  0: the AC flew level, no climb at all.
- [live, run66] The boost's direction follows the game camera's left and right, a little late.
- **[guess] So the climb follows the same camera's up and down.** No run so far has an assault boost with a tilted game
  camera, so it is not proven. The first boost with this on answers it (4).
- [static] The game hands its camera's pitch and yaw to the character every frame (`+0x6BFF40`), and many movement functions
  read them. The assault boost is movement type 130 in the game's own list (`+0x37EF9F0`). Its code was not found, nor
  whether it uses the pitch.

## 2. What it does

While the AC is in an assault boost, the right stick's Y is held until the game camera's pitch is where your head asks for.
The game tilts its own camera, within its own limits; nothing is written into the game. It is the way the auto-turn
([BODY-LOCK.md](BODY-LOCK.md)) does left and right, and the two add up without touching each other.

**Since the right stick's up and down are the repair kit and the scan ([BUTTONS.md](BUTTONS.md)), they no longer reach the game in play, nor this controller:**
the head alone steers. With `stick_dpad off` in `rubiconvr_hands.txt` a stick you push yourself wins again.

| | |
|---|---|
| Is it an assault boost? | The left stick's click, then nothing pulling the AC down (the physics' no-fall byte). Or, without a click seen, 0.7 s of flight over 120 m/s along the camera. A quick boost, plain boosting and the sword's lunge are not one. |
| When is it over? | When the AC falls or stands again, or goes under 45 m/s. Legs that can hover (four legs, or legs not known, [LEGS.md](LEGS.md)) may do neither: there it is also over after 0.35 s under three quarters of the speed the boost itself holds, which is measured in each sortie (141 m/s on the two-legged AC of runs 67 to 78; 85 m/s counts until then). The log's `boost: over` line says which it was. **No four-legged AC has flown with it yet.** |
| How far | The head's angle against the horizon, less a dead zone of 4 degrees, times 1.2, at most 60. |
| Which way the stick goes | Measured while it works, so a camera turned upside down in the game's options is found out after a short wrong start. `sign -1` avoids that start. |
| After the boost | The camera is brought back to -1 degrees (at most 2 s): the game does not level it by itself [live, run63: 40 s at -10]. If you moved it with the stick, or a lock did, it stays there. |
| You push the right stick up or down | You win at once. A turn that is a little askew is still a turn. |
| Target Assist holds the camera | It lets go: the camera is the game's. A target box alone does not move the camera ([LOCK-ON.md](LOCK-ON.md)), so it steers on; `lock any` lets go then too. |
| Menu, scene, garage, death, headset or controller lost | It lets go. If our thread stops, the stick's value is dead after 150 ms. |

**Only in the assault boost, not always.** Walking and plain boosting stay level whatever the camera's pitch [live, runs 33
and 63], so `always` gains nothing there, and the camera's pitch has other users:

- Shoulder weapons fired without our own aim go along the game's camera or the barrel ([SHOULDER-AIM.md](SHOULDER-AIM.md)
  2): with a tilted camera they go up or down with it. In the boost that is where you look anyway.
- The AC's own aiming pose follows it.
- Which camera the lock-on's target choice uses is not known.
- Your view and the reticle do not change.

## 3. The words

| Word | Default | |
|---|---|---|
| `on` / `off` | on with a file, off without | `off` with `probe` only looks |
| `always` | off | also outside the assault boost |
| `gain` | 1.2 | degrees of the camera per degree of the head |
| `dead` | 4 | degrees of the head that ask for nothing |
| `most` | 60 | degrees, up and down |
| `rate` | 120 | degrees a second at most |
| `invert` | off | look up to dive |
| `sign` | `auto` | `1` or `-1`: which way the stick tilts the camera |
| `lock` | `assist` | `any`: lets go at any target |
| `probe` | off | a line a second, four in a boost |
| `log` | on | a line at the start and end of each boost |

## 4. The first live test

Look for `boost: over after ...` in the log. It has the camera's highest and lowest pitch, the AC's, and
`it climbed N deg for each degree of the camera`:

- **near 1**: the guess in 1 is right.
- **near 0, with the camera well up**: the boost ignores the camera's pitch. Then this way is closed, and what is left is a
  velocity of our own (`Mover::Ask`, `bridge/MoveObjects.h`), as the sword's push does.
- **the camera itself stayed at 0** (`goes no further up than ...`): the game takes no right stick up or down in the boost.
  Then the pitch would have to be written, or the velocity used.
- **no `boost: an assault boost` line at all**: it was not recognised; run it with `probe`.

Guesses to check there: how fast a full stick tilts the camera (60 degrees a second until measured; the yaw's is 49 to 61
[live, run66]), and the game's stick dead zone (0.2).

## 5. The code

`body/BoostSteer.h` (words, the watch, the loop; pure), `input/PitchInject.h` (the stick handed to the hooks; pure),
`body/BoostSteerLive.cpp` (file, reads, log; on the AC eyes' anchor thread after the body lock), `WithTilt` in
`input/InputHooks.cpp`. Test: `boost_steer_selftest`, against a simulated camera of 35 to 200 degrees a second, late, smooth,
limited and upside down.
