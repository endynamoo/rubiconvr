#pragma once
// Where a sound comes from (docs/HOLSTERS.md "Sound and feel"): a place in the player's room, heard by a head that
// turns. Equal power between the ears, at most 9 dB apart (a sound in one ear alone is unpleasant in a headset), the
// far ear a little later (Woodworth's spherical head: up to 0.66 ms), and nearer is louder.
//
// Player's metres in OpenXR's LOCAL space, never the game's world: a boost at 200 m/s moves nothing here.
// Pure: carry_sound_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "sound/Synth.h"
#include "xr/StereoMath.h"

namespace rv::sound {

using stereo::Pose;
using stereo::Vec3;

// What each ear gets of a sound: 0 left, 1 right.
struct Ears {
    float gain[2] = {0.707f, 0.707f};
    float late[2] = {0, 0};  // samples
};
inline constexpr float kMostLate = 40.0f;

// Right of the head +1, left of it -1.
inline Ears EarsAcross(float across, float gain = 1.0f, bool late = true) {
    across = std::clamp(across, -1.0f, 1.0f);
    // atan2(0.34, 0.94) at the side: 9 dB.
    const float angle = 0.785398f + 0.438200f * across;
    Ears e;
    e.gain[0] = gain * std::cos(angle);
    e.gain[1] = gain * std::sin(angle);
    if (late) {
        const float phi = std::asin(std::fabs(across));
        e.late[across > 0 ? 0 : 1] = 0.0875f / 343.0f * (std::sin(phi) + phi) * static_cast<float>(synth::kRate);
    }
    return e;
}

// No poses: the hand's side.
inline Ears SideEars(int side) { return EarsAcross(side == 0 ? -1.0f : 1.0f, 1.0f, false); }

// 1 where a hand mostly is (0.6 m); the blade past the ear up to 1.6.
inline float NearGain(float metres) { return std::clamp(0.7f / (std::max(metres, 0.0f) + 0.1f), 0.5f, 1.6f); }

// `at`: in the head's own space (x right, y up, z back), metres.
inline Ears HearAt(Vec3 at) {
    const float d = stereo::Length(at);
    // Close to the head's middle it has no side: no jump from ear to ear as it passes through.
    return EarsAcross(at.x / std::max(d, 0.12f), NearGain(d));
}

inline Vec3 IntoHead(const Pose& head, Vec3 p) { return stereo::Rotate(stereo::Conjugate(head.q), stereo::Sub(p, head.p)); }

// The poses of one moment.
struct Where {
    bool head = false;
    Pose headPose;
    bool hand[2] = {};
    Pose handPose[2];  // OpenXR's aim pose: -z along the ray
    int64_t timeNs = 0;
};

// What is behind the shoulders, from the headset alone: turned as the body is, which follows a glance only when it lasts
// (35 degrees loose, 3 s: reload/ReloadFlow.h's BodyFrame has the same rule for the hands). A little further off than a hand
// reaches there: right at it, a clamp is a third of a metre from the ear, and twice as loud as the same one in the hand.
class Shoulders {
public:
    void Reset() { have_ = false; }
    void Step(const Pose& head, float dt) {
        const Vec3 f = stereo::Rotate(head.q, {0, 0, -1}), u = stereo::Rotate(head.q, {0, 1, 0});
        const float x = f.x - u.x * f.y, z = f.z - u.z * f.y;  // looking down, the head's up points ahead
        if (x * x + z * z > 1e-4f) {
            const float yaw = std::atan2(x, -z);
            if (!have_) yaw_ = yaw;
            float off = Wrap(yaw - yaw_) * std::exp(-std::clamp(dt, 0.0f, 1.0f) / 3.0f);
            off = std::clamp(off, -0.61f, 0.61f);
            yaw_ = Wrap(yaw - off);
            have_ = true;
        }
        head_ = head.p;
    }
    bool Have() const { return have_; }
    Vec3 At(int side) const {
        const float out = side == 0 ? -0.28f : 0.28f, back = 0.35f, s = std::sin(yaw_), c = std::cos(yaw_);
        return {head_.x + out * c - back * s, head_.y - 0.22f, head_.z + out * s + back * c};
    }

private:
    static float Wrap(float a) { return std::remainder(a, 6.2831853f); }
    bool have_ = false;
    float yaw_ = 0;
    Vec3 head_;
};

// A glowing line heard as one place: its points weighed by how near they are. Smooth however it sweeps.
struct Beam {
    Vec3 at;
    float metres = 1;
};
inline Beam HearBeam(Vec3 root, Vec3 tip) {
    constexpr int kPoints = 7;
    constexpr float kSoft = 0.03f;  // m^2: through the head it stays finite
    Vec3 sum;
    float weights = 0;
    for (int i = 0; i < kPoints; ++i) {
        const float x = static_cast<float>(i) / (kPoints - 1);
        const Vec3 p = stereo::Add(root, stereo::Scale(stereo::Sub(tip, root), x));
        const float w = 1.0f / (p.x * p.x + p.y * p.y + p.z * p.z + kSoft);
        sum = stereo::Add(sum, stereo::Scale(p, w));
        weights += w;
    }
    Beam b;
    b.at = stereo::Scale(sum, 1.0f / weights);
    b.metres = std::sqrt(std::max(0.0f, kPoints / weights - kSoft));
    return b;
}
inline Ears EarsOf(const Beam& b) {
    return EarsAcross(b.at.x / std::max(stereo::Length(b.at), 0.12f), NearGain(b.metres));
}

// The bend of a sound that comes nearer (over 1) or goes (under 1). Not physics: a hand moves too slowly to be heard
// bending, so the sound is 45 m/s fast here. At most an eighth.
inline float Bend(float approachMps) { return 1.0f + std::clamp(approachMps / 45.0f, -0.125f, 0.125f); }

}  // namespace rv::sound
