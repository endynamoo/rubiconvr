#pragma once

// Face-look (docs/FACE-LOOK.md; DESIGN.md M3 "the AC faces where you look"): the headset's yaw (and, as an
// option, its pitch) drive the game's own camera rig, ChrCam's follow camera (its m_camRot), so the AC
// turns and aims where the player looks; the head camera (render/CamWrite.cpp) keeps a yaw base of ours,
// never read back from the rig (no feedback loop).
//
// Behind rubiconvr_face_look.txt next to the game's exe (camwrite/FaceLook.h lists the words): `probe` logs
// which of the rig's floats follow the camera (read-only), `on` writes. No file at the start: nothing is
// started. With it, the file is re-read every 250 ms; deleting it stops everything.
//
// Every access goes through the game bridge (bridge::ChrCam, bridge::FollowCam: vtables checked on every
// call; writes only floats in the follow camera's heap object, never code). Writes only while the head
// camera sits at the AC's eyes in play (its gate: not the garage) and the rig is in its Follow mode (0).
// The log: "face:" lines in rubiconvr.log, one a second while on.

#include <cstdint>

namespace rv::facelook {

// From the loader's thread after bridge::Start and camwrite::Start.
void Start();

// The camera write's watcher saw the game write its camera for Present count `frame` (the rig's update for
// that frame has run). Never blocks; nothing when face-look is not running.
void Kick(uint64_t frame);

// The head camera's yaw base while face-look holds the rig (radians, the game's convention), corrected to
// the head camera's current reference (`refGeneration`, `refYaw`: camwrite's). False otherwise. Lock-free,
// no game memory: called from the camera write's watcher.
bool ViewYaw(uint32_t refGeneration, float refYaw, float* yaw);

}  // namespace rv::facelook
