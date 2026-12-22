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
| `haptics 0..2` | the vibrations (1) |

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
