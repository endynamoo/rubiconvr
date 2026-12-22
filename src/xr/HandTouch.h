#pragma once

// What a reload by hand (reload/Reload.cpp) and the holsters (carry/Carry.cpp) read of the controllers besides their
// poses: the thumbrests, the triggers and the left stick as pushed, before any of it is mapped to the game's pad, and the
// grips as that pad has them. Written each headset frame by the XR thread (xr/XrInput.cpp), read by any thread. Pure.

#include <cstdint>

namespace rv::xrinput {

// A grip: pressed when its button in the game's pad is (input/PadMap.h's thresholds); gone: no controller answers for it.
enum GripState : uint32_t { kGripOpen, kGripPressed, kGripGone };

struct HandTouch {
    uint64_t tickMs = 0;      // GetTickCount64 at the sync
    uint32_t focused = 0;     // the controls are ours
    uint32_t rest[2] = {};    // 0 left, 1 right: the thumb touches its rest
    float trigger[2] = {};    // 0..1
    float stickX = 0, stickY = 0;  // the left stick
    uint32_t grip[2] = {kGripGone, kGripGone};
};

// One vibration for the XR thread, in one word: strength 1..1000 (0: none), milliseconds, hertz (0: the runtime's own).
inline uint64_t PackPulse(float strength, float ms, float hz) {
    auto part = [](float v, float most) { return static_cast<uint64_t>(v > 0 ? (v < most ? v + 0.5f : most) : 0.0f); };
    return part(strength * 1000.0f, 1000.0f) | part(ms, 60000.0f) << 16 | part(hz, 60000.0f) << 32;
}
inline bool UnpackPulse(uint64_t word, float* strength, float* ms, float* hz) {
    *strength = static_cast<float>(word & 0xFFFF) / 1000.0f;
    *ms = static_cast<float>(word >> 16 & 0xFFFF);
    *hz = static_cast<float>(word >> 32 & 0xFFFF);
    return *strength > 0 && *ms > 0;
}

}  // namespace rv::xrinput
