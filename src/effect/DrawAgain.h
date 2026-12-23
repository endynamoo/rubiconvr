#pragma once
// Way B of docs/SWORD-EFFECT.md: one of the game's own draws, drawn again in a later frame. The parts without Direct3D:
// sword_effect_selftest. Nothing draws with them yet: which draws are the blade's is for the probe to say.
//
// A caught draw binds two kinds of things. What belongs to its FRAME (the camera's constants, the lists of lights) is stale in the
// next one; what belongs to IT (its own numbers, its textures) is what it is caught for. Which is which needs no knowledge of the
// shader: what the draw just before it in the same pass bound as well, at the same root with the same signature, is the frame's. In a
// later frame it is taken from that same neighbour, which is drawn in every one.
//
// Its place: moved from where the forearm was when it was caught to where it is now, with the words' move, turn and size on top.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "body/VrikMath.h"

namespace rv::effect {

inline constexpr int kRoots = 12;

struct Buffer {
    uint64_t va = 0;
    uint32_t size = 0, stride = 0;
};
// What a list has bound at a draw.
struct Bound {
    uint64_t pso = 0, rootSig = 0, rt = 0, dsv = 0, ib = 0;
    uint8_t targets = 0, topology = 0;
    Buffer vb[2];
    uint8_t kind[kRoots] = {};  // 'c' a constant buffer, 's' a buffer read, 't' a table, 'u' a buffer written; 0: nothing seen
    uint64_t root[kRoots] = {};
};

namespace again {

using camwrite::V3;
using stereo::Quat;

// A bit for each root the two draws have the same at. Another signature: none, its roots mean other things.
inline uint32_t SharedRoots(const Bound& a, const Bound& b) {
    if (!a.rootSig || a.rootSig != b.rootSig) return 0;
    uint32_t mask = 0;
    for (int i = 0; i < kRoots; ++i)
        if (a.kind[i] && a.kind[i] == b.kind[i] && a.root[i] == b.root[i]) mask |= 1u << i;
    return mask;
}

// What to bind for the caught draw in the frame of `now`, its neighbour as drawn there. `shared`: SharedRoots of the two in the frame it
// was caught in. False: the neighbour is not what it was (another pipeline, signature, or a kind at a shared root), or nothing was shared at all,
// so that not even the camera would be this frame's.
inline bool Rebind(const Bound& caught, uint32_t shared, uint64_t neighbour, const Bound& now, Bound* out) {
    if (!shared || now.pso != neighbour || now.rootSig != caught.rootSig) return false;
    Bound b = caught;
    b.rt = now.rt;
    b.dsv = now.dsv;
    for (int i = 0; i < kRoots; ++i) {
        if (!(shared & (1u << i))) continue;
        if (now.kind[i] != caught.kind[i]) return false;
        b.root[i] = now.root[i];
    }
    *out = b;
    return true;
}

// Where a forearm is: its bone's turn, and the wrist.
struct Fore {
    Quat q;
    V3 at;
};
// p' = to + turn * (p - from) * size, in the world. From the wrist, not from the map's middle: turning a place kilometres out would lose
// centimetres in a float.
struct Shift {
    Quat turn;
    V3 from, to;
    float size = 1;
    V3 Point(V3 p) const { return to + vrik::Rot(turn, p - from) * size; }
    V3 Way(V3 v) const { return vrik::Rot(turn, v); }
};
// `move` in metres and `turn` in degrees about the forearm's own axes (x, y, z of its bone), `size` about the wrist.
inline Shift Carry(const Fore& then, const Fore& now, const float move[3], const float turn[3], float size) {
    constexpr float kRad = 3.14159265f / 180;
    const Quat own = vrik::QMul(vrik::AxisAngle({1, 0, 0}, turn[0] * kRad), vrik::QMul(vrik::AxisAngle({0, 1, 0}, turn[1] * kRad), vrik::AxisAngle({0, 0, 1}, turn[2] * kRad)));
    Shift s;
    s.turn = vrik::QNorm(vrik::QMul(vrik::QMul(now.q, own), vrik::QConj(then.q)));
    s.size = size;
    s.from = then.at;
    s.to = now.at + vrik::Rot(now.q, V3{move[0], move[1], move[2]});
    return s;
}

// Three floats at `at` of each vertex, moved in place: a place (`way` false) or a direction. False: they do not fit, or one is no number.
inline bool MoveVertices(uint8_t* v, size_t bytes, uint32_t stride, uint32_t at, const Shift& s, bool way) {
    if (stride < 12 || at + 12 > stride) return false;
    for (size_t i = 0; i + stride <= bytes; i += stride) {
        float f[3];
        std::memcpy(f, v + i + at, 12);
        if (!std::isfinite(f[0] + f[1] + f[2])) return false;
        const V3 p = way ? s.Way({f[0], f[1], f[2]}) : s.Point({f[0], f[1], f[2]});
        f[0] = p.x, f[1] = p.y, f[2] = p.z;
        std::memcpy(v + i + at, f, 12);
    }
    return true;
}
// A 3x4 matrix, rows, the place in the last column, that takes a model's points into the world.
inline void MoveMatrix(float m[12], const Shift& s) {
    for (int c = 0; c < 4; ++c) {
        const V3 v{m[c], m[4 + c], m[8 + c]};
        const V3 r = c == 3 ? s.Point(v) : s.Way(v) * s.size;
        m[c] = r.x, m[4 + c] = r.y, m[8 + c] = r.z;
    }
}

// Which of `n` caught frames is shown `seconds` into the loop: up and down again, so that no jump is seen at its end.
inline int LoopAt(double seconds, int n, double perSecond) {
    if (n < 2 || !(seconds > 0) || !(perSecond > 0)) return 0;
    const int span = 2 * (n - 1), i = static_cast<int>(std::fmod(seconds * perSecond, span));
    return i < n ? i : span - i;
}

}  // namespace again
}  // namespace rv::effect
