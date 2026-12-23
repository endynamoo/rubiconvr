# Steady hands, and weapons that weigh something

The owner, 2026-12-23, after run 87: "can we add smoothing to the controllers or add weight to all hand held weapons?" Both, in one file:
`rubiconvr_weight.txt`. It ships as `light`: the owner felt all three in run89 (2026-12-23), said of `light` "Feels good", of the gun held still "Calmer", and chose it. Code: `src/body/WeaponWeight.h` (pure, `weapon_weight_selftest`), used in `src/body/VrikFrame.h`
(`Goal`) and fed in `src/body/Vrik.cpp` (`Feel`, `PollWeight`). Status: 🧪 **not tried in the headset.**

Marked below: [test] from the self-test, [trace] the owner's recorded hands sent through this code, [static] read from the exe on disk, [guess].

## 1. Two hands

| | What it is | Who uses it |
|---|---|---|
| **The real hand** | what the headset says, led to the moment the picture lights up ([HAND-LEAD.md](HAND-LEAD.md)) | the holsters; the hips, the thumb, the flick, the slam and the pull of a reload; the sword's grip and place |
| **The weapon's hand** | the same after `Held::Step`: steadied, then as heavy as the weapon | the AC's arm and hand, the gun in it, the magazine well, the line at the gun, `aim::LatestRay` (the shots), the aim assist, the sword as drawn |

The shot's direction is read off the gun **as posed**, so picture, line and shot are one [test: 0.00 deg apart]. The assist takes that ray and
bends the shot alone; nothing of it goes back into the arm, so it cannot pull against the spring. Shoulder weapons go by the reticle: untouched.

## 2. Steady hands

A One-Euro filter (Casiez, Roussel, Vogel, CHI 2012) on the controller's turn and place: 1 Hz for a still hand, 1.5 Hz more for each deg/s over
3. Two things are ours:

- **A leash.** The gun is never more than 0.4 deg (the hand 1 mm) behind, so a move is not held back while the filter still opens.
- **The speed is smoothed at 1 Hz.** A tremor goes to and fro: smoothed slowly it is no speed, and the filter stays shut on it.

**After the prediction, not before it.** Before is not to be had: the runtime predicts inside `xrLocateSpace`, from sensors we do not see. And it
would win next to nothing. Runs 69 and 70, with 33 ms of our own straight-line prediction in the runtime's place [trace]:

| | tremor over 4 Hz, held still | off the hand 33 ms later, at 5 to 20 deg/s | at 60 to 200 |
|---|---|---|---|
| the hand itself | 0.051 deg | | |
| predicted | 0.122 | 0.41 deg | 1.75 |
| filtered, then predicted | 0.049 | 0.42 | 1.79 |
| predicted, then filtered | 0.054 | 0.42 | 1.78 |

So the prediction more than doubles a tremor, and the filter takes most of that back wherever it stands.

**What it does to the owner's hands** [trace: runs 71, 75 and 76, 166 seconds of a controller held nearly still, at 120 Hz]. The tremor over 4 Hz,
mean of each run: 0.138, 0.099 and 0.133 deg; with the filter of until now (`aim_steady 10 2`) 0.128, 0.092, 0.124; with this one 0.099, 0.073,
0.097. **About 27 % less, where until now it was 7.** Of the slower sway (0.3 to 0.5 deg) it takes little: only a late gun could.
These are small numbers: 0.13 deg is 8 mm at the muzzle. Whoever still sees the *picture* jump sees something else.

What it costs [test, 72 Hz, an even turn]: 38 ms at 5 deg/s (0.2 deg), 13.7 at 10, 6.0 at 20, 1.8 at 60, 0.5 at 200. Under one frame of 72 Hz from
10 deg/s on. In the traces the gun was 0.14 deg from the hand between 5 and 30 deg/s, 0.29 at 95 of 100 moments.

The trace beside runs 78 to 87 is one file, copied along: run 78's. No trace was written after it.

## 3. How heavy

**The game's own number.** A weapon's row has its weight as a float at `+0x10` [static]: `+0xB88950` takes one float out of the row of any kind of
part (a weapon's at `+0x10`, an armour part's at `+0x24`), and `+0x46CA70` adds that up over all the parts. The row is the one the reloads read already
(`bridge/AmmoObjects.h`). **The number has not been seen live.** It is believed between 300 and 60,000, taken for the garage's unit [guess]; the log
says what it was and whether it was used: `weight: the right arm: weapon 10020100 (type 0x11), its row says ...`.

If it is not believed, by kind [guess]: the rifle's type and all that heats: medium; else by the magazine, as the reloads tell a weapon's size: over 24
rounds light, 7 to 24 medium, 6 or fewer heavy.

A gun's heft is (weight / 7000) to the power 0.6, from 0.2 to 1.2: less than evenly, or a pistol would be nothing beside a bazooka.

| | Weight | Heft | `heavy`: behind an even turn, at most | `light` |
|---|---|---|---|---|
| light: pistol, SMG | 1,800 | 0.44 | 31 ms, 5.3 deg | 15 ms, 2.7 deg |
| medium: rifle | 3,500 | 0.66 | 46 ms, 7.9 deg | 23 ms, 4.0 deg |
| heavy: bazooka, gatling, cannon | 7,000 | 1.00 | 70 ms, 12 deg | 35 ms, 6.0 deg |
| an empty hand, a sword | | 0 | nothing | nothing |

**A sword weighs nothing.** Its swing is measured from the solved arm: a trailing one would be slower and might not count. Steadying leaves it all of
its speed (8.51 m/s in, 8.51 out; 930 and 932 deg/s [test]). `sword 0.3` gives it a share, to try.

## 4. How it weighs

**Only the direction trails; the grip stays in the hand.** That is Genkō's rule for its katana (same owner, MIT, `src/game/NativeWeight.h` at
`c5ab1ed2e`; its idea and numbers, no code): "The hand and arm never lag: the player does not want that." Its numbers are where these start: there 15 deg at most was too heavy, 10.5 was
confirmed, at 41 ms behind an even turn. A rifle at `heavy` is about that. The hand's place can be made to trail with `place`, and does not as it ships.

- **Two equal lags in a row**, which is a critically damped spring. It starts softly, and it cannot pass the hand or swing back: each one only ever goes
  toward the one before it. Genkō's passes the middle a little (0.7); here shots leave along the thing, so it must not.
- **The first degrees are given back** (`ease`): of a small trail nearly nothing is shown, so slow aiming is the hand's own.
- **Past `most` it falls no further behind**, and eases into that limit.
- In OpenXR's own space, on the hands' own clock. Turning the AC by the stick, body lock, a boost at 230 m/s: none of it is a movement of the hand, and
  none of it moves the gun in it [test: 0.00 deg while the AC turns at 170 deg/s].

90 degrees in a quarter of a second, 675 deg/s at the most, then still, at 72 Hz [test]:

| | Behind at most | Past the end | Within 0.5 deg after |
|---|---|---|---|
| `light`: light gun, rifle, bazooka | 2.5, 3.7, 5.5 deg | 0 | 0, 14, 28 ms |
| `heavy`: light gun, rifle, bazooka | 4.9, 7.3, 11.0 deg | 0 | 28, 56, 111 ms |

Slow aiming at `heavy`, the steadying's share in it [test]: a target at 10 deg/s is followed 0.36, 0.38 and 0.42 deg behind, at 30 deg/s 0.55, 0.74 and
1.14; a correction by 3 deg in 0.4 s is there with the hand (0.38 to 0.50 deg behind on the way). A `light` rifle over the owner's own aiming [trace, runs
71, 75, 76]: 0.18 deg behind between 5 and 30 deg/s, 0.5 up to 150, 1.7 over that; a `heavy` bazooka 0.4, 1.8 and 4.7.

## 5. The awkward moments

| | What happens | Which hand |
|---|---|---|
| Tracking lost, back within 0.1 s | it goes on | the weapon's |
| Lost for longer | the gun is in the hand at once, no sweep from the old place. Arms: as before, still for 0.25 s, then faded out | the weapon's, from the real one |
| Controller put down | the gun lies as it lies, to 0.02 deg | the same |
| Recentred | the poses jump: at most the usual trail, gone after 0.3 s; past 45 deg none | the same |
| A missed frame, a long one | the weight goes by time, not frames: 36, 72 and 120 a second alike within 0.1 deg; after a quarter of a second it is at the hand | the same |
| The same look at the hands twice, or an older one | nothing moves on | the same |
| A reload, from the magazine in the hand to the last part shut | **no weight in either hand**, gone and back within 0.2 s: the magazine must meet the gun where it is seen. What the reload measures is the real hand all the time | the real one |
| Stowing, drawing | the holsters read the real hand; the weapon has no weight on its way, and an empty hand none | the real one |
| Two hands at once | each has its own | |

Steadying stays on in all of them: it is never more than the leash.

## 6. Words, `rubiconvr_weight.txt` (read four times a second)

A word a line, the last one counts, `#` begins a remark. Without the file: `light`, or what was chosen in the launcher (Combat, Weight: Off, Light, Heavy;
`weight.mode` in `launcher.ini`). A choice made there goes over the file's word: press Default on that page before tuning by file.

| Word | Default | What |
|---|---|---|
| `off`, `light`, `heavy` | `off` | the weight. `on` is `light`; `light` is half of `heavy`, in ms and in degrees |
| `steady on`, `off`, `auto` | `auto` | steady hands; auto: with a weight |
| `mass <100 to 100000>`, `mass off` | off | every weapon counts as this heavy: feel a bazooka's with the rifle |
| `lag <ms>` | 70 | behind an even turn, for a weapon of heft 1 at `heavy` |
| `most <deg>` | 12 | and no further than this |
| `ease <deg>` | 2.5 | more: slow aiming is more the hand's own. 0: the plain spring |
| `place <cm>` | 0 | how far the hand's place may trail |
| `sword <0 to 1>` | 0 | the share of its weight a sword has |
| `steady_aim <Hz> <Hz per deg/s> <deg>` | 1 1.5 0.4 | the filter: at rest, for each deg/s over 3, the leash |

The log: the words when they change; each arm's weapon with its weight; every 5 s how far the guns trailed at most. `vrik: aim:` says it too.

**Recommended when it has been felt: `light`.** The shots go where the gun points, so a weight costs hits as well as it gives feel, and a rifle at `light`
is there 14 ms after a quick turn. `heavy` is for who wants to feel it.

## 7. Not known

- Everything the headset has to say. First: is `light` felt at all, and is `heavy` still aimed with?
- The weight's unit and its place in the row, live (section 3): the first log line tells.
- Whether 0.3 deg less tremor is seen. If not, `steady off` with a weight costs nothing.
- `tools/arm_truth` compares the drawn barrel with the controller's ray: with a weight on, they differ by it.
