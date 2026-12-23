# Help with aiming the guns in the hands

The owner, run81 (2026-12-22): "we need more auto aim on the held weapons". `assist` in `rubiconvr_aim.txt` bends a **shot** onto an enemy that
the hand points close by. The hand, the arm, the gun's picture and the aim's dot stay where the player holds them.

**Run82 (2026-12-22): 148 of the rifle's 255 shots were bent, by 2.9 degrees on average, and it felt right.** Marked: [live] seen in a run's log, [static] read from the exe, [test] made up in `aim_assist_selftest`, [choice].

## 1. Why there was no help

The game does help an arm's gun: while something is locked it turns the shot from the barrel toward the lock's point, by at most 15 degrees sideways
and 25 up or down for rifle 10020100 ([SHOT-AIM.md](SHOT-AIM.md) 1 [static], `may turn 15/25 deg` [live]). `aim slots` gives it a ready-made shot matrix,
and then that part never runs: 290 locked shots of runs 65 to 70 flew along the hand's ray to 0.1 degrees [live].

Giving the slot back to the game while something is locked would bring its help back with one line. Not done: outside its limits it still
turns the shot by the whole limit toward an enemy the hand does not point at (run60: "sticky"), without a lock there is none, and its shot starts at the
muzzle of whatever pose stands at that moment.

## 2. What it does

For each arm's gun, 500 times a second, before the slot's matrix is written (`src/aim/AimAssist.h`):

1. **How far the hand is off an enemy**, in degrees: from the hand's ray to where the enemy is seen, to where a bullet would meet it, or to anything between
   the two, whichever is nearest; less the enemy's own size. So who leads a flying enemy by hand is on it, and so is who points at the shoulder of one 20 m
   away.
2. **The share:** `assist 5 12`: 1 up to 5 degrees, falling smoothly to 0 at 12, and from there the hand alone, to the bit. No shot is turned by
   more than 12 degrees, but for the lead.
3. **Which enemy:** the least of those degrees. The slot's lock target counts as 3 degrees nearer, the one this hand is on already as 2.5 (no
   hopping), one twice as far away in the same line as a little further off [choice]. A lock's target that the hand does not point at is no reason to
   miss the one it does point at. Each hand has its own.
4. **Where to:** the body's axis, from its middle up to the point the game's own lock aims at. A ray that
   passes it closely anyway is left as it is; a shot into a big enemy (radius over 5 m) stays where the player aims it, for its weak places.

**The lead is off.** With `assist lead off` a shot goes to the nearest place between the enemy and where a bullet would meet it: who points at a flying enemy
hits where it is, who leads it keeps the lead and is helped with the rest. `assist lead on` gives the whole lead. Why off: the bullet's speed is
[live], but whether the place so worked out is where a flying enemy is hit is not proven. Run81 has five hits on the boss with a lead of over 6 m, in three
moments, all with the hand on the side the lead says, at 0.8 to 5 times its size: one look a second is too coarse to tell more.

**The lock's point** (`PlayerIns +0x5F0` while something is locked) is what the middle of a body is judged by. An AC's or an MT's is 7.2 to 7.8 m over its
place [live: seven kinds standing still, runs 73 to 81]. The first mission's boss, a helicopter, is another matter: in the nine seconds of run81 that can be laid beside its
place, most of them with hits (83 AP each), the hand pointed nearest to something 20 to 40 m over it, not 5 [calculated from one look a second: coarse]. Aiming
at the middle of a capsule on that place would have drawn good shots off it. So the height is read while an enemy is locked, which comes by itself with one in sight, and kept for all of its kind (class, most AP, size) until
the game is closed. A kind that was never locked: the capsule's middle.

| What | From |
|---|---|
| The enemies | the characters of the world, as the sword reads them (`bridge/TargetObjects.h` [live, runs 66 to 81]): the enemy's side, alive, can be hurt, within `assist range`; counted four times a second, eight each look |
| The lock's target | `bridge::LockTarget`; its handle is the character's own [live: run68, run73, run76, `..17300000` in both logs] |
| Body | the capsule it walks with, on its place; else 3.5 m by 10; and the lock's height |
| Its speed | its places over the last 0.1 s; a jump, or 50 ms in one place: none |
| The bullet's speed | the bullet itself, `+0x60`: its way in a second (500.00 m for the rifle, 68 of 69 bullets [live]); the middle of a weapon's first three shots. Not known: no lead |

**No help:** a melee weapon, a shield, a weapon in its holster, an enemy behind or within 2 m, `test N`, the head camera not at the AC's eyes,
no `aim slots`. Whatever cannot be read leaves the hand alone. The shoulders: section 3. Nothing new is written: the same matrix in the
same slot; nothing in the exe is touched.

**Why 5 and 12:** the owner asked for "a bit". Of the rifle's 336 shots in run81 (the first mission and its boss) 228 can be laid beside the hand's
ray and the enemies' places of the same second [calculated from the log, once a second each, so to a few degrees at a fast enemy]:

| The hand off the nearest enemy's body | shots |
|---|---|
| on it, up to 1 deg | 49 (21 %) |
| 1 to 5 deg: with `5 12` the whole help | 87 (38 %) |
| 5 to 12 deg: a share | 50 (22 %) |
| more: none | 42 (18 %) |

They were 150 to 190 m away, where an AC is a degree wide to either side, and most flew slowly or stood (up to 65 m/s). Made-up shots at an AC that keeps
its way, the hand off by 3 degrees each way, a bullet of 500 m/s, hits in a hundred [test]:

| | by hand | `assist 5 12` | and `assist lead on` |
|---|---|---|---|
| 200 m, it stands | 8 | 96 | 96 |
| 200 m, 80 m/s, the hand leads it | 8 | 62 | 97 |
| 200 m, 80 m/s, the hand points at it | 2 | 15 | 97 |
| 80 m, it stands | 40 | 100 | 100 |
| 80 m, 80 m/s, the hand leads it | 40 | 82 | 100 |

Real enemies dodge.

## 3. The shoulders

The owner, run82: "Shoulder weapons need the same auto aim as the gun it seems." **Not run in the game yet.**

Of that run's 30 shoulder shots 24 left with a target locked, and those were the game's own: it turns them off the AC's front by at most
15 degrees sideways and 20 up or down, while the player looked 25 to 75 degrees off that front [live]. The other 6 went to the reticle, without help.

With `assist` and `shoulder reticle` (`src/aim/ShoulderAssist.h`) the player's line of sight through the reticle is the "hand". Who is under it is judged from
the eyes; the shot then goes from the weapon's own muzzle to the place found, so the weapon's 2 m beside the eyes do not show close by. In this order:

1. **An enemy under the reticle**, off it by no more than the first angle (5), that the weapon can turn to: the lock's target or another.
2. **Else the lock's target**, the whole way, wherever you look, up to `shoulder limit` (60 degrees) off the AC's front. It is what the game would have shot at.
   No half help here: between two enemies it would miss both.
3. **Else**, nothing locked or its target further round: an enemy near the reticle, by the arms' share (none from 12 degrees on).
4. **Else the reticle**, as without `assist`.

**The game keeps the shot** of what launches straight up or in a way of its own; at a lock's target that we cannot read; of shells slower than 150 m/s
while something is locked (missiles: they home); and, while the shells' speed is not known, at a locked target that moves and is within the weapon's own
limits. The lock itself is never touched.

**The first shot of a sortie is helped too.** The muzzle that no shot has shown yet is taken from the tested AC's cannons, 2.2 m out, 9.3 up and 3.9 ahead [live, run73].
The shot starts where we say, so a wrong guess moves its start and not where it goes. Only for a weapon that is read to launch along its barrel. A charged shot
swaps the weapon's row for 10 to 16 ms [live, run82]: that no longer counts as another weapon.

**The lead is on**, unlike the arms': nobody leads with the head. The speed is measured from the shoulder's own first three shells, for the charged shot by itself.
Whether the game leads its own locked shots: the logs speak against it, without proving it. In runs 73 and 76, 15 such shots at an enemy crossing at 40 m/s or
more left 0.9 degrees behind its flight on average (give or take 1.7), where a whole lead is 5 to 8 ahead; places are logged once a second, and three shots
further off are left out [calculated].

4000 made-up shots at a locked target up to 60 degrees off the front, flying at up to 80 m/s a way, the player looking at it, at another or anywhere: the game's rule (even
with a whole lead) hits 1079, this 3939, and none that the game's hits is lost [test]. Real enemies dodge.

## 4. The words

| `rubiconvr_aim.txt` | |
|---|---|
| `assist 5 12` | full help within the first angle, none from the second on (0 to 45 degrees) |
| `assist on`, `assist off` | on with the angles last given, else 5 and 12; as before |
| `assist lead on`, `assist lead off` | off: no lead is given, and none of the player's own is taken away; on: the shot goes where a bullet would meet the enemy |
| `assist shoulders off`, `assist shoulders on` | off: the shoulders as before, to the reticle, and the game's while something is locked; on (default): section 3 |
| `shoulder lead off`, `shoulder lead on` | off: at the enemy; on (default): where the shell will meet it |
| `assist range 400` | metres (20 to 2000); a lock's target counts at any distance |

Off without the word. What ships has `assist 5 12` (`common/ShippedSwitches.h`): the owner in run82, "it's good".

## 5. The log, once a second

`aim: assist: 3 enemies of 34 characters | L arm: no gun | R arm: 17300000 (locked) 142 m off, the hand 3.2 deg beside it, share 1.00, the shot turned 4.0 deg,
lead 2.3 m (the hand's own), aimed at the lock's height; 6 of 7 shot(s) bent, by 3.8 deg on average, 5.1 at most; its AP 11250 -> 9800`

- `the lock aims 23.1 m over the place of enemies like 13D0005A (..)`: once for each kind.
- `share` always 1 and AP that does not fall: the place aimed at is wrong (its height). `lead 0.0` at a flying enemy with `assist lead on`: look for
  `the R arm's bullets (weapon ..) fly .. m/s`.
- `nobody within 12 deg` while shooting at one: the angles are too small, or it is not among the enemies.
- With `probe`, `off: hand ray` of a shot is by how much it was bent.

The shoulders have a line of their own: `aim: assist: L shoulder: to the lock's target 17300000, 142 m off, 31.0 deg beside the reticle, share 1.00, the shot turned
31.9 deg, led 6.1 m, aimed at the lock's height; 2 shot(s): 1 onto the enemy at the reticle, 1 onto the lock's target, by 17.2 deg on average, 31.9 at most, 0 to the
reticle, 0 the game's; its AP 9800 -> 8650 | R shoulder: the game's: ..`

- `from a GUESSED muzzle`: no shot of the game's has shown it. `the L shoulder's shells (row 0x..) fly .. m/s`: once or up to three times for each row.
- Shots at the lock's target and AP that does not fall at a flying enemy: `shoulder lead off` for comparison.

## 6. Open

- The shoulders: a muzzle that was guessed stays so while the slot is ours, since only a shot of the game's own shows it. Whether the picture of the shot leaving
  from there looks right on another AC, only the game can show.

- An enemy behind a wall counts too: nothing measures the line of sight here yet. The lock's 3 degrees favour one that is seen.
- Weapons whose bullets fall or home: the lead is for a straight flight.
- Beams and flames that stay on the gun ask for the game's aim every frame and get neither the hand's ray nor help (SHOT-AIM.md 2).
- Whether the lock's point has the game's own lead in it: beside a flying enemy it is 3 to 15 m aside of its place [live, run73]. Only its height is
  used. The boss's own height was never in a log: the next run says it.

Code: `src/aim/AimAssist.h` (the maths), `ShoulderAssist.h` (section 3), `AimTargets.h` (the enemies), `AimConfig.h`, `ShotAim.cpp` (`LookForEnemies`, `Help`, `HelpShoulder`, `SayHelp`, `SayShoulderHelp`);
`tests/aim_assist_selftest.cpp`.
