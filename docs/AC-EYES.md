# The AC's eyes (M3, first step)

The owner, 2026-12-21: "Want to start hooking VR camera in mech?" DESIGN 5e / M3: the head camera sits at
the AC's eyes, your head moves it (Genkō-style room scale: lean and look around inside the AC's head), the
AC's own head is hidden from the view and nearby geometry culled, with a VRIK body later.

Status: second build (after run12), self-tested, **not run in the game yet**. The first build (d0ce408)
ran once (run12): the skeletons and bones were found, the eyes were placed wrong, and the garage
flickered (section 0).

Code: `src/body/BodyPose.h` (bone maths), `src/body/Havok.h` (hkaSkeleton, RTTI, debug names),
`src/body/BodyPlace.h` (where the AC is, by watching it move), `src/body/BodyFind.h` (the player, the
walk, the skeletons, the pose, the frame read), `src/body/AcEyes.h` and `.cpp` (the eye anchor, the
in-play gate, the finder and anchor threads, the probe's log), wired into `src/render/CamWrite.cpp` in
blocks marked `--- AC eyes ---`. Self-tests: `body_pose_selftest`, `body_find_selftest`,
`body_place_selftest`, `ac_eyes_selftest`, and checks in `cam_config_selftest` and
`bridge_objects_selftest`.

## 0. run12 (2026-12-21): what the first build did

Logs: `D:\RubiconVR-recordings\run12\rubiconvr_body_probe.log`, `rubiconvr_session.log`. The garage with
`anchor ac`, then the AC test with the probe only (standing, boosting, turning).

| Seen | Why | Fixed by |
|---|---|---|
| The player at `[WorldChrMan] + 0xA5A0`, PlayerIns' vtable | VRIK-BODIES 2.3's guess holds | (kept) |
| The game's own classes have **no RTTI**; Havok's have (`hkaSkeleton`, `hkaSkeletonMapper`, `hknpPhysicsSceneData`, `hkaAnimationBinding`, ...). The player's ~60 modules hang off **PlayerIns +0x320** (a plain array of objects with vtables) | MSVC RTTI stripped for game code | the walk no longer relies on names |
| The walk stopped at its 6000 objects inside Havok's resources (`+0x10 +0x128`: seven {physics scene data, two mappers} groups) | no pruning | Havok classes are leaves now (except `hkaAnimatedSkeleton`); 20000 objects, 6 levels |
| Skeletons: in the garage `c0200` (182 bones) and `c0100` (210); in the AC test seven `Master` (136 x3, 210, 182, 114, 130) each paired with a `Ragdoll_*` (12-29 bones) | each group is a loaded rig: the animation skeleton (Master) and its ragdoll, joined by the mappers: **resources, not instances**. Which one animates the player is told by the moving pose buffer's bone count, not by the skeleton list | the pose search tries every AC skeleton's count |
| The 136-bone Master has a full upper body: `Spine`, `Spine1`, `Neck`, `Head`, clavicles, `L/R_ArmJoint`, `UpperArm`, `ForeArm`, `Wrist`, `Hand`, **five fingers of three joints each** (`L_Finger0..4`, `..1`, `..2`), `L/R_Weapon_00`; legs for 2-leg, reverse-joint and 4-leg (`LB/LF/RB/RF_*`), `Tank_Height`, `*_Hover` | VRIK-BODIES 6 step 4b answered: **the AC has fingers** (6b applies) | |
| The chosen "pose" stayed at Pelvis (0, 2, 0), Head (0, 7.98, -0.08) while boosting | it was another skeleton's **reference pose** (`skeleton +0x40`, same bone count as the chosen skeleton, so not excluded) | rest poses and copies of them are left out; a pose must move to be used |
| The "placement" at `+0x80 +0x270` = (0, 0, 1), yaw 0 always | a constant matrix that happened to fit | the AC's position is now found by motion (1b) |
| The camera write fell to 86-92 % in time (ours up to 26-46 ms late, 7-14 frames a second with no write) once `anchor ac` read the pose on the watcher's thread | game-memory reads on the camera's critical path | the watcher reads only a published copy (2b) |
| In the garage the head drove the game's camera (`anchor camera` fall-back), 35 m from the AC | no gate | outside play the game's camera is left alone (3b) |

### run17 (2026-12-21, d23f026, the garage only)

- **Flicker fixed:** in time 120/120 (100 %), ours 0.002 ms after the game's write (2b holds).
- **The garage was still taken:** the chosen "AC position" was `+0x320 +0x20 +0x40`, a splat (x = y = z,
  0.07..0.99: a scalar stored in all lanes) that wandered 15 m while the garage camera stood still, 22 m
  from it, so it passed the 30 m gate. "0.00 m off the camera's moves" meant *no data* (the camera never
  moved), not a perfect follow. The other candidates (`+0x3C0 +0xD0 +0xA0`, `+0x320 +0x148 +0x80`, ...)
  were the same kind.
- Fixed: a candidate must now move **with** the camera (1b), splats are never positions, and in play
  also needs the AC in front of the camera (3b).
- In the garage the skeletons are named after their rigs (`c0000`, `c0001` 130 bones; `c0300`-`c0302`
  136; `c0100` 210; `c0200` 182) and weapons have their own (`WP_L_0211` 53 bones, `WP_A_9900` 5).
- CSMenuMan words that flipped when the garage came up: `+0x1E8 0->1`, `+0x390 0->1` (then a block of
  -1s). Candidates for a garage or menu flag; the next run's AC test and pause menu tell.

## 1. Finding the AC (read-only, through the bridge)

VRIK-BODIES.md 6, V1. Every read goes through `bridge::Mem()` (guarded, page-checked); nothing is
written; nothing in the exe is touched.

| Step | How | Status |
|---|---|---|
| 1. The player | `[WorldChrMan] + 0xA5A0`, checked by PlayerIns' vtable; else a scan of WorldChrMan | [live] run12 |
| 2. The walk | pointers out of the player, breadth first: 6 levels, 20000 objects; never into the exe's image, never out of another PlayerIns or WorldChrMan, never out of a Havok resource (RTTI `hk*`, except `hkaAnimatedSkeleton`) | |
| 3. The skeletons | hkaSkeleton objects (arrays at +0x20 [live]); the AC's have `Neck` and `Pelvis` | [live] run12 |
| 4. **The placement** (1b) | where the AC stands, found by watching it move | new, [guess] until live |
| 5. The pose (optional) | a buffer of as many transforms as an AC skeleton's bones, that fits it (local or hierarchical), is not a reference pose or a copy, sits at the placement (world space) or at the origin (model space), and **moves** (two looks 300 ms apart). Tried every 5 s, six times, once the placement is known | [guess] |

Without a moving pose the eyes use the first AC skeleton's **rest pose** turned and placed by the
placement (the head 7.98 m up on the 136-bone Master); with one, the animated head.

### 1b. The placement: watching the AC move

The game's classes are unnamed, so the AC's world position is found by what it does. **The chase camera
keeps the AC at nearly the same place in its own frame** (in front of it, a little below its centre) while
the AC moves through the world and the camera swings round it; world fixtures drift through the camera's
frame, and things that move on their own drift too.

Candidates: every 16-byte-aligned float triple in the player's objects with a vtable up to four steps
away and plain ones up to two (at most 3000 objects, their first 0x800 bytes), read four times a second,
the game camera read just before and just after (its midpoint is the look's camera; a look where it
jumped over 3 m is dropped). A candidate qualifies when, over 8 or more looks:

- its position in the camera's frame (right, up, forward) wanders no more than 2 m, or a fifth of its
  distance, from its mean (the **spread**: RMS);
- it got **15 m or more from where it was first seen** (the AC really moved; the garage's AC never does,
  and a value that only jitters never gets far, however long its path);
- it was in front of the camera in 70 % of the looks, 1.5 m or more from it on average (not a camera
  copy), and within 30 m in 75 % of the looks (a camera cut does not end it);
- it is never a splat (x = y = z, not zero).

The steadiest wins; among those within 0.5 m of it, the lowest in the camera's frame (the AC's root is at
its feet, where the rest pose starts); then the nearer the player. The turn: a rigid row matrix ending at
the position, else a yaw-only unit quaternion within 0x80 bytes that turned; none: the head's height only.

**So the AC is found once it has moved 15-20 m (a short boost).** Until then, and in the garage, there is
no anchor. No choice in two minutes: the walk starts again.

run19 (2026-12-21, bc74b18, AC test): the old test compared paths (each candidate's moves against the
camera's). The best candidates (`+0x18 +0x1A0`, `+0x18 +0x150`, `+0x320 +0x18 +0x50`, `+0x320 +0x18
+0x90`) moved about 23 m while the camera moved 60.6 m, all within two steps of the player, so the AC's own
position was not among them. And a single look over 30 m away killed a candidate for good, so after a
camera cut nothing was left (`still looking` with an empty list for 200 looks). The new test fixes both
and watches deeper objects. The player was at `+0xA5A0` after all: the first read caught the pointer
being set during the load, and the scan found it at the same offset (now logged as such).

runs 21-22 (22d8e1f): in the garage a point carried by the garage camera's move (`+0x28 +0x248 +0x2C8
+0x10 +0x130`, 21 m ahead, 5.6 m down) qualified, and in the load into the AC test a point 18 m straight
below the camera (`+0x1A0 +0x10 +0xD0 +0x150 +0x4E0`) after 8 looks. The gate was decided per camera
(cams 0, 1, 3) and flipped between them every few ms (153 `AC eyes ON` lines): the owner saw the camera
"thrown everywhere". Now:

- **Never in the garage:** while the game camera has the garage's FOV (0.48869 rad [live, run6]) the
  search does not look and the gate stays shut.
- **Never during a load:** nothing is looked at in the first 8 s after a new player object, and a camera
  jump over 25 m between looks (a cut) forgets everything seen before it.
- **Where a chase camera has the AC:** on average 5-40 m ahead, within 8 m up or down, 10 m aside; over
  12 looks (3 s).
- **Havok's characters first:** the walk reaches the world's signal slots naming `hknpCharacterProxy`
  (six steps in); the proxies and character rigid bodies one step past them are added and watched, and
  one that qualifies wins over any other candidate (the probe logs each as `proxy:`).
- **The gate:** decided once per game frame from cam1's game value (the one the game wrote, before
  ours) and the game's FOV, with hysteresis (on after 1 s of passing, off after 0.5 s of failing); its
  log lines at most twice a second.
- **The rest pose:** never the pilot's rigs (`c0000`, `c0001`).
- **No turn found:** the head's height above the AC only, facing the game camera's yaw (the default).

run24 (f4adf39): the garage was left alone, but the AC test never found the AC: the one 20000-object walk
spent itself (on Havok's objects and the four-step vtable objects) before the AC's rig, so `no AC
skeleton`. Now three walks, each with its own budget, and the step that ran out logged once per player:

1. **Skeletons:** up to 80000 objects, seven steps, the player's known offsets first (`+0x10`, `+0x28`:
   the rig resources in runs 12, 17 and 19; `+0x320`: the modules), ending as soon as an AC skeleton is
   in (its siblings in the same list come with it).
2. **The player's objects** (placement search, poses): 20000 objects, the same known offsets first.
3. **Havok's characters through the physics world:** from each `hknpWorld` the player's walk meets, a
   walk of its own into Havok's objects (20000, four steps) and one step past the signal slots naming a
   character; their paths are the world's path from the player plus the character's from the world.

run27 (7e83fc5): **the AC was found**: its position is **PlayerIns +0x5F0** (three floats; y 6.0 on the
AC test's floor), chosen after 36 looks, 26 m ahead of and 5.5 m below the chase camera, wandering
0.3 m. The view sat at the AC's head with good head control. But the gate's facing test flipped
whenever the AC turned and the chase camera swung ("ping ponged", 22 flips), and no facing was found
beside the position (no rigid matrix ending there, no yaw quaternion that turned). Also: no Havok
character reached (2 physics worlds walked, 0 characters); the skeleton walk ended after 9814 objects
at the first AC skeleton, `c0200` (182 bones); the only pose buffers were rest copies (still).

Now:

- **The known place first:** `bridge::Player::Position` reads PlayerIns +0x5F0 (finite, under 100 km,
  not a splat). Valid: the AC is placed at once, no boost; the movement search runs only when it is not.
- **The gate:** an anchor, not the garage's FOV, the game camera within 100 m of the AC (a scene's
  camera far off is not play); no facing test; hysteresis as before. Off for the garage, a new player
  object, an anchor that fails, or a far camera. A pause menu is still not detected (no flag found).
- **The facing (1c, `body/BodyTurn.h`):** every way of storing it is tried within 0x100 bytes of the
  position: a unit quaternion (each axis, either sign), a 3x3 basis (each row or column, either sign),
  an angle (sin/cos, either order and sign). While the AC moves, its heading (each 3 m) is the truth;
  the way that follows it within 30 deg on average over 8 looks, having turned 45 deg or more, wins.
- **Facing auto (the default):** once the AC's facing is known, the view turns from it, not from the
  game camera's yaw: run27 suggests the chase camera picks up our head's turn (the owner: "good camera
  control with the headset"), so the camera's yaw is not a steady base. `facing camera` and `facing
  body` force one.
- **c0200:** one of the loaded character rigs (the garage lists c0000, c0001, c0100, c0200, c0300-c0302);
  the skeleton walk stops at the first AC-shaped one, so it is not known to be the player's rig. The
  eyes use its rest head (9.61 m up) until a moving pose is found; `eye_up` corrects the height. The live
  pose is still not found: the candidates were rest copies.

Next if this still finds nothing: a direct source, the AC's physics body in the Havok world
(PHYSICAL-WORLD.md: `[+0x4E210F8]` CSHavokMan, `+0x78` the world; `hknpCharacterProxy` and
`hknpCharacterRigidBody` have RTTI) or the chase camera's own target point.

## 2. The anchor rule

**2026-12-22, [LOCK-ON.md](LOCK-ON.md):** while there is a target, PlayerIns +0x5F0 is the **target's** point, not the
AC's (run56). The AC's place is the physics module's position at any distance from it.

**2026-12-22, [HEAD-TRANSFORM.md](HEAD-TRANSFORM.md):** PlayerIns +0x5F0 is 6.00 m above the model's origin (the
physics module's position, at the feet) and a frame or two of travel away from it at speed, and the placement
had no rotation, so the `bone` below sat 6 m above the real head, on the AC's vertical axis. The head file's
`source` word (`rest`, the default: as below; `body`, `pose`, `draw`) puts the bone on the character's own
matrix instead, with its orientation.

```
eye    = anchor bone (Head, else Neck; `bone NAME`) + eye_up (world up) + eye_forward (along the facing, on the floor)
         (not on two legs: the place LEGS.md 3 finds for that AC, in place of the bone)
bone   = placement x (the moving pose's bone, or the rest pose's)
facing = the game camera's yaw (default) | the AC's yaw (`facing body`: the placement's +Z, when its turn is known)
view   = eye + the head's room-scale movement in the facing's frame x scale;  orientation = facing's yaw x head rotation
```

- **Scale 1 by default (real metres)**: leaning 30 cm moves the eye 30 cm, inside the AC's head; the
  inner ear and the eye distance agree, so the world keeps its size. `scale` is there to try.
- **Room scale** (`roomscale on` in the same file, docs/ROOM-SCALE.md): that movement held inside the AC's
  head (`roomscale_radius`, a soft edge), the AC walked after a step, recentred with the headset.
- **Defaults 0 m forward, 0 m up**: the camera centred on the head bone (the owner, 2026-12-22; the first
  build's 0.8 and 0.6 put it in front of the face); `eye_forward` and `eye_up` move it, live.
- **Nothing is smoothed.**

### 2b. Off the camera's critical path (run12's flicker)

The watcher (CamWrite.cpp) never reads the game's memory for the eyes. When it sees the game write its
camera it calls `acEyes::Kick()` (an event) and writes at once with the newest published anchor; our
anchor thread wakes, reads the frame's anchor (a few guarded reads) and publishes it through a sequence
lock; the watcher's next poll sees it and writes again, well before the render thread starts. The
watcher's own cost is a lock-free copy per poll. `near` uses the FOV write's own guarded copies, not the
bridge, for the same reason. The probe's logging is on the finder thread only. Goal: 120/120 in time, as
before the eyes.

## 3. The near plane and hiding the head

`near N` (metres) writes the camera's five near-plane copies (+0x9C +0xA0 +0xA4 +0xB4 +0xB8, NATIVE-STEREO
6; 0.1 in missions) at each game write, the FOV's way: removing the word puts the game's back. The quick
cull while the head or the core's top fills the view.

The real head hide (view only, the shadow keeps the head) is later work, in order (VRIK-BODIES 3): the
game's camera fade (`CamFadePlayerModelTargetAlpha`, `CameraDitherFadeID`, separate `DitherFade` and
`ShadowDitherFade`) with the camera inside the head; a per-model display mask on the head part; skipping
the head part's draws in the main view only (Genkō HEAD-SHADOW-PLAN 6). Never collapse the head's bones
(the shadow would lose it too).

### 3b. Only in play

With `anchor ac`, the head camera takes the game's camera only when there is an anchor **and** the game
camera is a chase camera on the AC (`acEyes::InPlay`): within 30 m and looking toward it. The garage's
camera stands 35 m off [run12]. The main guard is upstream: an anchor exists only after the AC moved with
the camera in this player object (the garage never does), and every new player object (garage, sortie,
load) starts the search again. Otherwise the game's camera is left as the game wrote it (and our near plane taken
back): the garage, menus with their own camera, loading, the AC not found yet. One `cam:` line each way.

Open: a pause menu over play keeps the chase camera, so the head camera stays. The probe hunts for a menu
flag: CSMenuMan's first 0x800 bytes each second, logging 4-byte words that were steady and then flipped
(`menu: flips:`); open and close the pause menu a few times in the next run to find it.

## 4. The body probe (`rubiconvr_body_probe.txt`)

An empty file next to the game's exe. Without it the finder still runs when the head file says
`anchor ac` (summary in `rubiconvr.log`, `body:` lines). With it, `rubiconvr_body_probe.log` gets, per
player object: `find:` the player; `walk:` the objects to depth 2 and every RTTI-named one deeper;
`skeleton:` each skeleton with its count and its rest head; `bones:` the first AC skeleton's bones;
`find: watching N objects`; `place:` every 10 s while looking, the most travelled candidates (path,
offset, metres moved, distance from the camera, how far off the camera's moves, QUALIFIES), and the
choice; `pose: try N` and, on the first try, every candidate buffer (path, skeleton, layout, space,
frame, MOVING or still); `dummy:` objects whose debug name says Model, their +0x650/+0x640 matrices.
Every second: `bones (rest pose | moving pose):` Pelvis, Spine1, Neck, Head, arm joints, hands in the
world, the AC's position, the camera and its distance; `yaw:` the AC's against the camera's; `menu:`.

## 5. The live test

Files next to `armoredcore6.exe`: `rubiconvr_body_probe.txt` (empty) and `rubiconvr_cam_head.txt` with
`anchor ac`.

1. **Garage:** the game's own camera, untouched by the head, no flicker (`cam: AC eyes: no anchor ...`).
2. **AC test, standing:** still the game's camera (the AC is not found until it moves).
3. **Boost about 15-20 m:** `body: the AC found: its position at ...` and `cam: AC eyes ON`; the view
   jumps to the AC's head height, just in front of it, facing where the game camera faced. Look around,
   lean, look down at the arms and weapons.
4. **Boost, turn, jump:** the view stays at the AC's head without lagging or wobbling; the `cam:` line
   each second says in time 120/120 (or close to it).
5. **Pause menu open and close** three times (for the menu flag), then back to the garage: the game's
   camera again (`more than 30 m from the AC` or `no anchor`).

| What you see | Meaning | Next |
|---|---|---|
| Step 3 never happens | no candidate qualified | `place:` lines: the most travelled candidates and why they fail |
| The view at the AC but too high or low, or inside the head | rest head height or offsets | `eye_up`, `eye_forward`, `near 1` |
| The view at a weapon or beside the AC | a part on the AC won the ranking | `place:` lines; we pin the right offset |
| The view lags a frame when boosting | the anchor arrives after the write | the `cam:` in-time line |
| Still flicker | something else on the watcher's path | the `cam:` lines: in time, late, no write |

Sources: VRIK-BODIES.md 2-3 and 6, NATIVE-STEREO-RESEARCH.md 6; Genkō (MIT, same author)
`docs/EYE-ANCHOR.md` and `CAMERA-ANCHOR.md` (one rigid anchor, no smoothing chain), `HEAD-SHADOW-PLAN.md`;
Havok's public SDK headers for the hkaSkeleton/hkArray/hkQsTransform field order; MSVC's documented RTTI
layout.
