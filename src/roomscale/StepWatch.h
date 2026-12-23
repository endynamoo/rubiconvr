#pragma once

// Which of the player's movements is a real step (docs/ROOM-SCALE.md 3): the AC walks after a step, never after a lean, a
// crouch, a turn on the spot, a swing of the sword or a reach for a holster. Pure: room_scale_selftest, which can also play
// recorded heads through it (`room_scale_selftest --heads <hand trace>...`).
//
// Measured on the NECK (the head less the neck model), so looking around is no movement at all, and from where you last STOOD
// (within kStandWithin for kStandFor), not from the recentre: shuffling about slowly never adds up to a step.
//
// A step and a lean differ in their height. Bending at the hips moves the neck on a circle about them, kHipToNeck long: 30 cm out
// is 9 cm down, 35 cm is 13 cm. A step of 50 cm lowers the hips by 4 cm at the most. Standing up from a chair, sitting down and
// crouching are mostly height as well.

#include <cmath>

namespace rv::roomscale {

struct V3 {
    float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Len(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline float Level(V3 a) { return std::sqrt(a.x * a.x + a.z * a.z); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

inline constexpr float kHipToNeck = 0.55f;     // m: Drillis and Contini's segments for 1.75 m, hip joint to the neck's pivot
inline constexpr float kLeanShare = 0.6f;      // of a lean's drop: this much height with that much way is a lean
inline constexpr float kHeightFree = 0.035f;   // m up or down that says nothing (a gait's own)
inline constexpr float kStandWithin = 0.06f;   // m: staying this close...
inline constexpr float kStandFor = 0.6f;       // ...for this many seconds is standing: steps count from here
inline constexpr float kStepSpeed = 0.35f;     // m/s: a step is somewhere at least this fast (a slow drift is none)
inline constexpr float kSpeedTime = 0.05f;     // s: the neck's speed, smoothed
inline constexpr float kBriskFrom = 0.6f;      // m/s: faster than this a step shows sooner...
inline constexpr float kBriskFull = 1.0f;      // ...and at this, a whole third sooner, when its height is a step's without doubt
inline constexpr float kBriskShare = 2.0f / 3.0f;
inline constexpr float kLeap = 0.05f;         // m in one look, and faster than...
inline constexpr float kLeapSpeed = 4.0f;     // ...this, m/s: no neck does that. The headset's pose stood still and caught up
                                              // (run 69: 13 and 17 cm in 8 ms after a menu): nobody saw a step, so none counts
inline constexpr float kWalkingOn = 0.8f;      // s after a step in which the next one the same way needs only...
inline constexpr float kOnShare = 0.5f;        // ...this much of the way
inline constexpr float kSameWay = 0.5f;        // cos: within 60 degrees of it

// How far a lean of `level` metres lowers the neck.
inline float LeanDrop(float level) {
    const float d = std::fmin(level, 0.95f * kHipToNeck);
    return kHipToNeck - std::sqrt(kHipToNeck * kHipToNeck - d * d);
}
// The height (up or down) a movement of `level` metres may have and still be a step.
inline float StepHeight(float level) { return std::fmax(kHeightFree, kLeanShare * LeanDrop(level)); }
// The share of the way a step needs at this speed.
inline float BriskShare(float speed) {
    const float t = std::fmin(1.0f, std::fmax(0.0f, (speed - kBriskFrom) / (kBriskFull - kBriskFrom)));
    return 1.0f + (kBriskShare - 1.0f) * t;
}

enum class StepNo : unsigned char { None, Short, Lean, Slow, Held };
inline const char* StepNoText(StepNo n) {
    switch (n) {
        case StepNo::None: return "a step";
        case StepNo::Short: return "too short";
        case StepNo::Lean: return "a lean, a crouch or getting up";
        case StepNo::Slow: return "too slow";
        case StepNo::Held: return "the AC was not to walk then";
    }
    return "?";
}

class StepWatch {
public:
    // You stand here now, whatever came before.
    void Stand(V3 neck) {
        from_ = near_ = last_ = neck;
        have_ = true;
        stood_ = 0;
        peak_ = 0;
        over_ = 0;
        speed_ = {};
        moved_ = 0;
    }
    void Forget() { have_ = false; }
    // The AC has come after a step that went along `way` (unit, level): you may be walking on.
    void After(V3 neck, V3 way) {
        const V3 v = speed_;
        Stand(neck);
        speed_ = v;
        onWay_ = way;
        on_ = kWalkingOn;
    }

    // One look, `dt` seconds after the last. True once: a real step, `need` metres or more, `hold` seconds long out there.
    bool Look(V3 neck, float dt, float need, float hold, bool allowed) {
        if (!have_) Stand(neck);
        const float leap = Len(neck - last_);
        if (leap > kLeap && leap > kLeapSpeed * dt) Stand(neck);
        if (dt > 0) {
            const V3 v = (neck - last_) * (1.0f / dt);
            const float k = 1.0f - std::exp(-dt / kSpeedTime);
            speed_ = speed_ + (v - speed_) * k;
        }
        last_ = neck;
        if (on_ > 0) on_ -= dt;

        // Standing: the place and the height steps count from.
        const V3 off = neck - near_;
        if (Len(off) > kStandWithin) {
            near_ = neck;
            stood_ = 0;
        } else {
            stood_ += dt;
            if (stood_ >= kStandFor) {
                from_ = near_ = neck;
                stood_ = 0;
                peak_ = 0;
            }
        }

        const V3 r = neck - from_;
        const float d = Level(r);
        moved_ = d;
        rose_ = r.y;
        const float v = Level(speed_);
        if (v > peak_) peak_ = v;
        float want = need;
        if (on_ > 0 && d > 1e-3f && (r.x * onWay_.x + r.z * onWay_.z) / d >= kSameWay) want *= kOnShare;
        const float up = std::fabs(rose_);
        const bool brisk = d < want && d >= want * BriskShare(v) && up < kLeanShare * LeanDrop(d);
        no_ = d < want && !brisk     ? StepNo::Short
              : up > StepHeight(d) ? StepNo::Lean
              : peak_ < kStepSpeed ? StepNo::Slow
              : !allowed           ? StepNo::Held
                                   : StepNo::None;
        if (d > most_) {  // for the log
            most_ = d;
            mostRose_ = rose_;
            mostNo_ = no_;
        }
        over_ = no_ == StepNo::None ? over_ + dt : 0;
        return no_ == StepNo::None && over_ >= hold;
    }

    V3 from() const { return from_; }        // where you stood
    float moved() const { return moved_; }   // m, level, from there
    float rose() const { return rose_; }     // m, up
    float speed() const { return Level(speed_); }
    V3 velocity() const { return speed_; }
    float peak() const { return peak_; }
    StepNo no() const { return no_; }
    // The longest movement since the last call, and why it was no step (or that it was one).
    float TakeMost(float* rose, StepNo* no) {
        const float m = most_;
        *rose = mostRose_;
        *no = mostNo_;
        most_ = mostRose_ = 0;
        mostNo_ = StepNo::Short;
        return m;
    }

private:
    bool have_ = false;
    V3 from_, near_, last_, speed_, onWay_;
    float stood_ = 0, peak_ = 0, over_ = 0, on_ = 0, moved_ = 0, rose_ = 0;
    float most_ = 0, mostRose_ = 0;
    StepNo no_ = StepNo::Short, mostNo_ = StepNo::Short;
};

}  // namespace rv::roomscale
