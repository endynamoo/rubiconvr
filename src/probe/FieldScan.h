#pragma once

// The face-look probe's scorer (docs/FACE-LOOK.md 5): which floats in a set of memory blocks follow the
// camera's yaw or pitch. Each sample gives every float and the camera's yaw and pitch (radians); each
// second, a field's own change is compared with the camera's in four ways (radians or degrees, either
// sign) whenever the camera turned enough that second; the fields that matched most often are the
// candidates. Wrap-around is handled per step (a field stored as an angle jumps by 2 pi, or 360, at the
// seam). Pure (no Windows or game code): field_scan_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rv::probe {

enum FieldUnit : int { kRadSame = 0, kRadNegated, kDegSame, kDegNegated, kFieldUnits };

inline const char* FieldUnitText(int u) {
    switch (u) {
        case kRadSame: return "rad+";
        case kRadNegated: return "rad-";
        case kDegSame: return "deg+";
        case kDegNegated: return "deg-";
    }
    return "?";
}

struct FieldCandidate {
    size_t index = 0;
    int unit = kRadSame;
    int hits = 0;   // turning seconds in which it matched in that unit
    int turns = 0;  // turning seconds it was watched in
    float value = 0;
};

class FieldScan {
public:
    static constexpr float kPi = 3.14159265358979f;
    static constexpr float kYawTurn = 10 * kPi / 180;   // a second counts for the yaw when the camera turned this much
    static constexpr float kPitchTurn = 5 * kPi / 180;  // ... for the pitch
    static constexpr float kTolerance = 0.2f;           // a match: within 20 % of the expected change

    struct SecondSummary {
        float dYaw = 0, dPitch = 0;  // the camera's turn over the second (radians)
        size_t changed = 0;          // fields that changed at all
        int samples = 0;
        bool yawTurn = false, pitchTurn = false;
    };

    size_t Size() const { return f_.size(); }
    // A new set of blocks: everything starts again.
    void Resize(size_t n) {
        f_.assign(n, Field{});
        haveCam_ = false;
        dYaw_ = dPitch_ = 0;
        samples_ = 0;
    }

    // One sample: `n` floats (a different count starts again), the camera's yaw and pitch.
    void Sample(const float* v, size_t n, float camYaw, float camPitch) {
        if (n != f_.size()) Resize(n);
        for (size_t i = 0; i < n; ++i) {
            Field& f = f_[i];
            const float x = v[i];
            if (!std::isfinite(x) || std::fabs(x) > 1e7f) {
                f.have = false;
                continue;
            }
            if (f.have) {
                const float d = x - f.last;
                if (d != 0) {
                    f.changed = true;
                    f.sumRad += WrapTo(d, 2 * kPi);
                    f.sumDeg += WrapTo(d, 360.0f);
                }
            }
            f.last = x;
            f.have = true;
        }
        if (std::isfinite(camYaw) && std::isfinite(camPitch)) {
            if (haveCam_) {
                dYaw_ += WrapTo(camYaw - lastYaw_, 2 * kPi);
                dPitch_ += camPitch - lastPitch_;
            }
            lastYaw_ = camYaw;
            lastPitch_ = camPitch;
            haveCam_ = true;
        }
        ++samples_;
    }

    // The second ends: each field's change against the camera's; the sums start again.
    SecondSummary EndSecond() {
        SecondSummary s;
        s.dYaw = dYaw_;
        s.dPitch = dPitch_;
        s.samples = samples_;
        s.yawTurn = std::fabs(dYaw_) >= kYawTurn;
        s.pitchTurn = std::fabs(dPitch_) >= kPitchTurn;
        for (Field& f : f_) {
            if (f.changed) ++s.changed;
            if (s.yawTurn) Score(f, dYaw_, &f.yawTurns, f.yawHits);
            if (s.pitchTurn) Score(f, dPitch_, &f.pitchTurns, f.pitchHits);
            f.sumRad = f.sumDeg = 0;
            f.changed = false;
        }
        dYaw_ = dPitch_ = 0;
        samples_ = 0;
        return s;
    }

    // The best `max` fields for the yaw (or the pitch): watched in at least `minTurns` turning seconds and
    // matching in more than half of them, by share then count.
    std::vector<FieldCandidate> Best(bool pitch, size_t max, int minTurns = 2) const {
        std::vector<FieldCandidate> out;
        for (size_t i = 0; i < f_.size(); ++i) {
            const Field& f = f_[i];
            const int turns = pitch ? f.pitchTurns : f.yawTurns;
            if (turns < minTurns) continue;
            const int* hits = pitch ? f.pitchHits : f.yawHits;
            int best = 0;
            for (int u = 1; u < kFieldUnits; ++u)
                if (hits[u] > hits[best]) best = u;
            if (hits[best] * 2 <= turns) continue;
            out.push_back({i, best, hits[best], turns, f.last});
        }
        std::sort(out.begin(), out.end(), [](const FieldCandidate& a, const FieldCandidate& b) {
            const float ra = static_cast<float>(a.hits) / a.turns, rb = static_cast<float>(b.hits) / b.turns;
            if (ra != rb) return ra > rb;
            if (a.hits != b.hits) return a.hits > b.hits;
            return a.index < b.index;
        });
        if (out.size() > max) out.resize(max);
        return out;
    }

    // To (-period/2, period/2].
    static float WrapTo(float a, float period) {
        const float half = period * 0.5f;
        a = std::fmod(a, period);
        if (a > half) a -= period;
        else if (a <= -half) a += period;
        return a;
    }

private:
    struct Field {
        float last = 0;
        bool have = false;
        bool changed = false;
        float sumRad = 0, sumDeg = 0;  // this second's change, wrapped per step at 2 pi / at 360
        int yawTurns = 0, pitchTurns = 0;
        int yawHits[kFieldUnits] = {};
        int pitchHits[kFieldUnits] = {};
    };

    static void Score(const Field& f, float camTurn, int* turns, int* hits) {
        ++*turns;
        const float deg = camTurn * (180.0f / kPi);
        const float want[kFieldUnits] = {camTurn, -camTurn, deg, -deg};
        const float got[kFieldUnits] = {f.sumRad, f.sumRad, f.sumDeg, f.sumDeg};
        for (int u = 0; u < kFieldUnits; ++u)
            if (std::fabs(got[u] - want[u]) <= kTolerance * std::fabs(want[u])) ++hits[u];
    }

    std::vector<Field> f_;
    bool haveCam_ = false;
    float lastYaw_ = 0, lastPitch_ = 0;
    float dYaw_ = 0, dPitch_ = 0;
    int samples_ = 0;
};

}  // namespace rv::probe
