#pragma once
// Manual reloads: the magazines' shapes (docs/RELOAD.md "The magazine and its well"). Made in code from a few
// convex pieces, our own plain heavy-industrial look; nothing of the game's is in here. Metres at mech scale
// (the AC's fingers are about six times a person's, so its magazine is about a metre long).
//
// The magazine's own axes, the same as a well's Place (ReloadTypes.h):
//   y  the way the barrel points (the rounds lie along it); in a hand, the way the fingers point
//   z  the way it goes IN; the origin is its mouth, so a magazine drawn at its well's Place is seated
//   x  what is left: y cross z with the game's own cross product (the weapon's left)
// Every triangle's (b - a) x (c - a) points out: clockwise from outside in Direct3D's left-handed view, its front face.
// Pure: magazine_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "reload/ReloadTypes.h"

namespace rv::reload {

struct MagVertex {
    float p[3];
    float n[3];
    float c[3];   // the colour in linear light
    float metal;  // 0 paint and rubber, 1 bare metal; kLit: paint that shines a little by itself
};
static_assert(sizeof(MagVertex) == 40);

enum class Shape : uint8_t { Box, Short, Drum, Shell, Spark, Halo, Plate, Count };
inline constexpr int kShapes = static_cast<int>(Shape::Count);
inline const char* ShapeText(Shape s) {
    switch (s) {
        case Shape::Box: return "box";
        case Shape::Short: return "short box";
        case Shape::Drum: return "drum";
        case Shape::Shell: return "shell";
        case Shape::Spark: return "spark";
        case Shape::Halo: return "halo";
        case Shape::Plate: return "plate";
        default: return "?";
    }
}

struct Mesh {
    std::vector<MagVertex> v;  // three to a triangle: small, and every edge is hard where it should be
    V3 low, high;              // its box
    float grow = 0;            // every piece this much larger all round: the shape's outline (MakeMesh)

    int Triangles() const { return static_cast<int>(v.size() / 3); }
    // The middle and how far the corners are from it: for "is it in the picture".
    V3 Centre() const { return (low + high) * 0.5f; }
    float Radius() const { return camwrite::Len(high - low) * 0.5f; }
};

namespace meshmake {

struct P2 {
    float u = 0, v = 0;
};
struct Paint {
    float r = 0.1f, g = 0.1f, b = 0.1f, metal = 0;
};
inline constexpr float kLit = 2.0f;  // MagVertex::metal of the marks that are found in the dark

// Which way a piece is pushed: along x (profile in y, z), y (z, x) or z (x, y). Always u cross v = w.
enum class Along : uint8_t { X, Y, Z };

inline V3 At(Along a, float u, float v, float w) {
    if (a == Along::X) return {w, u, v};
    if (a == Along::Y) return {v, w, u};
    return {u, v, w};
}

// The pieces below are drawn up with x along the barrel and y to the weapon's right; a quarter turn about z makes them
// the magazine's own axes.
inline void Put(Mesh* m, V3 p, V3 n, const Paint& c) {
    m->v.push_back({{-p.y, p.x, p.z}, {-n.y, n.x, n.z}, {c.r, c.g, c.b}, c.metal});
}
inline V3 Norm(V3 v) {
    const float l = camwrite::Len(v);
    return l > 1e-12f ? v * (1.0f / l) : V3{0, 0, 1};
}
inline void Triangle(Mesh* m, V3 a, V3 b, V3 c, const Paint& paint) {
    const V3 n = Norm(camwrite::Cross(b - a, c - a));
    Put(m, a, n, paint);
    Put(m, b, n, paint);
    Put(m, c, n, paint);
}

// One end of a piece: how far along, the profile's size there and its middle.
struct End {
    float w = 0, size = 1;
    P2 at;
};

// A convex profile (its points counter-clockwise in u, v) pushed from one end to the other, both ends closed. An end of
// size 0 is a point. `round`: the sides are shaded as one curved surface. `bevel`: the paint of a cut Rect's corners.
inline void Loft(Mesh* m, Along along, const std::vector<P2>& profile, End from, End to, const Paint& paint, bool round = false,
                 const Paint* bevel = nullptr) {
    const size_t n = profile.size();
    if (n < 3 || !(to.w > from.w)) return;
    const float grow = m->grow;
    from.w -= grow;
    to.w += grow;
    auto point = [&](size_t i, const End& e) {
        const P2 p = profile[i % n];
        const float r = std::sqrt(p.u * p.u + p.v * p.v);
        const P2 more = grow <= 0 || r <= 0 ? P2{} : round ? P2{p.u / r * grow, p.v / r * grow}
                                                          : P2{p.u > 0 ? grow : -grow, p.v > 0 ? grow : -grow};
        return At(along, e.at.u + p.u * e.size + more.u, e.at.v + p.v * e.size + more.v, e.w);
    };
    // The slope of a narrowing side leans its normal along w.
    const float slope = (from.size - to.size) / (to.w - from.w);
    auto normal = [&](size_t i) {
        const P2 p = profile[i % n];
        const float r = std::sqrt(p.u * p.u + p.v * p.v);
        return Norm(At(along, r > 0 ? p.u / r : 0, r > 0 ? p.v / r : 0, slope * r));
    };
    for (size_t i = 0; i < n; ++i) {
        const V3 a = point(i, from), b = point(i + 1, from), c = point(i + 1, to), d = point(i, to);
        auto side = [&](V3 p, V3 q, V3 r, size_t ip, size_t iq, size_t ir) {
            if (!round) {
                Triangle(m, p, q, r, bevel && n == 8 && i % 2 == 0 ? *bevel : paint);
                return;
            }
            Put(m, p, normal(ip), paint);
            Put(m, q, normal(iq), paint);
            Put(m, r, normal(ir), paint);
        };
        if (from.size > 0) side(a, b, c, i, i + 1, i + 1);
        if (to.size > 0) side(a, c, d, i, i + 1, i);
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        if (to.size > 0) Triangle(m, point(0, to), point(i, to), point(i + 1, to), paint);
        if (from.size > 0) Triangle(m, point(0, from), point(i + 1, from), point(i, from), paint);
    }
}

// A rectangle with its corners cut off (cut 0: a plain one).
inline std::vector<P2> Rect(float halfU, float halfV, float cut = 0) {
    if (cut <= 0) return {{halfU, -halfV}, {halfU, halfV}, {-halfU, halfV}, {-halfU, -halfV}};
    return {{halfU - cut, -halfV}, {halfU, -halfV + cut}, {halfU, halfV - cut}, {halfU - cut, halfV},
            {-halfU + cut, halfV}, {-halfU, halfV - cut}, {-halfU, -halfV + cut}, {-halfU + cut, -halfV}};
}
inline std::vector<P2> Circle(float radius, int sides) {
    std::vector<P2> p;
    for (int i = 0; i < sides; ++i) {
        const float a = 6.2831853f * static_cast<float>(i) / static_cast<float>(sides);
        p.push_back({radius * std::cos(a), radius * std::sin(a)});
    }
    return p;
}

inline constexpr Paint kSteel{0.135f, 0.142f, 0.152f, 0.70f};   // dark, worn
inline constexpr Paint kEdge{0.480f, 0.490f, 0.500f, 1.0f};     // bare metal where it rubs: every corner of the body
inline constexpr Paint kBlack{0.022f, 0.023f, 0.026f, 0.15f};   // rubber and polymer
inline constexpr Paint kRib{0.060f, 0.062f, 0.066f, 0.15f};     // ... where it stands out
inline constexpr Paint kOrange{0.900f, 0.260f, 0.018f, kLit};   // the marks: the same on every magazine, and on nothing else
inline constexpr Paint kBrass{0.560f, 0.350f, 0.110f, 1.0f};
inline constexpr Paint kCopper{0.430f, 0.170f, 0.080f, 1.0f};

// A round lying along x: the case, the shoulder and the bullet.
inline void Round(Mesh* m, float y, float z, float radius, float length) {
    const std::vector<P2> c = Circle(radius, 12);
    const float x0 = -length * 0.5f, x1 = x0 + length * 0.62f, x2 = x1 + length * 0.08f, x3 = x0 + length;
    const P2 at{y, z};
    Loft(m, Along::X, c, {x0, 1.0f, at}, {x1, 1.0f, at}, kBrass, true);
    Loft(m, Along::X, c, {x1, 1.0f, at}, {x2, 0.72f, at}, kBrass, true);
    Loft(m, Along::X, c, {x2, 0.66f, at}, {x2 + (x3 - x2) * 0.55f, 0.5f, at}, kCopper, true);
    Loft(m, Along::X, c, {x2 + (x3 - x2) * 0.55f, 0.5f, at}, {x3, 0.12f, at}, kCopper, true);
}

// One seen from the side only, in a window: the case and the bullet, no more.
inline void WindowRound(Mesh* m, float y, float z, float radius, float length) {
    const std::vector<P2> c = Circle(radius, 8);
    const float x0 = -length * 0.5f, x1 = x0 + length * 0.66f;
    Loft(m, Along::X, c, {x0, 1.0f, {y, z}}, {x1, 1.0f, {y, z}}, kBrass, true);
    Loft(m, Along::X, c, {x1, 0.8f, {y, z}}, {x0 + length, 0.3f, {y, z}}, kCopper, true);
}

// The part that goes into the weapon: two lips and the rounds between them.
inline void Mouth(Mesh* m, float halfX, float halfY, int rounds) {
    const float lip = 0.04f;
    for (const float s : {-1.0f, 1.0f})
        Loft(m, Along::Z, Rect(halfX * 0.80f, lip * 0.5f), {-0.02f, 1.0f, {-halfX * 0.14f, s * (halfY - lip)}},
             {0.075f, 1.0f, {-halfX * 0.14f, s * (halfY - lip)}}, kEdge);
    const float room = halfY - lip * 1.6f;
    const float radius = rounds > 1 ? room * 0.52f : std::min(room * 0.80f, 0.095f);
    for (int i = 0; i < rounds; ++i) Round(m, rounds > 1 ? (i ? 1.0f : -1.0f) * radius : 0.0f, 0.02f, radius, halfX * 1.80f);
}

// A wide head that goes into the gun, and under it the handle a fist closes round: from the side a T, which reads as a
// magazine from any distance. Rounds behind a window on either side, the orange band where head and handle meet.
inline void BoxMagazine(Mesh* m, float halfX, float halfY, float head, float length, int rounds) {
    const float cut = 0.05f, plate = 0.10f;
    const float gripX = halfX * 0.56f, gripY = halfY * 0.80f;
    Loft(m, Along::Z, Rect(halfX, halfY, cut), {-head, 1.0f, {}}, {-0.05f, 1.0f, {}}, kSteel, false, &kEdge);
    Loft(m, Along::Z, Rect(halfX * 0.965f, halfY * 0.88f, cut), {-0.05f, 1.0f, {}}, {0, 1.0f, {}}, kEdge);
    // The windows: a black frame let into each side, and the rounds in it.
    const float top = -0.13f, low = -head + 0.17f, tall = top - low;
    for (const float s : {-1.0f, 1.0f}) {
        const float a = s * (halfY - 0.03f), b = s * (halfY + 0.012f);
        Loft(m, Along::Y, Rect(tall * 0.5f, halfX * 0.66f), {std::min(a, b), 1.0f, {(top + low) * 0.5f, -halfX * 0.10f}},
             {std::max(a, b), 1.0f, {(top + low) * 0.5f, -halfX * 0.10f}}, kBlack);
        const float r = tall / static_cast<float>(2 * rounds + 1);
        for (int i = 0; i < rounds + 1; ++i)
            WindowRound(m, s * (halfY + 0.004f), low + r * (1.0f + 2.0f * static_cast<float>(i)) * 0.98f - r * 0.4f, r * 0.80f, halfX * 1.16f);
    }
    Loft(m, Along::Z, Rect(halfX + 0.014f, halfY + 0.014f, cut), {-head + 0.02f, 1.0f, {}}, {-head + 0.12f, 1.0f, {}}, kOrange);
    // The neck narrows to the handle.
    Loft(m, Along::Z, Rect(gripX, gripY, cut), {-head - 0.09f, 1.0f, {}}, {-head, 1.22f, {}}, kSteel, false, &kEdge);
    Loft(m, Along::Z, Rect(gripX, gripY, cut), {-length + plate, 1.0f, {}}, {-head - 0.09f, 1.0f, {}}, kBlack);
    const float lowest = -length + plate + 0.05f, highest = -head - 0.13f;
    const int ribs = 4;
    for (int i = 0; i < ribs; ++i) {
        const float w = lowest + (highest - lowest) * (static_cast<float>(i) + 0.5f) / static_cast<float>(ribs);
        Loft(m, Along::Z, Rect(gripX + 0.016f, gripY + 0.016f, cut), {w - 0.028f, 1.0f, {}}, {w + 0.028f, 1.0f, {}}, kRib);
    }
    // A steel spine down its front, and the floor plate with a mark of its own: the end that sticks out of the fist.
    Loft(m, Along::Z, Rect(0.035f, gripY * 0.5f), {-length + plate, 1.0f, {gripX + 0.022f, 0}}, {-head, 1.0f, {gripX + 0.022f, 0}}, kEdge);
    Loft(m, Along::Z, Rect(gripX * 1.16f, gripY * 1.24f, cut), {-length, 0.95f, {}}, {-length + plate, 1.0f, {}}, kSteel, false, &kEdge);
    Loft(m, Along::Z, Rect(gripX * 0.36f, gripY * 1.24f + 0.014f, 0.02f), {-length - 0.012f, 1.0f, {}}, {-length + plate * 0.8f, 1.0f, {}}, kOrange);
    Mouth(m, halfX, halfY, rounds);
}

inline void DrumMagazine(Mesh* m) {
    const float radius = 0.52f, half = 0.23f, neck = 0.24f;
    const P2 middle{-neck - radius * 0.94f, 0};  // u is z here, v is x
    const std::vector<P2> rim = Circle(radius, 24);
    Loft(m, Along::Y, rim, {-half, 1.0f, middle}, {half, 1.0f, middle}, kSteel, true);
    // The side plates, the hubs and the marked ring; a bare rim on either edge.
    for (const float s : {-1.0f, 1.0f}) {
        auto disc = [&](float size, float inner, float outer, const Paint& paint) {
            const float a = s * inner, b = s * outer;
            Loft(m, Along::Y, rim, {std::min(a, b), size, middle}, {std::max(a, b), size, middle}, paint, true);
        };
        disc(1.03f, half - 0.05f, half + 0.004f, kEdge);
        disc(0.90f, half - 0.01f, half + 0.025f, kBlack);
        disc(0.66f, half + 0.015f, half + 0.040f, kOrange);
        disc(0.54f, half + 0.030f, half + 0.052f, kSteel);
        disc(0.18f, half + 0.045f, half + 0.085f, kEdge);
    }
    // The neck that goes in.
    Loft(m, Along::Z, Rect(0.34f, 0.15f, 0.03f), {-neck - 0.10f, 1.10f, {}}, {0, 1.0f, {}}, kSteel, false, &kEdge);
    Mouth(m, 0.34f, 0.15f, 1);
}

// A single large round, going in nose first.
inline void ShellRound(Mesh* m) {
    const std::vector<P2> c = Circle(0.21f, 20);
    Loft(m, Along::Z, c, {-1.18f, 1.10f, {}}, {-1.12f, 1.10f, {}}, kEdge, true);  // the rim
    Loft(m, Along::Z, c, {-1.12f, 1.0f, {}}, {-0.52f, 0.985f, {}}, kBrass, true);
    Loft(m, Along::Z, c, {-0.52f, 1.03f, {}}, {-0.46f, 1.03f, {}}, kCopper, true);  // the driving band
    Loft(m, Along::Z, c, {-0.46f, 0.96f, {}}, {-0.34f, 0.96f, {}}, kOrange, true);
    Loft(m, Along::Z, c, {-0.34f, 0.96f, {}}, {-0.18f, 0.80f, {}}, kSteel, true);
    Loft(m, Along::Z, c, {-0.18f, 0.80f, {}}, {-0.06f, 0.52f, {}}, kSteel, true);
    Loft(m, Along::Z, c, {-0.06f, 0.52f, {}}, {0, 0.22f, {}}, kEdge, true);
}

}  // namespace meshmake

// `grow` metres larger all round: drawn from behind it is the outline (MagDraw.cpp).
inline Mesh MakeMesh(Shape s, float grow = 0) {
    using namespace meshmake;
    Mesh m;
    m.grow = grow;
    switch (s) {
        // Against the rifle 10020100 (its own magazine is 1.6 m long and 1.0 deep): about as large as that.
        case Shape::Box: BoxMagazine(&m, 0.65f, 0.18f, 0.58f, 1.22f, 2); break;
        case Shape::Short: BoxMagazine(&m, 0.56f, 0.24f, 0.52f, 1.10f, 1); break;
        case Shape::Drum: DrumMagazine(&m); break;
        case Shape::Shell: ShellRound(&m); break;
        case Shape::Spark: Loft(&m, Along::Z, Rect(0.5f, 0.5f), {-0.5f, 1.0f, {}}, {0.5f, 0.4f, {}}, {1.0f, 0.55f, 0.18f, 0}); break;
        // A metre each way, for a size of its own along each axis; its outline is a larger one, never a grown one.
        case Shape::Plate:
            m.grow = 0;
            Loft(&m, Along::Z, Rect(0.5f, 0.5f), {-0.5f, 1.0f, {}}, {0.5f, 1.0f, {}}, kOrange);
            break;
        // A flat square to look at: the shader makes a soft round glow of it.
        case Shape::Halo:
            for (const P2 p : {P2{-1, -1}, P2{-1, 1}, P2{1, 1}, P2{-1, -1}, P2{1, 1}, P2{1, -1}})
                m.v.push_back({{p.u, p.v, 0}, {0, 0, -1}, {kOrange.r, kOrange.g, kOrange.b}, 0});
            break;
        default: break;
    }
    if (!m.v.empty()) {
        m.low = m.high = {m.v[0].p[0], m.v[0].p[1], m.v[0].p[2]};
        for (const MagVertex& v : m.v) {
            m.low = {std::min(m.low.x, v.p[0]), std::min(m.low.y, v.p[1]), std::min(m.low.z, v.p[2])};
            m.high = {std::max(m.high.x, v.p[0]), std::max(m.high.y, v.p[1]), std::max(m.high.z, v.p[2])};
        }
    }
    return m;
}

// ---- Which magazine a weapon gets ---------------------------------------------------------------------------

struct Look {
    Shape shape = Shape::Box;
    float size = 1.0f;
};

// By how the weapon feeds and how much its magazine holds: our own rule, not the game's models.
inline Look LookOf(const Ammo& a) {
    if (a.feed == Feed::Single || (a.ok && a.magazineSize == 1)) return {Shape::Shell, 1.0f};
    const int n = a.ok ? a.magazineSize : 0;
    if (n <= 0) return {Shape::Box, 1.0f};
    if (n <= 8) return {Shape::Short, 1.0f};
    if (n < 80) return {Shape::Box, n < 24 ? 0.9f : 1.0f};
    return {Shape::Drum, n >= 200 ? 1.15f : 1.0f};
}

}  // namespace rv::reload
