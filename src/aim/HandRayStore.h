#pragma once

// The rays' other side (aim/HandRay.h is what a reader needs): published by the VRIK body once a game frame, and
// kept in the player's own space too, for the aim dots (xr/XrAimDots.h).

#include <cstdint>

#include "aim/HandRay.h"
#include "camwrite/CamMath.h"
#include "xr/StereoMath.h"

namespace rv::aim {

// The same ray in the view base's frame (x right, y up, z ahead of the head camera's yaw base, AC metres), from the
// AC's eyes at the head's reference: what the player's own space needs to show it (aim/AimDots.h).
struct ViewRay {
    uint32_t valid = 0;
    uint64_t tickMs = 0;
    uint64_t frame = 0;      // the game frame it was solved in
    uint64_t headFrame = 0;  // the headset frame whose head pose the solve used (StereoPose.h frameId)
    stereo::Pose ref;        // the head's reference (OpenXR LOCAL) the view base belongs to
    camwrite::V3 origin, dir;  // the gun's muzzle, and the way it points
    uint32_t late = 0;         // the arm of this solve is drawn so many game frames after `frame` (1 when it is written `at pose`)
    uint32_t blade = 0;        // the arm holds an energy blade, no gun: nothing to aim
};

// One writer (the VRIK body, under its lock).
void Publish(int hand, const HandRay& world, const ViewRay& view);
// Nothing aims now. Cheap when nothing did.
void Unpublish();

// The ray that belongs to an image: the one whose arm is drawn in the game frame `gameFrame` the image is of (or the last
// before it: a frame without a solve is drawn with the arms of the one before), so the line and the drawn gun are of one
// hand sample. That is `late` game frames after its solve; -1: as the ray itself says. `gameFrame` 0 (not known): by the headset frame
// `headFrame` whose head pose the image was drawn with, the newest one not newer than that; 0 as well: the newest.
// False when there is none, or it is over a quarter of a second old.
bool ViewRayFor(int hand, uint64_t headFrame, uint64_t gameFrame, ViewRay* out, int late = -1);

// Where the ray meets the world, when somebody knows (metres from the muzzle; good for a quarter of a second). The
// aim dot goes there; else to its fixed distance. SetHitDistance: one thread only.
void SetHitDistance(int hand, float metres);
bool HitDistance(int hand, float* metres);

}  // namespace rv::aim
