#pragma once
// Manual reloads, the game's side (docs/RELOAD.md): what the two ARM weapons have in their magazines, and their reload
// held open until the player's magazine is in. The shoulder weapons are read by the probe only, never written.
//   rubiconvr_reload.txt         there: both arms are held, unless it says `hold off` or `sim`: reload/AmmoConfig.h has the words
//   rubiconvr_reload_probe.txt   there: the read-only probe, all four slots in the log
//
// One thread of ours reads and writes, through the bridge only (bridge/AmmoObjects.h), some 250 times a second while a
// word is on or somebody asks; otherwise it looks at the two files four times a second.
//
// It lets go, and the game finishes the reload by itself within a second, when: nobody has loaded the weapon for `loads_itself`
// seconds (15), the hold is switched off or its file
// is gone, the hands' flow has not come for a quarter second, no hand is tracked or the weapon's magazine
// well not found for 2 s, the head camera is not at the AC's eyes in play (menu, scene, garage, loading), the game is
// paused or closing, the AC or the weapon is another, a check fails, or the thread stops.
#include "reload/Reload.h"
#include "reload/ReloadTypes.h"

namespace rv::weaponammo {

// Where an arm's magazine well is (reload::Parts::well).
using Well = bool (*)(reload::Arm arm, const reload::Carrier& ac, reload::Place* out);
using Listener = void (*)(const reload::Flow& flow, const reload::Ammo* ammo);

// Once, at the mod's start, after the bridge: the thread, and the hands' other parts (reload::Use): the ammunition, the
// events (Seated ends a held reload, a magazine thrown out on purpose starts one early) and `well`. Without a well a
// magazine can never be put in, so nothing is held but by `hold test`. `also`: who else hears every event (the picture).
void Start(Well well, Listener also);

// Any thread, no lock: the arm's weapon as last read (4 ms old or so). False: not read in the last quarter second, or
// nobody asked before (asking starts the reading).
bool Latest(reload::Arm arm, reload::Ammo* out);

// Whether this arm's reload waits for a magazine now.
bool Waits(reload::Arm arm);

}  // namespace rv::weaponammo
