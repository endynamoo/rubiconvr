#pragma once

// Hand aim (docs/HAND-AIM.md): the arm weapons' shots go where the hands' guns point; the shoulders keep the
// game's reticle and lock. Behind rubiconvr_aim.txt next to the game's exe (aim/AimConfig.h lists the words),
// re-read live; no file: nothing but the look for it.
//   probe      read-only: one "aim: shot" line per shot, a summary every 5 s
//   aim slots  writes the arm slots' shot matrix in the player's shoot module (aim/AimSlots.h)
//
// One thread of ours, never the game's nor the camera watcher's. Every access goes through the game bridge,
// checked by vtable and owner just before. Writes only while the head camera is at the AC's eyes in play
// (camwrite::AcEyesOn); what was written is put back when the word goes, the gate shuts, the ray stops or the
// player changes.

namespace rv::aim {

// From the loader's thread after bridge::Start and camwrite::Start.
void Start();

}  // namespace rv::aim
