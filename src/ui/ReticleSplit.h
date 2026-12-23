#pragma once

// The reticle on a layer of its own, locked to the head (docs/VR-UI.md 3c). The owner, 2026-12-22: "the reticle needs to be
// on a separate layer and constantly locked to your head ... in real time because we're aiming with that."
//
// The game's one HUD image is shown on two layers: everything bound to the aim and the world (the reticle, its arcs, the lock
// marks and their distances) on a quad in the headset's VIEW space, as large as the game drew it; the standing instruments on
// the panel, as before. This file says which pixel goes where: a share between 0 and 1 for the head's layer, the rest for the
// panel's, so nothing is lost and nothing is seen twice. UiConvert.cpp's shader does exactly HeadShare.
//
// Pure (no Windows, D3D or OpenXR code): reticle_split_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rv::ui {

// The reticle's middle at rest, fractions of the image from the left and the top. Measured on the eye images of run41 and
// run44 (3840 x 2160: the cross's middle at 1920, 1034.5); the same in run51's and run69's video.
inline constexpr float kReticleRestU = 0.5f, kReticleRestV = 0.479f;

// Fractions of the UI image.
struct Rect {
    float l = 0, t = 0, r = 0, b = 0;
    bool operator==(const Rect&) const = default;
};

// The words `reticle ...` of rubiconvr_vr_ui.txt.
struct ReticleConfig {
    bool head = true;         // `reticle head` / `reticle panel`: as before, all of the HUD on the panel
    float scale = 1.0f;       // `reticle_scale`: 1 = as large as the game drew it, so that a lock mark lies on its enemy
    float distanceM = 60.0f;  // `reticle_distance`: the aim dots' (aim/AimDots.h)
    // `reticle_region`: between the speed and height scales, down to the AP and ammo.
    Rect region{0.06f, 0.0f, 0.94f, 0.775f};
    // `reticle_messages`: the radio's lines, the task at the left ("Reach the catapult", from 0.034) and what else stands at the top.
    // On the panel. l >= r: none.
    Rect messages{0.0f, 0.0f, 0.8f, 0.21f};
    // `reticle_hints`: the game's hint box at the left edge ("Hold RB: RSW Multi-Lock Attack"; run81: 0 to 0.31, 0.545 to 0.733). It
    // was cut in two at the region's left edge, and its halves moved apart. On the panel. l >= r: none.
    Rect hints{0.0f, 0.535f, 0.315f, 0.743f};
    // `reticle_follow`: under lock the reticle sits on the enemy, anywhere in the image: it stays whole on the head's layer.
    bool follow = true;
    bool operator==(const ReticleConfig&) const = default;
};

// What a picture covers, as tangents (OpenXR's signs: left and down negative).
struct Tangents {
    float l = 0, r = 0, t = 0, b = 0;
    bool Known() const { return r - l > 0.1f && t - b > 0.1f && r - l < 20.0f && t - b < 20.0f; }
};
inline Tangents TangentsOf(float left, float right, float up, float down) {
    return {std::tan(left), std::tan(right), std::tan(up), std::tan(down)};
}

// ---- Which pixel goes where ----------------------------------------------------------------------------------

// The reticle with all that hangs on it, in image heights: the arcs reach 0.16, the enemy's stagger notice 0.20.
inline constexpr float kReticleRadius = 0.205f;
// The edges fade over twice this, in image heights: 16 pixels of 1440, inside the empty strips between the instruments.
inline constexpr float kSoft = 0.0056f;

struct LockMark {
    bool on = false;
    float u = 0, v = 0;
};

struct Mask {
    Rect region, messages, hints;
    float u = 0, v = 0, radius = 0;  // the reticle under lock; radius 0: none
    float aspect = 16.0f / 9.0f;
    float soft = kSoft;
};

inline constexpr Rect kNoRect{2.0f, 2.0f, -2.0f, -2.0f};

inline Mask MakeMask(const ReticleConfig& c, uint32_t uiW, uint32_t uiH, const LockMark& lock) {
    Mask m;
    // An edge on the image's border does not fade.
    const auto open = [](Rect r) {
        if (!(r.l < r.r) || !(r.t < r.b)) return kNoRect;
        if (r.l <= 0) r.l = -1;
        if (r.t <= 0) r.t = -1;
        if (r.r >= 1) r.r = 2;
        if (r.b >= 1) r.b = 2;
        return r;
    };
    m.region = open(c.region);
    m.messages = open(c.messages);
    m.hints = open(c.hints);
    if (uiW && uiH) m.aspect = static_cast<float>(uiW) / static_cast<float>(uiH);
    if (c.follow && lock.on) {
        m.u = lock.u;
        m.v = lock.v;
        m.radius = kReticleRadius;
    }
    return m;
}

namespace detail {
// `inside`: how far inside an edge, in image heights.
inline float Ramp(float inside, float soft) { return std::clamp(inside / (2.0f * soft) + 0.5f, 0.0f, 1.0f); }
inline float Inside(const Rect& r, float u, float v, float aspect) {
    return (std::min)((std::min)(u - r.l, r.r - u) * aspect, (std::min)(v - r.t, r.b - v));
}
}  // namespace detail

// The head layer's share of the pixel at (u, v). The panel's is the rest.
inline float HeadShare(const Mask& m, float u, float v) {
    float w = detail::Ramp(detail::Inside(m.region, u, v, m.aspect), m.soft) *
              (1.0f - detail::Ramp(detail::Inside(m.messages, u, v, m.aspect), m.soft)) *
              (1.0f - detail::Ramp(detail::Inside(m.hints, u, v, m.aspect), m.soft));
    if (m.radius > 0) {
        const float x = (u - m.u) * m.aspect, y = v - m.v;
        w = (std::max)(w, detail::Ramp(m.radius - std::sqrt(x * x + y * y), m.soft));
    }
    return w;
}

// The pixels of a `w` x `h` image that hold any of the head's share: what is drawn and shown.
struct PxRect {
    int32_t x = 0, y = 0, w = 0, h = 0;
};
inline PxRect HeadBounds(const Mask& m, uint32_t w, uint32_t h) {
    Rect r{2, 2, -2, -2};
    if (m.region.l < m.region.r) r = m.region;
    if (m.radius > 0) {
        r.l = (std::min)(r.l, m.u - m.radius / m.aspect);
        r.r = (std::max)(r.r, m.u + m.radius / m.aspect);
        r.t = (std::min)(r.t, m.v - m.radius);
        r.b = (std::max)(r.b, m.v + m.radius);
    }
    // One pixel more than the fade: the headset's filter reads an empty one at the rim.
    const auto low = [](float f, float soft, uint32_t n) {
        return std::clamp(static_cast<int32_t>(std::floor((f - soft) * static_cast<float>(n))) - 1, 0, static_cast<int32_t>(n));
    };
    const auto high = [](float f, float soft, uint32_t n) {
        return std::clamp(static_cast<int32_t>(std::ceil((f + soft) * static_cast<float>(n))) + 1, 0, static_cast<int32_t>(n));
    };
    PxRect p;
    p.x = low(r.l, m.soft / m.aspect, w);
    p.y = low(r.t, m.soft, h);
    p.w = (std::max)(high(r.r, m.soft / m.aspect, w) - p.x, 0);
    p.h = (std::max)(high(r.b, m.soft, h) - p.y, 0);
    return p;
}

// ---- Where it stands -----------------------------------------------------------------------------------------

// The image in front of the head: `scale` shrinks or grows it about the reticle at rest, so the aim's direction stays.
struct HeadView {
    Tangents view;
    float scale = 1.0f;

    // The tangents of a point of the image, seen from between the eyes.
    float X(float u) const { return Scaled(view.l + u * (view.r - view.l), view.l + kReticleRestU * (view.r - view.l)); }
    float Y(float v) const { return Scaled(view.t - v * (view.t - view.b), view.t - kReticleRestV * (view.t - view.b)); }

private:
    float Scaled(float at, float rest) const { return rest + (at - rest) * scale; }
};

// A quad in VIEW space (x right, y up, -z ahead) showing `p` of the `w` x `h` image, flat to the picture's own plane.
struct HeadQuad {
    float x = 0, y = 0, z = 0;
    float widthM = 0, heightM = 0;
};
inline HeadQuad PlaceHead(const HeadView& at, const PxRect& p, uint32_t w, uint32_t h, float distanceM) {
    const float l = at.X(static_cast<float>(p.x) / static_cast<float>(w)), r = at.X(static_cast<float>(p.x + p.w) / static_cast<float>(w));
    const float t = at.Y(static_cast<float>(p.y) / static_cast<float>(h)), b = at.Y(static_cast<float>(p.y + p.h) / static_cast<float>(h));
    return {0.5f * (l + r) * distanceM, 0.5f * (t + b) * distanceM, -distanceM, (r - l) * distanceM, (t - b) * distanceM};
}

// The image's width for the head's layer: the eyes' pixels over it, never more than the game drew.
inline uint32_t HeadPixels(const HeadView& at, uint32_t uiW, float pixelsPerTangent) {
    const float want = (at.X(1) - at.X(0)) * pixelsPerTangent;
    if (!(want > 0)) return uiW;
    return (std::min)(uiW, static_cast<uint32_t>((std::max)(want, 256.0f) / 8.0f + 0.5f) * 8u);
}

// ---- When ------------------------------------------------------------------------------------------------------

// The head's layer only while the game is played. A menu over the game stops the scene in the very image that brings the menu
// (docs/VR-UI.md 1b), long before the pause is noticed anywhere else: two images without the scene put all of it on the panel.
class HeadGate {
public:
    // Once an image. `play`: the eyes show the game, no pause known. `scene`: the game drew its scene for this image.
    bool Image(bool play, bool scene) {
        if (!play) {
            on_ = false;
            with_ = 0;
        } else if (scene) {
            without_ = 0;
            if (!on_ && ++with_ >= 3) on_ = true;
        } else {
            with_ = 0;
            if (on_ && ++without_ >= 2) on_ = false;
        }
        return on_;
    }

private:
    bool on_ = false;
    int with_ = 0, without_ = 0;
};

// ---- Where the reticle is under lock ---------------------------------------------------------------------------

// The enemy's point in the picture of the camera `world` (rows right, up, forward, place). An enemy beyond the picture's edge: at the
// edge, where the game puts its mark. False: behind the eyes, or on top of them (no lock's point).
inline bool ProjectMark(const float world[16], const Tangents& view, const float at[3], LockMark* out) {
    if (!view.Known()) return false;
    const float d[3] = {at[0] - world[12], at[1] - world[13], at[2] - world[14]};
    const auto along = [&](int row) { return d[0] * world[row] + d[1] * world[row + 1] + d[2] * world[row + 2]; };
    const float z = along(8);
    if (!(z > 3.0f)) return false;
    const float u = (along(0) / z - view.l) / (view.r - view.l), v = (view.t - along(4) / z) / (view.t - view.b);
    if (!std::isfinite(u) || !std::isfinite(v)) return false;
    *out = {true, std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f)};
    return true;
}

}  // namespace rv::ui
