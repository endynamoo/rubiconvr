#pragma once

// The VR UI's numbers (docs/VR-UI.md 3): the HUD quad's size from the headset, and the colour maths that turn
// the game's UI target into an OpenXR layer. Pure (no Windows, D3D or OpenXR code): tests/ui_math_selftest.cpp.
//
// The rules are Genkō's (Genkō: Fallen Tsushima, endynamoo/tsushimavr, MIT, same author; origin/test/beta
// docs/VR-UI-SINGLE-QUAD.md sections 0, 2 and 4, src/xr/HudLayout.h): ONE flat quad (the owner, 2026-12-16:
// the parts on curved quads were retired); its corners within 35 deg of straight ahead; about 60 deg wide
// (the game's small text then about 0.6 deg, 13 eye pixels on a Quest 3); 1.4 m away; its middle on the
// horizon; its image at the SAME pixel density as the eyes (the runtime's recommended eye width over the
// eye's tangents), so the compositor neither magnifies it nor throws pixels away. Rewritten here.

#include <cmath>
#include <cstdint>

#include "ui/UiPass.h"
#include "xr/ScreenMath.h"

namespace rv::ui {

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kDeg = kPi / 180.0f;

struct HudSettings {
    float widthDeg = 60.0f;      // Genkō VR-UI-SINGLE-QUAD 4.3 (62.8 is the most for 35 deg corners at 16:9)
    float distanceM = 1.4f;      // Genkō's (at 2 m it is the same angle; only the parallax with the hands changes)
    float cornerMostDeg = 35.0f; // the comfort limit (UI-AUDIT 3.4, the owner's rule)
    float fovMarginDeg = 5.0f;   // never closer than this to the edge of either eye's view
    float leastWidthDeg = 20.0f;
    uint32_t leastPx = 256;      // the swapchain's narrowest
};

struct HudQuad {
    float widthDeg = 0.0f, heightDeg = 0.0f;
    float widthM = 0.0f, heightM = 0.0f;
    float distanceM = 0.0f;
    float cornerDeg = 0.0f;      // how far a corner is from the middle
    uint32_t pxW = 0, pxH = 0;   // the swapchain: the eyes' density over the quad
    bool cornerLimited = false;  // narrowed to keep the corners within cornerMostDeg
    bool fovLimited = false;     // narrowed to the headset's view
    bool sourceLimited = false;  // the eyes would want more pixels than the game's UI has: the UI's own width
};

// How far off the middle a flat quad's corner is: atan(tan(w/2) sqrt(1 + a^2)).
inline float CornerDeg(float widthDeg, float aspect) {
    return std::atan(std::tan(0.5f * widthDeg * kDeg) * std::sqrt(1.0f + aspect * aspect)) / kDeg;
}

// The eyes' pixels a tangent in the middle: W / (tanL + tanR). 0 when unknown.
inline float EyePixelsPerTangent(uint32_t eyeW, float tanL, float tanR) {
    const float span = std::fabs(tanL) + std::fabs(tanR);
    return span > 0.0f ? static_cast<float>(eyeW) / span : 0.0f;
}

// The HUD quad for a UI image of `uiW` x `uiH` (square pixels). `view` (both eyes' half-view tangents) and the
// eye's size and tangents may be zero (not known yet): then only the corner rule applies and the swapchain takes
// the UI's own size.
inline HudQuad SizeHud(uint32_t uiW, uint32_t uiH, screen::HalfView view, uint32_t eyeW, float tanL, float tanR,
                       const HudSettings& s = HudSettings{}) {
    HudQuad q;
    q.distanceM = s.distanceM;
    const float aspect = (uiW && uiH) ? static_cast<float>(uiH) / static_cast<float>(uiW) : 9.0f / 16.0f;
    float halfTan = std::tan(0.5f * s.widthDeg * kDeg);
    const float cornerHalfTan = std::tan(0.5f * screen::WidestForCorner(s.cornerMostDeg, aspect) * kDeg);
    if (cornerHalfTan < halfTan) {
        halfTan = cornerHalfTan;
        q.cornerLimited = true;
    }
    if (view.tanH > 0.0f && view.tanV > 0.0f) {
        const float hLimit = std::atan(view.tanH) - s.fovMarginDeg * kDeg;
        const float vLimit = std::atan(view.tanV) - s.fovMarginDeg * kDeg;
        const float byH = hLimit > 0.0f ? std::tan(hLimit) : 0.0f;
        const float byV = vLimit > 0.0f ? std::tan(vLimit) / aspect : 0.0f;
        const float fov = std::fmin(byH, byV);
        if (fov < halfTan) {
            halfTan = fov;
            q.fovLimited = true;
        }
    }
    const float least = std::tan(0.5f * s.leastWidthDeg * kDeg);
    if (halfTan < least) halfTan = least;
    q.widthDeg = 2.0f * std::atan(halfTan) / kDeg;
    q.heightDeg = 2.0f * std::atan(aspect * halfTan) / kDeg;
    q.widthM = 2.0f * s.distanceM * halfTan;
    q.heightM = aspect * q.widthM;
    q.cornerDeg = CornerDeg(q.widthDeg, aspect);
    // The pixels: a flat quad facing the eye spans 2 tan(w/2) tangents; at the eyes' density that many pixels.
    const float ppt = EyePixelsPerTangent(eyeW, tanL, tanR);
    uint32_t w = ppt > 0.0f ? static_cast<uint32_t>(2.0f * halfTan * ppt / 8.0f + 0.5f) * 8u : uiW;
    if (uiW && w > uiW) {
        w = uiW;  // never more than the game drew: that would only blur
        q.sourceLimited = true;
    }
    if (w < s.leastPx) w = s.leastPx;
    q.pxW = w;
    q.pxH = static_cast<uint32_t>(static_cast<float>(w) * aspect + 0.5f);
    if (q.pxH < 1) q.pxH = 1;
    return q;
}

// ---- The colour maths ---------------------------------------------------------------------------------------
// The game draws its UI in display-coded (sRGB-encoded) RGBA8, premultiplied by its coverage: the UI target holds
// (u = c * cov, T) with T = 1 - cov the scene's transmittance (or cov itself in Coverage mode), and its composite
// is, per channel and in display code, out = u + scene * T. An OpenXR quad layer with
// XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT (no UNPREMULTIPLIED bit) is premultiplied and, from an _SRGB
// swapchain, is blended in LINEAR light: out = L + scene * (1 - A). No (L, A) gives the game's display-code blend
// over every scene, so the layer is fitted to be EXACT over a black and over a white scene (and so for every
// empty or opaque texel over any scene):
//   over black: L = lin(u);  over white: L + 1 - A = lin(u + T)  =>  A = 1 - (lin(u + T) - lin(u))
// (A from the mean of the three channels: exact for white, grey and black UI; the HUD's colours are close).
// Between, the error is small (ui_math_selftest prints the worst). The textbook alternative (unpremultiply,
// decode, premultiply by cov) is off by up to 0.24 a channel at soft edges over dark scenes: text looks bold.
// The shader in xr/XrUi.cpp does exactly ToLayer below.

struct Px {
    float r = 0, g = 0, b = 0, a = 0;
};

inline float SrgbToLinear(float c) {
    if (c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float LinearToSrgb(float c) {
    if (c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// Below this coverage a pixel is empty (less than half of one 8-bit step).
inline constexpr float kEmptyCoverage = 0.5f / 255.0f;

// The coverage of a UI target texel.
inline float Coverage(const Px& ui, AlphaMode mode) {
    const float c = mode == AlphaMode::Transmittance ? 1.0f - ui.a : ui.a;
    return c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
}

// A UI target texel (display code, premultiplied, alpha per `mode`) into the layer's linear premultiplied texel.
inline Px ToLayer(const Px& ui, AlphaMode mode) {
    const float cov = Coverage(ui, mode);
    if (cov <= kEmptyCoverage) return {};
    const float t = 1.0f - cov;
    const float u[3] = {ui.r, ui.g, ui.b};
    float l[3], k = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float v = u[i] < 0.0f ? 0.0f : (u[i] > 1.0f ? 1.0f : u[i]);
        l[i] = SrgbToLinear(v);
        k += SrgbToLinear(v + t > 1.0f ? 1.0f : v + t) - l[i];  // how much of a white scene shows through
    }
    float a = 1.0f - k / 3.0f;
    a = a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
    return {l[0], l[1], l[2], a};
}

// The game's own composite of the UI over the scene, in display code: ui.rgb + scene * T.
inline Px GameComposite(const Px& ui, const Px& scene, AlphaMode mode) {
    const float t = 1.0f - Coverage(ui, mode);
    return {ui.r + scene.r * t, ui.g + scene.g * t, ui.b + scene.b * t, 1.0f};
}

// The compositor's blend of a premultiplied linear layer texel over a linear scene texel.
inline Px LayerOver(const Px& layer, const Px& sceneLinear) {
    const float t = 1.0f - layer.a;
    return {layer.r + sceneLinear.r * t, layer.g + sceneLinear.g * t, layer.b + sceneLinear.b * t, 1.0f};
}

}  // namespace rv::ui
