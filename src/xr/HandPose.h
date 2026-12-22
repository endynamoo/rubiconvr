#pragma once

// The hands for the VRIK body (body/Vrik.h): each headset frame the XR thread publishes both controllers'
// grip poses (OpenXR's grip pose, LOCAL space, for the frame's predicted display time: the same space and
// time as the head's, StereoPose.h); the body's code reads the newest whenever it likes (a SeqBox, lock-free).
// Pure.

#include <cstdint>

#include "xr/StereoPose.h"

namespace rv::stereo {

struct HandsSnapshot {
    int64_t displayTime = 0;  // XrTime (ns) the poses are predicted for
    uint64_t tickMs = 0;      // GetTickCount64 when they were located
    Pose grip[2];             // 0 left, 1 right
    uint32_t valid[2] = {};   // 1: position and orientation were valid
};

}  // namespace rv::stereo
