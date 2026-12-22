# The energy blade

The owner, 2026-12-22: "the sword we will make a toggle that cost energy over time, super awesome and overpowered, we'll
tune it a little later". What the parts tell each other: `src/blade/BladeTypes.h`.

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
