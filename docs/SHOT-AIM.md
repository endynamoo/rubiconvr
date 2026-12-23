# Where the shots go: the game's side of the hand aim

The owner, in the headset (run59, 2026-12-22): "Let's decouple the right and left hand aiming from the reticle and make
it so you actually aim. Shoulder weapons remain reticle based." After run60: "the aim decoupled but it also seemed
sticky". This is the game's side: how a shot gets its direction, and the way in. Where a hand's gun points is
feat/hand-aim-ray's.

Everything marked **[static]** was read from armoredcore6.exe 1.9.0.0 on disk (the plain first `.text` and `.rdata`
only, as in RE-NOTES; the game not run, nothing in the exe hooked or changed). `+X` is an RVA. **Nothing here has run
in the game yet.** The game's memory is reached through the bridge only (GAME-BRIDGE.md).

## 1. How the game decides where a shot goes, and the ways in

A shot is made of three things [static]:

- **Where it starts: the muzzle's dummy point, out of the skeleton pose** (`+0x73D5B0`, PlayerIns' vtable `+0x578`). So
  the arms we pose move the muzzle, and the shots start at the gun we see.
- **Which way it goes**, worked out at the moment of the shot (`+0x73D5B0` → `+0x749BF0`), by the slot's launch type:
  `[shoot module +0xBC0 + slot*4]`, or when that is -1 the weapon's own (`+0x158E200`, from byte `+0x11` of its launch
  row: 1 gives type 3, 2 gives type 4, anything else type 2). (An earlier note here said "no lock: the camera's look";
  feat/shoulder-aim's reading corrected it.)
  - **type 2, most weapons, locked: the barrel, turned toward the lock's point, by at most a yaw and a pitch limit**
    (`+0x74A580` → `+0x679500`). The limits are two bytes of degrees in the weapon's parameter row (`+0xA1`, `+0x278`).
    Inside the limits the shot goes exactly to the target; outside, along the barrel turned by the limit. **This is a
    "sticky" aim**;
  - **type 2, no lock: the barrel as it is** (`+0x749E37` copies the muzzle's matrix);
  - type 4: the barrel as it is, locked or not; type 3: straight up; type 0, which no weapon has by itself: with no lock,
    the look direction of the game's own camera (`+0x749B50`);
  - before all that, for the player only: with both bits 0xC of PlayerIns `+0x365` the shot goes along a 1000 m line from
    `+0x2A0` (`+0x74A040`). When the game sets them is not known; the probe logs the byte.
- **What it homes on: the slot's lock target**, passed separately; the direction does not touch it.

Before any of that, the fire function looks for a **ready-made shot matrix for the weapon slot** and, when there is one,
takes it as it is (section 2).

| Rank | Way in | Verdict |
|---|---|---|
| 1 | **The slot's ready-made matrix** in the player's shoot module: origin and direction, one per weapon slot | **Built: `aim slots`.** Data only, per slot, no lock correction; homing keeps its target |
| 2 | **The muzzle out of the pose** (the arms we already write), corrected toward the aim | What happens today: with no lock probably right already; locked, the correction pulls it to the target. Removing the correction (limits of 0) would change a parameter row shared with every character that carries the weapon: not built |
| 3 | **The bullet after it is made** | Not for the aim itself: a race with its first frame. Built for the help on its way: `bend flight` ([AIM-ASSIST.md](AIM-ASSIST.md) 7), which also says what a bullet is made of |
| 4 | **An aim point** in the player's modules | Not built: the point is worked out on the stack at each shot (`+0x750F10`, `+0x6B2BE0` with the lead); I found none kept that the shot reads back. The probe still ranks every vector that follows the camera's ray |

**What the recordings say.** run60, 11:26:17 to 11:26:23 (the AC test, no enemy and no lock in the picture): the tracers
start at the muzzle where the player holds it, then draw in toward the reticle's height at the far wall instead of
spreading with the gun. The code says "no lock: the barrel" for most weapons; the barrel points roughly that way in the
picture too, so the video decides nothing, and the log has no shot directions: the probe has to. Now and then the gun and its flash jump to the game's
own arm for one frame (about 202.4 s into the video), and the log has the game taking the bones back some 470 times a
second: **a shot that leaves in such a moment starts at the game's muzzle**, a second kind of "sticky" that is ours.
The probe tells the two apart, shot by shot.

## 2. The shoot module's slots [static]

`[PlayerIns +0x320]` is the module table; `+0x130` CSChrShootModule (vtable `+0x3826040`, 0xCC0 bytes), `+0x138`
CSChrWeaponModule (vtable `+0x3829510`). Each module has its character at `+0x08`.

Weapon slots, from the game's own table (`+0x4CAFE70`, names in Japanese): **0 left hand, 1 right hand, 2 left shoulder,
3 right shoulder**; the rest are extensions, old forms and body weapons.

| CSChrShootModule | What |
|---|---|
| `+0x28` | bullets made so far |
| `+0xB0 + slot*4` | shots so far, by slot |
| `+0x130` (byte), `+0x134` (mask) | the game precomputed a slot's matrix; the slots it is to |
| `+0x144 + slot*0x40` (byte) | **the slot's matrix is valid: fire takes it** |
| `+0x150 + slot*0x40` | **the matrix**, 3 rows of 4 floats: columns X, Y, Z (the shot's direction), and the muzzle's place |

| CSChrWeaponModule | What |
|---|---|
| `+0x10 + slot*0x480` | the slot's weapon object, in place (`+0x905850` finds it) |
| the object's `+0x18` | its parameter row (shared by every character with that weapon: read only) |
| the object's `+0x264`, `+0x40 + mode*0x110` | the current mode, and the modes (a mode's muzzle dummy point: `+0x120 + mode*0x110`) |

- `+0x8F0DE0` (fire) copies the entry into the shot; `+0x6F6BF0` uses it when the byte is set (`+0x6F6E19`) and only
  otherwise asks for the game's own aim. The repeated shots of a burst do the same (`+0x67A180` → `+0x8EF2E0`).
- `+0x8EF590`, before the shots: while `+0x130` and `+0x134` are both 0 it leaves the entries alone. When an action asks
  for a precomputed slot it fills or clears them all; ours is set again at the next wake, 2 ms later, and counted ("the
  game cleared ours").

`aim slots` writes the matrix, then the byte; on the way out the byte first, then the game's own matrix back. While it is
held it is only rewritten when the aim moves. A slot's aim is a `SlotAim` (`src/aim/AimSlots.h`): an origin with a
direction, or with a point to hit.

**The shoulders** are the same function with slot 2 and 3 and no branch of their own that I saw, so they should take the
matrix as well: not proven. `shoulder reticle` aims them where the reticle is seen ([SHOULDER-AIM.md](SHOULDER-AIM.md)).
To watch there: the matrix replaces the launch direction of every weapon, a missile's that leaves upward too;
one matrix is one origin, for a launcher with many tubes as well; and no bone of theirs is known, so the probe logs
their muzzles in the AC's frame.

**Not covered:** beams and flames that stay fixed to the gun ask for the game's aim again every frame (`+0x6870B0`); an arm
weapon carried in a shoulder bay (its slot is probably a shoulder's); a second way to shoot, `+0x6F9750`, was not read. A
ready-made matrix also skips the game's check that the muzzle is not behind a wall: after making its own matrix `+0x73D5B0` casts a
ray for the player from the body (`+0x735050`) to the muzzle (`+0x14ABC50`, filter 0x4A) and pulls the shot back to the hit
[static]. So ours starts inside the gun (`shot_start`, [HAND-RAY.md](HAND-RAY.md) 3).

## 3. Bullets [static]

`[+0x4E09A00]` CSBulletManager: `+0x00` the bullets (0x400 of 0x1920 bytes, vtable `+0x37C2DE8`, own handle `+0x08`,
place `+0x30`, the matrix it was made with `+0x12C0`, slot `+0x12F8`); `+0x20` the emitters, one per shot (0x400 of 0xBA0
bytes: id `+0x418`, bullets made `+0x420`, their handles `+0x18`, shooter's handle `+0x490`, **the shot's matrix `+0xA70`**,
slot `+0xAA8`). A handle's low 14 bits are its place in the pool. Read only, by the probe.

## 3b. The muzzle of each weapon [static; read in run71]

The game asks its assembled model for a dummy point by number: PlayerIns' vtable `+0x578` (`+0xB64F30`) → `[player +0x47F8]`
the model, `+0xA8 + part*8` its parts (`+0x10DE570`; the number's thousands choose the part, `+0x132DDB0`), `+0x08` a part's pieces
(`+0x11063F0`), `[piece +0x10]` the model item, `+0x640` its bones' pose, `+0x650` its points' pose, `[+0x98]` the points: 0x50 bytes
each with the bone and a matrix (`+0x1332570`). `src/bridge/ModelPoints.h` reads them.

**Which number is the muzzle** comes with the shot (the action's own data); what section 2 says of the mode's `+0x120` is
doubtful: the code there only clears it. So `probe` writes the points of every part once for each set of weapons
(`aim: probe: points: part ..`), with the one that would be the muzzle.

**Run71 [live]:** the way there is right, 12 pieces read. A weapon's model looks along its **-Z**. Rifle 10020100 (part 10, the right
arm's; the left's is 6) has points 200 and 300 at (0.00, 0.50, -3.58): the 3.6 m that its shots and the picture gave. The height is
0.13 more than the 0.37 in the weapon bone, so the model sits that much lower on it [calculated]. The pulse blade has its 300 at
(0.52, -0.20, -1.36), the shoulders (7 and 11) both at (0.83, 4.69, -2.47), one mirrored.

**Open:** whether 200 or 300 is the muzzle of other weapons, and how each model sits on the weapon bone. Until that is read, the
ray takes the length from `muzzle` in `rubiconvr_vrik.txt`; the likely one's third number says what to write there.

## 4. The switch file

`rubiconvr_aim.txt` next to the game's exe, re-read live; without it nothing is on.

| Words | |
|---|---|
| `probe` | read-only: one line per shot, a summary every 5 s |
| `aim slots`, `aim off` | the arm weapons fire along the hands' rays (`aim/HandRay.h`) |
| `aim slots left-arm right-arm left-shoulder right-shoulder` | only the slots named; a shoulder named goes to the reticle |
| `shoulder reticle`, `shoulder game`, `shoulder distance N`, `shoulder limit N` | both shoulders, whatever `aim` says of the arms ([SHOULDER-AIM.md](SHOULDER-AIM.md) 4) |
| `assist F N`, `assist on`, `assist off`, `assist range N` | an arm's shot close by an enemy is bent onto it ([AIM-ASSIST.md](AIM-ASSIST.md)) |
| `bend muzzle`, `bend flight`, `bend off`, `bend probe` | where on its way ([AIM-ASSIST.md](AIM-ASSIST.md) 7) |
| `test N` | with `aim slots`: no hands needed, those weapons fire N degrees above the horizon, ahead of the game's camera (1 to 80) |

Writes only with the known build, while the head camera sits at the AC's eyes in play (not the garage, a menu, a scene),
with the module's vtable and owner checked just before. An aim older than 150 ms, not a direction, or starting over 40 m
from the AC is not used, and the slot goes back to the game. The AC's place is the physics module's: PlayerIns' own
(`+0x5F0`) is the target's while one is locked (LOCK-ON.md 1.1).

## 5. The live test

Arms on (`arms on` in `rubiconvr_vrik.txt`), in the AC test with an enemy, standing still.

1. **What the game does (30 s).** `rubiconvr_aim.txt`: `probe`. No lock: look straight ahead, point the right gun well
   to the right and fire five times, the left gun well to the left and fire five times, then each shoulder once.
   Lock on to an enemy and do the same.
2. **Whether the way in works (15 s).** The file: `probe`, `aim slots`, `test 30` on three lines. Fire each arm a few
   times with the guns pointing anywhere, then each shoulder. **The arms' shots must climb at 30 degrees; the
   shoulders' must not.**
3. **The shoulders' way in (15 s, for feat/shoulder-aim).** After step 1 without closing the game: `probe`, `aim slots
   left-shoulder right-shoulder`, `test 30`. Fire each shoulder: its shots must climb, the arms' must not.

The lines that decide:

- `aim: shot N R arm: followed ... | off: barrel, hand ray, game camera, view ... | lock, may turn Y/P deg, slot matrix ... |
  OUR arm / the GAME'S arm ...` (with `launch type`, -1: the weapon's own, and `aim flags`) and, every 5 s, `aim: so far: R arm: ... followed ...`.
- Step 1, expected: no lock `followed the barrel` (`the game camera's aim (not the barrel)` instead: look at `aim flags`,
  both bits 0xC, and `launch type` 0); locked `followed the barrel, turned onto the
  aim within the weapon's limit (sticky)`. `the GAME'S arm` on some shots: the pose was lost at that moment.
- Step 2, expected: `slot matrix OURS`, `followed OUR shot matrix (aim slots works)`, and `aim: slots TEST: L arm held, R arm
  held, L shoulder the game's, R shoulder the game's`. If the slots are held and the shots still go elsewhere, rank 1
  is wrong: take rank 3 from `a bullet's fields along its flight`.
- `its bullet was NOT found` on every shot: section 3 is wrong; the counts and step 2's picture still stand.
- `it started at (x, y, z) in the weapon bone, barrel +X`: the same on every shot when the AC stands still. The game's own
  shots start at the muzzle, ours inside the gun (`shot_start`). The barrel is `barrel` of `rubiconvr_vrik.txt`.

**Runs 65 to 70, right arm:** 936 shots followed our matrix, 646 with nothing locked and 290 locked. The bullet's own path is off
the matrix by 0.1 degrees in the middle in both cases, 0.6 (nothing locked) and 3.7 (locked) in 19 of 20: the game does not bend
them toward the target, `may turn 15/25 deg` is a limit it no longer uses. Why 31 of run68's 539 flew over 1 degree off is not known.

## 6. Limits

- `off: barrel` is measured from the barrel the VRIK body is told (`barrel`, +X), for every weapon. Until run71 it was the axis
  nearest to the shot's start, and since ours start inside the gun that was the bone's +Y or -X: run71's `barrel 90.0` and `178`
  are of that mistake, not of the shots.
- It sees a shot up to about 2 ms after it left: at boost speed the muzzle's place is off by up to that much travel, so
  the distances and `OUR arm / the GAME'S arm` are for standing still.
- `HandRay` is a stub that returns no ray until feat/hand-aim-ray is merged: until then `aim slots` needs `test N`. On that
  merge: done 2026-12-22.

Code: `src/aim/` (`AimConfig.h`, `AimMath.h`, `AimSlots.h`, `AimProbe.h`, `ShotAim.cpp`), `src/bridge/AimObjects.h`;
`tests/shot_aim_selftest.cpp`.
