#pragma once

// Room scale's follow, added to the player's own left stick (src/roomscale/RoomScale.h makes it). The
// player's stick wins: the follow's share drops at once as the stick leaves its dead zone and comes back
// over kReturn after it is let go, so the two never fight. The merge is pure (room_scale_selftest);
// MergeLeftStick is the runtime's call, in xr/XrInput.cpp Sync (marked "--- Room scale ---").

#include <cmath>

#include "input/PadMap.h"

namespace rv::roomscale {

inline constexpr float kPlayerStart = padmap::kStickDeadzone;  // the player's stick past this...
inline constexpr float kPlayerFull = 0.30f;                    // ...takes the follow's share away by this
inline constexpr float kReturn = 0.4f;                         // s for the share to come back

// The follow's push (0..1 after the game's dead zone) in the controller's raw units (before PadMap's
// radial dead zone, which rescales kStickDeadzone..kStickOuter to 0..1).
inline void ToRawStick(float fx, float fy, float* rx, float* ry) {
    const float m = std::sqrt(fx * fx + fy * fy);
    if (!(m > 1e-4f) || !std::isfinite(m)) {
        *rx = *ry = 0.0f;
        return;
    }
    const float mm = m > 1.0f ? 1.0f : m;
    const float raw = padmap::kStickDeadzone + mm * (padmap::kStickOuter - padmap::kStickDeadzone);
    *rx = fx / m * raw;
    *ry = fy / m * raw;
}

class StickMerge {
public:
    // `px, py`: the player's stick (-1..1, y forward); `fx, fy`: the follow (0..1 after the dead zone, the
    // same axes) or zero. The sum into `ox, oy` (may alias px, py), at most 1 long.
    void Merge(float px, float py, float fx, float fy, float dt, float* ox, float* oy) {
        if (!std::isfinite(px) || !std::isfinite(py)) px = py = 0.0f;
        if (!std::isfinite(fx) || !std::isfinite(fy)) fx = fy = 0.0f;
        if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
        const float player = std::sqrt(px * px + py * py);
        float t = (player - kPlayerStart) / (kPlayerFull - kPlayerStart);
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        const float want = 1.0f - t * t * (3.0f - 2.0f * t);
        if (want < share_) {
            share_ = want;  // the player takes over at once
        } else {
            share_ = std::fmin(want, share_ + dt / kReturn);
        }
        float rx = 0.0f, ry = 0.0f;
        ToRawStick(fx, fy, &rx, &ry);
        added_[0] = rx * share_;
        added_[1] = ry * share_;
        if (added_[0] == 0.0f && added_[1] == 0.0f) {
            *ox = px;
            *oy = py;
            return;
        }
        float x = px + added_[0], y = py + added_[1];
        const float m = std::sqrt(x * x + y * y);
        if (m > 1.0f) {
            x /= m;
            y /= m;
        }
        *ox = x;
        *oy = y;
    }

    float share() const { return share_; }
    const float* added() const { return added_; }

private:
    float share_ = 1.0f;
    float added_[2] = {0.0f, 0.0f};
};

// The runtime (RoomScaleInput.cpp), on the XR thread after xrSyncActions: adds the newest follow to the
// VR left stick. Nothing changes while room scale is off or has no fresh follow.
void MergeLeftStick(float* lx, float* ly);

}  // namespace rv::roomscale
