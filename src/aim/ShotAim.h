#pragma once

// Where the shots go (docs/SHOT-AIM.md): the arm weapons' where the hands' guns point; the shoulders' where the
// reticle is seen, the lock staying the game's (docs/SHOULDER-AIM.md). Behind rubiconvr_aim.txt next to the game's exe (aim/AimConfig.h lists the words),
// re-read live; no file: nothing but the look for it.
//   probe      read-only: one "aim: shot" line per shot, a summary every 5 s
//   aim slots  writes the asked slots' shot matrix in the player's shoot module (aim/AimSlots.h)
//   shoulder reticle  the same for both shoulders, from the reticle (aim/ReticleRay.h)
//
// One thread of ours, never the game's nor the camera watcher's. Every access goes through the game bridge,
// checked by vtable and owner just before. Writes only while the head camera is at the AC's eyes in play
// (camwrite::AcEyesOn); what was written is put back when the word goes, the gate shuts, the ray stops or the
// player changes.

namespace rv::shots {

// From the loader's thread after bridge::Start and camwrite::Start.
void Start();

}  // namespace rv::shots
