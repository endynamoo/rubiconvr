#pragma once

// Room scale's runtime (the pure part is RoomScale.h; docs/ROOM-SCALE.md): the switch file, the camera's
// call, the follow handed to the input side, and the log once a second while it is on.
//
// rubiconvr_roomscale.txt next to the game's exe turns it on (off by default; its words in RoomScale.h).
// Read every half second; a change of its text also recentres.
//
// The camera's one call (CamWrite.cpp Compose, inside `if (s.head && g_haveHead)`, the coordinator's to
// add at the merge; see docs/ROOM-SCALE.md "The call site"):
//
//     // --- Room scale --- (src/roomscale/RoomScaleLive.h): the neck held in the AC's reach, the AC
//     // walked after you; in place of the head's raw movement times scale.
//     roomscale::CameraIn rin;
//     rin.head[0] = g_head.pos.x; rin.head[1] = g_head.pos.y; rin.head[2] = g_head.pos.z;
//     rin.q = g_head.q;
//     rin.acValid = true;                              // or the eye anchor's: acEyes::Latest(&pose)
//     rin.ac[0] = p.pos.x; rin.ac[1] = p.pos.y; rin.ac[2] = p.pos.z;
//     rin.frameYaw = roomscale::YawFromForward(p.fwd.x, p.fwd.z);  // HeadCamera's YawFrame
//     float room[3];
//     if (s.headCfg.position && roomscale::OnCamera(rin, room)) {
//         h.pos = {room[0], room[1], room[2]};
//         scale = 1.0f;                                // the room scale's offset is already scaled
//     }
//
// and `roomscale::Recentre();` wherever CamWrite takes a new reference pose (g_haveRef = false).

#include <cmath>

#include "roomscale/RoomScale.h"  // YawFromForward, the settings
#include "xr/StereoMath.h"

namespace rv::roomscale {

// AsiMain: the file watcher and the log (a thread of its own; nothing else until the file is there).
void Start();

// Any thread: put the origin at the head again (the runtime's recentre, a binding).
void Recentre();

// Whether rubiconvr_roomscale.txt is there.
bool On();

struct CameraIn {
    float head[3] = {0, 0, 0};  // CamWrite's HeadDelta.pos: m, game handedness, its reference's yaw frame
    stereo::Quat q;             // HeadDelta.q
    bool acValid = false;
    float ac[3] = {0, 0, 0};    // the AC's position (or the game camera's that follows it), world, metres
    float frameYaw = 0;         // radians: the yaw the offset is placed in (RoomScale.h's frame)
    float stickYaw = NAN;       // the yaw the game's left stick moves along; NaN: frameYaw
};

// The camera side, once per camera write (any thread; serialized inside). True with `view` (AC metres,
// x right, y up, z forward of the frame) to use as the head's offset in place of head.pos * scale; false
// when room scale is off or has no head (then the camera does as before).
bool OnCamera(const CameraIn& in, float view[3]);

// The input side (RoomScaleInput.cpp).
bool LatestFollow(float* x, float* y);              // the newest push, when fresh (150 ms) and on
void NoteInput(float share, float addedX, float addedY);  // what reached the stick

}  // namespace rv::roomscale
