#pragma once
// Manual reloads: what moves and how it is seen (docs/RELOAD.md "The magazine and its well"): the old magazine falling,
// the sparks as the new one seats, each eye's projection, and the light around the magazine read from the finished
// image. Pure: magazine_selftest.
//
// The light is Genkō: Fallen Tsushima's idea (endynamoo/tsushimavr, MIT, same author; src/render/GadgetShade.h LightOf,
// branch test/next at 7ea0ca333): the brightness of the picture around the thing over 0.18, capped, with a third of its
// tint, and the light's side from where the picture is brighter. Written anew here for patches copied to the CPU.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "nstereo/ReplayPlan.h"
#include "reload/WellMath.h"

namespace rv::reload {

// ---- Falling ---------------------------------------------------------------------------------------------------
// Both are a formula of their age, never a step from the last picture: the age is the time of the game frame an image
// shows, the same for both eyes, whatever the frames did in between.

inline constexpr float kFallSolid = 1.5f;  // seconds it stays whole
inline constexpr float kFallGone = 2.1f;   // ... and is gone
inline constexpr float kGravity = 9.81f;

// `v` turned about the unit axis `k` by `a` radians (the game's cross product, so its turning sense).
inline V3 Turn(V3 v, V3 k, float a) {
    const float c = std::cos(a), s = std::sin(a);
    return v * c + camwrite::Cross(k, v) * s + k * (camwrite::Dot(k, v) * (1.0f - c));
}
inline V3 PointOf(const Place& p, V3 local) { return p.pos + p.x * local.x + p.y * local.y + p.z * local.z; }

struct Falling {
    bool on = false;
    Place from;     // where it began, in the world
    V3 velocity;    // m/s
    V3 axis{1, 0, 0};
    float spin = 0; // radians a second about `axis`
    V3 middle;      // the mesh's centre in its own space: it tumbles about that, not about its mouth
    Look look;
};

// Out of a well (`thrown`: pushed out along it), or let go of by a hand. `body`: the AC's own velocity, which it keeps.
inline Falling Drop(const Place& from, V3 body, const Look& look, V3 middle, bool thrown, uint32_t seed) {
    Falling f;
    f.from = Straight(from);
    if (!f.from.ok) return f;
    f.on = true;
    f.look = look;
    f.middle = middle * look.size;
    // A little different each time, from the count alone.
    const float a = 0.5f + 0.5f * std::sin(static_cast<float>(seed) * 12.9898f), b = std::sin(static_cast<float>(seed) * 78.233f);
    const Place& p = f.from;
    f.velocity = body + (thrown ? p.z * -(2.6f + a) + p.y * (0.5f * b) : p.y * (0.4f * b));
    f.axis = p.x * ((1.6f + 1.6f * a) * (b < 0 ? -1.0f : 1.0f)) + p.y * (0.9f * b) + p.z * (0.4f * a);
    f.spin = camwrite::Len(f.axis);
    if (!Unit(&f.axis)) f.spin = 0;
    return f;
}

// Not yet, or gone: not ok.
inline Place FallAt(const Falling& f, float age) {
    if (!f.on || age < 0 || age >= kFallGone) return Place{};
    Place p = f.from;
    p.y = Turn(p.y, f.axis, f.spin * age);
    p.z = Turn(p.z, f.axis, f.spin * age);
    p = Straight(p);
    const V3 c = PointOf(f.from, f.middle) + f.velocity * age - V3{0, 0.5f * kGravity * age * age, 0};
    p.pos = c - p.x * f.middle.x - p.y * f.middle.y - p.z * f.middle.z;
    return p;
}
inline float FallSolid(float age) {
    return age < 0 ? 0.0f : std::clamp((kFallGone - age) / (kFallGone - kFallSolid), 0.0f, 1.0f);
}

// ---- Sparks ------------------------------------------------------------------------------------------------------

inline constexpr int kSparks = 10;
inline constexpr float kSparkLife = 0.32f;

// Spark `i` of a burst at `well`, in the AC's own space (they are gone before the AC is): a thin streak flying out from
// the rim. `length`: along its z; false when it is out.
inline bool Spark(const Place& well, uint32_t seed, int i, float age, Place* out, float* length, float* bright) {
    if (!well.ok || i < 0 || i >= kSparks || age < 0) return false;
    const float r = 0.5f + 0.5f * std::sin(static_cast<float>((seed % 1000u) * 31u + static_cast<uint32_t>(i) * 7u) * 43.7585f);
    const float life = kSparkLife * (0.55f + 0.45f * r);
    if (age >= life) return false;
    const float a = 6.2831853f * (static_cast<float>(i) + 0.7f * r) / static_cast<float>(kSparks);
    const V3 side = well.x * std::cos(a) + well.y * std::sin(a);
    V3 v = side * (3.5f + 2.5f * r) - well.z * (1.2f + 2.0f * r);
    v.y -= 0.5f * kGravity * age;
    Place p;
    p.ok = true;
    p.pos = well.pos + side * 0.20f + v * age;
    p.z = v;
    p.y = well.z;
    *out = Straight(p);
    const float k = 1.0f - age / life;
    *length = 0.06f + 0.16f * k;
    *bright = 3.0f * k;
    return out->ok;
}

// ---- One eye's picture -------------------------------------------------------------------------------------------

struct Eye {
    V3 pos, right, up, forward;  // the camera, unit axes
    float p00 = 1, p11 = 1;      // the lens: symmetric (xr/EyeFrustum.h)
};

// `world`: the camera's rows (right, up, forward, place) as written for the left eye; `shift`: this eye's metres along
// its right axis (nstereo/EyePatch.h moves the game's right eye the same way).
inline Eye MakeEye(const float world[16], float shift, float p00, float p11) {
    Eye e;
    e.right = {world[0], world[1], world[2]};
    e.up = {world[4], world[5], world[6]};
    e.forward = {world[8], world[9], world[10]};
    Unit(&e.right);
    Unit(&e.up);
    Unit(&e.forward);
    e.pos = V3{world[12], world[13], world[14]} + e.right * shift;
    e.p00 = p00;
    e.p11 = p11;
    return e;
}

inline V3 ToView(const Eye& e, V3 p) {
    const V3 d = p - e.pos;
    return {camwrite::Dot(d, e.right), camwrite::Dot(d, e.up), camwrite::Dot(d, e.forward)};
}
inline V3 DirToView(const Eye& e, V3 d) {
    return {camwrite::Dot(d, e.right), camwrite::Dot(d, e.up), camwrite::Dot(d, e.forward)};
}

// The game's depth: d = a + b / z, z metres along the forward axis. Reversed: near is 1, far 0. The defaults are the
// lens the game had when it was looked at (near 1 m, far 10 km); the frame's own come from its constants.
struct DepthLens {
    float a = -0.00010001f, b = 1.00010001f;
};
inline float DepthOf(const DepthLens& l, float z) { return l.a + l.b / z; }
inline float MetresOf(const DepthLens& l, float d) {
    const float k = d - l.a;
    return k > 1e-7f ? l.b / k : 1e7f;
}
// From a projection's third row; the defaults when it is no such lens.
inline DepthLens LensFrom(float a, float b) {
    DepthLens l;
    if (std::isfinite(a) && std::isfinite(b) && std::fabs(a) < 0.1f && b > 0.001f && b < 100.0f) {
        l.a = a;
        l.b = b;
    }
    return l;
}

// A ball in the picture: its middle and half-size in pixels. False: outside it, or behind.
struct OnScreen {
    float x = 0, y = 0, rx = 0, ry = 0, z = 0;
};
inline bool Project(const Eye& e, V3 centre, float radius, float w, float h, OnScreen* out) {
    const V3 v = ToView(e, centre);
    if (!(v.z > -radius)) return false;
    const float z = std::max(v.z, 0.05f);
    out->z = v.z;
    out->x = (v.x * e.p00 / z * 0.5f + 0.5f) * w;
    out->y = (0.5f - v.y * e.p11 / z * 0.5f) * h;
    out->rx = radius * e.p00 / z * 0.5f * w;
    out->ry = radius * e.p11 / z * 0.5f * h;
    if (v.z < radius + 0.1f) return true;  // around the eye: anywhere
    return out->x + out->rx > 0 && out->x - out->rx < w && out->y + out->ry > 0 && out->y - out->ry < h;
}

// ---- The light around it --------------------------------------------------------------------------------------------

inline constexpr int kRing = 6;     // patches around a magazine
inline constexpr int kPatch = 4;    // pixels a side

// Patch i's corner in a w x h picture, on a ring just outside the magazine. False: the ring is off the picture there.
inline bool PatchAt(const OnScreen& s, int i, uint32_t w, uint32_t h, uint32_t* x, uint32_t* y) {
    const float a = 6.2831853f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kRing);
    const float px = s.x + std::cos(a) * (s.rx * 1.15f + 6.0f), py = s.y - std::sin(a) * (s.ry * 1.15f + 6.0f);
    const float most = 1e6f;
    if (!(std::fabs(px) < most && std::fabs(py) < most) || w < kPatch || h < kPatch) return false;
    if (px < 0 || py < 0 || px > static_cast<float>(w - kPatch) || py > static_cast<float>(h - kPatch)) return false;
    *x = static_cast<uint32_t>(px);
    *y = static_cast<uint32_t>(py);
    return true;
}

struct Light {
    V3 colour{0.55f, 0.55f, 0.55f};  // how strong, with its tint
    V3 from{0.25f, 0.85f, -0.45f};   // toward the light, in the eye's own axes
};

// What the picture was at each patch (display values 0..1; `have`: which were read).
inline Light LightOf(const std::array<V3, kRing>& rgb, const std::array<bool, kRing>& have) {
    Light l;
    V3 sum;
    int n = 0;
    float bright[kRing] = {};
    for (int i = 0; i < kRing; ++i) {
        if (!have[i]) continue;
        // Squared: near enough to the light the display's values stand for.
        const V3 c{rgb[i].x * rgb[i].x, rgb[i].y * rgb[i].y, rgb[i].z * rgb[i].z};
        sum = sum + c;
        bright[i] = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
        ++n;
    }
    if (n < 2) return l;
    const V3 mean = sum * (1.0f / static_cast<float>(n));
    const float y = 0.2126f * mean.x + 0.7152f * mean.y + 0.0722f * mean.z;
    const float e = std::clamp(y / 0.18f, 0.05f, 1.6f);
    auto tint = [&](float c) { return e * (0.7f + 0.3f * std::clamp(y > 1e-4f ? c / y : 1.0f, 0.0f, 3.0f)); };
    l.colour = {tint(mean.x), tint(mean.y), tint(mean.z)};
    // Where the picture is brighter than its mean pulls the light that way.
    float sx = 0, sy = 0;
    for (int i = 0; i < kRing; ++i) {
        if (!have[i]) continue;
        const float a = 6.2831853f * (static_cast<float>(i) + 0.5f) / static_cast<float>(kRing);
        const float d = (bright[i] - y) / (y + 0.02f);
        sx += std::cos(a) * d;
        sy += std::sin(a) * d;
    }
    const float k = 0.8f / static_cast<float>(n);
    V3 from{0.20f + std::clamp(sx * k, -0.8f, 0.8f), 0.80f + std::clamp(sy * k, -0.8f, 0.4f), -0.45f};
    if (Unit(&from)) l.from = from;
    return l;
}

// `now` drawn toward `to` over about `seconds`: the picture behind it changes at every step, its light may not.
inline Light Ease(const Light& now, const Light& to, float dt, float seconds = 0.25f) {
    const float k = 1.0f - std::exp(-std::max(dt, 0.0f) / seconds);
    Light l;
    l.colour = now.colour + (to.colour - now.colour) * k;
    l.from = now.from + (to.from - now.from) * k;
    if (!Unit(&l.from)) l.from = to.from;
    return l;
}

// ---- The scene's depth ----------------------------------------------------------------------------------------------

// The state `resource`'s depth plane (subresource 0) is in after the frame's transitions, in order. False: it has none,
// so its state is not known and it is not touched.
inline bool LastState(const std::vector<nstereo::Transition>& frame, uint64_t resource, uint32_t* state) {
    for (size_t i = frame.size(); i-- > 0;) {
        const nstereo::Transition& t = frame[i];
        if (t.resource != resource || (t.subresource != 0 && t.subresource != 0xFFFFFFFFu)) continue;
        *state = t.after;
        return true;
    }
    return false;
}

// A depth target that can be the picture's: its shape, and not much smaller (a lower render size, never a shadow map).
inline bool PictureShaped(uint32_t w, uint32_t h, uint32_t pictureW, uint32_t pictureH) {
    if (!w || !h || !pictureW || !pictureH) return false;
    const double shape = static_cast<double>(w) / h * pictureH / pictureW;
    return shape > 0.98 && shape < 1.02 && w * 5ull >= pictureW * 2ull && w <= pictureW * 2ull;
}

// Which depth target the scene is drawn with: each picture-shaped one bound with colour targets, `targets` at a
// time. A pass with three or more is the scene's own; the HUD binds one.
class DepthVote {
public:
    void Bound(uint64_t resource, int targets) {
        if (targets >= 1) Add(resource, targets >= 3 ? 100 : 1);
    }
    void Add(uint64_t resource, int votes) {
        if (!resource || votes <= 0) return;
        for (Entry& e : list_) {
            if (e.resource == resource) {
                e.votes += votes;
                return;
            }
        }
        list_.push_back({resource, votes});
    }
    uint64_t Best() const {
        const Entry* b = nullptr;
        for (const Entry& e : list_)
            if (!b || e.votes > b->votes) b = &e;
        return b ? b->resource : 0;
    }
    void Clear() { list_.clear(); }
    template <class F>
    void Each(F&& f) const {
        for (const Entry& e : list_) f(e.resource, e.votes);
    }

private:
    struct Entry {
        uint64_t resource = 0;
        int votes = 0;
    };
    std::vector<Entry> list_;
};

}  // namespace rv::reload
