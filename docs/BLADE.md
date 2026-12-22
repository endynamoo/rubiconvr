# The energy blade

The owner, 2026-12-22: "the sword we will make a toggle that cost energy over time, super awesome and overpowered, we'll
tune it a little later".

A melee weapon in the AC's hand becomes an energy blade: a pull of that hand's trigger lights it, the next puts it out.
While it is lit it costs energy, and swinging it through an enemy cuts. Everything is behind one file next to the game's
exe, `rubiconvr_blade.txt`, re-read four times a second. Without it nothing here runs, and the trigger does the game's own
slash. The parts and what they hand each other: `src/blade/BladeTypes.h`.

## The hand

`src/blade/Blade.cpp` reads and hands on; `BladeFlow.h` decides (pure, `blade_flow_selftest`). One step per camera write,
right after the arms are solved (`body/Vrik.cpp`), so it needs `arms on` in `rubiconvr_vrik.txt`.

### Which weapon

The two arm slots are read as the reloads by hand read them (`bridge/AmmoObjects.h`). A weapon with no magazine, no cooling
and rounds without end (-1) is a melee weapon. [static]: the fields. [guess]: that every melee weapon looks like this and
nothing else does. The game's own type byte (the row's `+0xE6`) is compared with constants all over the exe [static], but
which number is a blade is not known. So each weapon is logged with its type, and if a blade is not recognised, `type N`
takes its number live, or `any` takes whatever is in the arm. The rifle in the other hand is not touched.

Read-only: nothing of the game's is written by this part.

### The trigger

- **Out:** a pull lights it at once, as the trigger goes down.
- **Lit:** a short pull puts it out when it is let go (50 ms after, so a bounce is not a release).
- **Held over 0.4 s** (`slash_hold`): the game gets the trigger from then on: its own slash, with its dash at the target.
  The blade stays lit. How a held trigger is answered is the weapon's business (a charged slash is a [guess]).
- **Any part of ours** can have the game slash: `blade::AskSlash(arm)` (`Blade.h`): a full trigger for 120 ms, then none for
  80 ms at least. Refused (false) while the trigger is not the blade's.

A pull counts only when all of it was seen: up, down and up again, in play, with the controller tracked. A menu, a lost
controller, half a second without a frame, a gun in that arm or a holster in between makes it nobody's, and the trigger must
come up first. A controller that falls asleep with its trigger down reads 0: that is no release either.

The trigger is taken off the VR pad on its way to the game (`BladeInput.h`, called in `InputHooks.cpp`), for both routes;
a real pad's trigger still slashes. What is withheld expires after 150 ms, so it can never stick.

### When it goes out

| `Blade::why` | When | Goes in |
|---|---|---|
| `Toggle` | a short pull | 0.2 s |
| `NoEnergy` | the energy part says no; a pull without energy does not light it | 0.2 s |
| `Stowed` | its weapon is not in the hand (`Parts::inHand`) | 0.2 s, on the way to the hip |
| `NotInPlay` | menu, garage, loading, scene, death: at once. The controller or the headset gone for 1.5 s | |
| `NoBlade` | the arm's weapon is no blade any more, or it cannot be read for 0.25 s | at once |

A pause leaves it as it was and costs nothing. It never lights by itself: not when the energy comes back, not when the
weapon is drawn again.

### The line and what it swept

From the weapon bone as posed this frame (what the picture shows), along the barrel's axis [guess: which way a melee
weapon's blade comes out is not known; `axis`, `root` and `length` are there to find it], `length` x `lit` metres, through
the AC's own matrix into the world.

`rootBefore` and `tipBefore` are the last frame's, `dt` the time between: at 229 m/s the AC travels 2.5 m in a frame at 90,
and the quad has all of it. A missed frame makes it two frames wide, without a hole. `dt` is 0, and before equals now, when
nothing was swept: the blade was not out, over 0.1 s without a frame, the AC was put somewhere else, or its place could
not be read this once (the next quad then covers both).

### The swing

The tip's speed is taken in the player's own frame (the view's base, from the eyes), with the full length. So the AC's
travel, its turns, the stick's turn and the blade's own coming out are no swing. A stroke starts at 30 m/s of the tip,
counts once after 3 m, and ends when the tip slows under 14 m/s or turns back; `Blade::swing` is 1 at 120 m/s. Genkō's
numbers, which the owner tuned (3 m/s, 1.2 m/s), times ten: 8.19 for the AC's arm, the rest for the longer blade. The arms
turn at most 900 degrees a second (`joint_speed`), about 160 m/s at the tip.

A hand that moves faster than 15 m/s or turns faster than 45 rad/s in the room is the tracking finding it again, not an
arm: no swing for 0.3 s, while the AC's arm goes there. The same after a recentre.

### The words

| Words | |
|---|---|
| `on`, `off` | the file alone means on |
| `sim` | no energy is taken and nothing is hit: the hand, the picture and the log |
| `always` | lit as long as the weapon is in the hand, for judging the picture |
| `any`, `type N`, `arm left` / `right` / `either` | which weapon is a blade: any at all; one more type; only this arm's |
| `drain 0.06`, `ignite 0.03` | of the whole energy: each second while lit; once at each lighting |
| `length 9`, `width 0.35`, `damage 4` | metres, metres, times the weapon's own slash |
| `axis barrel` | or `up`, `down`, `left`, `right`, `back`, or three numbers: ahead, up, right |
| `root 0 0 0` | where it leaves the weapon, metres from the weapon bone: ahead, up, right (or only ahead) |
| `out_time 0.12`, `in_time 0.2` | seconds |
| `slash_hold 0.4` | seconds; `off`: a hold never reaches the game |
| `press 0.55`, `release 0.35` | the trigger's marks |
| `swing_from 30`, `swing_end 14`, `swing_full 120`, `swing_sweep 3` | m/s, m/s, m/s, metres |
| `hand_most 15`, `lost 1.5` | the player's hand, m/s; seconds without the controller |
| `log off` | without the line a second |

A word this part does not know is named in the log as another part's.

### For the other parts

- `blade::Latest(&b)`: the newest `Blade`, any thread, lock-free; false when it is over 0.25 s old (off, no arms, a pause).
  `blade::LatestTuning(&t)`: the numbers in force.
- `blade::Use(Parts)`, once, before `blade::Start`: `energy`, `hits`, `draw`, `event` (Lit, WentOut, NoPower, Swung, Hit) and
  `inHand`, called one at a time, once per camera write; and `cost`, called at each change of `drain` and `ignite`.
  `Blade.h` says what each is for.
- `Blade::arm` is the arm slot the blade is in. `Blade::frame` is the frame its line is of: the one before when the arm or the
  AC's place could not be read this once.
- While the blade is out, `tipSpeed` and `swing` are 0.

### The live test

1. `rubiconvr_blade.txt` with `sim`, `arms on` in `rubiconvr_vrik.txt`, a melee weapon in the left arm, a gun in the right.
   The log: `blade: the left arm's weapon is ... (type N, magazine 0, rounds -1, cooling 0.00): a MELEE weapon; its trigger
   switches the blade`, and the right one `its trigger is the game's`. If the left one is not a MELEE weapon: add `type N` with
   the number logged.
2. Pull the left trigger five times, a second apart. `blade: LIT` and `blade: OUT after ... switched off` in turn, no slash, no
   dash. The right gun still fires.
3. Hold the trigger for a second: the game's own slash, and no OUT.
4. `always`, with the picture part: does the beam start at the weapon and point the right way? Else `axis up` (and the
   others), then `root`, live.
5. Swing slowly, then hard; walk, boost, turn with the stick holding still. The line a second: `tip up to N m/s, swing up to
   N, N swings`. Standing still, boosting and turning: under 5 m/s and no new swings. A hard cut: over 100.
6. Open the menu with the trigger held, let it go there, come back: no switch.
