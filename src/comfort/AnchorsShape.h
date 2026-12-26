#pragma once
// Comfort, the anchors (docs/COMFORT.md "What stands still with you"): the shapes of the cockpit, the crosses, the horizon and the visor, made by code.
// Nothing here is anybody's asset. Pure: comfort_anchors_selftest.
//
// THE SEAT: x right, y up, z ahead, in the PILOT'S metres (not the game's), its origin where the pilot's eyes were when the seat was taken. It is fixed
// to the room (comfort/AnchorsFlow.h Seat), so the head turns and moves inside it.
//
// Free of anything solid, seen from the seat: the middle 40 degrees, and from 12 degrees below the eyes to 28 above them as far as 33 degrees to either
// side: that is where enemies are. The self-test holds the shapes to it.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "camwrite/CamMath.h"

namespace rv::comfort::anchors {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline constexpr float kDeg = 0.01745329252f;
inline V3 Unit(V3 v) {
    const float l = Len(v);
    return l > 1e-9f ? v * (1 / l) : V3{0, 1, 0};
}

// ---- The cockpit -----------------------------------------------------------------------------------------------------------

// How a face looks (comfort/AnchorsShaders.h). By number: the shader has the same.
enum class Skin : uint8_t { Frame, Dash, Screen, Tube, Pad, Joint, Plain };

// One flat face with four corners, as the shader reads it (128 bytes). Corners go round; side j is from corner j to j + 1: side 0 where its solid begins
// along its way, side 2 where it ends, 1 and 3 beside it. `beside`: the face across each side, by its normal; 0: nothing is there to be seen.
struct Face {
    V3 corner[4];
    V3 normal;
    V3 beside[4];
    float along = 0;  // metres from its solid's beginning to side 0
    float skin = 0;
    float kind = 0;   // 0 the face toward the pilot, 1 a bevel, 2 a side, 3 the back, 4 an end; plus 8 << j where side j is no edge
    float seed = 0;
    float whole = 0;  // its solid's length
};
static_assert(sizeof(Face) == 128);

struct Node {
    V3 at;
    float wide = 0.034f, deep = 0.05f;
};

struct Solid {
    std::vector<Node> way;  // its middle
    V3 looks;               // its face is turned toward this place
    float bevel = 0.006f;
    Skin skin = Skin::Frame;   // of the face toward the pilot
    Skin sides = Skin::Frame;  // of all the others
    bool closed = false;       // both ends are seen
    bool both = true;          // once on either side of the seat
};

// A solid with a bevelled rectangle all along its way, as flat faces.
inline void AddSolid(const Solid& s, float seed, bool mirror, std::vector<Face>* out) {
    const size_t n = s.way.size();
    if (n < 2) return;
    struct Ring {
        V3 c[6], mid;
    };
    std::vector<Ring> rings(n);
    for (size_t i = 0; i < n; ++i) {
        const Node& a = s.way[i];
        const V3 before = i ? Unit(a.at - s.way[i - 1].at) : V3{}, after = i + 1 < n ? Unit(s.way[i + 1].at - a.at) : V3{};
        const V3 t = Unit(before + after);
        V3 f = s.looks - a.at;
        f = Unit(f - t * Dot(f, t));
        const V3 x = Cross(t, f);
        const float w = a.wide * 0.5f, d = a.deep * 0.5f, b = std::min({s.bevel, w * 0.8f, d * 0.8f});
        const float cx[6] = {-w + b, w - b, w, w, -w, -w}, cf[6] = {d, d, d - b, -d, -d, d - b};
        for (int k = 0; k < 6; ++k) rings[i].c[k] = a.at + x * cx[k] + f * cf[k];
        rings[i].mid = a.at;
    }
    auto normalOf = [&](size_t seg, int k) {
        const Ring &a = rings[seg], &b = rings[seg + 1];
        const V3 p[4] = {a.c[k], a.c[(k + 1) % 6], b.c[(k + 1) % 6], b.c[k]};
        const V3 m = Unit(Cross(p[2] - p[0], p[3] - p[1]));
        const V3 out3 = (p[0] + p[1] + p[2] + p[3]) * 0.25f - (a.mid + b.mid) * 0.5f;
        return Dot(m, out3) < 0 ? m * -1 : m;
    };
    auto endNormal = [&](bool first) { return Unit(first ? s.way[0].at - s.way[1].at : s.way[n - 1].at - s.way[n - 2].at); };
    auto put = [&](Face f) {
        for (int j = 0; j < 4; ++j)
            if (Dot(f.beside[j], f.beside[j]) < 0.5f || Dot(f.beside[j], f.normal) > 0.95f) f.kind += static_cast<float>(8 << j);
        if (mirror) {
            auto flip = [](V3& v) { v.x = -v.x; };
            for (V3& c : f.corner) flip(c);
            for (V3& b : f.beside) flip(b);
            flip(f.normal);
        }
        out->push_back(f);
    };
    static constexpr float kKind[6] = {0, 1, 2, 3, 2, 1};
    float whole = 0, along = 0;
    for (size_t i = 0; i + 1 < n; ++i) whole += Len(s.way[i + 1].at - s.way[i].at);
    for (size_t i = 0; i + 1 < n; ++i) {
        for (int k = 0; k < 6; ++k) {
            Face f;
            f.corner[0] = rings[i].c[k];
            f.corner[1] = rings[i].c[(k + 1) % 6];
            f.corner[2] = rings[i + 1].c[(k + 1) % 6];
            f.corner[3] = rings[i + 1].c[k];
            f.normal = normalOf(i, k);
            f.beside[0] = i ? normalOf(i - 1, k) : s.closed ? endNormal(true) : V3{};
            f.beside[1] = normalOf(i, (k + 1) % 6);
            f.beside[2] = i + 2 < n ? normalOf(i + 1, k) : s.closed ? endNormal(false) : V3{};
            f.beside[3] = normalOf(i, (k + 5) % 6);
            f.along = along;
            f.skin = static_cast<float>(k == 0 ? s.skin : s.sides);
            f.kind = kKind[k];
            f.seed = seed;
            f.whole = whole;
            put(f);
        }
        along += Len(s.way[i + 1].at - s.way[i].at);
    }
    if (!s.closed) return;
    for (const bool first : {true, false}) {
        const Ring& r = rings[first ? 0 : n - 1];
        const size_t seg = first ? 0 : n - 2;
        const V3 e = endNormal(first);
        static constexpr int kHalf[2][4] = {{0, 1, 2, 5}, {5, 2, 3, 4}};
        for (int h = 0; h < 2; ++h) {
            Face f;
            for (int j = 0; j < 4; ++j) f.corner[j] = r.c[kHalf[h][j]];
            f.normal = e;
            f.beside[0] = h ? e : normalOf(seg, 0);
            f.beside[1] = normalOf(seg, h ? 2 : 1);
            f.beside[2] = h ? normalOf(seg, 3) : e;
            f.beside[3] = normalOf(seg, h ? 4 : 5);
            f.skin = static_cast<float>(s.sides);
            f.kind = 4;
            f.seed = seed;
            f.whole = whole;
            put(f);
        }
    }
}

// Every solid of the cockpit, the farther ones first: they are drawn in this order, without a depth buffer of our own. Built round a pilot who looks
// ahead: two slender struts at 36 to 39 degrees, a low rim under the enemies' height with the ground free before and behind it, an arch over the eyes,
// and rails that run back past the shoulders.
inline std::vector<Solid> CockpitSolids() {
    std::vector<Solid> all;
    auto add = [&](std::vector<Node> way, V3 looks, Skin skin, Skin sides, bool closed = false, bool both = true, float bevel = 0.006f) {
        all.push_back({std::move(way), looks, bevel, skin, sides, closed, both});
    };
    const V3 behind{0, 0.05f, -0.75f};
    // Behind the seat: two uprights and what ties them.
    add({{{-0.42f, 0.50f, -0.58f}, 0.04f, 0.04f}, {{0.42f, 0.50f, -0.58f}, 0.04f, 0.04f}}, {0, 0, 0}, Skin::Plain, Skin::Plain, false, false);
    add({{{0.50f, -0.68f, -0.52f}, 0.045f, 0.05f}, {{0.56f, -0.10f, -0.60f}, 0.045f, 0.05f}, {{0.42f, 0.50f, -0.58f}, 0.045f, 0.05f}}, {0, 0, 0}, Skin::Plain, Skin::Plain);
    // Overhead, from the arch to the back.
    add({{{0.42f, 0.50f, -0.58f}, 0.034f, 0.05f}, {{0.52f, 0.62f, -0.12f}, 0.034f, 0.05f}, {{0.53f, 0.60f, 0.24f}, 0.034f, 0.05f}, {{0.455f, 0.475f, 0.60f}, 0.034f, 0.05f}},
        {0, -0.1f, 0}, Skin::Plain, Skin::Plain);
    // Beside the pilot: a hoop at the shoulders.
    add({{{0.60f, -0.68f, 0.02f}, 0.045f, 0.045f}, {{0.80f, -0.38f, 0.0f}, 0.045f, 0.045f}, {{0.83f, 0.05f, -0.04f}, 0.04f, 0.045f}, {{0.70f, 0.44f, -0.08f}, 0.04f, 0.045f}, {{0.52f, 0.62f, -0.12f}, 0.04f, 0.045f}},
        {0, 0, 0.1f}, Skin::Frame, Skin::Frame);
    // The rail along the side, low.
    add({{{0.555f, -0.62f, -0.56f}, 0.036f, 0.045f}, {{0.80f, -0.42f, -0.02f}, 0.036f, 0.045f}, {{0.755f, -0.385f, 0.42f}, 0.034f, 0.045f}, {{0.560f, -0.330f, 0.745f}, 0.028f, 0.045f}}, {0, 0.25f, 0.1f},
        Skin::Plain, Skin::Plain);
    // From the rim's corners down and back: the consoles.
    add({{{0.50f, -0.72f, -0.50f}, 0.09f, 0.05f}, {{0.58f, -0.71f, 0.10f}, 0.09f, 0.05f}, {{0.57f, -0.63f, 0.52f}, 0.055f, 0.05f}, {{0.51f, -0.48f, 0.735f}, 0.040f, 0.05f}}, {0, 0.6f, -0.2f},
        Skin::Plain, Skin::Plain);
    // A thin line beside each strut, held to it by the collars below.
    add({{{0.552f, -0.40f, 0.780f}, 0.012f, 0.012f}, {{0.646f, -0.13f, 0.780f}, 0.012f, 0.012f}, {{0.646f, 0.165f, 0.740f}, 0.012f, 0.012f}, {{0.525f, 0.44f, 0.632f}, 0.012f, 0.012f}}, behind,
        Skin::Tube, Skin::Tube, false, true, 0.0035f);
    // The arch over the eyes, with the pod in its middle.
    add({{{-0.455f, 0.475f, 0.60f}, 0.034f, 0.05f}, {{-0.24f, 0.560f, 0.695f}, 0.036f, 0.055f}, {{0.24f, 0.560f, 0.695f}, 0.036f, 0.055f}, {{0.455f, 0.475f, 0.60f}, 0.034f, 0.05f}}, {0, -0.1f, 0}, Skin::Plain,
        Skin::Plain, false, false);
    for (const float x : {-0.24f, 0.24f})
        add({{{x - 0.022f, 0.560f, 0.690f}, 0.046f, 0.055f}, {{x + 0.022f, 0.560f, 0.690f}, 0.046f, 0.055f}}, {x * 0.5f, -0.1f, 0}, Skin::Joint, Skin::Joint, true, false, 0.010f);
    add({{{-0.080f, 0.562f, 0.676f}, 0.044f, 0.05f}, {{0.080f, 0.562f, 0.676f}, 0.044f, 0.05f}}, {0, -0.1f, 0}, Skin::Dash, Skin::Joint, true, false, 0.012f);
    // The two struts, with a collar where each of them bends.
    add({{{0.505f, -0.45f, 0.735f}, 0.040f, 0.055f}, {{0.600f, -0.14f, 0.755f}, 0.034f, 0.055f}, {{0.600f, 0.17f, 0.715f}, 0.034f, 0.055f}, {{0.455f, 0.475f, 0.600f}, 0.036f, 0.055f}}, behind, Skin::Frame,
        Skin::Frame);
    add({{{0.6085f, -0.165f, 0.7535f}, 0.052f, 0.068f}, {{0.6165f, -0.112f, 0.7515f}, 0.052f, 0.068f}}, behind, Skin::Joint, Skin::Joint, true, true, 0.012f);
    add({{{0.6160f, 0.146f, 0.7180f}, 0.052f, 0.068f}, {{0.6070f, 0.198f, 0.7070f}, 0.052f, 0.068f}}, behind, Skin::Joint, Skin::Joint, true, true, 0.012f);
    // The low rim: a dark pad along its top, the lit face below it.
    add({{{-0.505f, -0.452f, 0.745f}, 0.028f, 0.075f}, {{-0.34f, -0.464f, 0.825f}, 0.028f, 0.085f}, {{-0.13f, -0.470f, 0.865f}, 0.028f, 0.085f}, {{0.13f, -0.470f, 0.865f}, 0.028f, 0.085f}, {{0.34f, -0.464f, 0.825f}, 0.028f, 0.085f},
         {{0.505f, -0.452f, 0.745f}, 0.028f, 0.075f}},
        {0, 0.35f, -0.35f}, Skin::Pad, Skin::Pad, false, false, 0.010f);
    add({{{-0.50f, -0.492f, 0.715f}, 0.038f, 0.055f}, {{-0.335f, -0.504f, 0.795f}, 0.040f, 0.055f}, {{-0.13f, -0.510f, 0.835f}, 0.040f, 0.055f}, {{0.13f, -0.510f, 0.835f}, 0.040f, 0.055f}, {{0.335f, -0.504f, 0.795f}, 0.040f, 0.055f},
         {{0.50f, -0.492f, 0.715f}, 0.038f, 0.055f}},
        {0, 0.25f, 0}, Skin::Dash, Skin::Plain, false, false);
    // Two small screens under it.
    add({{{0.185f, -0.560f, 0.785f}, 0.072f, 0.022f}, {{0.325f, -0.556f, 0.745f}, 0.072f, 0.022f}}, {0.02f, 0, 0}, Skin::Screen, Skin::Joint, true, true, 0.005f);
    // Where they meet.
    add({{{0.476f, -0.480f, 0.736f}, 0.074f, 0.070f}, {{0.544f, -0.472f, 0.703f}, 0.070f, 0.070f}}, {0, 0.1f, -0.3f}, Skin::Joint, Skin::Joint, true, true, 0.015f);
    add({{{0.476f, 0.427f, 0.628f}, 0.052f, 0.066f}, {{0.440f, 0.500f, 0.592f}, 0.052f, 0.066f}}, behind, Skin::Joint, Skin::Joint, true, true, 0.013f);
    // What says where the seat's front is.
    add({{{0, -0.452f, 0.830f}, 0.020f, 0.016f}, {{0, -0.430f, 0.850f}, 0.010f, 0.016f}}, {0, 0, 0}, Skin::Joint, Skin::Joint, true, false, 0.003f);
    return all;
}

inline std::vector<Face> Cockpit() {
    std::vector<Face> out;
    float seed = 1;
    for (const Solid& s : CockpitSolids()) {
        AddSolid(s, seed, false, &out);
        if (s.both) AddSolid(s, seed + 0.5f, true, &out);
        seed += 1;
    }
    return out;
}

// ---- How the metal is worn ------------------------------------------------------------------------------------------------------

inline constexpr int kWear = 256, kWearSizes = 9;  // pixels a side, and how many halvings of it down to one

// Red, green, blue: soft patches some 30 mm across, spots of 8 mm, a grain of 2 mm. Alpha: a few long scratches. Goes round at its edges. One size after
// the other, each half the one before.
inline std::vector<uint8_t> Wear() {
    auto hash = [](uint32_t x, uint32_t y, uint32_t k) {
        uint32_t h = x * 374761393u + y * 668265263u + k * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
    };
    auto noise = [&](float x, float y, int cells, uint32_t k) {  // 0..1
        const float fx = x / kWear * static_cast<float>(cells), fy = y / kWear * static_cast<float>(cells);
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        float tx = fx - static_cast<float>(ix), ty = fy - static_cast<float>(iy);
        tx = tx * tx * (3 - 2 * tx);
        ty = ty * ty * (3 - 2 * ty);
        auto at = [&](int a, int b) { return hash(static_cast<uint32_t>((ix + a) % cells), static_cast<uint32_t>((iy + b) % cells), k); };
        const float a = at(0, 0) + (at(1, 0) - at(0, 0)) * tx, b = at(0, 1) + (at(1, 1) - at(0, 1)) * tx;
        return a + (b - a) * ty;
    };
    std::vector<float> now(static_cast<size_t>(kWear) * kWear * 4);
    for (int y = 0; y < kWear; ++y) {
        for (int x = 0; x < kWear; ++x) {
            float* p = &now[(static_cast<size_t>(y) * kWear + static_cast<size_t>(x)) * 4];
            const float fx = static_cast<float>(x), fy = static_cast<float>(y);
            p[0] = 0.7f * noise(fx, fy, 8, 1) + 0.3f * noise(fx, fy, 16, 2);
            p[1] = 0.75f * noise(fx, fy, 32, 3) + 0.25f * noise(fx, fy, 64, 4);
            p[2] = noise(fx, fy, 128, 5);
            p[3] = 0;
        }
    }
    for (uint32_t i = 0; i < 46; ++i) {  // the scratches
        float x = hash(i, 1, 9) * kWear, y = hash(i, 2, 9) * kWear;
        const float lean = (hash(i, 3, 9) - 0.5f) * 0.5f, deep = 0.35f + 0.65f * hash(i, 5, 9);
        const int n = 20 + static_cast<int>(hash(i, 4, 9) * 90);
        for (int k = 0; k < n; ++k, x += 1, y += lean) {
            const float fade = std::min(1.0f, static_cast<float>(std::min(k, n - k)) / 12.0f), part = y - std::floor(y);
            for (int b = 0; b < 2; ++b) {
                const int px = static_cast<int>(x) & (kWear - 1), py = (static_cast<int>(std::floor(y)) + b) & (kWear - 1);
                float& v = now[(static_cast<size_t>(py) * kWear + static_cast<size_t>(px)) * 4 + 3];
                v = std::max(v, deep * fade * (b ? part : 1 - part));
            }
        }
    }
    std::vector<uint8_t> out;
    for (int side = kWear; side >= 1; side /= 2) {
        for (const float v : now) out.push_back(static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f));
        std::vector<float> next(static_cast<size_t>(side / 2) * (side / 2) * 4);
        for (int y = 0; y < side / 2; ++y)
            for (int x = 0; x < side / 2; ++x)
                for (int c = 0; c < 4; ++c) {
                    auto at = [&](int a, int b) { return now[(static_cast<size_t>(2 * y + b) * side + static_cast<size_t>(2 * x + a)) * 4 + static_cast<size_t>(c)]; };
                    next[(static_cast<size_t>(y) * (side / 2) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)] = 0.25f * (at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1));
                }
        now = std::move(next);
    }
    return out;
}

// ---- The crosses and the horizon -----------------------------------------------------------------------------------------------

inline constexpr float kCrossFar = 5;     // the crosses' sphere, metres
inline constexpr float kHorizonFar = 12;  // the horizon's ring
inline constexpr int kHorizonParts = 72;

// One line or cross, as the shader reads it (32 bytes).
struct Mark {
    V3 at;
    float kind = 0;  // 0 a part of the horizon, 1 one of its ticks, 2 a cross
    V3 half;         // a line: from its middle to its end; a cross: its arm's length in x
    float seed = 0;
};
static_assert(sizeof(Mark) == 32);

inline V3 Toward(float azimuth, float up) {  // degrees; to the right and up are positive
    return {std::sin(azimuth * kDeg) * std::cos(up * kDeg), std::sin(up * kDeg), std::cos(azimuth * kDeg) * std::cos(up * kDeg)};
}

// The horizon's first, then its ticks: `*horizon` of them; the crosses after them.
inline std::vector<Mark> Marks(int* horizon) {
    std::vector<Mark> all;
    for (int i = 0; i < kHorizonParts; ++i) {
        const V3 a = Toward(360.0f * static_cast<float>(i) / kHorizonParts, 0) * kHorizonFar, b = Toward(360.0f * static_cast<float>(i + 1) / kHorizonParts, 0) * kHorizonFar;
        all.push_back({(a + b) * 0.5f, 0, (b - a) * 0.5f, 0});
    }
    for (int i = 0; i < 24; ++i) {
        const bool eighth = i % 3 == 0;  // 45 degrees
        const float tall = (eighth ? 1.5f : 0.8f) * kDeg * kHorizonFar;
        all.push_back({Toward(15.0f * static_cast<float>(i), 0) * kHorizonFar + V3{0, tall * 0.5f + 0.035f, 0}, 1, {0, tall * 0.5f, 0}, eighth ? 1.0f : 0.0f});
    }
    *horizon = static_cast<int>(all.size());
    // About 15 degrees apart, more of them below and beside the pilot than above; none at the horizon's own height.
    struct Row {
        float up;
        int count;
    };
    int r = 0;
    for (const Row& row : {Row{-52.5f, 14}, Row{-37.5f, 18}, Row{-22.5f, 22}, Row{-7.5f, 24}, Row{7.5f, 24}, Row{22.5f, 12}, Row{37.5f, 8}}) {
        for (int i = 0; i < row.count; ++i) {
            const float az = 360.0f * (static_cast<float>(i) + 0.5f * static_cast<float>(r % 2)) / static_cast<float>(row.count);
            all.push_back({Toward(az, row.up) * kCrossFar, 2, {0.80f * kDeg * kCrossFar, 0, 0}, static_cast<float>(i + 40 * r)});
        }
        ++r;
    }
    return all;
}

// ---- The visor -------------------------------------------------------------------------------------------------------------------

// The rim of a helmet, fixed to the head, `kVisorFar` ahead: near enough to be a frame, far enough that its marks are not seen double. A rounded opening:
// |x / a|^p + |y / b|^p = 1. How far it goes is set by what the headset shows, so that a broad edge of it is always in sight:
// with the game's picture (58 degrees to a side, 42 up and down) at 40 to a side, 33 up, 36 down. A Quest 3 shows 54 of the 58, and at 50, 37 and 39 the rim
// was taken for the headset's own edge (the owner, 2026-12-26).
inline constexpr float kVisorFar = 1.2f, kVisorRound = 3.4f;
inline constexpr int kVisorParts = 160;  // the shader has the same three
struct VisorSize {
    float side = 1.15f, top = 0.74f, below = 0.80f;  // tangents
};
inline VisorSize VisorFor(float tanH, float tanV) { return {std::min(0.84f, 0.56f * tanH), std::min(0.80f, 0.72f * tanV), std::min(0.92f, 0.80f * tanV)}; }

}  // namespace rv::comfort::anchors
