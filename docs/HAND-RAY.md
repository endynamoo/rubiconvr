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
| `aim_steady off \| <Hz> <Hz per deg/s>` | 4 0.6 | the One-Euro filter |
| `wrist_limit <deg>` | 125 | the barrel's most angle from the forearm; 180: none |
| `elbow_aim <0..1>` | 1 | 0: the elbow as before |
| `barrel <axis> <axis>` | x y | along the barrel, and its upper side, in the right weapon bone (the left: Y turned round) |
| `muzzle <ahead> <up> <right>` | 1.3 1.4 0 | metres from the weapon bone, where the ray starts [guess, from run51's picture; differs per weapon] |

`wrist_offset` acts only while the hand follows the grip.

What the steadying costs [test, at 90 Hz]:

| The hand turns at | behind | late |
|---|---|---|
| 5 deg/s | 0.11 deg | 22.7 ms |
| 30 deg/s | 0.22 deg | 7.2 ms |
| 100 deg/s | 0.25 deg | 2.5 ms |
| 300 deg/s | 0.26 deg | 0.9 ms |

A flick of 90 degrees in 0.3 s from rest is at most 0.91 degrees behind on the way. A tremor of 0.134 degrees (rms)
comes out as 0.060. If the aim feels sticky, `aim_steady off` says in one second whether the filter is the reason.

## 4. The marks: `rubiconvr_aim_dots.txt`

Next to the game's exe, re-read once a second. No file, or no `on`: nothing is made.

| Word | Default | |
|---|---|---|
| `on` / `off` | off | |
| `size <deg>` | 0.5 | across, at any distance |
| `distance <m>` | 60 | along the barrel, while nobody knows the hit |
| `colour RRGGBB [RRGGBB]` | 7FE3FF FFC27A | the left's ring, the right's dot |

Each mark is a quad layer of the headset's compositor between the eyes and the HUD, placed where the game draws that
point of the world for each eye, from the ray of the frame that is on show. It hides with an untracked hand, in menus,
scenes and the pause.

**The distance is a guess, and it matters.** The muzzle is about 4 m from the AC's eyes, so with the mark at 60 m a
target at 200 m is hit about 2.7 degrees beside it, one at 20 m about 7.6. The scene's depth buffer would settle it, but
native stereo has no cheap way to read it on the CPU. Whoever knows the hit calls `aim::SetHitDistance(hand, metres)`
(`aim/HandRayStore.h`, from one thread) and the mark goes there for the next quarter of a second.

## 5. The ray

`aim::LatestRay(hand, &ray)`: any thread, never blocks. World space, metres; the origin is the muzzle and the direction
the barrel **as posed**, so a gun held short by the wrist limit shoots where it is seen to point. False while the hand is
not tracked, while the arm fades, in menus, or when the ray is over 250 ms old.

## 6. Live recipe

1. `rubiconvr_vrik.txt`: `arms on`, `at pose`, as before. `rubiconvr_aim_dots.txt`: `on`.
2. The log, once a second: `vrik: aim: L barrel at yaw .. pitch .. deg, 0.00 deg off the controller's ray (wrist bent ..)`.
   `NO ray`, `LIMITED` or a number well over 0 is the thing to look at.
3. Point both controllers straight ahead. Upside-down left gun: `aim_offset left 0 0 180`.
4. **Tuning in ten seconds:** look at something far, point as feels natural, and move the gun onto it with `aim_offset
   right <up> <right> 0`, then the left.
5. A mark beside where shots land: `distance` first, then `muzzle`.

## 7. Open

- The left barrel, the muzzle per weapon, and how each runtime's aim pose feels.
- Whether the physics body ever leans: the solve allows for it, no log has shown it. The aim line ends with
  `the AC leans X deg`.

Sources: the OpenXR 1.0 specification (standard pose identifiers; 10.1, swapchain images); G. Casiez, N. Roussel,
D. Vogel, "1 EUR Filter", CHI 2012 (the formulas, written here for a rotation); our own logs. No other project's code.
