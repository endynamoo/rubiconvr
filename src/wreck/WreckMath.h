#pragma once

// Small sums for the pieces of an enemy (docs/WRECK.md). Pure.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "wreck/WreckTypes.h"

namespace rv::wreck {

inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3& operator+=(V3& a, V3 b) { return a = a + b; }
inline V3& operator-=(V3& a, V3 b) { return a = a - b; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Len2(V3 a) { return Dot(a, a); }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline V3 Unit(V3 a, V3 none = {}) {
    const float n = Len(a);
    return n > 1e-9f && std::isfinite(n) ? a * (1 / n) : none;
}
inline V3 Mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
inline V3 Least(V3 a, V3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline V3 Most(V3 a, V3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
// Any direction square to `n`.
inline V3 Aside(V3 n) { return Unit(std::fabs(n.y) < 0.9f ? Cross(n, {0, 1, 0}) : Cross(n, {1, 0, 0}), {1, 0, 0}); }

inline Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat Back(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Quat Unit(Quat q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(n > 1e-9f) || !std::isfinite(n)) return {};
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}
inline V3 Rotate(Quat q, V3 v) {
    const V3 u{q.x, q.y, q.z};
    const V3 t = Cross(u, v) * 2;
    return v + t * q.w + Cross(u, t);
}
inline V3 Unrotate(Quat q, V3 v) { return Rotate(Back(q), v); }
inline Quat About(V3 axis, float radians) {
    const V3 a = Unit(axis) * std::sin(radians * 0.5f);
    return {a.x, a.y, a.z, std::cos(radians * 0.5f)};
}
inline V3 Apply(const Rigid& r, V3 p) { return Rotate(r.turn, p - r.about) + r.about + r.move; }

inline V3 Apply(const M34& a, V3 p) {
    return {a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3], a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
            a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3]};
}
inline M34 operator*(const M34& a, const M34& b) {
    M34 o;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c] + (c == 3 ? a.m[r][3] : 0.0f);
    return o;
}
inline M34 Placed(Quat q, V3 at) {
    const V3 x = Rotate(q, {1, 0, 0}), y = Rotate(q, {0, 1, 0}), z = Rotate(q, {0, 0, 1});
    M34 o;
    const V3 row[3] = {{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}};
    const float t[3] = {at.x, at.y, at.z};
    for (int r = 0; r < 3; ++r) {
        o.m[r][0] = row[r].x;
        o.m[r][1] = row[r].y;
        o.m[r][2] = row[r].z;
        o.m[r][3] = t[r];
    }
    return o;
}
inline float Turned(const M34& a) {  // the determinant: under 0 it is a mirror
    return a.m[0][0] * (a.m[1][1] * a.m[2][2] - a.m[1][2] * a.m[2][1]) - a.m[0][1] * (a.m[1][0] * a.m[2][2] - a.m[1][2] * a.m[2][0]) +
           a.m[0][2] * (a.m[1][0] * a.m[2][1] - a.m[1][1] * a.m[2][0]);
}
// False: flat, there is no way back.
inline bool Undo(const M34& a, M34* out) {
    const float d = Turned(a);
    if (!(std::fabs(d) > 1e-12f) || !std::isfinite(d)) return false;
    const float k = 1 / d;
    M34 o;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            const int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
            o.m[r][c] = (a.m[r1][c1] * a.m[r2][c2] - a.m[r1][c2] * a.m[r2][c1]) * k;
        }
    for (int r = 0; r < 3; ++r) o.m[r][3] = -(o.m[r][0] * a.m[0][3] + o.m[r][1] * a.m[1][3] + o.m[r][2] * a.m[2][3]);
    *out = o;
    return true;
}

// The same numbers from the same seed on every machine (splitmix64).
class Dice {
public:
    explicit Dice(uint64_t seed) : s_(seed + 0x9E3779B97F4A7C15ull) {}
    uint64_t Next() {
        uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float Share() { return static_cast<float>(Next() >> 40) * (1.0f / 16777216.0f); }  // 0 up to 1
    float Between(float a, float b) { return a + (b - a) * Share(); }
    V3 Way() {  // any direction
        const float z = Between(-1, 1), a = Between(0, 6.2831853f), r = std::sqrt(std::max(0.0f, 1 - z * z));
        return {r * std::cos(a), z, r * std::sin(a)};
    }

private:
    uint64_t s_;
};

// The 13 directions (and back) a body's outermost points are looked for in.
inline constexpr int kWays = 13;
inline constexpr V3 kWay[kWays] = {{1, 0, 0},           {0, 1, 0},           {0, 0, 1},           {0.577f, 0.577f, 0.577f}, {0.577f, 0.577f, -0.577f},
                                   {0.577f, -0.577f, 0.577f}, {-0.577f, 0.577f, 0.577f}, {0.707f, 0.707f, 0},   {0.707f, -0.707f, 0},
                                   {0, 0.707f, 0.707f}, {0, 0.707f, -0.707f}, {0.707f, 0, 0.707f}, {0.707f, 0, -0.707f}};

}  // namespace rv::wreck
