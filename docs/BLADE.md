# The energy blade

**Parked since 2026-12-22:** the owner wants the game's own green sword, not a second one beside it. The same parts now carry
that one by its own rules, behind `rubiconvr_sword.txt`: [GAME-SWORD.md](GAME-SWORD.md). While that file is there it is read instead
of `rubiconvr_blade.txt`; without it everything below works as before. Since 2026-12-26 that sword cuts by how fast it meets an enemy, burns while it is in, and
costs energy by the clock (`rules contact`): the energy below is taken in just this way, and the hits are written in just this way.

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

The two arm slots are read as the reloads by hand read them (`bridge/AmmoObjects.h`). The game's own type byte (the row's
`+0xE6`) tells a blade: the pulse blade on the test AC's left arm is `0x17` [live, run64: 1 round of 1, and it cools]; the
rifle is `0x11`, the shoulder weapons `0x15`. So does its number, by the exe's own list of melee weapons
([GAME-SWORD.md](GAME-SWORD.md), "Which weapon is a sword"). Each weapon is logged with its type, and if a blade is not
recognised, `type N` takes its number live, or `any` takes whatever is in the arm. The rifle in the other hand is not touched.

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
| `swing_rest 0`, `swing_most 0.9`, `swing_wait 0` | seconds: a stroke so soon after a swing is part of it; so long at most; after the sword's last one |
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
## The hits

A swing of the lit blade through an enemy takes its AP, more the harder and the deeper the cut. The blade is swept against
the enemies near in our own code, and the AP is written the way the game's own code writes it. The game's own hit effect,
sound and stagger do not come with it (see "The three ways").

**Status: built and tested over fake memory (`blade_sweep_selftest`). Nothing here has been seen in the running game yet.**
Every fact is [static], our own read of `armoredcore6.exe` 1.9.0.0 on disk, unless it says otherwise.

### The three ways

| | A. A bullet | B. The game's own slash, its volume put on our blade | C. The AP itself (built) |
|---|---|---|---|
| How | the slash's shot or a gun's bullet is sent where the blade is | the slash runs; its damage volume takes its place from us | sweep our blade, write the AP |
| Evidence | the shot matrix works for guns [live]; the slash's damage is no bullet: it is a volume of the damage manager. A bullet of our own needs a call into the exe | the volume is started by an event in the attack's animation (`+0x7758F0`, `+0x775BA0`, `+0x77DCE0` → `+0x86C480` → `+0x9A5920`). Each frame it is put on two points of the AC's real pose (`+0x99F060` → `+0x9A0D50`), or, with bit 4 of its `+0x274`, stays at the matrix in its `+0x2B0`. Its radius is `+0xE8`, its length `+0xEC`, its time left `+0x2A0`; 0x400 places of 0x3510 bytes at [manager `+0x10`] | the game stores AP as a plain int (`+0x82C6A0`), and its kill is that int at 0 and one bit (`+0x739670`) |
| What it feels like | a shot, not a cut; costs a round | the real hit: spark, sound, stagger, the weapon's own numbers. But only while the slash runs, with its dash and its cooldown, not a toggle | any swing cuts, as often as you like; the AP bar drops, the enemy does not flinch |
| Effort | large, and still not a blade | middle: find the volume by its owner, write bit and matrix each frame | done |
| Risk | bullets of other owners, rounds | [guess] what else reads bit 4; writes into a pool that is used again at once | small: one int, checked just before |
| Verdict | not this way | next, for the effects: holding the trigger already gives the game's slash | the first version |

What starts B's volume cannot be reached by data alone: no queue of attacks or of damage was found that could be filled. The
game's hit (`+0x86EAB0`, `+0x878AB0`) is one call from start to end.

**Stagger.** The gauge is a module of its own ([modules `+0x40`]: `+0x10` left, `+0x14` the most; that it is the bar on the
HUD is a [guess], the probe will show it). The game's plain drain (`+0x8F2740`) also sets a pause before it fills again, and
that number only comes from a call; the break itself happens only inside the game's hit (`+0x8F2C90`). So it is read and
logged, not written.

### What is read, and what is checked

| | Where |
|---|---|
| all characters | WorldChrMan `+0xA558` how many sets, `+0xA568` the table of them (0x18 bytes each); a set: `+0x10` how many places, `+0x18` them (0x10 bytes each) |
| a character's handle, side, AP | `+0x08`; `+0xA0`, or for a while another (list at `+0x4100`, kind 0x24); [[`+0x320`] `+0x00`] `+0x278` now, `+0x27C` most |
| its place and size | the physics module [[`+0x320`] `+0x68`]: `+0x60` at the feet, height `+0x56C`, radius `+0x570` |
| who is whose enemy | the game's table at `+0x4CB31C0`, 34 by 34: ours to theirs, by the same rule object as host to enemy |

The size is the capsule it walks with. For very large enemies the body reaches beyond it [guess]; the blade's `reach` helps.

An enemy is only written when, just before the write, all of this holds: its class table is in the exe's read-only data; the
data module is of its known class and points back at it, the physics module too; the handle is still the same; it is an enemy
by the game's table; it is wholly loaded, alive and not dying; and nothing the game itself asks says "cannot be hurt" (No
Damage, No HP loss, invincible in its move, held by the mission). What cannot be read counts as "no". One that cannot die (a
mission's flag, a special effect, one that gets up again) keeps 1 AP, and the game's floors for a boss's phase hold.

The kill: the last attacker (`+0x310`) becomes the pilot's AC, AP 0, and bit 0 of `+0x366`, "is to die". The character's own
next frame starts its death (`+0x746B30`, each frame from `+0x747B70`), as after the game's own kill.

Known limits: if the game changes the same AP within the same few instructions, its change is lost once. An enemy that gets
up again does so from the game's own hit, not from ours.

### How a swing counts

- The sweep goes from our own last look to this one, in the enemy's own frame, so a boost at 200 m/s or a missed frame leaves
  no gap. A jump (over 500 m/s, a turn over 120° in one frame, over 150 ms between two looks) sweeps nothing.
- One hit for each enemy and swing. While the cut goes on and gets deeper, the rest is added: never more than one full hit.
- A cut is worth 25 % (a slow graze) to 100 % (a full swing through the middle) of `slash` times `damage`: 4000 AP. The
  weapon's own number is not read: `slash` 1000 is a choice.
- A lit blade held still in an enemy burns 5 % of that a second.

### The words

In `rubiconvr_blade.txt`, with the other parts':

| Words | |
|---|---|
| `hits log` | the default: the log says what it would have hit and for how much; nothing is written |
| `hits on` | takes the AP, and leaves the last point |
| `hits kill` | and kills |
| `hits off` | |
| `enemies` | the probe, read-only: the AP of the AC and of each near enemy once a second and at each change |
| `slash 1000`, `damage 4` | AP of the weapon's own slash (a choice); times that for a full hit |
| `graze 0.25`, `burn 0.05` | of a full hit: the lightest cut; a still blade, a second |
| `again 0.3` | seconds before a new swing hits the same enemy again |
| `width 0.35`, `reach 0.5` | metres: the beam's width; what is added all round it |
| `size 3.5 10` | metres: radius and height of an enemy whose own is not read |
| `range 400` | metres: enemies further off are left alone |
| `sim` | as `hits log`, whatever `hits` says |

It cuts only while the head camera is at the AC's eyes in play (no menu, garage, scene or loading).

### For the other parts

`hits::Start()` runs from the loader. The hand gives each blade once per camera write:
`hits::Give(arm, blade)`, which never waits and returns how many hits there were so far. `hits::Latest(arm, &seen)` has the
newest one for the sound, the picture and the buzz: where on the beam, how much of a full hit, whether it killed.

### The live test

1. `enemies` alone, in the AC test. `blade: enemies: N characters listed, the player's own among them, ... 1 of them the
   player's enemies in range; sides read`. `blade: the player: AP A of B` is what the HUD says. Shoot the enemy once: `blade: AP
   of enemy ...: 9000 -> 8650 (-350)`, and its bar agrees. Watch `stagger` against its stagger bar.
2. Add `hits log` and swing the lit blade through it. `blade: L: would have hit enemy ... AP 9000 -> 5600 (-3400); cut, 85 % of a
   full hit`. One line a swing; swinging beside it says nothing. Hits that should not be: `reach 0`; misses: `reach 1.5`.
3. `hits on`: the bar drops by what the log says (`HIT`), and stops at the last point.
4. `hits kill`: `KILLED`, and it blows up as it does from a gun. The test or the mission must go on as usual.
5. Then a mission with allies and one with a boss: allies keep their AP, a boss's phases still change.

Stop and send the log if the AP does not match the HUD, an ally is named, or an enemy at 0 AP stays standing.
## The picture

A white-hot beam out of the AC's weapon with a coloured glow, a trail when it is swung and a flash when it comes on, drawn
into both eyes. `src/blade/BladeDraw.cpp` carries values between the threads, `BladeStory.h` decides which blade belongs into
which picture, `BladeMesh.h` and `BladeShaders.h` are the light, `BladePass.cpp` is the Direct3D pass.

**Status: built. The self-test (`blade_draw_selftest`) passes, on the software graphics card. Nothing of it has been seen in
the game yet.**

### Where it is drawn

Where the reload's magazines are (`docs/RELOAD.md`): into each finished eye image at Present, before it is copied to the
headset, with the camera that image was drawn with. Both eyes get it or neither.

- **The right frame.** At 200 m/s the AC moves about 2 m between two frames, so the newest blade would stand up to 3.7 m
  beside the weapon. Each blade is kept in the AC's own space under its game frame, and put into the world with the AC of the
  frame the picture was drawn from. The self-test: under 0.1 mm off. A missed frame is bridged by the camera's travel (4 cm
  off, instead of 1.8 m); after more than three missed frames nothing is drawn.
- **Hidden by what is in front.** By the scene's own depth, found as for the magazines. Whether that depth still holds the
  scene when the frame ends is a [guess] until it is seen live. Where none is found, or with `behind arms`, rounded sticks
  along the AC's upper arms and forearms hide it (their thickness, 0.60 and 0.55 m, is a [guess]).
- **Without a depth** the blade is over everything else: an enemy or a wall in front of it does not cover it, nor do the AC's
  hull, the weapon and the hand. The worst is at the root: the beam's round end shows on top of the weapon instead of coming
  out of it. The sticks take the glow off the forearm, and nothing more. `blade_5_depth_arms_nothing.png` shows all three.

### The light

The glow is the exact sum of the light of a line along each pixel's ray, so it is right from the side, along its length and from
inside. It is added in linear light and laid over the picture as `1 - (1 - picture)(1 - ours)`: nothing gets darker, nothing
is cut off hard at white. A fixed pattern finer than one step of the display keeps the faint glow from showing rings.
The light wavers by 5 % along the blade; its place never does.

**It never comes to your eyes.** The sword's glow reaches 3 m, and in the wind-up over the shoulder the sword passes 1 to 2 m beside the head.
The eye then stood in the glow, so the whole view was green, and dark at once when the beam went behind the eye: a flash over everything, twice in
a swing (run81). Now the glow ends half the way to the eyes and the core at three tenths of it, by one number for both eyes. From 6.4 m on nothing
is changed.

**In the ground, or half behind something** (2026-12-25): the glow comes from what is *seen* of the blade. Each of 64 places along it is held against the scene at its own pixel, and
the first and the last seen part shine on all around them, the ground before the place it goes in too. Until then a pixel asked only whether the blade's nearest point was hidden, and a
tip in the ground stood in a hard dark disc. `blade_draw_selftest` swings the sword past the head at 0.1, 0.9, 1.6 and 2.6 m and fails if there is a veil.

### When the light is gone for a moment

A light that goes out for a picture or a few is a flash as well. Each one is counted with its reason, every 5 s, and only when there was one:
`blade: the picture: the light was gone for a moment 2 time(s), 24 picture(s) at the longest: ...`. What was behind them in runs 79 and 81:

| | Seen | In the headset too? | Now |
|---|---|---|---|
| The glow over the whole view | run81, 20:18:46, 20:20:31, 20:21:59 | yes, both eyes | it ends before the eyes |
| The arms kept their last answer, and nobody told the pictures | run81, 20:22:00, 24 pictures | yes, both eyes | they are told in every frame; the limit that made the arms wait (a bone's scale of 1.10; the game goes to 1.11) is 1.20 |
| A frame without a pair of ours (`native: ... skipped`) | run79, 19:19:15 to 17, one picture in ten to five | no: the headset keeps the pair before; the game's window, and a recording of it, show the game's own picture | as it was; run81 had none |

### The trail

A ribbon through the last 12 frames at most, gone after 0.12 s, brighter with `Blade::swing`. It is kept **against the AC's
body**, not the world: in the world a boost at 200 m/s would pull it out over 20 m behind the AC and say nothing of the swing.
So an arm at rest leaves none, however fast the AC goes.

### What it costs

Measured on a Radeon RX 9070 XT, the pass alone, without the game; GPU milliseconds for both eyes together:

| An eye | held ahead | swinging, with its trail | two swinging | across the face |
|---|---|---|---|---|
| 2082x1440 | 0.023 | 0.052 | 0.096 | 0.125 |
| 2560x1440 | 0.026 | 0.061 | 0.118 | 0.149 |
| 2944x3216 | 0.056 | 0.149 | 0.308 | 0.379 |

The goal was 0.15. Two blades at once, or one right across the face, are over it at the largest size.

### The words

In `rubiconvr_blade.txt`, beside the other parts' words; each part passes over the others'.

| Words | |
|---|---|
| `colour 2F9BFF` | the glow's colour, RRGGBB |
| `core 1`, `glow 1` | how bright, 0 to 4 |
| `width 0.35` | metres, 0.02 to 3 (the hand's part reads it too) |
| `flicker 0.05` | how much the light wavers, 0 to 0.5 |
| `trail on` / `off` | |
| `test`, `test swing`, `test off` | a blade ahead of the seat, still or slashing, with no weapon, arms or other part |
| `behind depth` / `arms` / `nothing` | what hides it |
| `lag N` | -3 to 3: the AC of N game frames later, to find a frame that does not match |
| `off` | the file is there, nothing is drawn |

### The live test

1. `rubiconvr_blade.txt` with only `test`, native stereo on, in a mission. A blue blade stands ahead, a little left of the
   middle. One blade, not two; the same when either eye is closed; no flicker; it stays there as the head moves. The log:
   `blade: it can be drawn`, then every 5 s `blade: the picture, ... eyes drawn`, with `hidden by the scene's depth`,
   `ONE EYE ONLY 0` and the GPU's time.
2. Walk up to a wall until the blade is in it: the wall should hide it. If it has holes, or is hidden by nothing: try
   `behind arms` and say which was better.
3. `test swing`: the slashes leave a trail that is gone at once; every 8 s it goes in and comes out with a flash.
4. Without `test`, with the hand's part: lit, does it start on the weapon? Boost and turn hard: it must not leave the weapon.
   If it runs ahead or behind: `lag 1`, then `lag -1`.

## Sound and feel

Status: built 2026-12-22, self-tests pass, **untested in the headset** (🧪), and nobody has listened to it in the game yet.
Code: `src/blade/BladeSynth.h` (the single sounds), `BladeVoice.h` (the hum), `BladeWatch.h` (what happened), `BladeFeel.h`
(vibrations), `BladeSource.h` and `BladeSound.cpp` (the part as the player runs it); `src/sound/` (the player, shared).
Self-tests: `carry_sound_selftest`, `sound_player_selftest`. To listen without the game:
`carry_sound_selftest --preview <folder>` writes 38 WAV files and a page with players (not in the repository).

### What is heard

Everything is computed, no recording, nothing of the game's. The single sounds are made at the start, three takes each.

| When | What it is |
|---|---|
| it lights (`on`) | a hard electric crack into a rising roar, 1.3 s; the hum climbs with `lit` underneath |
| it is lit | the hum: two voices a hair apart that beat, a fifth and an octave over them; 62 Hz at rest |
| it swings (`swing`, `tipSpeed`) | the hum opens and rises to about 110 Hz, and noise tears over it, by speed, either way; 11 to 12 dB louder than at rest |
| a stroke counts (`swings`) | the air torn open, once |
| it hits (`hits`) | a thump, a hissing cut, sparks; louder and deeper the harder the swing. Several hits between two looks are one |
| it is held in something | hits one after another with hardly a swing: a frying burn, not a cut each time |
| under 15 % energy | the hum drops out for moments, more often the less there is |
| it goes out | the roar falls with a fizz; lower when the energy ran out; nothing when it was a menu |
| no energy to light it | a dry click |

**No seam.** The hum is not a loop: its oscillators run on while the blade is lit, so there is no loop point to click. Every
value that comes in glides to the samples over about 10 ms.

**Where.** The hand's sounds are at the hand, the hum, the swing and the hit on the beam: the controller's ray, as long as the
beam is out, heard where it is nearest to the head. Coming nearer bends it up, going away down, an eighth at most. All of
it in the player's own metres: how fast the AC flies does not matter. Without a tracked hand: at the hand's side.

**Stale.** A Blade older than 0.25 s, a menu, a pause, the garage: silent within 30 ms, and what is counted meanwhile is
not played afterwards.

### What the hand feels

`BladeFeel.h`: lighting, a hit (a full kick of 95 ms, then less), going out and the refusal have patterns timed with their
sounds. While it is lit a light hum runs in the hand (0.055 of full at rest, up to about 0.35 in a full swing, more while it
burns). A new vibration ends the one running in a hand, so the hum waits while a pattern has it, a reload's too.

### The words

In `rubiconvr_blade.txt`, read once a second; without the file there is no sound of the blade:

| Word | |
|---|---|
| `sound on` / `off` | on with the file; off leaves the vibrations |
| `volume 0..2` | all of it (1) |
| `volume_hum`, `volume_swing`, `volume_hit`, `volume_power` | 0..2 each (1); power: lighting, going out, the click |
| `haptics 0..2` | the vibrations (1): a kick as a swing counts, a rumble in both hands that grows while it carries you, two thumps at a hit, longer at a kill |
| `haptics_boost 0..2` | the low rumble of the assault boost (1; 0: none). It needs `rubiconvr_boost_steer.txt`, which sees the boost |

### The one stream

`src/sound/Player.cpp` has one thread and one WASAPI stream (shared mode, 48 kHz, 20 ms) for every sound of the mod. The
reload, the holsters and the blade are its sources: each reads its own file, makes its sounds (one at a time, at the lowest
priority, never while something plays) and adds its samples; a limiter that looks 1.5 ms ahead keeps the sum under -3 dBFS.
It asks `carry::Latest` and `blade::Latest` a hundred times a second; nothing is called from the game's threads. Silent for
0.4 s, the stream stops. The stream belongs to the game's session in Windows' volume mixer, so the game's mute mutes it
too; the log says so (`sound: MUTED`) and nothing changes the mixer.

### For the main session

- `Parts::event` of `blade/Blade.h` should be, or call, `bladesound::Tell`: only its NoPower is used. The Blade itself does not
  show a second refusal in a row, so without it only the first one clicks.
- Everything else joins itself: the sources include `blade/Blade.h`, `carry/Carry.h` and `xr/HandTouch.h` when they are there.

### The live test

1. `rubiconvr_blade.txt` in place. The log: `blade sound: on, volume 1.00 ...`, `blade sound: its 15 sounds are made`, `sound:
   the default output is open`. If `sound: MUTED` follows, unmute the game in Windows' volume mixer.
2. Light it: the crack, the roar, then the hum at that hand; the log: `blade sound: the first one plays`. Turn the head: the
   hum stays with the hand.
3. Hold it still for half a minute. Is the hum tiring, or lost under the game? `volume_hum`.
4. Swing slowly, then hard, both ways, and once past the face.
5. Cut something; hold the blade in it.
6. Let the energy run down: it stutters, goes out; light it at once: a click.
7. Open the menu with it lit: silent. Back: the hum, no lighting sound.
