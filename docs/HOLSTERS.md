# Holsters behind the shoulders

Reach back over your own shoulder and squeeze the grip: the weapon in that hand is stowed on your AC's back. The same again
draws it. The parts and what they tell each other: `src/carry/CarryTypes.h`.

They were at the hips until run68, 2026-12-22. The owner: "if I want to shoot my shoulder weapons, I have to hit grip, and if I'm
relaxing my arms, that's exactly where the hip holsters are". So the holsters went behind the shoulders, where nobody rests a
hand. The magazines and the quick reload stayed at the hips ([RELOAD.md](RELOAD.md)).

## The hands

Status: the reach was tried in run69 with the hip holsters moved up by hand, and was good, also "relaxed arms and the grip fire the
shoulder weapons". What was built from that run is **untested in the headset** (🧪). Code: `src/carry/CarryFlow.h` (what happens
when), `CarryConfig.h` (the words), `Carry.cpp` (the live part), `src/input/HolsterHold.h` (what the game does not get). Self-test:
`carry_flow_selftest`.

### What the pilot does

1. Reach back beside your neck with an open hand, the left one over the left shoulder, the right one over the right. A tick says:
   the grip is the holster's now.
2. Squeeze, whenever you like. The weapon flies the last bit to the AC's back, a fifth of a second.
3. The hand is empty. Its trigger does nothing, its aim dot is gone, and it can do other things.
4. The same again, and the weapon is in the hand and fires as before.

With your arms down, or held out, a grip is always the shoulder weapon's.

### Where it is

From the headset alone, measured from the neck: 17 cm to the side, 14 cm above, 4 cm behind. A hand is there within 24 cm of that,
no more than 10 cm ahead of the neck, and nearer to it than to its hip. It has left 4 cm past that. A hand is behind its own shoulder
until it is 10 cm past the body's middle.

Run69 recorded both hands in every frame of the headset, 380 s of them:

| The hand | From the neck: out, up, ahead | There |
|---|---|---|
| six reaches, where the hand stopped | 12 to 18, 10 to 19, -10 to 5 | yes, 7 to 18 cm deep |
| at rest, elbows bent, the nearest it came | 20, -11, 9 | no, by 4 cm |
| arms hanging (run68) | 20 to 30, -62 to -45, -6 to 15 | no |
| aiming (run68) | 0 to 30, -25 to 0, 25 to 45 | no |

Nothing else in that run was inside. A wider zone is worse: 30 cm would have held the resting hand for two and a half seconds, and its
grip would have stowed the gun instead of firing.

### Whose grip is it

In play a grip fires that side's shoulder weapon. The game reads the pad at moments of its own, up to a frame before we see
the same press, so deciding after the press would be too late: the missile is gone. The grip is therefore taken **before**
it is squeezed, from the tick on. A press then reaches only us:

| The hand at that moment | The grip is |
|---|---|
| behind its shoulder, for however long | the holster's until it opens, wherever the hand goes |
| came there with the grip closed | the shoulder weapon's until it opens |
| fired its weapon or its shoulder's within 0.3 s (`guard`) | the shoulder weapon's |
| swinging past at more than 4.5 m/s (`slow`) | the shoulder weapon's |
| anywhere else | the shoulder weapon's, at once |

An empty hand draws whatever its trigger did. With `early 0.2` a grip may also close up to 0.2 s before the hand arrives, within 8 cm
of the zone (`band`). It is off. If the log often says `it closed before the hand got there`, try it.

A press that was not taken beforehand never moves a weapon, so no press does both. The self-test runs the headset at 72 to
125 Hz against 22 to 90 game frames a second and has the game read the pad every millisecond.

The grips are taken from the VR pad on its way to the game (`HolsterHold.h`), as an empty weapon's trigger is
(`TriggerHold.h`). A stowed weapon's trigger goes the same way; the reload holds a trigger for its own reason, and either
one is enough. A real gamepad is never held back. The values are 400 ms old at most: when our thread stops, everything is
the pilot's again. In a menu, every grip and trigger is the menu's.

### The magazines at the hips

At a hip the holsters have no say. One thing keeps a grip from the shoulder weapon there: a magazine that is **out**, for it is taken
with thumb and grip, and in run65 the grip came 0.24 s before the thumb, with it, and 0.03 s after it. A squeeze is one thing's only:

| At a hip | The squeeze |
|---|---|
| no magazine is out | fires the shoulder weapon at once, thumb or no thumb |
| thumb and grip, a weapon's magazine is out | takes a magazine, or loads this hand's own empty weapon |
| the grip alone, a magazine is out | waits 0.3 s (`pair` in `rubiconvr_reload.txt`) for the thumb, then fires the shoulder weapon. A short tap is handed on afterwards; a second tap ends the wait |
| a hand with a magazine | fires nothing |

That is `take thumb`. With the grip alone (`take grip`, the word that is in force) there is nothing to wait for, so the place is small and the
hand has to go there: [RELOAD.md](RELOAD.md) "A small place to grab".

| Near a hip, the grip alone | The squeeze |
|---|---|
| no magazine is wanted | fires the shoulder weapon at once |
| one is, and the hand reached for it, or lies on it with the eyes there | takes it |
| one is, but the hand only rests there | fires at once |
| ... reached, the eyes ahead, and open again within 0.3 s on the spot | fires then, as long as it was |

Away from the hips a hand with a magazine fires its shoulder weapon as always; only a grip that closes within half a second (`after`)
of taking the magazine is still part of holding it. Behind the shoulder the thumb means nothing, no magazine is taken there, and a hand
that has one, or had one half a second ago, moves no weapon.

All of this runs without `rubiconvr_holsters.txt` too; then nothing is ever stowed. A weapon that is not in its hand takes no
magazine. One that was on its way to it is let go after half a second, and nothing is lost.

### Lost hands and everything else that goes away

- **The headset does not see the hand behind the shoulder.** OpenXR says so with its *tracked* bit, and the mod then holds the hand
  still ([HAND-TRACKING.md](HAND-TRACKING.md)), so it would stop short of the holster. The holsters look at the place the runtime
  guesses instead, for half a second. A hand also counts as there when it was last seen going there and would have been 5 cm inside
  within a quarter of a second. It stays there until it is seen elsewhere, or for 3 s (`lost`). At a hip a lost hand stays where it was
  held. The price: a hand lost while it rises fast toward the shoulder, and then lowered unseen, still has the holster's grip for up to
  3 s, so a squeeze then stows instead of firing.
  With Virtual Desktop the bit never went in run69, so there none of this is needed, and none of it has been tried in a headset.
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
  `sides either` that can be the other shoulder.
- `Stowed` and `Drawn` come when it arrives. The start is `way` leaving 1.
- The energy blade (`blade/Blade.h`, `Parts::inHand`): a stowed sword cannot be lit, and a lit one goes out as it leaves the hand.
- The reload asks `carry::ForReload`: which squeezes are its own, and which hand is behind a shoulder, so at no hip.
- One event a write; `events` counts them. `eventWeapon` is the weapon, `eventSide` the shoulder, `eventHand` the hand that feels it.

### The words

`rubiconvr_holsters.txt` next to the game's exe, read again every 250 ms. A file with `on` in it is all it takes; without the file
nothing here runs. `arms on` in `rubiconvr_vrik.txt` is needed. Lengths are the pilot's centimetres, times are seconds.

| Word | Without it | What it does |
|---|---|---|
| `shoulder OUT UP BACK` | 17 14 4 | where to reach, from the neck |
| `zone_size` | 24 | this near it |
| `zone_front` | 10 | no further ahead of the neck than this |
| `zone_keep` | 4 | past either by this the hand has left |
| `sides own` / `sides either` | own | each hand its own shoulder, or either one |
| `across` | 10 | this far past the body's middle a hand is behind the other shoulder |
| `lost` | 3 | a hand the headset lost there still counts as there for this long |
| `early` | 0 | a squeeze just outside waits this long for the hand; 0 is off |
| `band` | 8 | how far outside that may be |
| `way` | 0.2 | the weapon's flight; 0 is at once |
| `guard` | 0.3 | no stowing this soon after the trigger |
| `slow` | 450 | nor by a hand faster than this, cm a second |
| `withhold on/off` | on | a stowed weapon's trigger is kept from the game |
| `hint on/off` | on | the tick |
| `log on/off` | on | the line a second, while something goes on |
| `sim` | off | to try the hands without the picture: each tick is logged, too |
| `off` | | the whole feature |

The sounds and the vibrations have words of their own in the same file (below); each part names the other's in the log. `hip`, `height`,
`stay` and `nearer` were words of the hip holsters: the log says they are not used. **An old file's `zone_` words still count**, and
those numbers were for the hips: take them out.

### Where the numbers come from

The place and the zone: run69, above. Genkō's scabbard, back slot and quiver (`src/game`), whose owner tuned them in the headset:
0.16 s to turn a sword into the hand and 0.2 s to leave a bow string (`way`), 0.3 s after a parry before the katana may be sheathed
(`guard`; 1.5 s was "hard to get in a fight"), 450 cm/s for the back slot (`slow`; 300 refused real ones). Guesses: `lost`, `across`,
`band`, the half and the quarter of a second of a hand out of sight, the 3 s of a scene.

## Sound and feel

Status: built 2026-12-22, self-tests pass, **untested in the headset** (🧪), and nobody has listened to it in the game yet.
Code: `src/carry/CarrySynth.h` (the sounds), `CarryWatch.h` (what happened), `CarryFeel.h` (vibrations), `CarrySource.h` and
`CarrySound.cpp`. The player, the output, the volume mixer's mute and the preview page: docs/BLADE.md "Sound and feel".
Self-test: `carry_sound_selftest`.

**Stowed and drawn are recorded sounds**, out of `rubiconvr_sounds.pak` ([RELOAD.md](RELOAD.md#the-recorded-sounds)): a latch, then the clamp's blow at
94 ms and its rattle, as the weapon arrives behind the shoulder; a catch and steel sliding as it leaves, heard **and felt** at once and not when it
reaches the hand 0.2 s later. The weapon's way is silent then. Without the pack those two are silent and only felt. The rest of this table is made by the
mod, and with `sound made` all of it is:

| When | What it is | In the hand |
|---|---|---|
| Near | one soft tick of a servo, at most twice a second | a tick |
| a weapon starts for the back | the magnet: a servo running up over a hum, cut short by the clunk | |
| Stowed | the clamp snaps, the weight lands, the frame rings out for more than a second, the servo locks it | a hard thump, then its ring |
| a weapon starts for a hand | the clamps let go, steel slides, a servo rises | |
| Drawn | it locks into the hand (without a way before it: the whole sound of the draw) | a kick |
| Refused | a dull double knock | two knocks |

The clunk comes with the weapon: Stowed and Drawn are told as `way` reaches 1. A weapon that turns back on its way ends the
magnet and is heard leaving, without a clunk. Each sound is behind its shoulder or at its hand as the head turns. Behind the shoulder
is 28 cm to the side, 35 behind and 22 under the eyes, turned as the body is: a little further off than the hand reaches, for a clamp
right at the ear would be twice as loud.

A Carry older than 0.25 s, a menu, a pause: nothing is played, and nothing of it afterwards.

The words, in `rubiconvr_holsters.txt`, read once a second; without the file there is no sound of the holsters: `sound on`,
`off` or `made`, `volume 0..2` (1), `volume_near`, `volume_stow`, `volume_draw`, `volume_refused` (0..2, 1 each), `haptics 0..2` (1).

The live test: reach over a shoulder (the tick), stow (the magnet, then the clunk as the weapon arrives, not before), turn the
head while it rings (it stays behind that shoulder), and draw. The log: `holster sound: on ...`,
`holster sound: its 18 sounds are made`, `holster sound: the first one plays`.

## The picture

Status: written 2026-12-22, **untested in the headset** (🧪). Code: `src/carry/CarryPose.h` (the place on the back, the way, the
bones), `CarryPalette.h` (the same in the draw data), `CarryPoseConfig.h` (the words); small insertions in `body/Vrik.cpp` and
`render/Palette.cpp`. Self-test: `carry_pose_selftest`.

A stowed weapon hangs on the AC's back behind that shoulder, barrel or blade down and slightly back, its upper side outward so that it
lies flat. You do not see it unless you look over your shoulder. The empty hand's fingers open half, and it lies as you hold the grip:
there is nothing in it to aim. The other hand goes on aiming.

On its way (`Weapon::way`) the weapon turns the shorter way round. From a hand beside the neck the way is short and all but straight. From
one held ahead (`show`, a controller lost) a straight way would go through the chest, so it passes a metre over the shoulder.

### Where it hangs

From the shoulder's joint as the rest pose has it, fastened to the chest (`Spine1`, the bone both arms hang from).

- **It goes with the AC's chest**, which turns with your own body. Not with your head, not with the legs, and not with the clavicle, which
  moves with a reaching arm. So every kind of legs is the same.
- The rest pose [live, run68, metres from the feet]: the shoulder's joint at 9.2, the head at 9.6, the shoulder weapons' muzzles from 10.3 up.
  The weapon's grip is at 8.0 and 2.2 behind the joint: below the shoulder weapon, beside the head, behind the elbow.
- How deep the AC's back is, and where a shoulder weapon is fastened to it, is not known: `place` and `hang` are **guesses**. The log's line
  a second gives the grip's place. A weapon that sinks into the back needs a smaller AHEAD (-2.6), one that floats a larger one (-1.8).

### A weapon longer than that is high

On a tank the shoulders are 3 m lower than over two legs, so the grip hangs some 5 m up and a long gun would go through the ground. The
length is measured (`src/carry/WeaponSize.h`): a gun's from its grip to the dummy point furthest ahead in its own model, 3.58 m on rifle
10020100 [live, run71]. A weapon too long leans further back until its end is half a metre (`ground`) over the AC's feet, no more than it
has to. On made-up ACs of about the game's sizes, standing as at rest [test]:

| Length | Two legs | Reverse joints | Four legs | A tank |
|---|---|---|---|---|
| up to 3.58 m | as before | as before | as before | as before |
| 5 m | as before | as before | as before | 10 deg further back |
| 6.5 m | as before | as before | as before | 34 |
| 8.5 m | 19 deg further back | 18 | 27 | 46 |

- In play an AC stands lower than at rest: over two legs the stowed weapon's grip was 5.5 to 8.3 m up in run76, 8.0 at rest [live]. So
  every length leans further, and sooner, than the table says; on a tank that stands 2 m lower the rifle does too [test].
- It follows the legs: when they crouch it swings back, at 240 degrees a second at most. On its way to or from the hand its end stays
  over the ground from four tenths of the way on, by height.
- A blade, a lance or a pile bunker may stand in the hand in any way, so only the most it can be long is taken. That its lower end is where that says
  is not known.
- A length that cannot be read: it hangs as before. The line `vrik: parts:` in the log has each weapon's length, or says that it is not known.
- **Not known:** how high and how deep a tank's own hull is behind the shoulders. A gun may stand in it. `ground 3` lifts the ends over
  3 m, until that is measured.

### Which bones a weapon hangs on

| Mesh | Follows | From |
|---|---|---|
| the gun in the right hand | `R_Hand`, `R_Weapon_00` or a thumb bone: they move as one, so the palettes cannot tell | [live, run62, run63] |
| the sword on the left arm | `L_Wrist` or its helper `L_HandTwist`, **not** the hand and not `L_Weapon_00` | [live, run62, run63] |

So moving the weapon bone alone moves a gun at best, and never this sword. The two ways to draw them:

- **In the draw data** (`BONE-PALETTE.md`): a weapon's own palette is told from the arms' (it is modelled about an origin metres
  from the rest pose, and all its bones are below one elbow). It gets a hand and a wrist of its own, on the back; the arm's
  palettes keep the player's. This covers both weapons, whichever bone each was named by.
- **In the pose** (`at pose`): the weapon bone goes to the back in the model array alone. The game often writes only a bone's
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
  would leave from the back, downward or turned toward the lock. The hands' part keeps a stowed weapon's trigger from the
  game and gives it no ray, so neither happens while it runs. With `show` alone nothing is kept back: do not fire.
- **The lock and melee** do not ask where the weapon is drawn [guess]. A stowed sword's trigger is withheld as a gun's is.
- **Glow, muzzle flash and trails** hang on the weapon part's own points, worked out by the game. With the draw data
  they are **not** moved: a glowing blade would leave its glow at the arm. With `at pose` they follow if the game
  places the parts after our write [guess]. What to look for: a glow left behind at the wrist.

### The words

In `rubiconvr_holsters.txt`, next to the hands' words; read again every 250 ms. Lengths are the AC's **metres**. The hands'
`shoulder` is where you reach, in centimetres; where the AC carries it is `place`. `arms on` in `rubiconvr_vrik.txt` is needed.

| Word | Without it | What it does |
|---|---|---|
| `show left`, `right`, `both`, `off` | off | that arm's weapon hangs on the back, whatever the hands do: to judge the place |
| `place [left or right] OUT UP AHEAD` | -0.6 -1.2 -2.2 | the grip from the shoulder's joint |
| `hang [left or right] PITCH YAW ROLL` | 100 0 90 | the barrel down from straight ahead (90 is straight down, more leans back), turned outward, its upper side turned outward |
| `ground METRES` or `off` | 0.5 | a weapon too long for its height leans further back, its end this far over the AC's feet; `off`: it does not |
| `arc` | 1 | how far over the shoulder the way passes from a hand ahead of it, metres |
| `open` | 0.5 | the empty hand: 0 as the game closes it, 1 the skeleton's rest pose |
| `carrier left` or `right BONE`, `off` | off | a second bone that goes along, with `at pose` |

The hands' `off` does not end `show`: that is a word of its own. Without the file nothing here runs.

### Letting go

No file, no Carry, or one that stopped: the weapons fly back to their hands. A menu, the garage, a scene or a loading: they
are the game's at once, and afterwards they are where they belong without a flight. A controller that is lost: the arm goes
back to the game, the stowed weapon stays on the back. A thread of ours that comes late: a missed third of a second goes
on from where the weapon was shown.
