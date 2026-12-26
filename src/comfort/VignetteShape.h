#pragma once
// The view that closes (docs/COMFORT.md "The view"): where the picture is dark, and how dark, for one place in it. What moves when is in
// comfort/VignetteStory.h, the shader in comfort/VignetteShaders.h: Dark() here is the same on the CPU, and comfort_view_selftest holds one
// against the other. Pure.
//
// Where the edge is. Everything is an angle off straight ahead of the HEAD, the same numbers in both eyes' pictures. Both pictures have one
// lens, symmetric about straight ahead (xr/EyeFrustum.h), so the edge stands on the same column in both: it floats at infinity. That is the
// calmest distance there is. The pilot looks at things tens of metres off (6 m and more of their own size: 0.6 degrees of the eyes' angle, or
// less), so their eyes stand nearly parallel, and an edge at infinity is single for them; one on goggles 5 cm away would be there twice, some
// 60 degrees apart. And it does not move when the head moves sideways. A circle around the middle of each eye's own lopsided picture (54
// degrees out, 40 in on a Quest 3) would be 14 degrees apart in the two: never do that.
//
// How far it closes, half angles. A Quest 3 shows 54 degrees to the outside, 40 to the nose, and the game's picture ends 42 up and down.
//   light   34 to 54: where both eyes see it only begins, and at the far edge it is nine tenths dark. It was 40 to 62 after the subtle
//           restrictor of Fernandes and Feiner (3DUI 2016), which most did not notice: nor did the owner (2026-12-26), in the headset or in the recording.
//   medium  30 to 48: all of the far edge is gone, the hands and the enemy ahead are not.
//   strong  20 to 35. Wu and Suma Rosenberg (VRST 2022, doi 10.1145/3562939.3565611) closed theirs between 55 and 60 degrees, "similar to
//           those used in commercial applications": across, as we read it, so 30 to a side, where ours is three quarters closed. Nothing
//           ever reaches into the middle 40 degrees.
// The ramps are wide (15 to 22 degrees): a sharp rim is a thing one looks at.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "comfort/ComfortTypes.h"

namespace rv::comfort::view {

inline constexpr float kDeg = 0.017453293f;
inline float TanDeg(float degrees) { return std::tan(std::clamp(degrees, 0.0f, 85.0f) * kDeg); }

struct Ring {
    float clear, closed;  // degrees: nothing within the first, all it does from the second on
    float most;           // how dark it is there, 0..1
};
inline constexpr Ring kRings[4] = {{85, 85, 0}, {34, 54, 0.90f}, {30, 48, 1}, {20, 35, 1}};
inline constexpr float kTravel = 26;  // degrees the ring comes in from, as the motion grows

// `floor`: the ground stays open. Sines: of the angle below the horizon (closed at the first, open from the second on), and of the angle to
// the side of straight ahead (open to the first, closed from the second on). Wide ramps here too: 3 to 15 degrees down looked like a shelf.
inline constexpr float kGround[4] = {0, 0.375f, 0.440f, 0.866f};  // the horizon and 22 degrees down; 26 and 60 to the side

// What both eyes' shaders get, but for the picture's own size and lens.
struct Look {
    Shape shape = Shape::Round;
    float ringClear = 0, ringClosed = 0, ringMost = 0;               // tangents; most 0: no ring
    float sideClear = 0, sideClosed = 0;                             // the fixed narrower view: tangents; closed 0: none
    float blink = 0;                                                 // the whole view
    float edge[3] = {0.05f, 0.055f, 0.065f};                         // what it closes to, as the display takes it
    V3 down{0, -1, 0}, across{1, 0, 0};                              // the world's down, and level to the side, in the picture's axes

    bool Ringed() const { return ringMost > 0.002f; }
    bool Sided() const { return sideClosed > 0; }
    bool Any() const { return Ringed() || Sided() || blink > 0.002f; }
};

inline float Ease(float t) {  // no kink at either end: a kink is seen as a line
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * t * (t * (t * 6 - 15) + 10);
}

inline float GroundOpen(const Look& k, float x, float y) {
    const float n = 1 / std::sqrt(x * x + y * y + 1);
    const float below = (x * k.down.x + y * k.down.y + k.down.z) * n, aside = std::fabs((x * k.across.x + y * k.across.y + k.across.z) * n);
    return Ease((below - kGround[0]) / (kGround[1] - kGround[0])) * (1 - Ease((aside - kGround[2]) / (kGround[3] - kGround[2])));
}

// How dark it is at the tangents x (right), y (up) from straight ahead, 0..1. `tone`: how much of that is the edge's tone; the rest is black.
// The narrower view closes to black, for it is always there and ends where the headset's own view would end: in black. A dim tone there was a
// band between the picture and the dark.
inline float Dark(const Look& k, float x, float y, float* tone = nullptr) {
    float ring = 0, side = 0;
    if (k.Ringed()) {
        const float off = k.shape == Shape::Sides ? std::fabs(x) : std::sqrt(x * x + y * y);
        ring = k.ringMost * Ease((off - k.ringClear) / std::max(k.ringClosed - k.ringClear, 1e-4f));
        if (k.shape == Shape::Floor) ring *= 1 - GroundOpen(k, x, y);
    }
    if (k.Sided()) side = Ease((std::fabs(x) - k.sideClear) / std::max(k.sideClosed - k.sideClear, 1e-4f));
    const float closed = 1 - (1 - ring) * (1 - k.blink);
    if (tone) *tone = closed * (1 - side);
    return 1 - (1 - closed) * (1 - side);
}

// The world's down and its level to the side, from the camera's rows (right, up, ahead; the game's y is up).
inline void SetGround(const float world[16], Look* k) {
    const V3 down{-world[1], -world[5], -world[9]};
    const float n = std::sqrt(down.x * down.x + down.y * down.y + down.z * down.z);
    k->down = {0, -1, 0};
    k->across = {1, 0, 0};
    if (!(n > 0.5f && n < 2.0f)) return;
    k->down = {down.x / n, down.y / n, down.z / n};
    // The picture's right, made level. With the head on its side there is none: then the ground is open wherever it is.
    const float lift = k->down.x, w = std::sqrt(std::max(0.0f, 1 - lift * lift));
    k->across = w < 0.2f ? V3{0, 0, 0} : V3{(1 - lift * lift) / w, -lift * k->down.y / w, -lift * k->down.z / w};
}

// ---- The colour it closes to --------------------------------------------------------------------------------------------------------------
// Black looks like a hole in the headset, and every dark line that runs into it flickers. So it is a dim, calm tone: a quarter of the picture's
// own brightness and a hint of its colour, over a blue-grey; never more than half as bright as the picture, or the dark would shine in a dark
// place. Display values.
enum class Tint : uint8_t { Picture, Grey, Black };

struct Rgb {
    float r = 0, g = 0, b = 0;
};
inline float Bright(const Rgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

inline Rgb EdgeOf(const Rgb& mean, Tint t) {
    if (t == Tint::Black) return {};
    constexpr Rgb cool{0.88f, 1.0f, 1.24f};
    if (t == Tint::Grey) return {0.055f * cool.r, 0.055f * cool.g, 0.055f * cool.b};
    const float l = std::max(Bright(mean), 1e-3f), level = std::min({0.012f + 0.24f * l, 0.45f * l, 0.13f});
    auto one = [&](float m, float c) { return level * std::clamp(0.5f * c + 0.5f * m / l, 0.5f, 1.6f); };
    return {one(mean.r, cool.r), one(mean.g, cool.g), one(mean.b, cool.b)};
}

// ---- What the shader gets -----------------------------------------------------------------------------------------------------------------
struct Constants {  // comfort/VignetteShaders.h, cbuffer View
    float size[4];    // the lens's tangents to the right and up; one over the picture's width and height
    float ring[4];    // clear, closed, most, shape
    float side[4];    // clear, closed (0: none), the picture's steps (255; 1023), 0
    float edge[4];    // rgb, blink
    float down[4];    // xyz; w 1: the target blends in linear light
    float across[4];  // xyz, 0
    float ground[4];
};

inline Constants Fill(const Look& k, float tanH, float tanV, uint32_t w, uint32_t h, float steps, bool linear) {
    Constants c{};
    c.size[0] = tanH, c.size[1] = tanV, c.size[2] = 1.0f / static_cast<float>(w), c.size[3] = 1.0f / static_cast<float>(h);
    c.ring[0] = k.ringClear, c.ring[1] = std::max(k.ringClosed, k.ringClear + 1e-4f), c.ring[2] = k.Ringed() ? k.ringMost : 0;
    c.ring[3] = static_cast<float>(k.shape);
    c.side[0] = k.sideClear, c.side[1] = k.sideClosed, c.side[2] = steps;
    for (int i = 0; i < 3; ++i) c.edge[i] = k.edge[i];
    c.edge[3] = k.blink > 0.002f ? k.blink : 0;
    c.down[0] = k.down.x, c.down[1] = k.down.y, c.down[2] = k.down.z, c.down[3] = linear ? 1.0f : 0.0f;
    c.across[0] = k.across.x, c.across[1] = k.across.y, c.across[2] = k.across.z;
    for (int i = 0; i < 4; ++i) c.ground[i] = kGround[i];
    return c;
}

}  // namespace rv::comfort::view
