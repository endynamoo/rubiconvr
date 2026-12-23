#pragma once
// The reload's sounds in the headset (docs/RELOAD.md "Sound and feel"), each heard at its hand as the head turns: the
// recorded ones out of rubiconvr_sounds.pak (sound/Pack.h), or the set reload/ReloadSynth.h makes.
//   rubiconvr_reload.txt   next to the game's exe; without it nothing here runs. `sound on | off | 0..1 | made`,
//                          `sound_part on | off` (reload/ReloadSoundLogic.h)
//
// The thread and the output are the mod's one player, sound/Player.h, shared with the holsters and the blade.
#include <cstddef>

#include "reload/ReloadFeel.h"
#include "reload/ReloadTypes.h"

namespace rv::reloadsound {

// Once, at the mod's start: a source of the player.
void Start();

// Any thread, the camera's write included: never a wait, no lock, no allocation.
void Play(const reload::Sensed& s);
// Any thread: the vibrations go with the recorded set (reload/ReloadFeel.h SensedOf). False: `sound made`.
bool Recorded();

// For the self-test's --open-output: the output opened, one buffer of silence written and closed, never started.
// What happened into `text`; false when it could not be opened.
bool TryOutput(char* text, size_t size);

}  // namespace rv::reloadsound
