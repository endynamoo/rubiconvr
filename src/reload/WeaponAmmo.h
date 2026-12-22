#pragma once
// Manual reloads, the game's side (docs/RELOAD.md): what the two ARM weapons have in their magazines, and their reload
// held open until the player's magazine is in. The shoulder weapons are read by the probe only, never written.
//   rubiconvr_reload.txt         `hold on` (off without it): reload/AmmoConfig.h has the words
//   rubiconvr_reload_probe.txt   there: the read-only probe, all four slots in the log
//
// One thread of ours reads and writes, through the bridge only (bridge/AmmoObjects.h), some 250 times a second while a
// word is on or somebody asks; otherwise it looks at the two files four times a second.
//
// It lets go, and the game finishes the reload by itself within a second, when: the hold is switched off or its file
// is gone, no flow has come for some 0.3 s, the head camera is not at the AC's eyes in play (menu, scene, garage,
// loading), the game is paused or closing, the AC or the weapon is another, a check fails, or the thread stops.
#include "reload/ReloadTypes.h"

namespace rv::weaponammo {

// Once, at the mod's start, after the bridge.
void Start();

// Any thread, no lock: the arm's weapon as last read (4 ms old or so). False: not read in the last quarter second, or
// nobody asked before (asking starts the reading).
bool Latest(reload::Arm arm, reload::Ammo* out);

// The hands' flow, one of the two ways. Seated finishes the reload of `eventWeapon`'s weapon; OldOut with a magazine in
// the hand starts one early, when that weapon still has rounds.
//   Use     once, at the start: where the newest flow is read, from this part's own thread (reload::LatestFlow). False
//           from it means the hands are gone.
//   OnFlow  every frame, from one thread, while the hands are live; no lock. Not called for 0.3 s: they are gone.
void Use(bool (*latestFlow)(reload::Flow* out));
void OnFlow(const reload::Flow& flow);

// Whether this arm's reload waits for a magazine now.
bool Waits(reload::Arm arm);

}  // namespace rv::weaponammo
