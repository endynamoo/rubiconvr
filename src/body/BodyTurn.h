#pragma once

// M3, the AC's eyes (docs/AC-EYES.md 1c): which way the AC faces, found next to its position by watching
// it move. run27 (2026-12-21) found the AC's position at PlayerIns +0x5F0, but no rigid matrix ending
// there and no yaw-only quaternion beside it that turned. The facing may be stored another way, so every
// way is tried in the bytes around the position (0x100 either side):
// - a unit quaternion (any, not only yaw), each of its axes x, y, z, either sign, as the forward;
// - three 16-byte rows of an orthonormal basis, each row or column, either sign;
// - a single angle in radians, as (+-sin a, 0, +-cos a) or (+-cos a, 0, +-sin a).
// The truth: while the AC boosts, it mostly faces the way it moves. Each time the AC has moved 3 m since
// the last look, its heading is that move; a candidate's forward (on the floor) is compared with it. A
// candidate qualifies after 8 such looks with a mean error under 30 deg, having turned 45 deg or more
// (a constant never qualifies). The smallest error wins; a quaternion or rows before an angle.
// Pure (no Windows or game code): body_turn_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "body/BodyPose.h"

namespace rv::body {

enum class TurnKind : uint8_t { None, Quat, Rows, Angle };

inline const char* TurnText(TurnKind k) {
    switch (k) {
        case TurnKind::Quat: return "a quaternion";
        case TurnKind::Rows: return "a 3x3 basis";
        case TurnKind::Angle: return "an angle";
        case TurnKind::None: return "none";
    }
    return "?";
}

// One way to read the facing: where, how, and which axis (quaternion: 0-2; rows: 0-2 rows, 3-5 columns;
// angle: 0-3 the (sin, cos) pairing and signs below, `swap` for (cos, sin)) with which sign.
struct TurnSource {
    TurnKind kind = TurnKind::None;
    uint32_t off = 0;
    uint8_t axis = 0;
    bool negate = false;
    bool swap = false;  // the angle: (cos a, sin a) instead of (sin a, cos a)
    bool negX = false;  // the angle: the x part negated
};

inline size_t TurnBytes(TurnKind k) { return k == TurnKind::Quat ? 16 : k == TurnKind::Rows ? 48 : k == TurnKind::Angle ? 4 : 0; }

// The facing on the floor (unit), from the object's bytes; false when the bytes are not that kind.
inline bool TurnForward(const uint8_t* obj, size_t size, const TurnSource& t, V3* out) {
    if (t.kind == TurnKind::None || t.off + TurnBytes(t.kind) > size) return false;
    V3 f;
    if (t.kind == TurnKind::Quat) {
        float q[4];
        std::memcpy(q, obj + t.off, 16);
        for (float v : q)
            if (!std::isfinite(v)) return false;
        if (std::fabs(std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]) - 1) > 0.01f) return false;
        const V3 axis = t.axis == 0 ? V3{1, 0, 0} : t.axis == 1 ? V3{0, 1, 0} : V3{0, 0, 1};
        f = camwrite::RotateV(Quat{q[0], q[1], q[2], q[3]}, axis);
    } else if (t.kind == TurnKind::Rows) {
        float m[12];
        std::memcpy(m, obj + t.off, 12);
        std::memcpy(m + 3, obj + t.off + 16, 12);
        std::memcpy(m + 6, obj + t.off + 32, 12);
        for (int i = 0; i < 9; ++i)
            if (!std::isfinite(m[i])) return false;
        const V3 r0{m[0], m[1], m[2]}, r1{m[3], m[4], m[5]}, r2{m[6], m[7], m[8]};
        const float eps = 0.01f;
        if (std::fabs(camwrite::Len(r0) - 1) > eps || std::fabs(camwrite::Len(r1) - 1) > eps ||
            std::fabs(camwrite::Len(r2) - 1) > eps || std::fabs(camwrite::Dot(r0, r1)) > eps ||
            std::fabs(camwrite::Dot(r0, r2)) > eps || std::fabs(camwrite::Dot(r1, r2)) > eps)
            return false;
        if (t.axis < 3) f = t.axis == 0 ? r0 : t.axis == 1 ? r1 : r2;
        else f = V3{m[t.axis - 3], m[t.axis], m[t.axis + 3]};  // a column
    } else {
        float a;
        std::memcpy(&a, obj + t.off, 4);
        if (!std::isfinite(a) || std::fabs(a) > 7.0f) return false;
        const float s = std::sin(a), c = std::cos(a);
        f = t.swap ? V3{c, 0, s} : V3{s, 0, c};
        if (t.negX) f.x = -f.x;
    }
    if (t.negate) f = f * -1.0f;
    const V3 flat{f.x, 0, f.z};
    const float l = camwrite::Len(flat);
    if (l < 0.3f) return false;  // pointing up or down: no facing
    *out = flat * (1.0f / l);
    return true;
}

// The angle between two directions on the floor, degrees (0..180).
inline float FloorAngleDeg(V3 a, V3 b) {
    const float d = std::fmax(-1.0f, std::fmin(1.0f, a.x * b.x + a.z * b.z));
    return std::acos(d) * 57.29578f;
}

struct TurnChoice {
    TurnSource src;
    float meanErrDeg = 0;   // its mean difference from the AC's heading
    float turnedDeg = 0;    // how far it turned from its first look
    int samples = 0;        // heading looks it was compared in
    int qualified = 0;
};

inline constexpr float kTurnStep = 3.0f;       // metres the AC moves between heading looks
inline constexpr int kTurnMinSamples = 8;
inline constexpr float kTurnMaxErr = 30.0f;
inline constexpr float kTurnMinTurned = 45.0f;

class TurnSearch {
public:
    // The candidates in [lo, hi) of the object's bytes.
    void Start(uint32_t lo, uint32_t hi) {
        *this = TurnSearch{};
        for (uint32_t off = lo; off < hi; off += 4) {
            for (uint8_t axis = 0; axis < 3; ++axis)
                for (bool neg : {false, true}) cands_.push_back({{TurnKind::Quat, off, axis, neg, false, false}});
            if (off % 16 == 0)
                for (uint8_t axis = 0; axis < 6; ++axis)
                    for (bool neg : {false, true}) cands_.push_back({{TurnKind::Rows, off, axis, neg, false, false}});
            for (bool swap : {false, true})
                for (bool negX : {false, true})
                    for (bool neg : {false, true}) cands_.push_back({{TurnKind::Angle, off, 0, neg, swap, negX}});
        }
    }

    size_t Candidates() const { return cands_.size(); }
    int Looks() const { return looks_; }

    // One look: the object's bytes and the AC's position now.
    void Sample(const uint8_t* obj, size_t size, V3 acPos) {
        if (!havePos_) {
            lastPos_ = acPos;
            havePos_ = true;
            for (Cand& c : cands_) c.haveFirst = TurnForward(obj, size, c.src, &c.first);
            return;
        }
        const V3 move{acPos.x - lastPos_.x, 0, acPos.z - lastPos_.z};
        const float l = camwrite::Len(move);
        if (l > 60.0f) {  // a jump (a respawn, a cut): start the heading again
            lastPos_ = acPos;
            return;
        }
        if (l < kTurnStep) return;
        const V3 heading = move * (1.0f / l);
        lastPos_ = acPos;
        ++looks_;
        for (Cand& c : cands_) {
            if (c.dead) continue;
            V3 f;
            if (!TurnForward(obj, size, c.src, &f)) {
                c.dead = true;
                continue;
            }
            if (!c.haveFirst) {
                c.first = f;
                c.haveFirst = true;
            }
            c.turned = std::fmax(c.turned, FloorAngleDeg(c.first, f));
            c.err += FloorAngleDeg(f, heading);
            ++c.n;
        }
    }

    bool Best(TurnChoice* out) const {
        const Cand* best = nullptr;
        int qualified = 0;
        for (const Cand& c : cands_) {
            if (!Qualified(c)) continue;
            ++qualified;
            if (!best || Better(c, *best)) best = &c;
        }
        if (!best) return false;
        *out = Describe(*best);
        out->qualified = qualified;
        return true;
    }

    // For the probe's log: the closest followers of the heading that turned (qualified or not).
    std::vector<TurnChoice> Top(size_t most) const {
        std::vector<const Cand*> v;
        for (const Cand& c : cands_)
            if (!c.dead && c.n > 0 && c.turned >= 10.0f) v.push_back(&c);
        std::vector<TurnChoice> out;
        for (size_t k = 0; k < most && !v.empty(); ++k) {
            size_t bi = 0;
            for (size_t i = 1; i < v.size(); ++i)
                if (v[i]->err / v[i]->n < v[bi]->err / v[bi]->n) bi = i;
            TurnChoice t = Describe(*v[bi]);
            t.qualified = Qualified(*v[bi]) ? 1 : 0;
            out.push_back(t);
            v.erase(v.begin() + static_cast<std::ptrdiff_t>(bi));
        }
        return out;
    }

private:
    struct Cand {
        TurnSource src;
        V3 first;
        bool haveFirst = false;
        float turned = 0;
        double err = 0;
        int n = 0;
        bool dead = false;
    };

    static bool Qualified(const Cand& c) {
        return !c.dead && c.n >= kTurnMinSamples && c.turned >= kTurnMinTurned && c.err / c.n <= kTurnMaxErr;
    }
    static bool Better(const Cand& a, const Cand& b) {
        const double ea = a.err / a.n, eb = b.err / b.n;
        if (std::fabs(ea - eb) > 2.0) return ea < eb;
        const bool aa = a.src.kind == TurnKind::Angle, ba = b.src.kind == TurnKind::Angle;
        if (aa != ba) return !aa;
        return a.src.off < b.src.off;
    }
    static TurnChoice Describe(const Cand& c) {
        TurnChoice t;
        t.src = c.src;
        t.meanErrDeg = c.n ? static_cast<float>(c.err / c.n) : 0.0f;
        t.turnedDeg = c.turned;
        t.samples = c.n;
        return t;
    }

    std::vector<Cand> cands_;
    V3 lastPos_;
    bool havePos_ = false;
    int looks_ = 0;
};

// A yaw-only rotation (rows right, up, forward in the game's frame) from a facing on the floor.
inline Xf YawRows(V3 fwd) {
    Xf x;
    x.r2 = fwd;
    x.r1 = {0, 1, 0};
    x.r0 = camwrite::Cross(x.r1, fwd);
    return x;
}

}  // namespace rv::body
