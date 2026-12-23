#pragma once

// M2 step P3: the frustum the game draws each eye with, and what the headset gets out of it
// (docs/NATIVE-STEREO-RESEARCH.md section 7). Pure (no Windows, D3D or OpenXR code):
// tests/eye_frustum_selftest.cpp.
//
// The decision. The game's camera takes one vertical FOV and an aspect: a SYMMETRIC frustum. A headset
// eye's view is asymmetric (Quest 3 on Virtual Desktop, run8: left eye 54 deg out, 40 deg in, 44 up,
// 55 down). So the game draws a symmetric frustum that COVERS both eyes' views (the largest tangent of
// each side, both eyes together, so the camera's lens never changes between eyes: one value written
// every frame), and the projection layer is told exactly that frustum for each image (XrFovf: the
// rendered one, not the eye's). The compositor then maps each pixel where it belongs: nothing is
// stretched; the part of the image outside the eye's view is simply not seen.
// - vertical: tanV = max(tan up, tan down) over both eyes -> the game's FOV fields = 2 atan(tanV);
// - horizontal: tanH = max(tan left, tan right) over both eyes -> the aspect fields = tanH / tanV, IF the
//   game builds its projection from those fields (rubiconvr_stereo.txt `aspect on`, the default). If it
//   uses the window's 16:9 instead (`aspect off`), the image covers tanV x 16/9 sideways and the layer
//   is told so. A wrong guess shows at once: everything squeezed sideways (about 1.8x) in both eyes.
// The FOV written covers the eye's view either way (the vertical is the larger need), so only the layer's
// horizontal angles depend on the aspect question.

#include <cmath>
#include <cstdint>

#include "xr/StereoMath.h"

namespace rv::stereo {

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kRad = kPi / 180.0f;

// The symmetric frustum written into the game's camera.
struct RenderFrustum {
    float tanH = 0, tanV = 0;  // half-width and half-height at distance 1
    float fovY = 0;            // radians, the game's FOV fields
    float aspect = 0;          // tanH / tanV, the game's aspect fields
    bool Valid() const { return tanH > 0 && tanV > 0 && std::isfinite(tanH) && std::isfinite(tanV); }
};

inline float AbsTan(float angle) { return std::fabs(std::tan(angle)); }

// Covers both eyes' views, each side widened by `marginDeg` (an angle, applied before the tangent).
// Angles are clamped below 85 deg (a tangent past that is meaningless for a game camera).
inline RenderFrustum Covering(const Fov& a, const Fov& b, float marginDeg = 0.0f) {
    auto widest = [&](float x, float y, float z, float w) {
        float m = std::fabs(x);
        if (std::fabs(y) > m) m = std::fabs(y);
        if (std::fabs(z) > m) m = std::fabs(z);
        if (std::fabs(w) > m) m = std::fabs(w);
        m += marginDeg * kRad;
        if (m > 85.0f * kRad) m = 85.0f * kRad;
        return std::tan(m);
    };
    RenderFrustum f;
    f.tanH = widest(a.angleLeft, a.angleRight, b.angleLeft, b.angleRight);
    f.tanV = widest(a.angleUp, a.angleDown, b.angleUp, b.angleDown);
    if (!f.Valid()) return RenderFrustum{};
    f.fovY = 2.0f * std::atan(f.tanV);
    f.aspect = f.tanH / f.tanV;
    return f;
}

// A symmetric XrFovf-style field of view from half-tangents.
inline Fov SymmetricFov(float tanH, float tanV) {
    const float h = std::atan(tanH), v = std::atan(tanV);
    return {-h, h, v, -v};
}

// What the image the game draws actually covers: the written frustum when the game takes our aspect
// (`aspectWritten`), else the written vertical FOV at the game's own aspect (its window's, 16:9).
inline Fov ImageFov(const RenderFrustum& f, bool aspectWritten, float gameAspect) {
    const float tanH = aspectWritten ? f.tanH : f.tanV * gameAspect;
    return SymmetricFov(tanH, f.tanV);
}

// The `check` word's FOV for the right eye: the written vertical FOV widened by `factor` in tangent
// (the image then looks smaller in the eye that gets it), capped at 2.6 rad.
inline float CheckFovY(const RenderFrustum& f, float factor = 1.6f) {
    float y = 2.0f * std::atan(f.tanV * factor);
    if (y > 2.6f) y = 2.6f;
    return y;
}

// Whether `image` covers `eye` on every side (to `epsRad`).
inline bool Covers(const Fov& image, const Fov& eye, float epsRad = 1e-4f) {
    return image.angleLeft <= eye.angleLeft + epsRad && image.angleRight >= eye.angleRight - epsRad &&
           image.angleUp >= eye.angleUp - epsRad && image.angleDown <= eye.angleDown + epsRad;
}

// What one eye effectively gets from a game image of imgW x imgH covering `image`, against the headset's
// own eye image (eyeW x eyeH over `eye`). Pixels per degree at the centre (tan' = 1 there).
struct Coverage {
    float pxW = 0, pxH = 0;          // game pixels across the eye's own view
    float ppdH = 0, ppdV = 0;        // game pixels per degree at the centre
    float headsetPpdH = 0, headsetPpdV = 0;
    float usedFraction = 0;          // of the game image, the part inside the eye's view
};

inline Coverage EffectiveResolution(uint32_t imgW, uint32_t imgH, const Fov& image, const Fov& eye, uint32_t eyeW,
                                    uint32_t eyeH) {
    Coverage c;
    const float imgSpanH = std::tan(image.angleRight) - std::tan(image.angleLeft);
    const float imgSpanV = std::tan(image.angleUp) - std::tan(image.angleDown);
    const float eyeSpanH = std::tan(eye.angleRight) - std::tan(eye.angleLeft);
    const float eyeSpanV = std::tan(eye.angleUp) - std::tan(eye.angleDown);
    if (!(imgSpanH > 0) || !(imgSpanV > 0) || !(eyeSpanH > 0) || !(eyeSpanV > 0)) return c;
    const float pxPerTanH = static_cast<float>(imgW) / imgSpanH, pxPerTanV = static_cast<float>(imgH) / imgSpanV;
    c.pxW = pxPerTanH * eyeSpanH;
    c.pxH = pxPerTanV * eyeSpanV;
    c.ppdH = pxPerTanH * kRad;
    c.ppdV = pxPerTanV * kRad;
    c.headsetPpdH = static_cast<float>(eyeW) / eyeSpanH * kRad;
    c.headsetPpdV = static_cast<float>(eyeH) / eyeSpanV * kRad;
    if (imgW && imgH) c.usedFraction = (c.pxW * c.pxH) / (static_cast<float>(imgW) * static_cast<float>(imgH));
    return c;
}

}  // namespace rv::stereo
