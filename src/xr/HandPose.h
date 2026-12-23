#pragma once

// The hands for the VRIK body (body/Vrik.h): each headset frame the XR thread publishes both controllers'
// grip poses (OpenXR's grip pose: where the hand is) and aim poses (OpenXR's aim pose: -Z along the ray the
// controller points, +Y up), in LOCAL space, for the moment the image drawn from them lights up (xr/HandLead.h);
// the body's code reads them whenever it likes (a SeqBox, lock-free). Pure.

#include <cstdint>

#include "xr/StereoPose.h"

namespace rv::stereo {

struct HandsSnapshot {
    int64_t displayTime = 0;  // XrTime (ns) the poses are predicted for
    uint64_t tickMs = 0;      // GetTickCount64 when they were located
    Pose grip[2];             // 0 left, 1 right
    uint32_t valid[2] = {};   // 1: position and orientation were valid
    Pose aim[2];
    uint32_t aimValid[2] = {};
    uint32_t tracked[2] = {};  // 1: a camera of the headset sees it, as the runtime says (xr/HandTrack.h)
    Vec3 raw[2];               // the grip's place as the runtime had it, guessed when not seen
    // The head of the same moment, and which head snapshot belongs to these hands: the same headset frame's.
    Pose head;                 // VIEW in LOCAL, for `displayTime`
    uint32_t headValid = 0;
    uint32_t led = 0;          // 0: `lead off`: take the newest hands and the newest head, as before
    int64_t headTime = 0;      // that HeadSnapshot's displayTime
    int64_t locatedNs = 0;     // pace::NowNs when they were located
};

// The hands beside the head the camera was drawn from: what counts is the hand from the head at one moment, so a head that
// belongs to another moment takes the hands along. Returns how far, metres.
inline float BesideHead(HandsSnapshot* s, Vec3 cameraHead) {
    if (!s->headValid) return 0;
    const Vec3 d = Sub(cameraHead, s->head.p);
    for (int hand = 0; hand < 2; ++hand) {
        s->grip[hand].p = Add(s->grip[hand].p, d);
        s->aim[hand].p = Add(s->aim[hand].p, d);
        s->raw[hand] = Add(s->raw[hand], d);
    }
    return Length(d);
}

}  // namespace rv::stereo
