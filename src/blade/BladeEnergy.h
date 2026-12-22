#pragma once

// The energy of the blade (docs/BLADE.md "The energy"): while it is on it takes its share of the AC's own energy, the one
// boosting uses, as a cost of the game's own frame; at zero it goes out, and the recharge delay and the empty generator are
// the game's. The cost, one payment a frame: blade/EnergyDrain.h; the game's fields: bridge/EnergyObjects.h.
//
// The probe (read-only): rubiconvr_energy_probe.txt next to the game's exe, read live: `energy probe:` lines.

namespace rv::blade {

// Once per step of the blade, from the one place that steps it (never from two threads; a second caller at the same moment
// takes nothing). `dt`: seconds since the last step. `on`: lit, or to be lit now. *share: 0..1 of the energy left, -1 when
// it is not read. True: the energy carries it. False: none left, or too little to light it.
// Not read, the bridge's energy write off, or not in play: true, and nothing is taken.
bool TakeEnergy(float dt, bool on, float* share);

// The sword's price (docs/GAME-SWORD.md): `amount` units of energy, once, the way the game takes its own costs, and never
// more than is left. Returns what was taken; 0 with *why (a fixed text) when nothing was. Any thread; no wait, no log.
float ChargeEnergy(float amount, const char** why);

// What it costs from now on (Tuning's drainShare and igniteShare; those are the values without this call).
void SetEnergyCost(float drainShare, float igniteShare);

// From the loader, after the bridge: the probe's switch file and the log lines, on a thread of their own.
void StartEnergy();

}  // namespace rv::blade
