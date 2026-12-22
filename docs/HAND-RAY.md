# The gun points where the controller points (2026-12-22)

The player's side of the hand aim: the barrel in the AC's hand runs along the controller's aim ray, that ray is
published for whoever steers the shots (`aim/HandRay.h`), and a small mark in the headset shows where each gun points.
The shoulder weapons and the game's reticle are not touched.

**Not tried in the headset.** What was measured is marked: [live] from a run's log or video, [test] from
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
- **The drawn right barrel lies on the ray** [live, run70]: the vanishing point of the drawn gun's straight edges against
  the ray's, in the video, at 21 moments with the gun nearly still: 0.7 degrees apart in the middle, 20 of them under 1.5, one
  2.3, which is about what the method can tell. While the gun moves it cannot tell (2 to 4 degrees and more). The left arm held a pulse blade in runs 68 to 70: its barrel is still a guess.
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

The gun is what one aims with: a short faint line grows out of the muzzle, and a small mark lies far along it. The mark
follows from the barrel, and with the gun down there is neither [a choice, not tried in the headset].

Next to the game's exe, re-read once a second. No file, or no `on`: nothing is made.

| Word | Default | |
|---|---|---|
| `on` / `off` | off | |
| `line <m>\|off` | 14 | from the muzzle to this far past it, fainter all the way |
| `dot on\|off` | on | the mark |
| `size <deg>` | 0.35 | the mark across, at any distance |
| `distance <m>` | 130 | along the barrel, while nobody knows the hit |
| `fade <deg> <deg>\|off` | 35 60 | the angle between the barrel and the way the head looks: full up to the first, gone from the second |
| `blades on\|off` | off | also for an arm that holds an energy blade |
| `plain` | | as until run70: a mark of 0.5 degrees at 60 m, no line, no fading, on blades too |
| `colour RRGGBB [RRGGBB]` | 7FE3FF FFC27A | the left's ring, the right's dot |

Each is a quad layer of the headset's compositor between the eyes and the HUD, placed where the game draws that part of
the world for each eye, from the ray solved in the very game frame that is on show (`ViewRayFor`): the drawn gun and the
mark are of one hand sample. (Until run70 by the head pose's number alone, which two game frames can share.) The line is
drawn over the picture: something nearer than it does not hide it. It hides with an untracked hand, in menus,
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
5. A mark beside where shots land: `distance`. A line that does not come out of the barrel: `muzzle`.

## 7. Open

- The left barrel, the muzzle per weapon, and how each runtime's aim pose feels.
- Whether the physics body ever leans: the solve allows for it, no log has shown it. The aim line ends with
  `the AC leans X deg`.

Sources: the OpenXR 1.0 specification (standard pose identifiers; 10.1, swapchain images); G. Casiez, N. Roussel,
D. Vogel, "1 EUR Filter", CHI 2012 (the formulas, written here for a rotation); our own logs. No other project's code.
