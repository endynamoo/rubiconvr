# The shoulder weapons: at the reticle

The owner, 2026-12-22: "Let's decouple the right and left hand aiming from the reticle and make it so you actually aim.
Shoulder weapons remain reticle based." Then: "Grip will fire shoulder weapons, and we need to couple shoulder aim to
reticle", and "Shoulder weapons will auto reload as normal."

Marks: **[static]** read from armoredcore6.exe 1.9.0.0 on disk; **[log]**, **[picture]** from the recorded runs; **[guess]**.
**`shoulder reticle` moves the shots:** in run73 16 followed our matrix [log]. With `assist` they are helped, locked or not: [AIM-ASSIST.md](AIM-ASSIST.md) 3. The slots, the shot matrix and its writer are SHOT-AIM.md's.

## 1. Where the reticle is [picture]

It is part of the game's HUD, at one fixed place of the image: its middle at **0.500 across, 0.479 down** (1920, 1034.5 of
3840 x 2160 in the eye images of run41 and run44; the same share in run51's video, at two headings). Both eyes get it at the
same place, and both images are drawn with parallel axes, so it is seen far away, **along one direction fixed to the head:
straight ahead and 2.2 deg up** (with the 83.9 deg tall lens of runs 51 to 60).

With the HUD on its own layer (`rubiconvr_vr_ui.txt` `on`) the reticle is on a second one, locked to the head
(`docs/VR-UI.md` 3c): 2.2 deg above where the head points, always. With `reticle panel` it is a mark on the HUD's panel, 1.4 m away and about 7 deg
below the eyes' height. The panel follows late (from 30 deg), so there it can be up to 30 deg beside where the head points.

## 2. Where a shoulder weapon shoots [static]

The fire function is one for all slots (SHOT-AIM.md 2). What decides, in this order:

| | Where the shot goes |
|---|---|
| the slot's ready-made matrix is valid | along it: no turn, no limit, no wall check |
| **a target locked** (its side's, `PlayerIns +0x4A60` / `+0x4A80`, else the common one, `+0x2F0`) | the barrel, turned toward the target by at most the weapon's limits; a missile gets the target separately and homes |
| **no lock** | **the raw barrel** |

How a weapon launches is in its parameters: the slot's object `+0x264` the mode, `+0x48 + mode*0x110` that mode's, its `+0x40`
the launch row, whose byte `+0x11` says 1 **straight up** (launch 3), 2 **the bare barrel, never turned** (launch 4), anything else **the
barrel, turned to the lock** (launch 2). An action can ask for another (`shoot +0xBC0 + slot*4`, -1: none).

| Kind of weapon | |
|---|---|
| cannons, guns, missiles that leave forward | launch 2 [guess: which weapon has which is not read; the log says it for the ones carried] |
| missiles that leave upward | launch 3, then they home |
| launch 4 | not known which |
| shields, blades, anything that makes no bullet | no shot is counted, so nothing of this touches them |
| turrets and drones that aim by themselves | not known; they may count shots on the slot |

One case is not explained: with both bits `0xC` of the player's `+0x365` set, the game aims along a 1000 m line instead.

**How far apart.** The barrel goes with the mech's front M; the reticle goes with the head. The mech starts to turn when the
head is 15 deg off and stops within 3 deg (BODY-LOCK.md), and it never takes the head's pitch.

| The head | The shot beside the reticle, no lock |
|---|---|
| straight ahead | 2 deg, and the weapon's own offset from the eyes |
| turned 10 deg | **10 deg, and it stays so**: the mech does not follow |
| turned 40 deg | 40 deg at once, under 3 deg when the mech has come round (about 1 s) |
| pitched | the whole pitch |

This table is geometry from the two rules, not measured shots. In the logs of runs 55 to 60, of the seconds where something
moved, the head was over 3 deg off the front in 59 % of those with the mech at rest, and over 10 deg in 14 %; while it turned,
over 10 deg in 45 % [log].

### 2.1 run63: right about the game, stopped by our own check [log]

`shoulder reticle` was on, and the four shoulder shots (124 to 127) were the game's: along its camera's heading (0.4 to 1.5 deg off,
so the mech's front), 15 to 35 deg beside the reticle, no lock. As section 2 has it. Both muzzles were learned. Every line said
`no weapon read`: the launch row's address was turned away because it does not start on 8 bytes. It need not: it is a row of a parameter
table, packed in its file (`+0x158E770` puts it there, from the weapon row's `+0x398`). The same rule had hidden the left arm's own
row (it fired, `limits not read`). Rows are now taken at any address (`PlausibleRow`). That this was the reason is [static] and these
lines; the next run's `launch row 0x..` proves it.

**So the shot is moved, not the reticle.** The reticle is where the player looks, and the shot has a clean way in. Drawing
the reticle where the barrel points (the other way round) would tie it to the mech again. It stays the fallback if the
matrix turns out not to work for slots 2 and 3.

## 3. What is built

`shoulder reticle`, for each shoulder by itself:

1. **The line of sight** (`src/aim/ReticleRay.h`): from the middle between the eyes through the reticle, in the game's world. The
   camera that drew the image on the screen now gives it (the write log's tag). With the reticle locked to the
   head, it goes along the head as the headset shows it now (not as the picture was drawn), turned by the reticle's place in the
   image; with `reticle panel`, through its place on that panel (`src/ui/HudPlace.h`, published by `xr/XrUi.cpp`).
2. **The point**: 150 m along it. Nobody measures yet what the line hits. The weapon sits beside the eyes, so its shot crosses
   the line there; at any other distance D it passes beside it by (its offset) x |1 - D/150|: never more than the offset
   itself up to 300 m. A measured distance only has to be handed to `AimAtReticle`.
3. **The limit**: a shoulder weapon turns at most 60 deg off the AC's front; past that it shoots as far round as it goes.
4. **The muzzle**: no bone of a shoulder weapon is known, so its place is learned from the game's own shot, in the AC's
   frame. **The first shot of each shoulder is the game's** (not with `assist`); another weapon there is learned again.
5. **How it launches not readable**: taken as along the barrel, and the log says `ASSUMED`. If the shot that showed the muzzle left
   over 40 deg up, it stays the game's.

**The game keeps the slot** (its matrix off, the reason in the log) for launch 3 and 4 and, without `assist`, while a target is locked and before the
muzzle is known (with it: [AIM-ASSIST.md](AIM-ASSIST.md) 3), without native stereo's `eyes`, and outside play.

**The grips** (`src/input/PadMap.h`), settled: left grip, left shoulder (LB); right grip, right shoulder (RB). Pressed at 0.55,
released under 0.35, so a charged shot or a volley's lock-ons stay held while the hand relaxes. In play the grips press
nothing else, nothing else presses LB or RB, and the thumb rests press no button: they take magazines. The shoulders
reload by themselves, as the game does it: not touched.

## 4. The words

`rubiconvr_aim.txt` next to the game's exe, re-read live; without the file nothing is on.

| Words | |
|---|---|
| `shoulder reticle` | both shoulders to where the reticle is seen, whatever `aim` says of the arms |
| `shoulder game` | the game's own aim (the default) |
| `shoulder distance N` | metres where the shots cross the line of sight, 20 to 2000 (150) |
| `shoulder limit N` | degrees off the AC's front at most, 5 to 90 (60) |

## 5. The live test (3 minutes)

AC test, a cannon or a gun on one shoulder and a missile launcher on the other, standing still, no enemy near.

1. The file: `probe`. Look at a mark on the far wall with the head turned about 10 deg and up a little; fire each shoulder
   twice. Expected: **beside the reticle**. The `aim: shot N L shoulder` line ends in `X deg off the reticle`: that is the gap.
2. The file: `shoulder reticle` and `probe`, on two lines. The same again. Expected: `slot matrix OURS`, under 1 deg off the
   reticle, and the hit under it. Then with the head turned 40 deg, and pitched 20 deg down.
3. Lock on to an enemy and fire each: the shots must go to it, and missiles must still home. The log says `NOT held: a target is
   locked` (with `assist` the slot is ours then: use `assist shoulders off` for this step).
4. A launcher with several tubes: do its missiles all leave from one tube now? One matrix is one place.
5. The same with the HUD on its panel (`on` in `rubiconvr_vr_ui.txt`).

Once a second: `aim: shoulders: the reticle is seen at yaw .. pitch .., N deg off the AC's front, in the picture | L shoulder: launches along the
barrel (2), muzzle known | ...`. `NOT held:` in `aim: slots` gives the reason. Once per change:
`aim: L shoulder: weapon row 0x.., launches along the barrel (2) | raw: asked -1, mode 0, in use 1, launch row 0x.., its kind 0`.

If the slots are held and the shots still go along the barrel, the way in is wrong for the shoulders: draw the reticle where
they aim (section 2).

## 6. Limits

- What the line of sight hits is not measured (section 3.2). Close up, under about 50 m, a shot can pass beside a small target
  by nearly the weapon's own offset: `shoulder distance 50` for a close fight.
- One matrix is one muzzle: a launcher's tubes may all fire from one place, and a volley already under way when the
  muzzle becomes known turns to the reticle half way.
- The muzzle is learned with the torso as it stood. If the AC twists at the waist, the shot starts that much aside.
- With our matrix the game does not check that the muzzle is behind a wall.
- With `reticle panel`, the shots follow the reticle on the panel. Which camera the game locks with, the head's or its own, is
  not known; run56's one lock fits both. If it is the head's, the panel's reticle is not where it locks.
- An arm weapon carried in a shoulder bay: not known which slot it fires from.

Code: `src/aim/ReticleRay.h`, `src/aim/ShotAim.cpp` (`TakeSight`, `ShoulderAim`), `src/bridge/ShoulderWeapon.h`, `src/ui/HudPlace.h`,
`src/input/PadMap.h`; `tests/reticle_ray_selftest.cpp`, `shot_aim_selftest`, `pad_map_selftest`.
