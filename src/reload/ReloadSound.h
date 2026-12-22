#pragma once
// The reload's sounds in the headset (docs/RELOAD.md "Sound and feel"): one for each reload::Event, made at the
// start by reload/ReloadSynth.h and played on Windows' default output, in the game's process.
//   rubiconvr_reload.txt   next to the game's exe; without it nothing here runs. `sound 0..1` is the volume (0.6)
//
// One thread of ours makes the sounds, opens the output and mixes. No output, or one that goes away: quiet, one
// line in the log, tried again every few seconds. Our sound is part of the game's in Windows' volume mixer: muted
// there, ours is silent too, and the log says so (nothing here changes the mixer).
#include <cstddef>

#include "reload/ReloadTypes.h"

namespace rv::reloadsound {

// Once, at the mod's start: the thread that watches the file.
void Start();

// Any thread, the camera's write included: never a wait, no lock, no allocation. `side`: the arm it is heard at
// (reload/ReloadFeel.h HeardAt; a dry fire's own arm). `weapon`: how heavy it sounds (WeightOf).
void Play(reload::Event event, reload::Arm side, const reload::Ammo& weapon);

// For the self-test's --open-output: the output opened, one buffer of silence written and closed, never started.
// What happened into `text`; false when it could not be opened.
bool TryOutput(char* text, size_t size);

}  // namespace rv::reloadsound
