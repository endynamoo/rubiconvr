#pragma once
// The reload's sounds in the headset (docs/RELOAD.md "Sound and feel"): one for each reload::Event, made at the
// start by reload/ReloadSynth.h and heard at its hand as the head turns.
//   rubiconvr_reload.txt   next to the game's exe; without it nothing here runs. `sound 0..1` is the volume (0.6)
//
// The thread and the output are the mod's one player, sound/Player.h, shared with the holsters and the blade.
#include <cstddef>

#include "reload/ReloadFeel.h"
#include "reload/ReloadTypes.h"

namespace rv::reloadsound {

// Once, at the mod's start: a source of the player.
void Start();

// Any thread, the camera's write included: never a wait, no lock, no allocation. `side`: the arm it is heard at
// and `weight` as reload/ReloadFeel.h SensedOf has them.
void Play(reload::Event event, reload::Arm side, reload::Weight weight);
inline void Play(reload::Event event, reload::Arm side, const reload::Ammo& weapon) { Play(event, side, reload::WeightOf(weapon)); }

// For the self-test's --open-output: the output opened, one buffer of silence written and closed, never started.
// What happened into `text`; false when it could not be opened.
bool TryOutput(char* text, size_t size);

}  // namespace rv::reloadsound
