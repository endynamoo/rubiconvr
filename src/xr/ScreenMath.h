#pragma once

// M1's flat screen: where the game's image hangs in the headset, how big, and in which OpenXR
// swapchain format it is copied. Pure (no Windows, D3D or OpenXR code): screen_math_selftest.
//
// The sizing follows Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) at commit
// 088f0ed6b: docs/VR-UI-SINGLE-QUAD.md ("Formulas for other headsets") and src/xr/HudSingle.h:
// one flat quad, its corners within ~35 deg of straight ahead, never closer than 5 deg to the
// edge of either eye's view; the headset's density from the runtime's eye size and the views'
// tangents (docs/HEADSET-RESOLUTION.md). Rewritten here for a whole game image at 2.5 m.

#include <cmath>
#include <cstdint>

namespace rv::screen {

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kDeg = kPi / 180.0f;

inline constexpr float kDistanceM = 2.5f;      // the screen's distance ahead of the start pose
inline constexpr float kCornerMostDeg = 35.0f; // Genkō's comfort limit for a flat quad's corners
inline constexpr float kFovMarginDeg = 5.0f;   // this far inside the narrowest half-view
inline constexpr float kLeastWidthDeg = 20.0f; // never smaller than this, whatever the headset

// The half-view tangents (all positive) that BOTH eyes see: each the smallest of the eyes'.
struct HalfView {
    float tanH = 0.0f;  // left and right
    float tanV = 0.0f;  // up and down
};

// From two XrFovf (radians; angleLeft and angleDown negative).
inline HalfView Narrowest(const float left[4], const float right[4]) {
    // Each array: angleLeft, angleRight, angleUp, angleDown.
    auto t = [](float a) { return std::tan(std::fabs(a)); };
    const float h = std::fmin(std::fmin(t(left[0]), t(left[1])), std::fmin(t(right[0]), t(right[1])));
    const float v = std::fmin(std::fmin(t(left[2]), t(left[3])), std::fmin(t(right[2]), t(right[3])));
    return {h, v};
}

// The widest flat quad (degrees) of shape `aspect` (height / width) whose corners stay within
// `cornerDeg` of its middle: w = 2 atan(tan(c) / sqrt(1 + a^2)).
inline float WidestForCorner(float cornerDeg, float aspect) {
    return 2.0f * std::atan(std::tan(cornerDeg * kDeg) / std::sqrt(1.0f + aspect * aspect)) / kDeg;
}

struct Quad {
    float widthDeg = 0.0f;
    float heightDeg = 0.0f;
    float widthM = 0.0f;
    float heightM = 0.0f;
    float distanceM = kDistanceM;
    bool fovLimited = false;  // the headset's view, not the corner limit, set the width
};

// The screen for a game image of `imageW` x `imageH` pixels (square pixels), `distanceM` ahead.
// `view` may be all zero (not known yet): then only the corner limit applies.
inline Quad Size(uint32_t imageW, uint32_t imageH, HalfView view, float distanceM = kDistanceM) {
    Quad q;
    q.distanceM = distanceM;
    const float aspect = (imageW && imageH) ? static_cast<float>(imageH) / static_cast<float>(imageW) : 9.0f / 16.0f;
    float halfTan = std::tan(0.5f * WidestForCorner(kCornerMostDeg, aspect) * kDeg);
    if (view.tanH > 0.0f && view.tanV > 0.0f) {
        const float hLimit = std::atan(view.tanH) - kFovMarginDeg * kDeg;
        const float vLimit = std::atan(view.tanV) - kFovMarginDeg * kDeg;
        const float byH = hLimit > 0.0f ? std::tan(hLimit) : 0.0f;
        const float byV = vLimit > 0.0f ? std::tan(vLimit) / aspect : 0.0f;
        const float fov = std::fmin(byH, byV);
        if (fov < halfTan) {
            halfTan = fov;
            q.fovLimited = true;
        }
    }
    const float leastHalfTan = std::tan(0.5f * kLeastWidthDeg * kDeg);
    if (halfTan < leastHalfTan) halfTan = leastHalfTan;
    q.widthDeg = 2.0f * std::atan(halfTan) / kDeg;
    q.heightDeg = 2.0f * std::atan(aspect * halfTan) / kDeg;
    q.widthM = 2.0f * distanceM * halfTan;
    q.heightM = aspect * q.widthM;
    return q;
}

// The eye image's pixels a degree in its middle: W / (tanL + tanR), per radian, in degrees.
inline float EyePixelsPerDegree(uint32_t eyeWidth, float tanLeft, float tanRight) {
    const float span = std::fabs(tanLeft) + std::fabs(tanRight);
    return span > 0.0f ? static_cast<float>(eyeWidth) / span * kDeg : 0.0f;
}

// The game width (multiple of 8) whose pixels land about 1:1 on the eye's pixels on this quad:
// a flat quad facing the eye spans 2 tan(w / 2) tangents.
inline uint32_t MatchingGameWidth(const Quad& q, uint32_t eyeWidth, float tanLeft, float tanRight) {
    const float span = std::fabs(tanLeft) + std::fabs(tanRight);
    if (span <= 0.0f) return 0;
    const float px = 2.0f * std::tan(0.5f * q.widthDeg * kDeg) * static_cast<float>(eyeWidth) / span;
    return static_cast<uint32_t>(px / 8.0f + 0.5f) * 8u;
}

// ---- The swapchain's format --------------------------------------------------------------
// DXGI_FORMAT values (dxgiformat.h), here so the header needs no Windows code.
inline constexpr int64_t kRgba16Float = 10;
inline constexpr int64_t kRgb10a2Unorm = 24;
inline constexpr int64_t kRgba8Unorm = 28;
inline constexpr int64_t kRgba8Srgb = 29;
inline constexpr int64_t kBgra8Unorm = 87;
inline constexpr int64_t kBgra8Srgb = 91;

struct FormatPick {
    int64_t format = 0;     // 0: the runtime offers none the game's image can be copied into
    bool washedOut = false; // gamma-encoded pixels in a format the runtime reads as linear
};

// The game's image is copied (CopyTextureRegion, no shader), so the swapchain must be in the
// image's own format family. 8-bit UNORM images hold sRGB-encoded pixels: the _SRGB swapchain
// format first, so the runtime decodes them (the same bytes; a UNORM swapchain looks washed out).
inline FormatPick ChooseFormat(int64_t gameFormat, const int64_t* offered, uint32_t count) {
    int64_t wanted[2] = {0, 0};
    bool washed[2] = {false, false};
    switch (gameFormat) {
        case kRgba8Unorm:
        case kRgba8Srgb: wanted[0] = kRgba8Srgb; wanted[1] = kRgba8Unorm; washed[1] = true; break;
        case kBgra8Unorm:
        case kBgra8Srgb: wanted[0] = kBgra8Srgb; wanted[1] = kBgra8Unorm; washed[1] = true; break;
        case kRgb10a2Unorm: wanted[0] = kRgb10a2Unorm; washed[0] = true; break;
        case kRgba16Float: wanted[0] = kRgba16Float; break;
        default: break;
    }
    for (int w = 0; w < 2; ++w) {
        if (!wanted[w]) continue;
        for (uint32_t i = 0; i < count; ++i) {
            if (offered[i] == wanted[w]) return {wanted[w], washed[w]};
        }
    }
    return {};
}

// The swapchain is made again when the game's image changes size or format (a resolution change).
inline bool NeedNewSwapchain(uint32_t haveW, uint32_t haveH, int64_t haveGameFormat, uint32_t w, uint32_t h,
                             int64_t gameFormat) {
    return haveW != w || haveH != h || haveGameFormat != gameFormat;
}

// Where the screen hangs: `distanceM` ahead of the head along its facing, level (the head's yaw only,
// so tilting the head when it is placed doesn't tilt the screen), at the head's height. The pose is in
// the same space as the head's; the quad faces back at the head (OpenXR's forward is -Z, and a quad
// is seen from its +Z side). 2026-12-21: the first M1 launch put the screen 2.5 m ahead of the LOCAL
// space's origin, which faces where the headset looked when the session began: behind the owner,
// who started the game facing the desk. `qx..qw` is the head's orientation (OpenXR's x, y, z, w).
// Since 2026-12-21 the screen is a floating panel (xr/PanelFollow.h) whose snap is this placement
// (panel_follow_selftest checks they agree); this stays as the reference.
struct Placement {
    float px = 0, py = 0, pz = 0;     // position
    float qx = 0, qy = 0, qz = 0, qw = 1;  // orientation: a yaw about +Y only
    bool ok = false;                  // false: the head looked straight up or down (no yaw): keep the old
};

inline Placement PlaceInFront(float hx, float hy, float hz, float qx, float qy, float qz, float qw,
                              float distanceM) {
    Placement p;
    // The head's forward, -Z rotated by q: v' = v + 2w(q x v) + 2 q x (q x v), with v = (0, 0, -1).
    const float vx = 0.0f, vy = 0.0f, vz = -1.0f;
    const float cx = qy * vz - qz * vy, cy = qz * vx - qx * vz, cz = qx * vy - qy * vx;  // q x v
    const float dx = qy * cz - qz * cy, dy = qz * cx - qx * cz, dz = qx * cy - qy * cx;  // q x (q x v)
    float fx = vx + 2.0f * (qw * cx + dx);
    float fz = vz + 2.0f * (qw * cz + dz);
    (void)dy;
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!(len > 0.05f)) return p;  // looking almost straight up or down: no reliable heading
    fx /= len;
    fz /= len;
    p.px = hx + fx * distanceM;
    p.py = hy;
    p.pz = hz + fz * distanceM;
    // A yaw `a` turns -Z into (-sin a, 0, -cos a); we want that to be (fx, 0, fz).
    const float a = std::atan2(-fx, -fz);
    p.qy = std::sin(a * 0.5f);
    p.qw = std::cos(a * 0.5f);
    p.ok = true;
    return p;
}

// The same screen bent round the player (the owner, 2026-12-22: "Cut scenes and menus should be curved as well"), for
// XR_KHR_composition_layer_cylinder: as far away and as wide to the eye as the flat one, its middle in the same place. The
// cylinder's centre is where the head was when the screen was placed. `p*`, `q*` is the flat screen's middle and turn (its +Z
// toward the head); the cylinder keeps the turn, its visible part being on its own -Z.
struct CurvedScreen {
    bool ok = false;
    float radiusM = 0, angleRad = 0;
    float aspect = 0;                 // the arc's length over the height, as the extension has it: the picture's own
    float cx = 0, cy = 0, cz = 0;     // the cylinder's centre
};

inline CurvedScreen CurveScreen(float widthM, float heightM, float distanceM, float px, float py, float pz, float qx, float qy,
                                float qz, float qw) {
    CurvedScreen c;
    if (!(widthM > 0) || !(heightM > 0) || !(distanceM > 0)) return c;
    c.radiusM = distanceM;
    c.angleRad = 2.0f * std::atan(0.5f * widthM / distanceM);
    c.aspect = widthM / heightM;
    // The turn's +Z axis.
    c.cx = px + 2.0f * (qx * qz + qw * qy) * distanceM;
    c.cy = py + 2.0f * (qy * qz - qw * qx) * distanceM;
    c.cz = pz + (1.0f - 2.0f * (qx * qx + qy * qy)) * distanceM;
    c.ok = true;
    return c;
}

}  // namespace rv::screen
