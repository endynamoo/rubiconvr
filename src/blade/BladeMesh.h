#pragma once
// The energy blade's shape for one eye (docs/BLADE.md "The picture"): the beam as numbers for the shader, and the trail as
// a ribbon. No mesh is stored: the beam is a line with a light around it, worked out for each pixel from the distance
// between that pixel's ray and the line, so it is right from every side, along its length and from inside its glow.
//
// The light around the beam is the sum over the line of 1 / (d^2 + a^2), d from the ray to each of its points. With the ray
// from the eye along the unit vector r, the line root + s * u, p = root x r and q = u x r:
//   d(s)^2 = |p + s q|^2          A = q.q, B = p.q, C = p.p + a^2
//   sum over 0..L = atan2(L * D, C + L * B) / D,   D^2 = A a^2 + |p x q|^2
// which stays whole when the ray runs along the blade (A = B = D = 0: it is L / C, brighter because it is longer).
//
// Pure (no Windows, no D3D): blade_draw_selftest.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "blade/BladeDrawConfig.h"
#include "blade/BladeTypes.h"
#include "camwrite/CamMath.h"
#include "reload/MagMotion.h"

namespace rv::blade {

using camwrite::V3;
using reload::DepthLens;
using reload::Eye;

inline constexpr int kMostBlocks = 4;    // the AC's arms, for a picture without a depth
inline constexpr int kTrailFrames = 12;  // the newest blade and up to 11 before it
inline constexpr float kTrailLife = 0.12f;  // seconds
inline constexpr float kNear = 0.10f;    // the beam is cut off this far ahead of the eye, metres
inline constexpr int kBeamVertices = 96;  // the eight-sided stick around it
inline constexpr float kFlashReach = 3.2f;  // how far the ignition's flash is seen from the root, metres

// Where the blade was, some frames ago, already in the world of the frame that is drawn.
struct TrailPoint {
    V3 root, tip;
    float age = 0;                  // seconds before the picture's frame
    float rootSpeed = 0, tipSpeed = 0;  // m/s against the AC's body
    float swing = 0;                // 0..1
};
// A thing of the AC's own that hides the blade when there is no depth: a rounded stick.
struct Block {
    V3 a, b;
    float radius = 0;
};
// One blade in one picture, in the world.
struct BeamShot {
    bool on = false;
    V3 root, tip;       // as far as it has come out
    float lit = 1;      // 0..1
    float flash = 0;    // 0..1 the ignition's flash at the root
    float light = 1;    // the light's own wavering
    float time = 0;     // seconds, for what runs along the beam
    float away = 1e6f;  // metres from the nearer eye to the nearest of it, the same for both eyes (FromTheEyes)
    int points = 0;
    std::array<TrailPoint, kTrailFrames> trail;
};

inline float Smooth(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// The light's wavering at a time: two slow waves, never a step from one frame to the next.
inline float Waver(double at, float amount) {
    const double t = std::fmod(at, 1000.0) * 6.283185307179586;
    return 1.0f + amount * static_cast<float>(0.6 * std::sin(7.3 * t) + 0.4 * std::sin(11.9 * t + 1.3));
}
// The flash at the root, `age` seconds after the switch: at once, and gone in a quarter of a second.
inline float FlashAt(float age) {
    if (!(age >= 0) || age >= 0.25f) return 0;
    const float k = 1.0f - age / 0.25f;
    return k * k * Smooth(-0.001f, 0.012f, age);
}
// How thick it is while it comes out or goes back.
inline float ThickAt(float lit) { return 0.25f + 0.75f * Smooth(0.0f, 0.5f, lit); }

// The shader's numbers for one beam (blade/BladeShaders.h, cbuffer Beam).
struct BeamConstants {
    float root[4];    // where it begins, in the eye's axes; w: the core's radius
    float along[4];   // the way it goes, a unit vector; w: its length
    float colour[4];  // the glow's linear colour times its strength; w: the glow's own radius (a above)
    float core[4];    // the core's linear colour times its strength; w: how much runs along it
    float reach[4];   // where the glow ends; where the flash ends; metres cut off before `root`; the whole length
    float times[4];   // seconds; the flash; how many blocks; 1: the target encodes by itself (an sRGB view)
    float lens[4];    // P00, P11, 2 / width, 2 / height
    float depth[4];   // the game's depth a, b (d = a + b / z); 1: look at it; 1: a flame, not a beam
    float pixel[4];   // the depth's pixels to one of the picture's; zw: its last pixel
    float block[2 * kMostBlocks][4];  // a, radius; b, -
};
static_assert(sizeof(BeamConstants) == 272);

struct Size {
    float w = 1, h = 1;
};

struct Look {  // the file's words as light
    V3 colour{0.03f, 0.33f, 1.0f};
    float core = 1, glow = 1, width = 0.35f, flicker = 0.05f;
    bool flame = false;
};
inline Look LookOf(const DrawConfig& c) {
    Look l;
    l.colour = LinearOf(c.rgb);
    l.core = c.core;
    l.glow = c.glow;
    l.width = c.width;
    l.flicker = c.flicker;
    l.flame = c.flame;
    return l;
}

inline void Put(float out[4], V3 v, float w) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}

// What both the beam and the trail need of the picture.
inline void PutPicture(BeamConstants* k, const Eye& eye, const DepthLens& lens, bool useDepth, Size picture, Size depth, bool encodes) {
    k->times[3] = encodes ? 1.0f : 0.0f;
    k->lens[0] = eye.p00;
    k->lens[1] = eye.p11;
    k->lens[2] = 2.0f / picture.w;
    k->lens[3] = 2.0f / picture.h;
    k->depth[0] = lens.a;
    k->depth[1] = lens.b;
    k->depth[2] = useDepth ? 1.0f : 0.0f;
    k->pixel[0] = depth.w / picture.w;
    k->pixel[1] = depth.h / picture.h;
    k->pixel[2] = depth.w - 1;
    k->pixel[3] = depth.h - 1;
}

// The glow reaches 3 m from the sword. An eye nearer than that stood IN it, and then every ray of the picture begins in the
// light, also those that look away from the beam: the whole picture was green, and dark at once in the picture in which the
// beam went behind the eye (run81: in every wind-up over the shoulder, a flash over the whole view). So the glow never comes
// to the eye: it ends at this share of the way there, 30 degrees beside the beam as one sees it. What is level with the eye
// is then out of the picture together with its glow, and nothing is left that could go out at once. The core is held to 17
// degrees in the same way, or the picture would be white with the sword drawn through one's head. From 6.4 m on nothing is
// changed, and the core from 2.1 m on.
inline constexpr float kGlowShare = 0.5f;
inline constexpr float kCoreShare = 0.3f;

// `eye`: the left eye's place, `shift`: how far the right one is to its right. Both get the same light: by the way from
// their middle, less half of what is between them.
inline void FromTheEyes(BeamShot* s, V3 eye, V3 right, float shift) {
    const V3 middle = eye + right * (0.5f * shift), way = s->tip - s->root;
    const float whole = camwrite::Dot(way, way);
    const float t = whole > 1e-8f ? std::clamp(camwrite::Dot(middle - s->root, way) / whole, 0.0f, 1.0f) : 0.0f;
    const float away = camwrite::Len(s->root + way * t - middle) - 0.5f * std::fabs(shift);
    s->away = std::isfinite(away) ? std::max(away, 0.0f) : 0.0f;
}

// How much of it is before the eye.
enum class Seen : uint8_t { Nothing, Trail, All };  // Trail: the beam itself is behind it, what it left behind may not be
inline Seen MakeBeam(const BeamShot& s, const Look& look, const Eye& eye, const Block* blocks, int blockCount, BeamConstants* k) {
    if (!s.on || !(s.lit > 0)) return Seen::Nothing;
    V3 a = reload::ToView(eye, s.root), b = reload::ToView(eye, s.tip);
    const V3 way = b - a;
    const float whole = camwrite::Len(way);
    if (!std::isfinite(whole) || !std::isfinite(a.x + a.y + a.z) || whole < 1e-3f) return Seen::Nothing;
    const V3 u = way * (1.0f / whole);
    // Both eyes look the same way and stand side by side: the plane cuts the blade at the same place for both.
    float from = 0, to = whole;
    const bool behind = a.z < kNear && b.z <= kNear;
    if (behind) {
        to = 0;
    } else if (a.z < kNear) {
        from = (kNear - a.z) / u.z;
    } else if (b.z < kNear) {
        to = (kNear - a.z) / u.z;
    }
    const float thick = ThickAt(s.lit), radius = std::min(0.5f * look.width * thick, std::max(kCoreShare * s.away, 0.02f));
    const V3 light = look.colour * (3.2f * look.glow * s.light * (0.4f + 0.6f * thick));
    const float hot = 7.0f * look.core;
    // The core is white-hot, with a breath of the glow's colour.
    const V3 core{hot * (0.72f + 0.28f * look.colour.x), hot * (0.72f + 0.28f * look.colour.y), hot * (0.72f + 0.28f * look.colour.z)};
    Put(k->root, a + u * from, radius);
    Put(k->along, u, to - from);
    Put(k->colour, light, look.width * 0.55f * thick);
    Put(k->core, core, look.flicker);
    k->depth[3] = look.flame ? 1.0f : 0.0f;
    // A flame is wide enough as it is.
    k->reach[0] = std::max(std::min(look.width * (look.flame ? 2.8f : 5.0f) * thick, kGlowShare * s.away), 0.05f);
    k->reach[1] = kFlashReach;
    k->reach[2] = from;
    k->reach[3] = whole;
    k->times[0] = s.time;
    k->times[1] = from > 0 ? 0.0f : s.flash;
    int n = 0;
    for (int i = 0; i < blockCount && n < kMostBlocks; ++i) {
        if (!(blocks[i].radius > 0)) continue;
        Put(k->block[2 * n], reload::ToView(eye, blocks[i].a), blocks[i].radius);
        Put(k->block[2 * n + 1], reload::ToView(eye, blocks[i].b), 0);
        ++n;
    }
    k->times[2] = static_cast<float>(n);
    return behind ? Seen::Trail : Seen::All;
}

// ---- The trail -----------------------------------------------------------------------------------------------------

struct TrailVertex {
    float p[3];   // in the eye's axes
    float glow;   // 0..1
    float along;  // 0 the root .. 1 the tip
    float age;    // 0 now .. 1 gone
};
static_assert(sizeof(TrailVertex) == 24);

inline constexpr int kTrailSteps = 4;   // pieces between two frames: at 60 m/s they are over half a metre apart
inline constexpr int kTrailAcross = 8;  // and from the root to the tip
inline constexpr int kTrailColumns = (kTrailFrames - 1) * kTrailSteps + 1;
inline constexpr int kTrailVertices = kTrailColumns * (kTrailAcross + 1);
inline constexpr int kTrailIndices = (kTrailColumns - 1) * kTrailAcross * 6;

// The same for every trail: draw the first (columns - 1) * kTrailAcross * 6 of them.
inline void TrailIndices(uint16_t* out) {
    for (int c = 0; c + 1 < kTrailColumns; ++c) {
        for (int r = 0; r < kTrailAcross; ++r) {
            const uint16_t a = static_cast<uint16_t>(c * (kTrailAcross + 1) + r), b = static_cast<uint16_t>(a + kTrailAcross + 1);
            const uint16_t quad[6] = {a, b, static_cast<uint16_t>(a + 1), static_cast<uint16_t>(a + 1), b, static_cast<uint16_t>(b + 1)};
            for (uint16_t i : quad) *out++ = i;
        }
    }
}

// A smooth curve through p1 and p2, `t` 0..1 between them (Catmull-Rom).
inline V3 Curve(V3 p0, V3 p1, V3 p2, V3 p3, float t) {
    const float t2 = t * t, t3 = t2 * t;
    return p0 * (-0.5f * t3 + t2 - 0.5f * t) + p1 * (1.5f * t3 - 2.5f * t2 + 1.0f) + p2 * (-1.5f * t3 + 2.0f * t2 + 0.5f * t) +
           p3 * (0.5f * t3 - 0.5f * t2);
}

// The ribbon through a blade's last places, for one eye. Returns its columns (under 2: none).
inline int MakeTrail(const BeamShot& s, const Eye& eye, TrailVertex* out) {
    const int n = std::min(s.points, kTrailFrames);
    if (n < 2) return 0;
    int columns = 0;
    auto at = [&](int i) -> const TrailPoint& { return s.trail[static_cast<size_t>(std::clamp(i, 0, n - 1))]; };
    for (int i = 0; i + 1 < n; ++i) {
        const TrailPoint &p0 = at(i - 1), &p1 = at(i), &p2 = at(i + 1), &p3 = at(i + 2);
        for (int k = 0; k < kTrailSteps + (i + 2 == n ? 1 : 0); ++k) {
            const float t = static_cast<float>(k) / static_cast<float>(kTrailSteps);
            auto mix = [&](float TrailPoint::* m) { return p1.*m + (p2.*m - p1.*m) * t; };
            const V3 root = reload::ToView(eye, Curve(p0.root, p1.root, p2.root, p3.root, t));
            const V3 tip = reload::ToView(eye, Curve(p0.tip, p1.tip, p2.tip, p3.tip, t));
            const float age = std::clamp(mix(&TrailPoint::age) / kTrailLife, 0.0f, 1.0f);
            const float swing = 0.3f + 0.7f * std::clamp(mix(&TrailPoint::swing), 0.0f, 1.0f);
            const float rootSpeed = mix(&TrailPoint::rootSpeed), tipSpeed = mix(&TrailPoint::tipSpeed);
            for (int r = 0; r <= kTrailAcross; ++r) {
                const float v = static_cast<float>(r) / static_cast<float>(kTrailAcross);
                const V3 p = root + (tip - root) * v;
                // Only what moves leaves light behind: the tip more than the root, a blade at rest nothing.
                const float moves = Smooth(2.0f, 30.0f, rootSpeed + (tipSpeed - rootSpeed) * v);
                *out++ = {{p.x, p.y, p.z}, swing * moves * (1.0f - age) * (1.0f - age), v, age};
            }
            ++columns;
        }
    }
    return columns;
}

}  // namespace rv::blade
