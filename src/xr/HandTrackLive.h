#pragma once
// xr/HandTrack.h's words and trace: a thread of its own reads rubiconvr_hands.txt and writes rubiconvr_hand_trace.csv, so the
// headset's frame never waits for a disk.
#include "xr/HandPose.h"
#include "xr/HandTrack.h"

namespace rv::handtrack {

void Start();                          // once; from the XR thread
stereo::HandTrackConfig Words();       // any thread
struct Row {
    uint64_t tickMs = 0;
    int64_t timeNs = 0;
    stereo::Pose head;
    stereo::Pose raw[2], aim[2];       // the runtime's own
    stereo::Vec3 used[2];
    uint32_t flags[2] = {};            // XrSpaceLocationFlags of the grip: 1 turn valid, 2 place valid, 4 turn tracked, 8 place tracked
};
void Trace(const Row& r);              // the XR thread only; dropped when the disk is behind

}  // namespace rv::handtrack
