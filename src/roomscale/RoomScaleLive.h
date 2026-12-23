#pragma once

// Room scale's runtime (the pure part is RoomScale.h; docs/ROOM-SCALE.md): the settings from the head file,
// the camera's call, the follow handed to the input side, and the log once a second while it is on.
//
// Off by default. rubiconvr_cam_head.txt turns it on with `roomscale on` (or `standing`, `seated`) and tunes
// it with `roomscale_<word>` (camwrite/CamConfig.h parses them; render/CamWrite.cpp hands them here with
// Configure whenever the file is read). The old rubiconvr_roomscale.txt is no longer read (logged once).
//
// The camera's call is CamWrite.cpp's RoomView (marked `--- Room scale ---`), from Compose (the head file
// alone) and ComposeEye (stereo, both the alternating eyes and native stereo's left eye; the replay's right
// eye is that camera moved by the eye distance, so it carries the same room offset). CamWrite recentres the
// room whenever it takes a new head reference (an edit of the head file, `recenter`, the runtime's recentre).

#include <cmath>
#include <cstdint>

#include "roomscale/RoomScale.h"  // YawFromForward, the settings
#include "xr/StereoMath.h"

namespace rv::roomscale {

// AsiMain: the log thread (once a second while on, and each walk's start and end; nothing else).
void Start();

// CamWrite's watcher, each time the head file is read: the settings (`s.on` false: off). Asks a recentre and
// logs the settings.
void Configure(const Settings& s);

// Any thread: put the origin at the head again.
void Recentre();

// Whether the head file turned room scale on.
bool On();

struct CameraIn {
    float head[3] = {0, 0, 0};  // CamWrite's HeadDelta.pos: m, game handedness, its reference's yaw frame
    stereo::Quat q;             // HeadDelta.q
    bool acValid = false;
    float ac[3] = {0, 0, 0};    // the AC's position (or the game camera's that follows it), world, metres
    float frameYaw = 0;         // radians: the yaw the offset is placed in (RoomScale.h's frame)
    float stickYaw = NAN;       // the yaw the game's left stick moves along; NaN: frameYaw
    bool inPlay = false;        // the camera is at the AC's eyes, in play: a step may move the AC
    float eyeScale = 1.0f;      // the eyes' scale (the stereo file's `scale`, else the head file's): `scale auto`
};

// The camera side, once per camera write (one caller at a time: CamWrite holds g_camLock; no lock and no log in
// here). True with `view` (AC metres, x right, y up, z forward of the frame) to use as the head's offset in place of head.pos * scale; false
// when room scale is off or has no head (then the camera does as before). A change of the scale in use
// recentres (the room's metres would otherwise jump by the change).
bool OnCamera(const CameraIn& in, float view[3]);

// The AC eyes' anchor thread, once a game frame, after the body lock: whether the AC stands on the ground and is in no
// animation (WalkGate.h), read through bridge/MoveObjects.h. Nothing while room scale is off or never walks.
void GroundTick(uint64_t player, uint64_t nowMs);

// The input side (RoomScaleInput.cpp).
bool LatestFollow(float* x, float* y);              // the newest push, when fresh (150 ms) and on
void NoteInput(float share, float addedX, float addedY);  // what reached the stick

}  // namespace rv::roomscale
