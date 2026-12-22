# The energy blade

The owner, 2026-12-22: "the sword we will make a toggle that cost energy over time, super awesome and overpowered, we'll
tune it a little later". What the parts tell each other: `src/blade/BladeTypes.h`.

## The energy

While the blade is lit it takes its share of the AC's own energy, the one boosting uses: `drainShare` (6 % of the whole) a
second and `igniteShare` (3 %) once as it lights. It is read on the game's own gauge. At zero it goes out.

**Status: built, and tested against a stand-in that plays the rules below (`blade_energy_selftest`). Nothing here has been seen
in the running game yet.** Each fact below is [static], read in the exe on disk, unless it says otherwise.

### Where the energy is (armoredcore6.exe 1.9.0.0)

`[WorldChrMan]` → `+0xA5A0` the player → `+0x320` the module table → **`+0x150` CSEnergyModule** (vtable `+0x3816F48`,
constructor `+0x889CD0`, 0x78 bytes, the character at `+0x08` and again at `+0x18`). Its class name is in the exe, and a debug
print of the game's own (`+0x88BE40`) names the fields: `EN : [%.2f / %.2f]` prints `+0x24` and `+0x20`, `RecoverDelayTime`
prints `+0x30`, then `FrameGenerateValue`, `FrameRecoverValue`, `FrameDrainValue` and `FrameEmptyRecoverValue`. The HUD's reader
(`+0xCFC1C0`) takes the same route and the same numbers. No other field came up as a candidate.

| Offset | What |
|---|---|
| `+0x10` byte | locked: costs are refused, the energy counts as none, until it is full again |
| `+0x11` byte | filled once since it was made |
| `+0x20`, `+0x24` float | the maximum (worked out again each frame), the energy now |
| `+0x30` float | seconds until it recharges; `+0x40` what a cost sets that to, `+0x50` what running empty sets it to |
| `+0x58`, `+0x5C` float | this frame's recharge and gifts |
| `+0x60` float | **this frame's costs, summed** |
| `+0x64` float | given back when an empty generator begins to recharge |
| `+0x68` byte | **a cost was taken this frame, so the delay starts again**; `+0x69`: it starts again anyway |
| `+0x6A` byte | it ran empty, until it recharges |
| `+0x70` bit 0 | endless energy: costs nothing |

### How the game spends it, and so do we

An action's cost (`+0x88C0E0`; all of them come through the switch at `+0x7A3210`, but which of its kinds is the quick boost
is not known) is two plain steps: the byte `+0x68` is set, and the cost is added to `+0x60`. Once a frame `+0x88B550` takes the sum
off the energy, starts the delay again (a frame with a cost gets no recharge), marks the generator empty at zero, and clears
both. The blade does the same two steps (`EnergyModule::Take`, `src/bridge/EnergyObjects.h`), so the delay, the empty state and the
gauge follow from the game's own code. The energy itself is never written, and nothing of the exe is called or changed.

**When:** the frame's start is in `ChrIns_PreBehavior` (`+0x88B770`: the maximum, the delay counting down, the recharge); actions add
their costs; the sum is taken in `ChrIns_PostPhysicsSafe` (`+0x88B730`). A cost added at any time between is taken exactly once.
The game's threads add to the same float, so ours goes in by compare-and-swap: only over the sum that was read, never over a
cost of the game's or its clearing. In the other direction one of our payments could be lost in the few nanoseconds of the
game's own add; the blade then costs a frame less.

**By the clock** (`src/blade/EnergyDrain.h`): what is owed grows with the time gone by and is paid once a game frame. The next
payment waits until the game has taken the last. In a pause it takes none, so one frame's worth waits there and no more; a hitch
counts as a quarter of a second at most. The last payment is what is left and no more, so it lands on zero and the
generator is empty by the game's own rule. An empty or locked generator, or less than the ignition's share, does not light it.

**Different from a boost:** the game multiplies its costs by a rate from the character's effects (`+0x966110`); ours are the plain
share of the maximum.

**When it cannot be read** (another build, a value that makes no sense, not in play), nothing is taken, the share says -1,
and the blade burns for free: the log says why.

### The log and the probe

While it burns, one line a second: `energy: the blade burns it; 71.4 % left; taken 855.0 in all (180.0 since the last line), 412
payments, lit 2 times, 0 refused`; and one at each change (empty, locked, stands still, the blade is out).

`rubiconvr_energy_probe.txt` next to the game's exe (an empty file is enough; read live) only looks. One line a second with every
field, the change a second and the raw words, and a line at each change of 2 % or more in one frame, when the delay begins or
ends, and when it runs empty. Words: `jump <percent>`, `off`, `#` for a note.

### To try, in this order

1. **The probe alone**, in a mission: stand still (the gauge full: `now` equals the maximum), boost (it falls evenly), quick boost
   (one drop and `the recharge delay began`), run it empty (`it ran EMPTY`, the longer delay), let it recharge. The numbers and
   the gauge must agree at each.
2. **Pause** for ten seconds with the probe on: nothing moves. Note `frame` then ([guess]: 0).
3. **The blade**, standing still: full to empty in about 16 s, evenly, then it goes out and the gauge does what it does after
   boosting empty.
4. The blade and boosting together: both count. A pause with the blade lit: the gauge is where it was, less one frame.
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
