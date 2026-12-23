# The gun points where the controller points (2026-12-22)

The player's side of the hand aim: the barrel in the AC's hand runs along the controller's aim ray, that ray is
published for whoever steers the shots (`aim/HandRay.h`), and a short faint line shows which way each gun points.
The shoulder weapons and the game's reticle are not touched.

Tried in the headset up to run71; section 4's line without the mark is not. What was measured is marked: [live] from a run's log or video, [test] from
`hand_ray_selftest`, [guess] otherwise.

## 1. The barrel in the AC's hand

- The weapon bone sits in the hand unturned, always: `L_Weapon_00` at (0.573, -0.212, 0.175) and `R_Weapon_00` at
  (0.573, 0.212, 0.175) in the Hand bone, rotation identity [live, run51 and run58, the `vrik: probe:` lines].
- **Right gun: +X of the bone is the barrel, +Y its upper side** [live]. While the game itself fires that gun at its
  reticle (run51, 10:17:35 to 10:17:48) the bone's +X is -0.6 to +5 degrees in yaw and 0.6 to 4 degrees in pitch off
  the model's front.
- **Left gun: +X, with -Y up** [guess: the left arm's bones are the right one's mirrored in Y]. It held no gun that
  fired in run51. If it lies upside down in the headset: `aim_offset left 0 0 180`.
- With the game's own aiming the barrel follows the forearm within 0 to 11 degrees [live, run51].
- **The drawn right barrel lies on the ray** [live, run71, not firing, nearly still]: 0.8 ± 0.9 degrees to the left of it and 0.2 ± 0.4
  below (median and spread; 0.8 apart in the middle, 2.1 at most), over 7 pictures with the ray 0 to 35 degrees to the side and 5 to 33 up.
  How: 14 moments chosen by the trace alone (slow, the gun in view and seen from the side); the gun outlined by hand on the plain
  picture; the point its straight edges run to found without the ray, which was looked at only afterwards. Left out: 4 with fewer
  than 10 edges on that point (0.5, 5.0, 12.9 degrees off, and one that found none) and 3 next to a flash of the game's own arm (0.6, 1.5
  and 1.9 off). The rule about edges was made after the numbers were seen. Edges turned by a known 5 to 6 degrees gave them back within 0.2.
  (Run70's `0.7 degrees at 21 moments` is **withdrawn**: only edges that already ran near the ray had been let in.)
- **The shots land on the ray** [live, run71]: the glow left on the wall by the last shots of a burst, in the four bursts where one stayed
  for 9 looks or more in 0.3 s: 0.1 to 0.7 degrees from the ray at the best distance along it; at a far distance 0.2 ± 1.0 to the
  left and 0.6 ± 0.1 below. (Six other bursts left none that stayed; that rule, too, was made after a first look.)
- The left arm held a pulse blade in runs 68 to 71: its barrel is still a guess.
- **The muzzle of rifle 10020100 is 3.6 m ahead and 0.37 m up** [live: six shots the game aimed itself in runs 63 to 65;
  in run70's video that point lies on the drawn muzzle and in its flash]. Until run70 the ray began 1.3 m ahead and 1.4 m
  up: in the air a metre over the gun, so the shots flew beside the barrel toward the mark.

## 2. From the controller to the bones

1. OpenXR's **aim pose** (`/input/aim/pose`, -Z ahead, +Y up) is located beside the grip pose, for the display time the
   head's pose is located for: the headset frame that will show the image, not the current one.
2. The hand's place still comes from the grip; only its turn comes from the aim pose.
3. The aim is steadied (section 3), carried into the model's space, and the hand is turned so that the barrel lies on it.
4. The wrist is two joints in one place: the roll about the forearm goes to the Wrist bone, the bend to the Hand bone.
   Before, the game's own bend of the Hand bone stayed on top of ours. Only while aiming: a hand that follows the grip has
   no limit, and bent far back its roll spins (10 degrees in one frame in `vrik_frame_selftest`), so there both bones
   turn as one piece.
5. `wrist_limit` eases in over its last 20 degrees. `elbow_aim` swings the elbow behind the gun when the wrist would
   bend past 30 degrees. Over 10 places of the hand, 25 directions and 2 stances [test]: the bend is 38 degrees in the
   middle case and 80 in 9 of 10 (50 and 89 without `elbow_aim`); the limit held the gun short in 10 of 500, by 7.9
   degrees at most (an arm hanging straight down with the gun raised).

No aim pose from the runtime, or `aim off`: the hand lies as the grip is held.

## 3. Words in `rubiconvr_vrik.txt` (re-read live)

| Word | Default | |
|---|---|---|
| `aim on\|off` | on | needs `arms on` and `wrist on` |
| `aim_offset [left\|right] <pitch> <yaw> <roll>` | 0 0 0 | degrees: up, to the right, clockwise. The same signs for both hands |
| `aim_steady off \| <Hz> <Hz per deg/s>` | 10 2 | the One-Euro filter (4 0.6 until run70) |
| `wrist_limit <deg>` | 125 | the barrel's most angle from the forearm; 180: none |
| `elbow_aim <0..1>` | 1 | 0: the elbow as before |
| `barrel <axis> <axis>` | x y | along the barrel, and its upper side, in the right weapon bone (the left: Y turned round) |
| `muzzle <ahead> <up> <right>` | 3.6 0.37 0 | metres from the weapon bone: the barrel's end, where the line and the mark start. Both hands (up is up in both) [live for rifle 10020100, a guess for the others] |
| `shot_start <ahead>` | 1.3 | metres from the weapon bone: where on the barrel's line the bullet starts, never past the muzzle |

`muzzle 1.3 1.4 0` is run70's. **Why the bullet starts inside the gun:** the game pulls its own shots back to the shooter's side
of a wall the barrel is poked through (a ray from the body to the muzzle, `+0x735050` and `+0x14ABC50` [static]); a shot that
takes our matrix skips that. From 1.3 m ahead a wall or an enemy between the hand and the muzzle is hit. It is not seen: the
bullet covers 4 to 6 m in its first frame. A hand that is itself through the wall still shoots from behind it.

`rubiconvr_weight.txt` with `steady on` (or a weight) steadies the hand more strongly, place and turn, and takes `aim_steady`'s part:
[WEAPON-WEIGHT.md](WEAPON-WEIGHT.md) 2.

`wrist_offset` acts only while the hand follows the grip.

What the steadying costs [test, at 90 Hz; at rest: the formula]:

| The hand turns at | `4 0.6`: behind, late | `10 2`: behind, late |
|---|---|---|
| 0 | 39.8 ms | 15.9 ms |
| 5 deg/s | 0.11 deg, 22.7 ms | 0.04 deg, 8.0 ms |
| 30 deg/s | 0.22 deg, 7.2 ms | 0.07 deg, 2.3 ms |
| 100 deg/s | 0.25 deg, 2.5 ms | 0.08 deg, 0.8 ms |

What it buys is little. The owner's hand held still (153 one-second pieces of runs 69 and 70, from `rubiconvr_hand_trace.csv`)
moves by 0.2 to 0.35 degrees rms, nearly all of it slower than 4 Hz: the hand's own sway, which only a late gun could hide.
Over 8 Hz, the tremor, it is 0.03 to 0.06 degrees. On that trace `4 0.6` left 84 of 100 parts of the movement, `10 2` 94.

## 4. The line and the mark: `rubiconvr_aim_dots.txt`

The gun is what one aims with: a short faint line grows out of the muzzle, and nothing lies where the shot will land. With the
gun down there is no line. In run71 there was a mark as well, and the player's word for it was that the shots still follow the
dot. What can have made it feel so [the numbers live, run71, 280 shots; the reason a guess]: the gun is fired pointing away, its
barrel 11 degrees off the line of sight, so a fifth of its length is seen; the mark lay 7 degrees off the way the head looked, 8
from the muzzle, always sharp. And it was ahead of the gun, by a game frame or two (below). So the mark is off [a choice, not tried in the headset].

Next to the game's exe, re-read once a second. No file, or no `on`: nothing is made.

| Word | Default | |
|---|---|---|
| `on` / `off` | off | |
| `line <m>\|off` | 8 | from the muzzle to this far past it, fainter all the way |
| `bright <percent>` | 60 | the line's strength, in steps of 20 |
| `late auto\|0\|1\|2` | auto | how many game frames after its solve the arm is drawn: the line waits for the gun |
| `dot on\|off` | off | the mark |
| `size <deg>` | 0.35 | the mark across, at any distance |
| `distance <m>` | 130 | along the barrel, while nobody knows the hit |
| `fade <deg> <deg>\|off` | 35 60 | the angle between the barrel and the way the head looks: full up to the first, gone from the second |
| `blades on\|off` | off | also for an arm that holds an energy blade |
| `run71` | | as it was then: the mark, a line of 14 m at full strength, `late 0` |
| `plain` | | as until run70: a mark of 0.5 degrees at 60 m, no line, no fading, on blades too |
| `colour RRGGBB [RRGGBB]` | 7FE3FF FFC27A | the left's ring, the right's dot |

Each is a quad layer of the headset's compositor between the eyes and the HUD, placed where the game draws that part of
the world for each eye, from the ray whose arm is drawn in the very game frame that is on show (`ViewRayFor`): the drawn gun and
the line are of one hand sample. Such a layer is not newer than the picture: it changes only when a new picture shows.

**The line must not lead the gun.** Arms written `at pose` are drawn later than their solve, and until run71 the line and the mark were the
solve's own: they led. In 110 pictures of run71 with the gun moving, not firing and no flash near, the drawn barrel lies best on the ray of
12 ms before (16 to 84 %: 10 to 16). No lateness fits best in 1 of 100 resamples, one frame in 46, two in 50. `tools/arm_truth` finds
13 ms by following points of the gun. By the code it is one frame, so `late auto` waits one `at pose` and none with the palettes'
writer, which puts each answer on its own frame. One frame was 0.3 degrees at the middle one of run71's shots and 0.65 at one in ten;
two frames 0.4 and 1.0. While the game's own arm flashes up the line stays with the player's: it does not hide the flash.

The line is drawn over the picture: something nearer than it does not hide it. It hides with an untracked hand, in menus,
scenes and the pause.

**The distance is a guess, and it matters.** The muzzle is about 4 m from the AC's eyes, so with the mark at 130 m a
target at 200 m is hit about 0.6 degrees beside it, one at 60 m about 2.1 (at 60 m: 2.7 degrees for the one at 200). The scene's depth buffer would settle it, but
native stereo has no cheap way to read it on the CPU. Whoever knows the hit calls `aim::SetHitDistance(hand, metres)`
(`aim/HandRayStore.h`, from one thread) and the mark goes there for the next quarter of a second.

## 5. The ray

`aim::LatestRay(hand, &ray)`: any thread, never blocks. World space, metres; the origin is the shot's start (`shot_start`) and the direction
the barrel **as posed**, so a gun held short by the wrist limit shoots where it is seen to point. False while the hand is
not tracked, while the arm fades, in menus, or when the ray is over 250 ms old.

## 6. Live recipe

1. `rubiconvr_vrik.txt`: `arms on`, `at pose`, as before. `rubiconvr_aim_dots.txt`: `on`.
2. The log, once a second: `vrik: aim: L barrel at yaw .. pitch .. deg, 0.00 deg off the controller's ray (wrist bent ..)`.
   `NO ray`, `LIMITED` or a number well over 0 is the thing to look at.
3. Point both controllers straight ahead. Upside-down left gun: `aim_offset left 0 0 180`.
4. **Tuning in ten seconds:** look at something far, point as feels natural, and move the gun onto it with `aim_offset
   right <up> <right> 0`, then the left.
5. A line that does not come out of the barrel: `muzzle`. One that runs ahead of the gun, or behind it, when the gun is swung:
   `late 0`, `1`, `2`. To compare with run71: `run71`. A mark beside where shots land: `distance`.

## 7. Open

- The left barrel, the muzzle per weapon (the model has it: [SHOT-AIM.md](SHOT-AIM.md) 3b), and how each runtime's aim pose feels.
- Whether the physics body ever leans: the solve allows for it, no log has shown it. The aim line ends with
  `the AC leans X deg`.

Sources: the OpenXR 1.0 specification (standard pose identifiers; 10.1, swapchain images); G. Casiez, N. Roussel,
D. Vogel, "1 EUR Filter", CHI 2012 (the formulas, written here for a rotation); our own logs. No other project's code.
