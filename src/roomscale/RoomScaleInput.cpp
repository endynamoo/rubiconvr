// Room scale's follow into the VR left stick (roomscale/RoomScaleInput.h): called on the XR thread from
// xr/XrInput.cpp Sync, after the controllers are read and before PadMap turns them into the pad.
#include "roomscale/RoomScaleInput.h"

#include <windows.h>

#include "roomscale/RoomScaleLive.h"
#include "xr/GameEyeSource.h"

namespace rv::roomscale {

void MergeLeftStick(float* lx, float* ly) {
    if (!lx || !ly) return;
    static StickMerge merge;  // the XR thread only
    static int64_t last = 0, freq = 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
    }
    float dt = last ? static_cast<float>(static_cast<double>(now.QuadPart - last) / static_cast<double>(freq)) : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    last = now.QuadPart;
    float fx = 0.0f, fy = 0.0f;
    LatestFollow(&fx, &fy);  // zero when off or stale
    if (stereo::gameeyes::SceneStill()) fx = fy = 0.0f;  // the pause menu: a push would move it (docs/LOCK-ON.md 3.5)
    merge.Merge(*lx, *ly, fx, fy, dt, lx, ly);
    NoteInput(merge.share(), merge.added()[0], merge.added()[1]);
}

}  // namespace rv::roomscale
