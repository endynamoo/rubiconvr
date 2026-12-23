#pragma once

// The maths the AC-place probes share (body/CamRig.h: the chase camera's chain; body/HavokWorld.h: the
// physics world) and the facing comparison that logs them side by side with the AC eyes' facing
// (body/PlaceProbes.cpp, the `facing:` line): yaws, quaternions, PlayerIns +0x5F0, the heading of travel,
// and how well a yaw source follows that heading. Both probes were written apart and each had its own copy
// of these; one header keeps them from clashing when both are built in. Pure (no Windows or game code):
// place_math_selftest.

#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::acplace {

using camwrite::V3;

// PlayerIns +0x5F0: the AC's world position the AC-eyes motion search found live (run27: steady at
// (0, -5.5, 26.2) in the chase camera's frame, 0.3 m wander). bridge::Player::Position reads the same.
inline constexpr uint32_t kPlayerPos = 0x5F0;

// The yaw of a direction on the floor (degrees, 0 = +Z, positive toward +X).
inline float YawOf(V3 d) { return std::atan2(d.x, d.z) * 57.29578f; }

// a - b in degrees, wrapped to [-180, 180) (any inputs).
inline float YawDiff(float a, float b) {
    float d = std::fmod(a - b, 360.0f);
    if (d < -180.0f) d += 360.0f;
    else if (d >= 180.0f) d -= 360.0f;
    return d;
}

// +Z turned by the unit quaternion (x, y, z, w): the third row of its row-vector rotation matrix.
inline V3 QuatForward(const float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return {2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)};
}

// The yaw of the quaternion's +Z. False when it is not a unit quaternion (to 2 %) or its +Z points
// (almost) straight up or down.
inline bool QuatYaw(const float q[4], float* deg) {
    const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(n) || std::fabs(n - 1.0f) > 0.02f) return false;
    const V3 f = QuatForward(q);
    if (std::sqrt(f.x * f.x + f.z * f.z) < 1e-3f) return false;
    *deg = YawOf(f);
    return true;
}

// ---- The heading of travel ---------------------------------------------------------------------------------

// The AC's positions with their times (a few a second); the heading it travelled in over a window. A jump
// over kJump metres between two looks (a load, a respawn) or a gap over kGapMs starts again.
class HeadingTrack {
public:
    static constexpr int kMost = 32;
    static constexpr float kJump = 60.0f;
    static constexpr uint64_t kGapMs = 2000;

    void Reset() { n_ = 0; }

    void Add(uint64_t ms, V3 pos) {
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) return;
        if (n_) {
            const Sample& last = At(n_ - 1);
            if (ms <= last.ms) return;
            if (ms - last.ms > kGapMs || camwrite::Len(pos - last.pos) > kJump) n_ = 0;
        }
        if (n_ == kMost) {
            first_ = (first_ + 1) % kMost;
            --n_;
        }
        s_[(first_ + n_) % kMost] = {ms, pos};
        ++n_;
    }

    int Samples() const { return n_; }

    // Over the samples within `windowMs` of the newest: the heading (degrees, YawOf) and the speed on the
    // floor (m/s). False with fewer than two samples spanning at least half the window; `speed` is still
    // set when there are two. True only at `minSpeed` or faster.
    bool Get(uint64_t windowMs, float minSpeed, float* headingDeg, float* speed) const {
        if (speed) *speed = 0;
        if (n_ < 2) return false;
        const Sample& newest = At(n_ - 1);
        int i = n_ - 1;
        while (i > 0 && newest.ms - At(i - 1).ms <= windowMs) --i;
        if (i == n_ - 1) return false;
        const Sample& oldest = At(i);
        const float dt = static_cast<float>(newest.ms - oldest.ms) / 1000.0f;
        const V3 d = newest.pos - oldest.pos;
        const float flat = std::sqrt(d.x * d.x + d.z * d.z);
        const float v = dt > 0 ? flat / dt : 0;
        if (speed) *speed = v;
        if (newest.ms - oldest.ms < windowMs / 2 || v < minSpeed) return false;
        *headingDeg = YawOf(d);
        return true;
    }

private:
    struct Sample {
        uint64_t ms = 0;
        V3 pos;
    };
    const Sample& At(int i) const { return s_[(first_ + i) % kMost]; }
    Sample s_[kMost];
    int first_ = 0, n_ = 0;
};

// ---- How well a yaw follows the heading -------------------------------------------------------------------

// One yaw source scored against the heading of travel at each look the AC travels (boosting forward, the
// heading is its facing). `MeanAbs` is the plain error; `Offset` the circular mean of the signed error and
// `Consistency` its length (1: always the same offset; near 0: unrelated), so a source that is right up to
// a fixed turn (an axis convention, e.g. 90 or 180 deg) shows as consistent with that offset.
struct FacingScore {
    int n = 0;
    float sumAbs = 0;
    float sumSin = 0, sumCos = 0;
    int within20 = 0;

    void Reset() { *this = FacingScore{}; }
    void Add(float yawDeg, float headingDeg) {
        if (!std::isfinite(yawDeg) || !std::isfinite(headingDeg)) return;
        const float e = YawDiff(yawDeg, headingDeg);
        ++n;
        sumAbs += std::fabs(e);
        sumSin += std::sin(e / 57.29578f);
        sumCos += std::cos(e / 57.29578f);
        if (std::fabs(e) <= 20.0f) ++within20;
    }
    float MeanAbs() const { return n ? sumAbs / n : 0.0f; }
    float Offset() const { return n ? std::atan2(sumSin, sumCos) * 57.29578f : 0.0f; }
    float Consistency() const { return n ? std::sqrt(sumSin * sumSin + sumCos * sumCos) / n : 0.0f; }
    float Within20() const { return n ? static_cast<float>(within20) / n : 0.0f; }
};

// The source that follows the heading best: the lowest mean error among those with at least `minLooks`
// looks and no more than `maxMean` degrees; -1 when none qualifies yet.
inline int BestFacing(const FacingScore* s, int count, int minLooks = 12, float maxMean = 30.0f) {
    int best = -1;
    for (int i = 0; i < count; ++i) {
        if (s[i].n < minLooks || s[i].MeanAbs() > maxMean) continue;
        if (best < 0 || s[i].MeanAbs() < s[best].MeanAbs()) best = i;
    }
    return best;
}

}  // namespace rv::acplace
