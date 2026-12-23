#pragma once

// The assault boost steered with the head, live (docs/BOOST-STEER.md): rubiconvr_boost_steer.txt, the reads, the log. What it
// decides is pure and tested (body/BoostSteer.h); what the game gets goes through input/PitchInject.h. Called by the AC eyes'
// anchor thread once per game frame, after the body lock.

#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::booststeer {

struct Reads {
    uint64_t now = 0;          // GetTickCount64
    uint64_t player = 0;       // PlayerIns; 0: none
    uint64_t chrCam = 0;       // the camera rig; 0: none
    bool camOk = false;        // its camera was read ...
    camwrite::V3 camFwd;       // ... and looks this way
    bool locked = false;       // Target Assist (docs/LOCK-ON.md 3.2)
    bool target = false;       // there is a target at all
    bool still = false;        // the game stands still
};

void Tick(const Reads& r);
// The switch file, every 250 ms: after the frame's anchor is out (it asks the disk). The same thread.
void Poll(uint64_t now);

}  // namespace rv::booststeer
