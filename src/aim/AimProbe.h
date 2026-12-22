#pragma once

// The aim probe's judging (docs/SHOT-AIM.md 3): what one shot followed (the barrel, our hand's ray, the game's
// camera, the view), whether our arm or the game's was in the pose when it left, the ranking of the vectors that
// follow the game camera's ray, and the bullet's fields that lie along its flight. Pure: shot_aim_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "aim/AimMath.h"

namespace rv::shots {

// ---- One shot ------------------------------------------------------------------------------------------------

enum class ArmPose : uint8_t { Unknown, NoArms, Ours, Games };

// Which pose the muzzle came out of: its distance from where our solved arm's muzzle was, and from the game's.
inline ArmPose ArmAtShot(float fromOurs, float fromGames) {
    if (!std::isfinite(fromOurs) || !std::isfinite(fromGames)) return ArmPose::Unknown;
    if ((std::min)(fromOurs, fromGames) > 2.0f || std::fabs(fromOurs - fromGames) < 0.15f) return ArmPose::Unknown;
    return fromOurs < fromGames ? ArmPose::Ours : ArmPose::Games;
}
inline const char* ArmPoseText(ArmPose p) {
    switch (p) {
        case ArmPose::NoArms: return "arms off";
        case ArmPose::Ours: return "OUR arm";
        case ArmPose::Games: return "the GAME'S arm";
        case ArmPose::Unknown: break;
    }
    return "arm unclear";
}

struct Shot {
    int slot = -1;
    bool haveDir = false;
    bool matrixOurs = false;      // the shot's matrix is the one `aim slots` wrote
    bool matrixSet = false;       // the slot's valid byte was set (ours, or the game's precompute)
    bool locked = false;
    bool haveLimits = false;
    int limitYaw = 0, limitPitch = 0;
    ArmPose arm = ArmPose::Unknown;
    // Degrees off the shot's direction; negative: not known.
    float barrel = -1, hand = -1, camera = -1, view = -1;
};

enum class Follows : uint8_t { Unknown, OurMatrix, Barrel, BarrelTurned, AtLimit, Hand, Camera, View };

inline const char* FollowsText(Follows f) {
    switch (f) {
        case Follows::OurMatrix: return "OUR shot matrix (aim slots works)";
        case Follows::Barrel: return "the barrel";
        case Follows::BarrelTurned: return "the barrel, turned onto the aim within the weapon's limit (sticky)";
        case Follows::AtLimit: return "the barrel, turned toward the aim as far as the weapon's limit";
        case Follows::Hand: return "our hand's ray";
        case Follows::Camera: return "the game camera's aim (not the barrel)";
        case Follows::View: return "the view (not the barrel)";
        case Follows::Unknown: break;
    }
    return "nothing we know";
}

inline constexpr float kSameDeg = 2.0f;

// What the shot followed. The barrel first: with an arm that points where the player looks, the camera agrees too.
inline Follows Judge(const Shot& s) {
    if (s.matrixOurs) return Follows::OurMatrix;
    if (!s.haveDir) return Follows::Unknown;
    if (s.barrel >= 0 && s.barrel <= kSameDeg) return Follows::Barrel;
    if (s.barrel >= 0 && s.haveLimits && s.locked) {
        const float most = std::sqrt(static_cast<float>(s.limitYaw * s.limitYaw + s.limitPitch * s.limitPitch));
        const float least = static_cast<float>((std::min)(s.limitYaw, s.limitPitch));
        if (most > 0 && s.barrel <= most + 1.0f) return s.barrel >= least - 1.0f ? Follows::AtLimit : Follows::BarrelTurned;
    }
    if (s.hand >= 0 && s.hand <= kSameDeg) return Follows::Hand;
    const bool camera = s.camera >= 0 && s.camera <= 2 * kSameDeg, view = s.view >= 0 && s.view <= 2 * kSameDeg;
    if (camera && (!view || s.camera <= s.view)) return Follows::Camera;
    if (view) return Follows::View;
    return Follows::Unknown;
}

// A slot's shots so far.
struct SlotTally {
    static constexpr int kKinds = 8;
    int shots = 0, seen = 0;     // fired; with a direction read
    int follows[kKinds] = {};
    int ours = 0, games = 0;     // the arm in the pose when it left
    float sum[4] = {};           // degrees: barrel, hand, camera, view
    int n[4] = {};

    void Add(const Shot& s) {
        ++shots;
        if (s.haveDir) ++seen;
        ++follows[static_cast<int>(Judge(s))];
        ours += s.arm == ArmPose::Ours;
        games += s.arm == ArmPose::Games;
        const float v[4] = {s.barrel, s.hand, s.camera, s.view};
        for (int i = 0; i < 4; ++i) {
            if (v[i] < 0 || !s.haveDir) continue;
            sum[i] += v[i];
            ++n[i];
        }
    }
    float Mean(int i) const { return n[i] ? sum[i] / static_cast<float>(n[i]) : -1.0f; }
    // The kind most shots were (Unknown only when nothing else was seen).
    Follows Most() const {
        int best = 0;
        for (int i = 1; i < kKinds; ++i)
            if (follows[i] > (best ? follows[best] : 0)) best = i;
        return static_cast<Follows>(best);
    }
};

// ---- Vectors that follow the game camera's ray ----------------------------------------------------------------

// Every aligned triple of floats in a set of blocks, against the camera's ray, at each look after the camera has
// turned: a unit direction along it, or a point on it 15 m to 2 km out. A vector that stood still while the
// camera turned scores nothing, so a constant can never win.
class RayScan {
public:
    static constexpr float kTurnDeg = 2.0f;
    static constexpr float kAlongDeg = 1.5f;
    struct Hit {
        size_t index = 0;
        bool point = false;
        int hits = 0, looks = 0;
    };
    void Resize(size_t n) {
        f_.assign(n, Field{});
        looks_ = 0;
        have_ = false;
    }
    size_t Size() const { return f_.size(); }
    int Looks() const { return looks_; }

    // `v`: Size() floats (NaN where unreadable). True when the look counted.
    bool Sample(const float* v, V3 camPos, V3 camFwd) {
        if (f_.size() < 3 || !Finite(camPos) || !Unit(camFwd, &camFwd)) return false;
        if (have_ && AngleDeg(camFwd, lastFwd_) < kTurnDeg) return false;
        const bool first = !have_;
        have_ = true;
        lastFwd_ = camFwd;
        if (!first) ++looks_;
        const float cosAlong = std::cos(kAlongDeg / kDegPerRad);
        for (size_t i = 0; i + 2 < f_.size(); ++i) {
            Field& f = f_[i];
            const V3 p{v[i], v[i + 1], v[i + 2]};
            const bool moved = !first && Finite(p) && Finite(f.last) && Len(p - f.last) > 0.01f;
            f.last = p;
            if (!moved) continue;
            const float l2 = Dot(p, p);
            if (l2 > 0.98f && l2 < 1.02f && Dot(p, camFwd) > cosAlong) {
                ++f.dir;
                continue;
            }
            const V3 d = p - camPos;
            const float along = Dot(d, camFwd);
            if (along > 15.0f && along < 2000.0f && Len(d - camFwd * along) < 0.3f + along * 0.01f) ++f.point;
        }
        return !first;
    }
    // The best, most hits first; at least half the looks, and three.
    std::vector<Hit> Best(size_t most) const {
        std::vector<Hit> out;
        for (size_t i = 0; i < f_.size(); ++i) {
            const Field& f = f_[i];
            const int h = (std::max)(f.dir, f.point);
            if (h >= 3 && h * 2 >= looks_) out.push_back({i, f.point > f.dir, h, looks_});
        }
        std::stable_sort(out.begin(), out.end(), [](const Hit& a, const Hit& b) { return a.hits > b.hits; });
        if (out.size() > most) out.resize(most);
        return out;
    }

private:
    struct Field {
        V3 last{};
        int dir = 0, point = 0;
    };
    std::vector<Field> f_;
    V3 lastFwd_{};
    bool have_ = false;
    int looks_ = 0;
};

// ---- A bullet's fields along its flight -----------------------------------------------------------------------

// Which aligned triples of a bullet's bytes lie along the way it flew: its direction and its velocity.
class FlightScan {
public:
    explicit FlightScan(size_t bytes) : hits_(bytes / 4), length_(bytes / 4) {}
    void Add(const uint8_t* bytes, V3 flight) {
        V3 dir;
        if (!Unit(flight, &dir)) return;
        ++bullets_;
        for (size_t i = 0; i + 2 < hits_.size(); ++i) {
            float f[3];
            std::memcpy(f, bytes + i * 4, 12);
            const V3 v{f[0], f[1], f[2]};
            const float l = Len(v);
            if (!std::isfinite(l) || l < 0.05f || l > 1e5f || AngleDeg(v, dir) > 1.0f) continue;
            ++hits_[i];
            length_[i] = l;
        }
    }
    int Bullets() const { return bullets_; }
    struct Hit {
        uint32_t off = 0;
        int hits = 0;
        float length = 0;
    };
    std::vector<Hit> Best(size_t most) const {
        std::vector<Hit> out;
        for (size_t i = 0; i < hits_.size(); ++i)
            if (hits_[i] >= 2 && hits_[i] * 2 > bullets_) out.push_back({static_cast<uint32_t>(i * 4), hits_[i], length_[i]});
        std::stable_sort(out.begin(), out.end(), [](const Hit& a, const Hit& b) { return a.hits > b.hits; });
        if (out.size() > most) out.resize(most);
        return out;
    }

private:
    std::vector<int> hits_;
    std::vector<float> length_;
    int bullets_ = 0;
};

}  // namespace rv::shots
