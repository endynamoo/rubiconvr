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
