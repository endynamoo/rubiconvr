#pragma once

// The hand where it will be when the picture made from it lights up (docs/HAND-LEAD.md).
//
// A picture is shown a few headset frames after the head pose its camera was drawn from. How many is measured from every
// pair shown (ShownAge) and the runtime is asked for the hand of that moment: xrLocateSpace takes a time in the future and
// answers with the runtime's own prediction. The headset turns the finished picture to where the head is by then; nothing
// does that for a hand, so what is missing here is seen.
//
// What a hand does later cannot be known: a prediction runs past a hand that stops. So the lead shrinks with the hand's speed
// while it brakes (LeadBrake). Pure: tests/hand_lead_selftest.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "xr/StereoMath.h"

namespace rv::stereo {

enum class LeadKind : uint8_t {
    Auto,   // measured
    Fixed,  // so many ms past the headset's current frame
    Off,    // the head pose's whole headset frames, and the newest hand whatever head the camera had: as it was before
};

inline constexpr float kLeadMostMs = 60;

// How many headset frames after its head pose a picture is shown: a running mean over about 32 pictures. The headset's own
// count is whole frames, 3 or 4 in turn; the mean is the lead with the smallest error over both.
class ShownAge {
public:
    void Note(int64_t frames) {
        if (frames < 0) return;
        const float f = static_cast<float>(std::min<int64_t>(frames, 8));  // a hitch is not the usual way
        n_ = std::min(n_ + 1, kPictures);
        const float d = f - mean_;
        mean_ += d / static_cast<float>(n_);
        spread_ += (std::fabs(d) - spread_) / static_cast<float>(n_);
    }
    bool Known() const { return n_ >= 8; }
    float Frames() const { return mean_; }
    float Spread() const { return spread_; }

private:
    static constexpr int kPictures = 32;
    int n_ = 0;
    float mean_ = 0, spread_ = 0;
};

// ns past the headset's current frame (its predicted display time) to ask the hands for. `aheadFrames`: the head pose's own.
// `lateNs`: how much later than its camera's picture the arm solved with it is drawn (`auto` only).
inline int64_t LeadNs(LeadKind kind, float fixedMs, const ShownAge& age, int aheadFrames, int64_t periodNs, int64_t lateNs = 0) {
    const int64_t head = aheadFrames * periodNs;
    if (kind == LeadKind::Off) return head;
    const double ns = kind == LeadKind::Fixed ? static_cast<double>(fixedMs) * 1e6
                      : (age.Known() ? static_cast<double>(age.Frames()) * static_cast<double>(periodNs) : static_cast<double>(head)) +
                            static_cast<double>(lateNs);
    return static_cast<int64_t>(std::clamp(ns, 0.0, static_cast<double>(kLeadMostMs) * 1e6));
}

inline Quat Mul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
// Radians between two turns; good down to the smallest (acos is not).
inline float TurnBetween(Quat a, Quat b) {
    const Quat d = Mul(Conjugate(a), b);
    return 2.0f * std::atan2(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), std::fabs(d.w));
}

struct LeadShare {
    float place = 1, turn = 1;  // of the lead, 0..1
};

// The share of the lead a braking hand gets: its speed now against 25 ms ago, place and turn each for itself.
class LeadBrake {
public:
    void Reset() { n_ = 0; }
    // `now`: the hand at the headset's own frame, not led; `frames`: headset frames since the last call.
    LeadShare Step(const Pose& now, int frames, float periodSec) {
        if (frames < 1 || frames > 3) Reset();
        frame_ += std::max(frames, 1);
        for (int i = kKept - 1; i > 0; --i) was_[i] = was_[i - 1];
        was_[0] = {now, frame_};
        if (n_ < kKept) ++n_;
        if (n_ < kKept || !(periodSec > 0)) return {};
        return {Share(Speed(0, periodSec), Speed(3, periodSec), kSlowM), Share(Turning(0, periodSec), Turning(3, periodSec), kSlowRad)};
    }

private:
    static constexpr int kKept = 6;
    // Below these speeds the share stays near 1: a hand at rest has no lead worth a change.
    static constexpr float kSlowM = 0.05f, kSlowRad = 0.09f;
    struct Was {
        Pose pose;
        int64_t frame = 0;
    };
    static float Share(float now, float before, float slow) { return std::min(1.0f, (now + slow) / (before + slow)); }
    float Seconds(int i, float period) const { return static_cast<float>(was_[i].frame - was_[i + 2].frame) * period; }
    float Speed(int i, float period) const { return Length(Sub(was_[i].pose.p, was_[i + 2].pose.p)) / Seconds(i, period); }
    float Turning(int i, float period) const { return TurnBetween(was_[i].pose.q, was_[i + 2].pose.q) / Seconds(i, period); }

    Was was_[kKept];
    int n_ = 0;
    int64_t frame_ = 0;
};

// From the hand at the headset's own frame to the one of the picture's moment, as far as `share` goes.
inline Pose Led(const Pose& now, const Pose& then, LeadShare share) {
    Pose r;
    r.p = Add(now.p, Scale(Sub(then.p, now.p), share.place));
    const float s = share.turn, side = now.q.x * then.q.x + now.q.y * then.q.y + now.q.z * then.q.z + now.q.w * then.q.w < 0 ? -1.0f : 1.0f;
    Quat q{now.q.x + (side * then.q.x - now.q.x) * s, now.q.y + (side * then.q.y - now.q.y) * s, now.q.z + (side * then.q.z - now.q.z) * s,
           now.q.w + (side * then.q.w - now.q.w) * s};
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    r.q = n > 1e-6f ? Quat{q.x / n, q.y / n, q.z / n, q.w / n} : then.q;
    return r;
}

// `aim` moved as `grip` was moved to `used`: the two poses are one controller's and get one lead.
inline Pose WithGrip(const Pose& grip, const Pose& used, const Pose& aim) {
    const Quat turn = Mul(used.q, Conjugate(grip.q));
    return {Mul(turn, aim.q), Add(used.p, Rotate(turn, Sub(aim.p, grip.p)))};
}

}  // namespace rv::stereo
