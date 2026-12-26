#pragma once
// `rumble 0..1` (docs/COMFORT.md, "The push in your hands"): what a seat would press with, as a soft hum in the hands. A push to the right comes from the
// left: the left hand first, the right one a moment later and less. A push ahead comes from behind: both. Only while the speed changes: level flight and
// a steady boost are silent. A landing is one soft bump in both.
//
// It is a hum of the hands' shared player (sound/Hands.h): the strongest hum counts, every pattern (a shot, a reload, the sword's) comes before it.
// Pure: comfort_steady_selftest.
#include <algorithm>
#include <cmath>

#include "comfort/ComfortTypes.h"

namespace rv::comfort {

// A fall that ends: the speed it had, once, in the frame that shows it.
class LandWatch {
public:
    static constexpr float kFall = 5.0f, kStand = 1.0f;  // m/s down
    static constexpr float kKept = 0.045f;               // seconds: from full fall to a stand it takes 20 ms (52 landings); the boosters take longer
    // `up`: m/s. 0: no landing.
    float Step(float up, float dt) {
        age_ += dt;
        if (up > -kStand && up < kFall && fall_ > 0 && age_ <= kKept) {
            const float landed = fall_;
            fall_ = 0;
            return landed;
        }
        if (-up >= fall_ || age_ > kKept) {  // the fastest of the last moments
            fall_ = -up >= kFall ? -up : 0.0f;
            age_ = 0;
        }
        return 0;
    }
    void Reset() { *this = LandWatch{}; }

private:
    float fall_ = 0, age_ = 0;
};

struct HandsHum {
    float hand[2] = {};  // left, right: 0..1
};

class RumbleFeel {
public:
    static constexpr float kFree = 300.0f;    // m/s2: a fall is 115, starting to walk 130, circling at 17 m/s as tightly as it goes 180; a boost 450 and more
    static constexpr float kFull = 2000.0f;   // ... a quick boost
    static constexpr float kLeast = 0.10f, kMost = 0.45f;  // under 0.05 a controller gives nothing; the pull of the sword begins at 0.35
    static constexpr float kFar = 0.4f, kFarIn = 0.07f;    // the other hand: so much of it, so many seconds later
    static constexpr float kStop = 0.7f;      // a push from ahead: you hang in the straps
    static constexpr float kBump = 0.5f, kBumpFull = 60.0f, kBumpOut = 0.07f;  // a landing at 60 m/s and more; seconds

    HandsHum Step(const Motion& m, float rumble, float dt) {
        HandsHum h;
        if (!(rumble > 0) || !m.play || !std::isfinite(m.push.x + m.push.y + m.push.z + m.velocity.y)) {
            Reset();
            return h;
        }
        dt = std::clamp(dt, 0.0f, 0.1f);
        const float landed = land_.Step(m.velocity.y, dt);
        bump_ *= std::exp(-dt / kBumpOut);
        if (landed > 0) bump_ = std::max(bump_, kBump * (0.3f + 0.7f * std::min(1.0f, landed / kBumpFull)));

        // Up and down is the bump's.
        const float over = std::hypot(m.push.x, m.push.z);
        const float share = std::clamp((over - kFree) / (kFull - kFree), 0.0f, 1.0f);
        const float strength = share > 0 ? kLeast + (kMost - kLeast) * share : 0.0f;
        const float side = over > 0 ? m.push.x / over : 0.0f;  // 1: pushed to the right
        const float first = strength * (m.push.z < 0 ? 1.0f - (1.0f - kStop) * (-m.push.z / over) : 1.0f);
        const int from = side > 0 ? 0 : 1;
        far_[from] *= std::exp(-dt / kFarIn);
        far_[from ^ 1] += (first * kFar * std::fabs(side) - far_[from ^ 1]) * (1.0f - std::exp(-dt / kFarIn));
        h.hand[from] = first;
        h.hand[from ^ 1] = first * (1.0f - std::fabs(side)) + far_[from ^ 1];
        for (float& v : h.hand) {
            v = std::min(rumble, 1.0f) * std::max(v, bump_);
            if (v < 0.02f) v = 0;
        }
        return h;
    }
    void Reset() {
        land_.Reset();
        bump_ = far_[0] = far_[1] = 0;
    }

private:
    LandWatch land_;
    float bump_ = 0, far_[2] = {};
};

}  // namespace rv::comfort
