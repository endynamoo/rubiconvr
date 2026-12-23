# Slow motion at a sword's kill

✅ Seen working in the headset (run82, 2026-12-22): five kills, the world back at 1.0 after 1.80 to 1.82 s each time, 71 to 72 pictures a second meanwhile. On as
shipped; `slowmo off` in `rubiconvr_sword.txt` leaves it out.

When your sword kills an enemy, the world runs at 0.3 of its speed for 1.5 s, and is back at full speed 0.3 s later. Another kill
meanwhile starts the 1.5 s again. Your AC's own way through the world slows with it. Your head, your hands, the arms and the sword do not slow down, and neither does the headset's
picture: the game draws as many frames as before, each with a smaller step.

## The words

In `rubiconvr_sword.txt`, read again while the game runs:

| Word | Without it | |
|---|---|---|
| `slowmo on`, `slowmo off` | on, with the sword | |
| `slowmo_time N` | 1.5 | seconds from the kill until the world comes back (0.3 to 2) |
| `slowmo_speed N` | 0.3 | how fast the world runs meanwhile (0.1 to 0.9) |
| `slowmo probe` | | reads the game's clock and logs it once a second; writes nothing |
| `slowmo test N` | | a trial without a kill, every N seconds of play (5 to 60) |

`off` and `sim` in the file stop all of it.

## The game's own speed

The game has a clock object, `CSFlipper`: pointer `+0x4F30F38`, class table `+0x3B773D0`, 0x308 bytes, made at `+0x175EEA0`, updated
once a frame at `+0x175F2D0`. All of this is read from the exe on disk, 1.9.0.0 [static], unless it says otherwise.

| Field | What | How it is known |
|---|---|---|
| `+0x18` | the shortest time of a frame, for the limiter: 1/30, 1/60, 1/120 ... | the switch at `+0x175F39C`; the wait at `+0x175F7B0` and `+0x175F870` compares it with `QueryPerformanceCounter` |
| `+0x260` | counts the frames, 0 to 31 | `+0x175F95C` |
| `+0x268` | the frame's seconds: the mean of the last 16, a 20th at the most | `+0x175FB5D`, `+0x175FB80` |
| `+0x274` | **the world's speed**, 1.0 at the start | `+0x175EF45`; `+0x167DD25` |
| `+0x27C` | seconds until that speed is over | `+0x175FB8F` |
| `+0x288` | one frame's own speed, 1.0 again after each frame | set at `+0x175FE30`, back at `+0x175F110` |

- **What it does.** The main step (`+0x167DB50`, the same at `+0x167CAC0`) multiplies `+0x268` by `+0x274` and by `+0x288`, and gives that
  one number to the task manager (`+0x17CB5E0`, `+0x3222670`), which hands it to every task as its step. The copy it keeps at
  `+0x4DA61A0` read 0.0500 and 0.0276 s in the crash dumps of runs 13 and 23 [live], and the pointer was there in both [live].
- **It puts itself back.** At the end of the clock's update: is `+0x27C` over 0, the frame's seconds are taken off it; else `+0x274` is set to
  1.0 (`+0x175FB8F` to `+0x175FBB5`). Those seconds are real ones, not slowed.
- **The game uses it.** `+0x175FDF0` sets both, speed and seconds. The missions' event instructions call it with numbers of their own
  (`+0xA73EF6`), and the game calls it with 1 and 0 twice in the steps of a mission (`+0x126C579`, `+0x126D903`; that these are its beginning
  and its end is a [guess]).
- **No picture is lost** [static]: the limiter's wait comes before, and goes by the clock alone. `+0x274` is not in it.
- **Seen live** (run82): writing the two fields slows the world. In the 1.80 s of one kill it went on 0.67 s, in 129 steps for 130 frames.

## What we write

The same two fields as the game's own call, through the bridge (`bridge/ClockObjects.h`): the countdown first, then the speed, and the
speed only over the very value that is expected there (1.0, or what we wrote last), in one step.

It always ends, by four nets that do not need each other:

1. The time is up: 1.0 is written, and the countdown is 0. To the bit what was there.
2. Anything that is not play ends it at the next step, 4 ms later: a menu, a pause, a scene, a movie, a loading screen, the garage, the
   AC down, gone or another one, the game closing.
3. A step of ours more than 0.2 s late ends it, and 2.5 s after the newest kill it is over whatever the words say.
4. We only ever set the countdown 0.25 s ahead. When our thread stops for good, the game itself puts 1.0 back within that time.

If the mission sets a speed of its own, before or meanwhile, it is the mission's: its speed is never written over. One gap is left: should it
do so in the instant between our look and our write, its speed stays, but its countdown may become our 0.25 s.

## What the slow world does to the rest of the mod

| | |
|---|---|
| Head, hands, arms, sword, their sounds | nothing: they go by the headset's poses and the real clock |
| Turning with the right stick | the player's camera (`+0x6C02B0`, beside the constructor of ChrCam) gets the slowed step (`+0x126E285`) [static], so it should turn at 0.3 of its speed for that moment. Turning your head does not |
| The sword's push (`src/push`) | its time is real, its way is the world's: what is left of it covers less. A second enemy is only reached if near |
| The assault boost's steering (`BoostSteer.h`) | it measures how far the stick tilts the camera a real second. After a kill in the middle of a boost it is too low for up to 3 s [by its memory], and it steers more strongly |
| Reloads | the game's count runs slower. The last second of one may take up to 2.1 s; the hold gives the game 2 s more than the count needs (`kFinishMs`). A kill costs 1.1 s of that; several within one reload could use it up, and that reload is then the game's own |
| Learning a weapon's parts | nothing: it goes by the count |
| The aim's help (`src/aim`) | nothing as it is shipped. A lead, if asked for, would be too short meanwhile: the enemy is seen to move slower, the bullet's speed is taken as ever |
| The director | nothing: the camera is written once a frame as ever |
| `blade::slow::WorldSpeed()` | the speed we have set, 1 otherwise, for whoever needs it |

## In the log

`slowmo: slow motion: the world at 0.30 for 1.50 s; a frame takes 13.89 ms`, and at the end one line with the proof:
`slowmo: the world's own speed again: the time is up | 1.80 s, the slowest 0.30; 130 frames (72.0 a second); the world went on 0.70 s in
130 steps; lost writes 0; now 1, put back`. The frames a second must be the headset's, and the world's seconds, added up from the steps
of the AC's own movement, must be well under the real ones.

Pure parts: `kill_slowmo_selftest` (a made-up game with the clock as above).
