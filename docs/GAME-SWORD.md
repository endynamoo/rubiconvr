# The game's sword in your hand

The owner, 2026-12-22: "that green sword that already comes out of above the wrist should just toggle, and then you should be
able to do 2 swings the same way that the game does it for you, but we just make it physical." And: "The sword attack cooldown
shouldn't engage until I swing, so that the toggle just turns on, and if I want I can cancel it and turn it off if I see it's
not a good opportunity. [...] And then you just swing into the enemy, and that's how the attack happens."

**Two rules.** `rules contact` is new (2026-12-26, 🧪 built and self-tested, not seen in the running game yet) and what you get without a word. `rules swing` is
the sword as it was flown until then: [below](#rules-swing-the-sword-until-2026-12-26). Facts about the game are marked **[live]** (measured in the
owner's runs), **[static]** (read in the exe on disk) or **[guess]**. armoredcore6.exe 1.9.0.0, the pulse blade (weapon 20010000).

## How it plays

joeyohannes, a viewer, 2026-12-26: "If I put my arm next to my ac and turn on the blade without swinging it then just go to the enemy will it deal
damage? And I'm not slashing so is it not gonna go to cooldown". The owner: "contact should make damage but it should take a threshold of force.
Perhaps this calls for a DOT effect and `up time` drain. Currently, it has a timer cool down, but these change will fix that and remove it".

| What you do | What happens |
|---|---|
| Pull the left trigger | the sword comes out along the forearm. From now on it costs energy: 8 % of the whole a second, 16 while it burns in an enemy |
| Pull again | it goes away, and nothing is owed. The energy is back about a second later |
| Swing, or stab | up to 5000 AP, and the swing carries you to the enemy in range. Swing as often as you like. Only this lunge has a price: 150 units, 5 %. The step a swing gives with nobody in range is free |
| Hold the arm out and boost through an enemy | the blade cuts, once: about half of a good swing. No lunge |
| An enemy boosts into your still blade | the same |
| Walk into somebody, or lay the blade on them | sparks, and nothing else |
| Leave the blade in after a swing, a stab or a cut in passing | it burns: 2500 AP a second through the middle, 1000 with the point. Over the moment it is out. It can kill, and that is a sword's kill like any other |
| Forget it | from full it is dry after 12.5 s, sooner when you boost. It goes in by itself, and the game gives you no energy for 1.5 s. Pull again when there is a fifth |

- **Force** is how fast the blade meets the enemy on the way in, whoever makes the movement: your arm, your AC, the enemy, or all of them. From 50 m/s on it cuts, from
  120 on it is a full contact. Along the hull only the part counts that goes in; deep inside every way counts that leads through, but not drawing it straight back out.
- **Once for each time it goes in.** While it is in there it only gets deeper or harder, up to the most a contact can give. After that the blade must have been out of
  that enemy for half a second, or a real new swing cuts. A hand that shakes in and out saws nothing.
- **A boost with a swing in it** is one blow, the better of the two. So is a lunge whose point is there before you arrive.
- **A slow push** does nothing, however deep it goes. When the force comes, it cuts from wherever the blade is by then. The force is measured over 60 ms, so a jerk
  shorter than that from standing is not seen.
- **Slow motion** counts by the world's clock: a boost is as hard as ever, and the burn and the energy go as slowly as everything else.
- **When your hand is not tracked** the blade stays for 1.5 s and burns on where it is. But no contact counts while the arm is not yours, nor for 0.3 s after, as it finds its way
  back to your hand.
- **A pause** costs nothing and burns nothing. A scene, the garage and your own death put the sword away.
- **A swing** is the player's arm, not the AC's: the tip at 55 m/s or more over 6 m. Hands at rest reached 28 m/s in run65.
  A stroke within 0.25 s after the last one is part of it (`swing_rest`): the way back of the arm is no second swing.
- **A stab counts as a swing** (🧪 since 2026-12-25). It is told by the hand, not by the tip, which hardly moves across: the hand goes along the blade
  at 10 m/s or more (1.2 m/s of your own hand) over 1.5 m (18 cm of yours), and at most 31 degrees aside. A full one is 25 m/s, 3 of yours. Drawing back, before and after,
  is nothing. It pulls you to the enemy, hits and slows the world down as a swing does; it has a sound, a kick in the hand and a picture of its own. One motion is
  one of the two: a thrust that comes round into a cut is a cut. In two minutes of real aiming and reloading no motion of the hand came near one.

### The numbers

First values, on paper and in the self-test; the owner tunes them live. Every one is a word below.

| | A full swing | A boost, 90 m/s | The assault boost, 150 | Held in, the middle | Held in, the point |
|---|---|---|---|---|---|
| AP | 5000 | 2200, half as deep 1850 | 3250, half as deep 2600 | 2500 a second | 1000 a second |
| The hangar's AC, 11250 AP | 3 swings | 6 passes | 4 passes | 4.1 s with the cut that begins it, 66 % of the energy | 10 s: more than there is |
| A mission's small mechs, 470 to 1500 | 1 | 1 | 1 | the cut that begins it | the same |
| The boss of run81, 22796 | 5 | 11 | 8 | not from one full generator: 18900 until it is dry | |

**Why 50 m/s.** The owner's flights (`rubiconvr_ac_path.csv`, 14171 frames): on foot 15 to 36 m/s, a boost 80 to 100, the assault boost 130 to 175, and hardly anything from 45 to 75. From one
picture to the next the same walk measures up to 90, because the pictures come unevenly; over 60 ms none of 5088 frames of walking was over 48, and 99 of 100 were under 36.
An arm that only aims moves the sword's point at up to 28 m/s, and in a fight at 40 to 55.

**Why 8 % a second.** The generator holds 3140, waits 0.71 s after each cost and then gives back 2140 a second [live, run66]. While the sword is out it gives nothing, so that is what a second
costs: 251 units. A burst of 2.6 s takes a fifth, and it is back 1.1 s after the sword is away. The assault boost takes 376 a second more [live, run97]: together dry
after 5 s. Run dry it waits 1.54 s, and then has 14 % at once [live, run67].

**Why a price for the lunge and not a rest.** A lunge goes 40 to 90 m in a third of a second, more than a quick boost. With swings for nothing it would be the way to travel. 150 units are
felt when you do it again and again (with the time the sword is out, eight in a row empty the generator) and not at the one that counts. A rest would now and then take away the
lunge of the very swing that needs it. With less than 150 left there is no lunge; the swing still cuts what it reaches.

**What it costs the game.** The energy is taken as before, one payment a game frame at the most (docs/BLADE.md "How the game spends it"). A cut is one write, and one for each frame in which it gets deeper. The
burn is written ten times a second at the most, for each enemy the blade is in, with every check of a hit before each. Measured outside the game, on real pages of memory: one such write 0.8 µs, a
look at twelve enemies 2.5 µs (1.8 by `rules swing`), the energy 0.25 µs a frame (0.12 when it is only read). All but the energy is on the hits' own thread.

## `rules swing`: the sword until 2026-12-26

**One swing for each draw** since run66 (the owner, 2026-12-22: "count should just be one for now"). `swings 2` brings the second
swing back; the two rows marked (2) are for that.

| | What you do | What happens |
|---|---|---|
| Away | pull the left trigger | the sword comes out along the forearm. Nothing is paid, nothing heats, the game sees no trigger |
| Ready | pull again | it goes away, still for nothing. It may stay out as long as you like |
| Ready | swing for real | the attack is paid once: 279 energy. The swing cuts what it touches, when it touches it |
| Paid (2) | swing again within 3 s | the second swing, already paid for |
| Paid (2) | no second swing for 3 s, the trigger, or the holster | it ends as used up |
| Used up | | the sword goes and the weapon overheats: 1.5 s, then the game cools it, 5 s in all. A pull only clicks |

- Drawing back and the cut after it are one swing: the sword waits 0.6 s for the cut before it goes (`swing_wait`), also when the controller is lost for a moment. What
  is not counted as a swing cuts nothing and makes no sound, so a sword held out does no damage, and one that stays in an enemy does not burn.
- **A miss is paid as well** (`pay swing`). With `pay hit` only swings that hit count.
- **A pause** does not use up the 3 seconds. Death, a menu, the garage or a loading screen end it without anything written.
- **Too little energy:** the swing takes what is left. With none left the sword does not come out. What the game's attack does
  with too little is not known.

## Which sword you see

**Ours, made to look like the game's.** One sword, not two: the game's own effect never starts with the default words. It is the
beam of [BLADE.md](BLADE.md) with a new shape (`shape flame`): green, full in its first third, a long thin tail, on the forearm and
not out of the fist. Colour, shape and place are from the run65 recording; length and offsets are [guess] from one picture.

The game's effect cannot be held out, as far as was found:

- it is seen for about a quarter of a second, 0.2 to 0.45 s after the trigger [live];
- the glow on the forearm follows our hand, so it hangs on a bone; the slash itself follows the game's animation [live];
- it is started by the attack's animation. Starting or keeping an effect needs a call into the exe, which we never do. No field was
  found that keeps it on [static].

## What an attack costs [live]

| | |
|---|---|
| Energy | **278.9 once per attack** (8.9 % of 3140): 180.9 at once and the rest over 0.2 s, all before the cut. Same in three attacks |
| Heat | 0 to **1000 at once at the cut**, marked overheated, 1.50 s of waiting, then 282 a second (the weapon's own number): 5.1 s |
| A second cut | allowed while overheated (run64, close to a locked enemy). It starts the 1.50 s again: 5.9 s. Its energy was not measured |
| Trigger to cut | **0.50, 0.51 and 0.87 s; 1.0 s with the trigger held**; 1.4 s with a rush of 110 m at a locked enemy |

The ammo log shows three "shots" for one press. The first is the start (flash, rush). The second is the cut. The third, 0.9 s later,
has no picture, no cost and no heat: it is not a swing. One press without an enemy near is one cut.

## Why the hits are ours: `attack ours` and `attack game`

The game's damage exists only while its animation runs, half a second to a second after the trigger ([BLADE.md](BLADE.md)). A real
swing is over in a quarter of a second, so the game's hit always comes too late. So by default:

- **`attack ours`:** the game's attack never starts. The hit is the AP write of BLADE.md at the moment of contact, the price is
  taken the way the game takes its costs, and the heat is written as the game's attack leaves it. No rush, no animation that
  fights your arm. **Missing:** the game's sparks, stagger and slash effect.
- **`attack game`:** each counted swing also pulls the game's trigger for 0.12 s. The game then pays, heats and shows its effects by
  itself; we write neither energy nor heat. Its own cut follows late, with its rush and its animation on the arm, and may hit a
  second time (`hits off` leaves the damage to the game). For a moment two swords can be seen. For comparison, and for whatever
  needs the game's slash effect.

**The heat** is in the weapon's unit: `+0xD0` heat, `+0xD4` the wait, `+0xD8` the overheated byte. The game's update (`+0x908810`) counts
the wait down, then takes the row's `+0x58C` a second, and clears the byte at the end [static]. We write the wait, the heat and the
byte in that order, once, and the game does the rest. The update runs on another thread, so the next frames look whether it held
and write again, four times at most. Which code of the game sets the heat was not found.

## The words

`rubiconvr_sword.txt` next to the game's exe, read again every 250 ms. An empty file is enough. It goes before `rubiconvr_blade.txt`.
`off` in it, or no file: the blade's file counts again; without either the trigger does the game's own slash. The arms must be on
(`arms on` in `rubiconvr_vrik.txt`).

| Word | Default | |
|---|---|---|
| **`rules contact\|swing`** | contact | the two above. Each has its own numbers, and your words go over them |
| `contact <0..1>` | 0.65 | contact: the hardest contact, of a full swing. 0: contacts only open the burn |
| `contact_from <m/s>` | 50 | ... from this speed into the enemy on |
| `contact_full <m/s>` | 120 | ... and this one is a full contact |
| `contact_rest <seconds>` | 0.5 | ... out of an enemy, before a contact cuts it anew |
| `burn <0..10>` | 0.5 | contact: of a full swing a second, through the middle; the point does 0.4 of it |
| `drain <0..1>` | 0.08 | contact: of the whole energy a second, while it is out |
| `drain_burn <0..1>` | 0.08 | ... and so much more while it burns in an enemy |
| `enough <0..0.9>` | 0.2 | ... so much must be there to draw it |
| `lunge <units>` | 150 | ... for each lunge of a swing |
| | | **From here to `attack`: `rules swing` alone** |
| `swings <1..20>` | 1 | for one payment (2 until run66) |
| `wait <seconds>` | 3 | for the next swing, then it is used up |
| `pay swing\|hit` | swing | what counts and is paid |
| `price <energy>` | 279 | once |
| `cool on\|off` | on | overheat at the end |
| `cool_wait <seconds>` | 1.5 | before it cools |
| `attack ours\|game` | ours | see above |
| `mount forearm\|hand` | forearm | along the forearm, or along the barrel as the parked beam |
| `kind <2000..2009> swing\|game` | 2001 swing | this kind of melee weapon is swung, or keeps the game's own attack; one line for each |

All words of [BLADE.md](BLADE.md) work too, over these: `colour 3CDCA0`, `shape flame`, `length 8`, `width 1.1`, `root 1.2 0.5 -0.6` (from the
wrist: ahead, up, right), `swing_from 55`, `swing_sweep 6`, `swing_rest 0.25`, `stab on`, `hits kill`, `damage 5` (5000 AP for a full swing, a choice and not the
game's number), `graze 0.25`, `again 0.2`, `ignite 0`, `slash_hold off`. With `rules swing` also `swing_wait 0.6`, `burn 0`, `drain 0`.

The stab's own words: `stab on|off`, `stab_from 10`, `stab_end 4`, `stab_full 25` (the hand along the blade, the game's metres a second), `stab_reach 1.5` (metres before it counts),
`stab_stray 0.6` (of its way ahead: so much may go aside).

## Which weapon is a sword

Not every left arm holds one; many fly with a gun in each hand. The exe tells melee weapons apart by their number: it holds a list of
20000100, 20010000, 20020000, 20030000, 20040000, 20050000, 20060000, 20080000 and 20090000 (`+0x9A2D01` to `+0x9A2DBD`) [static]. So a number from 2000
to 2009 in front is a melee weapon, and each number is a kind. The type byte `0x17` is one too; `0x0C` and `0x1A`, probably the shields [guess], are not.

| Kind | What it is | A swing? |
|---|---|---|
| 2001 | the pulse blade (20010000) [live] | yes |
| 2000, 2002 to 2006, 2008, 2009 | melee weapons [static]; which is which the exe does not say | not known, so no |

A lance or a pile bunker is thrust, not swung. So for now **every melee weapon but the pulse blade keeps its trigger and the game's own attack**. The word
`weapons` in `rubiconvr_sword_push.txt` writes every one of them with its name into the log; `kind 2005 swing` then makes one a sword, live.

Both arms count. With a sword in each hand the pulled trigger says which one comes out, and while it is out the other trigger does nothing.

## The log

`rules contact`: `the sword is OUT along the left forearm, 100 % of the energy left`; for each contact `L: by CONTACT, 148 m/s into it: HIT enemy ...`; after a burn
`L: OUT of enemy ... after 2.31 s: the burn took 5120 AP`; at its kill `by the BURN, 3.40 s in there`; for one that was too soft `it lay on enemy ... for 1.20 s, at the most 31 m/s into it: 50 are
needed, nothing taken`; `OUT after 12.5 s: no energy left`.

`rules swing`: `blade: the sword is OUT`, `swing 1 of 2 at 88 m/s: took 279.0 energy`, `swing 2 of 2 [...] already paid for`, `OUT after 3.1 s: used up`, `its
weapon is overheated, 5.0 s to cool`, `cool again after 5.1 s`. With `attack game` also how long after the swing the game's own cut came.

## In the code

`src/blade/Sword.h` (words, both presets, the rule of `rules swing`, the overheating; pure), `Upkeep.h` (what being out costs; pure), `ForceOf` and `HitBook::Touch` in
`BladeSweep.h` with `HitEngine::StepContact` (contacts and the burn; pure), `src/blade/BladeFile.h` (which file all parts read), `SwordRule` in
`src/blade/Blade.cpp` (live), `WeaponModule::Overheat` in `src/bridge/AmmoObjects.h`, `ChargeEnergy` in `src/blade/BladeEnergy.cpp`,
`ForearmMount` in `src/blade/BladeFlow.h`. Self-tests: `blade_contact_selftest`, and for `rules swing` `game_sword_selftest`; the shape is in `blade_draw_selftest`. The picture costs at
most 0.43 ms of the GPU for both eyes at 2944x3216 (RX 9070 XT, without the game).

**For other parts:** `blade::Latest` gives the sword as it gave the blade. `swings` counts up when a swing is recognised. New: `Off::Used`, and
with the sword `swing` stays 0 until its stroke is counted. With `rules contact` a hit may come without a swing: `hits::Seen` and `hits::Killed` then say `contact`, and `way`, how the
blade went through the enemy (the plane of the cut is that of the blade and this way: `PlaneOfWay` in `src/wreck/DeathWatch.h`). `Blade::burns`: it burns in an enemy now.

## To test in the headset: `rules contact`

In the test hangar, with nothing about the rules in `rubiconvr_sword.txt`. The enemy there has 11250 AP.

1. **The viewer's case.** Fifty metres off, pull the left trigger, lay your arm beside your AC with the blade ahead or aside, keep it still, and boost past the enemy so that the
   blade goes through it. Its AP must drop once, by about 2000; with the assault boost by about 3000. No lunge, no overheating.
2. The same on foot: sparks, no damage.
3. Stand beside it and lay the blade on. Nothing. Push it in slowly. Nothing.
4. Stab it, and leave the blade in. The AP must run down evenly, for as long as it is in; pulled out, it must stop at once. Hold it in to the end: slow motion, and it comes apart.
5. Swing at it as fast as you can, five times. Every real swing must hit and carry you. No waiting anywhere.
6. Pull, and just hold the sword out: the energy must be gone after some twelve seconds, and the sword with it. Pull at once: a click. Pull again two seconds later: it is there.
7. Fight as you would: draw, cut, put it away. Does the energy get in your way? `drain 0.05` is kinder, `drain 0.12` harsher.
8. `rules swing` in the file, no restart: the sword as it was until now. `rules contact`: the new one again.

## To test in the headset: `rules swing`

1. `rubiconvr_vrik.txt` with `arms on`, `rules swing` in `rubiconvr_sword.txt`, a pulse blade on the left arm. Start a mission or the training.
2. Pull the left trigger. A green sword comes out along your forearm. Look whether it sits where the game's sits (`root`, `length`, `width`).
3. Wait ten seconds, pull again. It goes, and neither energy nor heat has moved.
4. Pull, then swing once through the air. The energy drops by a tenth, once. The sword stays.
5. Swing again. The sword goes, the weapon shows its overheating. Pull at once: only a click. After five seconds it comes out again.
6. Pull, swing once, wait three seconds. It goes by itself and overheats.
7. Pull next to an enemy and swing through it twice. Both swings must land when you touch it.
8. Turn, boost and wave about with the sword out. Nothing may be paid (else raise `swing_from`).
9. Write `attack game` into the file, no restart, and do step 7 again: compare the feel, and the arm.
