# Holsters at the hips

The owner, 2026-12-22: "figuring out holsters for left and right hip to stow weapons and grab them". The parts and what
they tell each other: `src/carry/CarryTypes.h`.

## Sound and feel

Status: built 2026-12-22, self-tests pass, **untested in the headset** (🧪), and nobody has listened to it in the game yet.
Code: `src/carry/CarrySynth.h` (the sounds), `CarryWatch.h` (what happened), `CarryFeel.h` (vibrations), `CarrySource.h` and
`CarrySound.cpp`. The player, the output, the volume mixer's mute and the preview page: docs/BLADE.md "Sound and feel".
Self-test: `carry_sound_selftest`.

| When | What it is | In the hand |
|---|---|---|
| Near | one soft tick of a servo, at most twice a second | a tick |
| a weapon starts for a hip | the magnet: a servo running up over a hum, cut short by the clunk | |
| Stowed | the clamp snaps, the weight lands, the hip rings out for more than a second, the servo locks it | a hard thump, then its ring |
| a weapon starts for a hand | the clamps let go, steel slides, a servo rises | |
| Drawn | it locks into the hand (without a way before it: the whole sound of the draw) | a kick |
| Refused | a dull double knock | two knocks |

The clunk comes with the weapon: Stowed and Drawn are told as `way` reaches 1. A weapon that turns back on its way ends the
magnet and is heard leaving, without a clunk. Each sound is at its hip or hand as the head turns; the hips are taken from
the headset (0.68 m under the eyes, 20 cm to each side, turned as the body is).

A Carry older than 0.25 s, a menu, a pause: nothing is played, and nothing of it afterwards.

The words, in `rubiconvr_holsters.txt`, read once a second; without the file there is no sound of the holsters: `sound on` or
`off`, `volume 0..2` (1), `volume_near`, `volume_stow`, `volume_draw`, `volume_refused` (0..2, 1 each), `haptics 0..2` (1).

The live test: bring a hand to a hip (the tick), stow (the magnet, then the clunk as the weapon arrives, not before), turn the
head while it rings (it stays at the hip), draw, and try a full holster (the double knock). The log: `holster sound: on ...`,
`holster sound: its 18 sounds are made`, `holster sound: the first one plays`.

## The picture

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/carry/CarryPose.h` (the place at the hip, the way, the
bones), `CarryPalette.h` (the same in the draw data), `CarryPoseConfig.h` (the words); small insertions in `body/Vrik.cpp` and
`render/Palette.cpp`. Self-test: `carry_pose_selftest`.

A stowed weapon hangs outside the AC's thigh, barrel or blade down and slightly back. On its way (`Weapon::way`) it flies
a small bow outward and turns the shorter way round. The empty hand's fingers open half, and it lies as you hold the
grip: there is nothing in it to aim. The other hand goes on aiming.

### Where a hip is

The frame is the lowest bone both thighs hang from (`Pelvis_Rot_XYZ` on two legs [live, run32]), measured against its own rest
pose, and the joint of that side's thigh. On four legs it is the middle of the side's two thighs. A tank has no thighs that
we know of [guess]: then it is a share of the shoulders' width beside the pelvis.

- **It goes with the pelvis, never with your head.** The AC's legs can face well away from your view (up to 100°), so the
  AC's hip is not always where your own hip is. You reach for your own (the hands' part); the weapon flies the rest.
- A knee that spreads pushes the weapon out with it (`spread`), up to 1.2 m, so a thigh does not swing through it.
- The sizes are guesses. The log's line a second gives the grip's place and the leg's push; `place` and `hang` correct them.

### Which bones a weapon hangs on

| Mesh | Follows | From |
|---|---|---|
| the gun in the right hand | `R_Hand`, `R_Weapon_00` or a thumb bone: they move as one, so the palettes cannot tell | [live, run62, run63] |
| the sword on the left arm | `L_Wrist` or its helper `L_HandTwist`, **not** the hand and not `L_Weapon_00` | [live, run62, run63] |

So moving the weapon bone alone moves a gun at best, and never this sword. The two ways to draw them:

- **In the draw data** (`BONE-PALETTE.md`): a weapon's own palette is told from the arms' (it is modelled about an origin metres
  from the rest pose, and all its bones are below one elbow). It gets a hand and a wrist of its own, at the hip; the arm's
  palettes keep the player's. This covers both weapons, whichever bone each was named by.
- **In the pose** (`at pose`): the weapon bone goes to the hip in the model array alone. The game often writes only a bone's
  turn into the local array and keeps the place it finds (run64 [live]): a place of ours there would leave the gun beside
  its hand for good. If the game composes the model array again after our write, the gun stays in the hand; then this way
  is closed. Whether the gun's part is fastened by that bone or by the hand is **not known**. The sword stays on the arm, because its wrist carries the hand. `carrier left
  L_HandTwist` moves the helper as well: if the sword hangs on it, it comes along. If the arm's own mesh uses the helper
  too, the cuff smears. One look in the headset decides both.

The game moves a weapon bone by itself during some moves: run51 has `L_Weapon_00` 4.53 m from its hand for a moment. While a
weapon is away that is ignored.

### What the game thinks

- **Bullets** leave from the muzzle's point of the game's own pose, or of ours when we write it [static, `SHOT-AIM.md`].
  With the draw data only the picture moves: a shot fired from a stowed gun would leave from the arm. With `at pose` it
  would leave from the hip, downward or turned toward the lock. The hands' part keeps a stowed weapon's trigger from the
  game and gives it no ray, so neither happens while it runs. With `show` alone nothing is kept back: do not fire.
- **The lock and melee** do not ask where the weapon is drawn [guess]. A stowed sword's trigger is withheld as a gun's is.
- **Glow, muzzle flash and trails** hang on the weapon part's own points, worked out by the game. With the draw data
  they are **not** moved: a glowing blade would leave its glow at the arm. With `at pose` they follow if the game
  places the parts after our write [guess]. What to look for: a glow left behind at the wrist.

### The words

In `rubiconvr_holsters.txt`, next to the hands' words; read again every 250 ms. Lengths are the AC's **metres**. The hands'
`hip` is your own hip in centimetres; the AC's is `place`. `arms on` in `rubiconvr_vrik.txt` is needed.

| Word | Without it | What it does |
|---|---|---|
| `show left`, `right`, `both`, `off` | off | that arm's weapon hangs at its hip, whatever the hands do: to judge the place |
| `place [left or right] OUT UP AHEAD` | 1.1 0.2 -0.7 | the grip from the thigh's joint |
| `hang [left or right] PITCH YAW ROLL` | 100 0 0 | the barrel down from straight ahead (90 is straight down, more leans back), turned outward, its upper side turned outward |
| `spread` | 1 | how much of the knee's spread pushes the weapon out, 0 to 1 |
| `arc` | 0.6 | the way's bow outward, metres |
| `open` | 0.5 | the empty hand: 0 as the game closes it, 1 the skeleton's rest pose |
| `carrier left` or `right BONE`, `off` | off | a second bone that goes along, with `at pose` |

The hands' `off` does not end `show`: that is a word of its own. Without the file nothing here runs.

### Letting go

No file, no Carry, or one that stopped: the weapons fly back to their hands. A menu, the garage, a scene or a loading: they
are the game's at once, and afterwards they are where they belong without a flight. A controller that is lost: the arm goes
back to the game, the stowed weapon stays at the hip. A thread of ours that comes late: a missed third of a second goes
on from where the weapon was shown.
