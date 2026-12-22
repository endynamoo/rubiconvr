# Holsters at the hips

The owner, 2026-12-22: "figuring out holsters for left and right hip to stow weapons and grab them". The parts and what
they tell each other: `src/carry/CarryTypes.h`.

## The hands

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/carry/CarryFlow.h` (what happens when),
`CarryConfig.h` (the words), `Carry.cpp` (the live part), `src/input/HolsterHold.h` (what the game does not get).
Self-test: `carry_flow_selftest`.

### What the pilot does

1. Bring an open hand to a hip, either one. A tick says: the grip is the holster's now.
2. Squeeze the grip within a second and a half. The weapon leaves the hand and flies the last bit into the holster, a fifth of a second.
3. The hand is empty. Its trigger does nothing, its aim dot is gone, and it can do other things.
4. Bring it back to that hip and squeeze again: the weapon flies into the hand and fires as before.

Each weapon belongs to its own arm's hand: the left hand draws the left arm's weapon, from whichever hip it hung it on.
A holster holds one weapon. A full one, or a hip where this hand has nothing to draw, refuses with an event of its own.

### Where a hip is

The place is the magazines' (`docs/RELOAD.md` "The hands"), from the headset alone: half a metre under the neck, 20 cm to
each side. The zone is wider: within 45 cm, at most 30 cm ahead of the neck, and left again 12 cm past either. A hand is at
its own hip until it is 10 cm past the body's middle.

The width is from the first evening in the headset (run64, `reload:` lines). With the magazines' 26 cm the hands never got
in: trying, the nearest was 24 to 39 cm. But in the same log both hands were within 45 cm of a hip most of the time, just
holding the guns:

| The hand | From the hip | Ahead of the neck | In the zone |
|---|---|---|---|
| on the hip | 3 cm | | yes |
| at the thigh, where a pistol hangs | 19 cm | 2 | yes |
| the arm hanging straight down | 25 cm | 5 | yes |
| the arm down and a little ahead | 32 cm | 12 | yes |
| elbows bent, guns at the waist | 33 cm | 28 | yes |
| run64, the right gun held at rest (worked out from the arms' lines, some 6 cm unsure) | 37 cm | 29 | just |
| run64, the left gun held at rest (the same) | 40 cm | 34 | no |
| on a seated pilot's knees | 48 cm | 42 | no |
| both arms held out to aim | 57 cm | 45 | no |

So a place alone cannot tell a hand that wants the holster from one that holds a gun. The movement can.

### Coming to a hip

The holsters look at a hand that has **come**, with its grip open: from outside the zone, or 8 cm (`nearer`) closer to the
hip than it was, inside it. The tick says so. It holds for 1.5 s (`stay`), and each 8 cm more begins it again. It ends early
when the hand goes 8 cm further off than it got. A hand whose squeeze at the hip has just opened has come, too, so what was
stowed can be drawn at once. An empty hand right at the hip (26 cm, where no gun is held at rest) may wait there as long as it
likes.

A hand that is only there, or came with its grip closed, is the shoulder weapon's. Lift it by a hand's width and put it back,
and it has come.

What is left: a gun that is lowered from aiming to the waist comes to the hip as well, and a shoulder shot from that hand within
the next second and a half stows it. In the self-test's made-up fight that was 22 of 60 shots fired within 1.3 s of lowering a gun,
and none later. If it happens in the headset: `stay 0.8`, or `zone_front 25`.

Learning the hips was looked at and left out. The head's height over the floor says nothing about a seated pilot's hips, and OpenXR's
LOCAL space, the one in use, does not have the floor. Where the hands rest is where the guns are held, 30 cm ahead of the hips:
holsters moved there would take every shoulder shot. The log now gives the hand's place with each tick, squeeze and draw, and that is
what to learn from.

### Whose grip is it

In play a grip fires that side's shoulder weapon. The game reads the pad at moments of its own, up to a frame before we see
the same press, so deciding after the press would be too late: the missile is gone. The grip is therefore taken **before**
it is squeezed, from the tick on. A press then reaches only us:

| The hand at that moment | The grip is |
|---|---|
| has come to the hip | the holster's until it opens, wherever the hand goes |
| at the hip for longer, or came with the grip closed | the shoulder weapon's |
| fired its weapon or its shoulder's within 0.3 s (`guard`) | the shoulder weapon's: that is a fight at the hip, not stowing |
| swinging past at more than 4.5 m/s (`slow`) | the shoulder weapon's |
| anywhere else, or already squeezed when it came | the shoulder weapon's until it opens |

With `early 0.2` a grip may also close up to 0.2 s before the hand arrives, within 8 cm of the zone (`band`); a press there by a
hand that is not coming then reaches the shoulder weapon one game frame late. It is off: only an open hand comes to a hip.

A press that was not taken beforehand never moves a weapon, so no press does both. The self-test runs the headset at 72 to
125 Hz against 22 to 90 game frames a second and has the game read the pad every millisecond.

The grips are taken from the VR pad on its way to the game (`HolsterHold.h`), as an empty weapon's trigger is
(`TriggerHold.h`). A stowed weapon's trigger goes the same way; the reload holds a trigger for its own reason, and either
one is enough. A real gamepad is never held back. The values are 400 ms old at most: when our thread stops, everything is
the pilot's again. In a menu, every grip and trigger is the menu's.

### A magazine at the same hip

Run65: each time the pilot took a magazine their sword went into its holster as well, three times out of three. The rule was
"the thumb takes magazines, the grip moves weapons, neither looks at the other", but a thing is held with both: the grip came
0.24 s before the thumb, with it, and 0.03 s after it. Since then one place (`CarryFlow.h` "WITH THE RELOADS") says whose a squeeze
at a hip is, and it is one thing's only, until the grip opens:

| At a hip | The squeeze |
|---|---|
| thumb and grip, a weapon's magazine is out | takes a magazine, or loads this hand's own empty weapon. No weapon moves |
| the grip alone, a magazine is out | waits 0.3 s (`pair` in `rubiconvr_reload.txt`) for the thumb, then stows or draws |
| thumb and grip, none out but one part-used | refused with the buzz: there is nothing to take yet, and no weapon moves |
| the grip alone, one part-used | waits 0.12 s, then stows; a thumb within 0.3 s still turns the weapon back |
| thumb or not, every magazine full | stows or draws at once |
| a hand with a magazine, or half a second after (`after`) | moves nothing |

Away from the hips a grip fires the shoulder weapon, also with a magazine in that hand; only one that closes within half a
second of taking it is still part of holding it. A hand that hangs by the hip and did not just come there fires at once, unless
its thumb is down right at the hip (26 cm) while a magazine is out. All of this runs without `rubiconvr_holsters.txt` too: then
nothing is ever stowed, but the squeeze that takes a magazine still fires no missile. (With no magazine out, a grip that closes
before its thumb does fire one there: nothing says yet that it is for a magazine.)

A weapon that is not in its hand takes no magazine. One that was on its way to it is let go after half a second, and nothing is
lost.

### Lost hands and everything else that goes away

- **The headset loses the hand**, which it does at the hips: the hand is where it was, and a squeeze within a second still
  counts there. Later the grip is the shoulder's.
- **The controller goes away** (asleep, off, out of range): its grip reads open, but nothing ends and nothing begins. When it
  comes back with the grip held, that is not a new squeeze.
- **Nothing but a squeeze moves a weapon.**
- **The pause menu**: the weapons stay where they are.
- **A scene, the garage, a loading**: for every other part both weapons are in the hands. After 3 s, or with another
  player object, they really are.
- **Death** is not looked for by itself: the holsters are empty at the next sortie.

### What the others do with it

`carry::Latest(&c)`, any thread, lock-free; false means both weapons are in their hands. `carry::Ready(c, i)`: weapon `i` is
in its hand and has arrived.

- The hands' rays (`body/Vrik.cpp`): none for a weapon that is not ready. So its aim dot is hidden, and `aim slots` leaves its
  slot to the game (`aim/ShotAim.cpp` asks by itself too, also for `test`).
- `Weapon::way` runs evenly from 0 to 1. A weapon can be turned back on its way: `way` then becomes 1 - `way`. A picture that
  eases it the same from both ends (a smooth step) shows no jump. `from` says where it comes from, which a draw needs: with
  `sides either` that can be the other hip.
- `Stowed` and `Drawn` come when it arrives. The start is `way` leaving 1.
- The energy blade (`blade/Blade.h`, `Parts::inHand`): a stowed sword cannot be lit, and a lit one goes out as it leaves the hand.
- One event a write; `events` counts them. `eventWeapon` is the weapon, `eventSide` the hip, `eventHand` the hand that feels it.

### The words

`rubiconvr_holsters.txt` next to the game's exe, read again every 250 ms. Without it nothing here runs. `arms on` in
`rubiconvr_vrik.txt` is needed. Lengths are the pilot's centimetres, times are seconds.

| Word | Without it | What it does |
|---|---|---|
| `sim` | off | to try the hands without the picture: each tick is logged, too |
| `sides either` / `sides own` | either | either hip for either hand, or each hand its own |
| `zone_size` | 45 | this near a hip |
| `zone_front` | 30 | no further ahead of the neck than this |
| `zone_keep` | 12 | past either by this the hand has left |
| `stay` | 1.5 | a grip stows this long after the hand came |
| `nearer` | 8 | this much closer to the hip and the hand has come again; as much further off and it has gone |
| `across` | 10 | this far past the body's middle a hand is at the other hip |
| `height` | 175 | the pilot's height, for the hips |
| `hip OUT DOWN BACK` | 20 0 5 | the hips from the neck instead; DOWN 0 is from the height |
| `early` | 0 | a squeeze just outside waits this long for the hand; 0 is off |
| `band` | 8 | how far outside that may be |
| `way` | 0.2 | the weapon's flight; 0 is at once |
| `guard` | 0.3 | no stowing this soon after the trigger |
| `slow` | 450 | nor by a hand faster than this, cm a second |
| `withhold on/off` | on | a stowed weapon's trigger is kept from the game |
| `hint on/off` | on | the tick at the hip |
| `log on/off` | on | the line a second, while something goes on |
| `off` | | the whole feature |

The sounds and the vibrations have words of their own in the same file (below); each part names the other's in the log.

`height` and `hip` are also words of `rubiconvr_reload.txt`, with the same defaults: change them in both. So are the `zone_`
words, whose defaults there are the magazines' own.

### Where the numbers come from

Genkō's scabbard, back slot and quiver (`src/game`), whose owner tuned them in the headset: 0.16 s to turn a sword into the
hand and 0.2 s to leave a bow string (`way`), 0.3 s after a parry before the katana may be sheathed (`guard`; 1.5 s was
"hard to get in a fight"), 450 cm/s for the back slot (`slow`; 300 refused real ones). The zone is from run64. Guesses: `stay`,
`nearer`, `across`, `band`, the second a lost hand still counts, the 3 s of a scene.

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

Status: written 2026-12-22, **untested in the headset** (🧪); in run65 the hands' part worked and the weapon stayed visible in
the hand: this is that part. Code: `src/carry/CarryPose.h` (the place at the hip, the way, the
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
  its hand for good. What we write into the model array is still there at the camera, the present and the render (run65
  [live]: held 249, 40 and 41 times in a second, never reverted), so the bone holds as well as the arms do.
  - The gun follows if its part is fastened by that bone. By the hand is as likely, and then it stays: **not known**.
  - The sword stays on the arm, because its wrist carries the hand. `carrier left L_HandTwist` moves the helper as well: if
    the sword hangs on it, it comes along; if the arm's own mesh uses the helper too, the cuff smears.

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
