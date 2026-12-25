# The game's sword in your hand

The owner, 2026-12-22: "that green sword that already comes out of above the wrist should just toggle, and then you should be
able to do 2 swings the same way that the game does it for you, but we just make it physical." And: "The sword attack cooldown
shouldn't engage until I swing, so that the toggle just turns on, and if I want I can cancel it and turn it off if I see it's
not a good opportunity. [...] And then you just swing into the enemy, and that's how the attack happens."

**Status: built and self-tested. Nothing of it has been seen in the running game yet.** Facts about the game are marked **[live]**
(measured in the owner's runs 64 and 65), **[static]** (read in the exe on disk) or **[guess]**. armoredcore6.exe 1.9.0.0, the pulse
blade (weapon 20010000).

## How it plays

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

- **A swing** is the player's arm, not the AC's: the tip at 55 m/s or more over 6 m. Hands at rest reached 28 m/s in run65. Drawing back and the cut
  after it are one swing: the sword waits 0.6 s for the cut before it goes (`swing_wait`), also when the controller is lost for a moment. What
  is not counted as a swing cuts nothing and makes no sound, so a sword held out does no damage for free.
- **A stab counts as a swing** (🧪 since 2026-12-25). It is told by the hand, not by the tip, which hardly moves across: the hand goes along the blade
  at 10 m/s or more (1.2 m/s of your own hand) over 1.5 m (18 cm of yours), and at most 31 degrees aside. A full one is 25 m/s, 3 of yours. Drawing back, before and after,
  is nothing. It is paid, pulls you to the enemy, hits and slows the world down as a swing does; it has a sound, a kick in the hand and a picture of its own. One motion is
  one of the two: a thrust that comes round into a cut is a cut. In two minutes of real aiming and reloading no motion of the hand came near one.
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
wrist: ahead, up, right), `swing_from 55`, `swing_sweep 6`, `swing_rest 0.25`, `stab on`, `swing_wait 0.6`, `hits kill`, `damage 5` (5000 AP for a full swing, a choice and not the
game's number), `burn 0`, `again 0.2`, `drain 0`, `ignite 0`, `slash_hold off`.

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

`blade: the sword is OUT`, `swing 1 of 2 at 88 m/s: took 279.0 energy`, `swing 2 of 2 [...] already paid for`, `OUT after 3.1 s: used up`, `its
weapon is overheated, 5.0 s to cool`, `cool again after 5.1 s`. With `attack game` also how long after the swing the game's own cut came.

## In the code

`src/blade/Sword.h` (words, preset, rule, the overheating; pure), `src/blade/BladeFile.h` (which file all parts read), `SwordRule` in
`src/blade/Blade.cpp` (live), `WeaponModule::Overheat` in `src/bridge/AmmoObjects.h`, `ChargeEnergy` in `src/blade/BladeEnergy.cpp`,
`ForearmMount` in `src/blade/BladeFlow.h`. Self-test: `game_sword_selftest`; the shape is in `blade_draw_selftest`. The picture costs at
most 0.43 ms of the GPU for both eyes at 2944x3216 (RX 9070 XT, without the game).

**For other parts:** `blade::Latest` gives the sword as it gave the blade. `swings` counts up when a swing is recognised. New: `Off::Used`, and
with the sword `swing` stays 0 until its stroke is counted.

## To test in the headset

1. `rubiconvr_vrik.txt` with `arms on`, an empty `rubiconvr_sword.txt`, a pulse blade on the left arm. Start a mission or the training.
2. Pull the left trigger. A green sword comes out along your forearm. Look whether it sits where the game's sits (`root`, `length`, `width`).
3. Wait ten seconds, pull again. It goes, and neither energy nor heat has moved.
4. Pull, then swing once through the air. The energy drops by a tenth, once. The sword stays.
5. Swing again. The sword goes, the weapon shows its overheating. Pull at once: only a click. After five seconds it comes out again.
6. Pull, swing once, wait three seconds. It goes by itself and overheats.
7. Pull next to an enemy and swing through it twice. Both swings must land when you touch it.
8. Turn, boost and wave about with the sword out. Nothing may be paid (else raise `swing_from`).
9. Write `attack game` into the file, no restart, and do step 7 again: compare the feel, and the arm.
