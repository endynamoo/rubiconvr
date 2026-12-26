#pragma once

// A made-up mech for the tests of the wrecks (docs/WRECK.md): a biped of hard shells, 8 m high, as a game would have it: some shells
// closed and stuck into each other, some open plates, a skinned bellows and a hose, 25 bones, six draws, the weapon and the backpack
// modelled in a space of their own, one shell of two materials. Nothing of it is of any game: boxes, tubes and balls.
//
//   rv::wrecktest::Mech m = rv::wrecktest::MakeMech();      // about 40,000 triangles; MakeMech(2) about four times as many
//   m.body                                                 // posed for a fight, its feet at (0, 0, 0) from Body::origin, facing +Z
//   m.body.parts[i], m.look[i]                             // a colour for each draw
//   rv::wrecktest::PoseMech(&m, rv::wrecktest::Stance::Bind);

#include <array>
#include <cmath>
#include <vector>

#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wrecktest {

using namespace rv::wreck;

enum Bone : int {
    kPelvis, kWaist, kChest, kNeck, kHead, kClavL, kUpperArmL, kForeArmL, kHandL, kClavR, kUpperArmR, kForeArmR, kHandR, kGun,
    kThighL, kShinL, kFootL, kToeL, kThighR, kShinR, kFootR, kToeR, kPack, kPod, kSkirt, kBoneCount
};
enum Draw : int { kFrame, kArmour, kTrim, kWeapon, kBack, kGlow, kDrawCount };
enum class Stance { Bind, Stand, Fight };

struct Mech {
    Body body;
    V3 look[kDrawCount];
    int shells = 0;
    bool clockwise = false;
    size_t Triangles() const {
        size_t n = 0;
        for (const Part& p : body.parts) n += p.index.size() / 3;
        return n;
    }
};

namespace detail {

struct BoneRest {
    int parent;
    V3 at;
};
// In the bind pose: the arms straight out, the legs straight down.
inline const BoneRest* Rest() {
    static const BoneRest r[kBoneCount] = {
        {-1, {0, 4.35f, 0}},             // pelvis
        {kPelvis, {0, 4.75f, 0}},        // waist
        {kWaist, {0, 5.45f, 0}},         // chest
        {kChest, {0, 6.95f, 0.1f}},      // neck
        {kNeck, {0, 7.15f, 0.15f}},      // head
        {kChest, {0.9f, 6.45f, 0}},      {kClavL, {1.6f, 6.45f, 0}},  {kUpperArmL, {3.05f, 6.45f, 0}},  {kForeArmL, {4.5f, 6.45f, 0}},
        {kChest, {-0.9f, 6.45f, 0}},     {kClavR, {-1.6f, 6.45f, 0}}, {kUpperArmR, {-3.05f, 6.45f, 0}}, {kForeArmR, {-4.5f, 6.45f, 0}},
        {kHandR, {-4.8f, 6.45f, 0}},     // the gun
        {kPelvis, {0.75f, 4.2f, 0}},     {kThighL, {0.8f, 2.55f, 0}}, {kShinL, {0.8f, 0.75f, -0.1f}},   {kFootL, {0.8f, 0.25f, 0.6f}},
        {kPelvis, {-0.75f, 4.2f, 0}},    {kThighR, {-0.8f, 2.55f, 0}}, {kShinR, {-0.8f, 0.75f, -0.1f}}, {kFootR, {-0.8f, 0.25f, 0.6f}},
        {kChest, {0, 6.2f, -0.9f}},      // the backpack
        {kPack, {0.95f, 7.2f, -1.0f}},   // a missile pod
        {kPelvis, {0, 4.2f, 0.7f}},      // the skirt's front plate
    };
    return r;
}

struct Maker {
    Mech* m;
    int n;  // cuts along an edge
    struct Skin {
        std::array<uint16_t, 4> joint{};
        std::array<float, 4> weight{1, 0, 0, 0};
    };
    // Where a draw's bind space is: the weapon and the back are modelled about their own places.
    static V3 Home(int draw) { return draw == kWeapon ? Rest()[kGun].at : draw == kBack ? Rest()[kPack].at : V3{}; }
    // The palette's row of a bone: the trim's palette is written the other way round, the weapon's and the back's are short.
    static uint16_t Row(int draw, int bone) {
        if (draw == kTrim) return static_cast<uint16_t>(kBoneCount - 1 - bone);
        if (draw == kWeapon) return bone == kGun ? 0 : 1;
        if (draw == kBack) return bone == kPack ? 0 : bone == kPod ? 1 : 2;
        return static_cast<uint16_t>(bone);
    }
    static Skin One(int draw, int bone) {
        Skin s;
        s.joint[0] = Row(draw, bone);
        return s;
    }

    uint32_t Vertex(int draw, V3 at, const Skin& s) {
        Part& p = m->body.parts[draw];
        p.bind.push_back(at - Home(draw));
        p.joint.push_back(s.joint);
        p.weight.push_back(s.weight);
        return static_cast<uint32_t>(p.bind.size() - 1);
    }
    void Triangle(int draw, uint32_t a, uint32_t b, uint32_t c) {
        std::vector<uint32_t>& i = m->body.parts[draw].index;
        i.push_back(a);
        i.push_back(m->clockwise ? c : b);
        i.push_back(m->clockwise ? b : c);
    }
    // A grid over (u, v) in 0..1, u x v outwards.
    template <class F>
    void Sheet(int draw, int nu, int nv, F at, const Skin& s) {
        const uint32_t first = static_cast<uint32_t>(m->body.parts[draw].bind.size());
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) Vertex(draw, at(static_cast<float>(i) / nu, static_cast<float>(j) / nv), s);
        const uint32_t row = static_cast<uint32_t>(nu + 1);
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const uint32_t a = first + j * row + i, b = a + 1, c = a + row, d = c + 1;
                Triangle(draw, a, b, d);
                Triangle(draw, a, d, c);
            }
    }
    // A closed box with slanted sides (`top`: the upper face's size against the lower one's). Six sheets whose borders lie on each
    // other: hard edges, as a game's. `lid`: the draw of its upper face, another material.
    void Box(int draw, int bone, V3 c, V3 h, float top = 1, int lid = -1) {
        auto at = [&](float x, float y, float z) {
            const float k = 1 + (top - 1) * (y + 1) * 0.5f;
            return c + V3{x * h.x * k, y * h.y, z * h.z * k};
        };
        const Skin s = One(draw, bone);
        Sheet(draw, n, n, [&](float u, float v) { return at(u * 2 - 1, v * 2 - 1, 1); }, s);
        Sheet(draw, n, n, [&](float u, float v) { return at(1 - u * 2, v * 2 - 1, -1); }, s);
        Sheet(draw, n, n, [&](float u, float v) { return at(1, v * 2 - 1, 1 - u * 2); }, s);
        Sheet(draw, n, n, [&](float u, float v) { return at(-1, v * 2 - 1, u * 2 - 1); }, s);
        const int up = lid < 0 ? draw : lid;
        Sheet(up, n, n, [&](float u, float v) { return at(u * 2 - 1, 1, 1 - v * 2); }, One(up, bone));
        Sheet(draw, n, n, [&](float u, float v) { return at(u * 2 - 1, -1, v * 2 - 1); }, s);
        ++m->shells;
    }
    // A round bar from a to b; its ends closed or open. `to`: another bone its far end follows (a hose, a bellows).
    void Tube(int draw, int bone, V3 a, V3 b, float ra, float rb, bool closed = true, int to = -1) {
        const V3 axis = Unit(b - a), x = Aside(axis), y = Cross(axis, x);
        const int round = std::max(8, n * 3), along = std::max(1, n);
        auto at = [&](float u, float t) {
            const float w = u * 6.2831853f, r = ra + (rb - ra) * t;
            return Mix(a, b, t) + x * (std::cos(w) * r) + y * (std::sin(w) * r);
        };
        const uint32_t first = static_cast<uint32_t>(m->body.parts[draw].bind.size());
        for (int j = 0; j <= along; ++j) {
            const float t = static_cast<float>(j) / along;
            Skin s = One(draw, bone);
            if (to >= 0 && t > 0) {
                s.joint[1] = Row(draw, to);
                s.weight = {1 - t, t, 0, 0};
            }
            for (int i = 0; i <= round; ++i) Vertex(draw, at(static_cast<float>(i % round) / round, t), s);
        }
        const uint32_t row = static_cast<uint32_t>(round + 1);
        for (int j = 0; j < along; ++j)
            for (int i = 0; i < round; ++i) {
                const uint32_t p = first + j * row + i;
                Triangle(draw, p, p + 1, p + row + 1);
                Triangle(draw, p, p + row + 1, p + row);
            }
        if (closed) {
            for (int e = 0; e < 2; ++e) {
                const Skin s = One(draw, e && to >= 0 ? to : bone);
                const uint32_t mid = Vertex(draw, e ? b : a, s);
                for (int i = 0; i < round; ++i) Vertex(draw, at(static_cast<float>(i) / round, static_cast<float>(e)), s);
                for (int i = 0; i < round; ++i) {
                    const uint32_t p = mid + 1 + i, q = mid + 1 + (i + 1) % round;
                    if (e) Triangle(draw, mid, p, q);
                    else Triangle(draw, mid, q, p);
                }
            }
        }
        ++m->shells;
    }
    void Ball(int draw, int bone, V3 c, float r) {
        const int round = std::max(8, n * 3), up = std::max(4, n * 2);
        auto at = [&](float u, float v) {
            const float a = u * 6.2831853f, b = (v - 0.5f) * 3.14159265f;
            if (v <= 0 || v >= 1) return c + V3{0, v <= 0 ? -r : r, 0};
            const float w = u >= 1 ? 0 : a;
            return c + V3{std::cos(b) * std::cos(w) * r, std::sin(b) * r, -std::cos(b) * std::sin(w) * r};
        };
        Sheet(draw, round, up, at, One(draw, bone));
        ++m->shells;
    }
    // An open plate: bent by `bow` radians about its own upright line, seen from outside only. `out`: the way it faces.
    void Plate(int draw, int bone, V3 c, V3 out, float w, float h, float bow, float lean = 0) {
        const V3 up0{0, 1, 0};
        out = Unit(out);
        const V3 right = Unit(Cross(up0, out), {1, 0, 0}), up = Unit(Cross(out, right) + out * lean);
        const float r = w / bow;
        Sheet(draw, n, n, [&](float u, float v) {
            const float a = (u - 0.5f) * bow;
            return c + right * (std::sin(a) * r) + out * ((std::cos(a) - 1) * r) + up * ((v - 0.5f) * h);
        }, One(draw, bone));
        ++m->shells;
    }
};

}  // namespace detail

// The palettes of a stance, and the feet on the ground at Body::origin.
inline void PoseMech(Mech* m, Stance stance) {
    using namespace detail;
    const BoneRest* rest = Rest();
    Quat turn[kBoneCount];
    const float d = 0.017453293f;
    const V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    if (stance != Stance::Bind) {
        const bool fight = stance == Stance::Fight;
        turn[kUpperArmL] = About(z, (fight ? -62.0f : -78.0f) * d);
        turn[kUpperArmR] = About(z, (fight ? 58.0f : 78.0f) * d);
        turn[kForeArmL] = About(y, (fight ? -70.0f : -15.0f) * d);
        turn[kForeArmR] = About(y, (fight ? 82.0f : 15.0f) * d);
        turn[kThighL] = About(x, (fight ? -38.0f : -10.0f) * d) * About(z, 7 * d);
        turn[kShinL] = About(x, (fight ? 62.0f : 18.0f) * d);
        turn[kFootL] = About(x, (fight ? -24.0f : -8.0f) * d);
        turn[kThighR] = About(x, (fight ? -20.0f : -10.0f) * d) * About(z, -7 * d);
        turn[kShinR] = About(x, (fight ? 55.0f : 18.0f) * d);
        turn[kFootR] = About(x, (fight ? -35.0f : -8.0f) * d);
        turn[kWaist] = About(y, (fight ? 14.0f : 0.0f) * d) * About(x, (fight ? 6.0f : 0.0f) * d);
        turn[kHead] = About(y, (fight ? -12.0f : 0.0f) * d);
        turn[kPod] = About(x, (fight ? -8.0f : 0.0f) * d);
        turn[kSkirt] = About(x, (fight ? -18.0f : -4.0f) * d);
        turn[kNeck] = About(x, (fight ? -3.0f : 1.0f) * d);
        turn[kClavL] = About(z, 2 * d);
        turn[kClavR] = About(z, -2 * d);
        turn[kHandL] = About(z, 8 * d);
        turn[kHandR] = About(z, -6 * d);
        turn[kGun] = About(x, 3 * d);
        turn[kPack] = About(x, 1 * d);
        turn[kToeL] = turn[kToeR] = About(x, (fight ? 5.0f : 1.0f) * d);
    }
    Quat q[kBoneCount];
    V3 at[kBoneCount];
    M34 pal[kBoneCount];
    for (int b = 0; b < kBoneCount; ++b) {
        const int p = rest[b].parent;
        q[b] = p < 0 ? turn[b] : Unit(q[p] * turn[b]);
        at[b] = p < 0 ? rest[b].at : at[p] + Rotate(q[p], rest[b].at - rest[p].at);
        pal[b] = Placed(q[b], at[b] - Rotate(q[b], rest[b].at));
    }
    for (int draw = 0; draw < kDrawCount; ++draw) {
        Part& part = m->body.parts[draw];
        const V3 home = Maker::Home(draw);
        part.palette.assign(draw == kWeapon ? 2 : draw == kBack ? 3 : kBoneCount, M34{});
        for (int b = 0; b < kBoneCount; ++b) {
            M34 r = pal[b];
            const V3 t = Apply(pal[b], home);
            r.m[0][3] = t.x;
            r.m[1][3] = t.y;
            r.m[2][3] = t.z;
            const uint16_t row = Maker::Row(draw, b);
            if (draw == kWeapon && b != kGun && b != kHandR) continue;
            if (draw == kBack && b != kPack && b != kPod && b != kChest) continue;
            part.palette[row] = r;
        }
    }
    float lowest = 1e9f;
    for (const Part& part : m->body.parts)
        for (size_t v = 0; v < part.bind.size(); ++v) {
            V3 p{};
            for (int k = 0; k < 4; ++k)
                if (part.weight[v][k] > 0) p += Apply(part.palette[part.joint[v][k]], part.bind[v]) * part.weight[v][k];
            lowest = std::min(lowest, p.y);
        }
    for (Part& part : m->body.parts)
        for (M34& r : part.palette) r.m[1][3] -= lowest;
}

// `rivets`: so many loose little boxes more all over it, as a real model has bolts, vents and lamps.
inline Mech MakeMech(float detail = 1, bool clockwise = false, int rivets = 0) {
    using namespace rv::wrecktest::detail;
    Mech m;
    m.clockwise = clockwise;
    m.body.handle = 0x10044001;
    m.body.origin = {1250.5f, 88.25f, -3170.75f};
    m.body.parts.resize(kDrawCount);
    for (int i = 0; i < kDrawCount; ++i) m.body.parts[i].key = 0xABC000 + i;
    m.look[kFrame] = {0.16f, 0.17f, 0.19f};
    m.look[kArmour] = {0.62f, 0.60f, 0.55f};
    m.look[kTrim] = {0.55f, 0.16f, 0.10f};
    m.look[kWeapon] = {0.24f, 0.26f, 0.29f};
    m.look[kBack] = {0.38f, 0.40f, 0.36f};
    m.look[kGlow] = {0.95f, 0.75f, 0.20f};
    Maker k{&m, std::max(2, static_cast<int>(std::lround(5 * detail)))};

    // The trunk: a frame inside, plates that do not close outside.
    k.Box(kFrame, kPelvis, {0, 4.3f, 0}, {0.75f, 0.32f, 0.5f}, 0.9f);
    k.Box(kArmour, kPelvis, {0, 4.0f, 0.35f}, {0.35f, 0.45f, 0.35f}, 1.3f);
    k.Tube(kFrame, kPelvis, {-0.95f, 4.2f, 0}, {0.95f, 4.2f, 0}, 0.24f, 0.24f);
    k.Tube(kFrame, kPelvis, {0, 4.5f, 0}, {0, 5.5f, 0}, 0.48f, 0.55f, true, kChest);  // the bellows of the waist
    k.Box(kFrame, kWaist, {0, 4.95f, -0.1f}, {0.42f, 0.3f, 0.42f}, 1.1f);
    k.Box(kFrame, kChest, {0, 6.05f, 0}, {0.85f, 0.75f, 0.65f}, 1.15f);
    k.Box(kArmour, kChest, {0, 6.25f, 0.75f}, {0.7f, 0.5f, 0.45f}, 0.7f, kTrim);  // the cockpit: its lid is another material
    k.Plate(kArmour, kChest, {0.75f, 6.2f, 0.95f}, {0.75f, 0, 0.7f}, 1.1f, 1.2f, 1.0f, -0.15f);
    k.Plate(kArmour, kChest, {-0.75f, 6.2f, 0.95f}, {-0.75f, 0, 0.7f}, 1.1f, 1.2f, 1.0f, -0.15f);
    k.Plate(kArmour, kChest, {0, 5.55f, 0.95f}, {0, 0, 1}, 1.5f, 0.7f, 0.8f, 0.3f);
    k.Plate(kArmour, kChest, {0, 6.2f, -0.78f}, {0, 0, -1}, 1.9f, 1.4f, 0.9f);
    k.Box(kTrim, kChest, {0.55f, 6.95f, -0.25f}, {0.3f, 0.12f, 0.35f}, 0.8f);
    k.Box(kTrim, kChest, {-0.55f, 6.95f, -0.25f}, {0.3f, 0.12f, 0.35f}, 0.8f);
    for (int i = 0; i < 3; ++i) k.Box(kFrame, kChest, {0.95f, 5.75f + 0.2f * i, 0.25f}, {0.12f, 0.06f, 0.2f});   // vents
    for (int i = 0; i < 3; ++i) k.Box(kFrame, kChest, {-0.95f, 5.75f + 0.2f * i, 0.25f}, {0.12f, 0.06f, 0.2f});
    k.Plate(kArmour, kSkirt, {0, 3.85f, 0.85f}, {0, 0, 1}, 0.8f, 0.9f, 0.5f, 0.2f);
    k.Plate(kArmour, kPelvis, {0, 3.95f, -0.6f}, {0, 0, -1}, 1.1f, 0.8f, 0.6f, 0.2f);
    // The head.
    k.Tube(kFrame, kNeck, {0, 6.7f, 0.1f}, {0, 7.25f, 0.15f}, 0.2f, 0.16f);
    k.Box(kArmour, kHead, {0, 7.5f, 0.2f}, {0.3f, 0.28f, 0.42f}, 0.75f);
    k.Box(kTrim, kHead, {0, 7.42f, 0.55f}, {0.18f, 0.12f, 0.2f}, 0.7f);
    k.Box(kGlow, kHead, {0, 7.55f, 0.6f}, {0.16f, 0.03f, 0.05f});
    k.Tube(kFrame, kHead, {0.27f, 7.6f, 0}, {0.35f, 8.25f, -0.2f}, 0.025f, 0.01f);  // an aerial
    // Arms.
    for (int side = 0; side < 2; ++side) {
        const float s = side ? -1.0f : 1.0f;
        const int clav = side ? kClavR : kClavL, upper = side ? kUpperArmR : kUpperArmL, fore = side ? kForeArmR : kForeArmL,
                  hand = side ? kHandR : kHandL;
        k.Tube(kFrame, clav, {0.7f * s, 6.45f, 0}, {1.65f * s, 6.45f, 0}, 0.3f, 0.3f);
        k.Ball(kFrame, upper, {1.6f * s, 6.45f, 0}, 0.42f);
        k.Plate(kArmour, upper, {1.95f * s, 6.95f, 0}, {0.6f * s, 0.8f, 0}, 1.5f, 1.1f, 1.3f);  // the shoulder, open below
        k.Box(kTrim, upper, {1.75f * s, 7.0f, 0}, {0.35f, 0.1f, 0.4f}, 0.8f);
        k.Tube(kFrame, upper, {1.6f * s, 6.45f, 0}, {3.05f * s, 6.45f, 0}, 0.22f, 0.2f);
        k.Box(kArmour, upper, {2.4f * s, 6.45f, 0}, {0.42f, 0.34f, 0.32f}, 0.9f);
        k.Ball(kFrame, fore, {3.05f * s, 6.45f, 0}, 0.3f);
        k.Tube(kFrame, fore, {3.05f * s, 6.45f, 0}, {4.5f * s, 6.45f, 0}, 0.2f, 0.16f);
        k.Box(kArmour, fore, {3.8f * s, 6.5f, 0}, {0.55f, 0.36f, 0.36f}, 0.85f);
        k.Plate(kTrim, fore, {3.8f * s, 6.5f, -0.45f}, {0, 0, -1}, 1.0f, 0.5f, 0.6f);
        k.Box(kFrame, hand, {4.68f * s, 6.45f, 0}, {0.22f, 0.12f, 0.2f});
        for (int f = 0; f < 3; ++f) k.Box(kFrame, hand, {4.98f * s, 6.45f, -0.14f + 0.14f * f}, {0.14f, 0.05f, 0.05f});
    }
    // The rifle, along the arm (it points ahead once the arm is bent), in a space of its own.
    k.Box(kWeapon, kGun, {-4.75f, 6.38f, 0.05f}, {0.35f, 0.24f, 0.12f});
    k.Tube(kWeapon, kGun, {-5.9f, 6.45f, 0.05f}, {-7.4f, 6.45f, 0.05f}, 0.09f, 0.07f);
    k.Box(kWeapon, kGun, {-5.35f, 6.45f, 0.05f}, {0.6f, 0.2f, 0.16f});
    k.Box(kWeapon, kGun, {-5.1f, 6.05f, 0.05f}, {0.14f, 0.28f, 0.1f});
    // Legs.
    for (int side = 0; side < 2; ++side) {
        const float s = side ? -1.0f : 1.0f;
        const int thigh = side ? kThighR : kThighL, shin = side ? kShinR : kShinL, foot = side ? kFootR : kFootL, toe = side ? kToeR : kToeL;
        k.Ball(kFrame, thigh, {0.78f * s, 4.2f, 0}, 0.38f);
        k.Tube(kFrame, thigh, {0.78f * s, 4.2f, 0}, {0.8f * s, 2.55f, 0}, 0.26f, 0.22f);
        k.Box(kArmour, thigh, {0.82f * s, 3.45f, 0.05f}, {0.4f, 0.6f, 0.42f}, 1.15f);
        k.Plate(kTrim, thigh, {1.28f * s, 3.6f, 0}, {s, 0, 0}, 0.8f, 1.0f, 0.7f);
        k.Tube(kFrame, shin, {0.45f * s, 2.55f, 0}, {1.15f * s, 2.55f, 0}, 0.3f, 0.3f);  // the knee's axle
        k.Tube(kFrame, shin, {0.8f * s, 2.55f, 0}, {0.8f * s, 0.75f, -0.1f}, 0.2f, 0.18f);
        k.Box(kArmour, shin, {0.8f * s, 1.6f, 0.08f}, {0.36f, 0.75f, 0.42f}, 1.25f);
        k.Plate(kArmour, shin, {0.8f * s, 2.6f, 0.52f}, {0, 0, 1}, 0.6f, 0.7f, 0.9f);  // the knee's plate
        k.Tube(kArmour, shin, {0.8f * s, 1.9f, -0.45f}, {0.8f * s, 1.1f, -0.55f}, 0.2f, 0.26f, false);  // a nozzle, open at both ends
        k.Ball(kFrame, foot, {0.8f * s, 0.75f, -0.1f}, 0.24f);
        k.Box(kArmour, foot, {0.8f * s, 0.35f, 0.1f}, {0.36f, 0.33f, 0.6f}, 0.6f);
        k.Box(kTrim, toe, {0.8f * s, 0.2f, 0.85f}, {0.32f, 0.18f, 0.32f}, 0.7f);
    }
    // The back.
    k.Box(kBack, kPack, {0, 6.25f, -1.2f}, {0.6f, 0.65f, 0.4f}, 0.85f);
    for (int side = 0; side < 2; ++side) {
        const float s = side ? -1.0f : 1.0f;
        k.Tube(kBack, kPack, {0.35f * s, 5.9f, -1.45f}, {0.5f * s, 5.2f, -1.9f}, 0.18f, 0.3f, false);  // thrusters
    }
    k.Tube(kBack, kPack, {0.3f, 6.8f, -1.1f}, {0.95f, 7.2f, -1.0f}, 0.12f, 0.12f);
    k.Box(kBack, kPod, {0.95f, 7.5f, -0.9f}, {0.38f, 0.32f, 0.6f});
    for (int i = 0; i < 4; ++i) k.Box(kGlow, kPod, {0.8f + 0.3f * (i & 1), 7.38f + 0.25f * (i >> 1), -0.3f}, {0.09f, 0.09f, 0.04f});
    k.Tube(kFrame, kPack, {-0.5f, 5.8f, -1.2f}, {-0.6f, 4.4f, -0.45f}, 0.07f, 0.07f, false, kPelvis);  // a hose down to the hips
    if (rivets > 0) {
        Dice dice(11);
        const Part armour = m.body.parts[kArmour];
        Maker one{&m, 1};
        for (int i = 0; i < rivets; ++i) {
            const size_t v = dice.Next() % armour.bind.size();
            one.Box(kArmour, armour.joint[v][0], armour.bind[v], {dice.Between(0.01f, 0.05f), dice.Between(0.01f, 0.05f), dice.Between(0.01f, 0.05f)});
        }
    }
    PoseMech(&m, Stance::Fight);
    return m;
}

}  // namespace rv::wrecktest
