#pragma once

// Calmer fine lines (docs/UPSCALE.md "The shimmer"), the pure parts of the pass that runs before EASU
// (upscale/CalmPass.h, CalmShaders.h): `soften`, a filter on lines one pixel thin, and `steady`, a history per
// eye. No Windows, D3D or OpenXR code: tests/calm_selftest.cpp. CalmPixel below is the shader in C++, line for
// line: the self-test measures it on a scene of thin lines, and tests/calm_pass_selftest.cpp holds the shader to it.
//
// Where a pixel was in the eye's last image. The camera is the one the image was drawn from (EyeImage::camera,
// from the frame's own tag): head AND mech turn it, so the headset's pose alone would be wrong. A turn moves
// every pixel the same way whatever its distance, so it is exact without a depth. Travel is not: its shift is
// travel / distance, and no depth is handed over. So the shift a thing `far` metres away would have is worked
// out per pixel, and the history counts less as that grows, none from 1.5 pixels. Boosting straight ahead the middle
// of the view keeps its history; boosting sideways nothing nearer than about `far` does.
//
// Two limits on a history in the wrong place (near things, moving things, the AC's own arms): it is clamped to the
// colours round the pixel in the new image, and the new image always has a share.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "upscale/StereoUpscaleMath.h"

namespace rv::upscale::calm {

inline constexpr float kSteadyMost = 0.95f;     // the history's largest share
inline constexpr float kClipSigma = 2.0f;       // the clamp's reach, in standard deviations of the 17 taps
inline constexpr float kMostCount = 64.0f;      // images a pixel's history counts, at most
inline constexpr uint64_t kGapMs = 250;         // no image for longer: a new start
inline constexpr double kJumpM = 25.0;          // farther than this between two images is a cut
inline constexpr double kJumpDeg = 60.0;

// --- The camera and the image it drew ------------------------------------------------------------------

struct Camera {
    double r[3] = {}, u[3] = {}, f[3] = {}, p[3] = {};  // right, up, forward, position (CSCamera's rows)
    bool ok = false;
};

inline double Dot(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// From the 16 floats of a CSCamera world matrix. Not ok: not finite, or its axes are not three unit ones at right angles.
inline Camera CameraOf(const float w[16]) {
    Camera c;
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(w[i])) return c;
    for (int i = 0; i < 3; ++i) {
        c.r[i] = w[i];
        c.u[i] = w[4 + i];
        c.f[i] = w[8 + i];
        c.p[i] = w[12 + i];
    }
    auto unit = [](const double* a) { return std::fabs(Dot(a, a) - 1.0) < 0.01; };
    auto square = [](const double* a, const double* b) { return std::fabs(Dot(a, b)) < 0.01; };
    c.ok = unit(c.r) && unit(c.u) && unit(c.f) && square(c.r, c.u) && square(c.r, c.f) && square(c.u, c.f);
    return c;
}

// One eye's image, as the history needs it.
struct Shot {
    Camera cam;
    stereo::Fov image;                             // what the whole image covers
    uint32_t imgW = 0, imgH = 0;
    uint32_t srcX = 0, srcY = 0, srcW = 0, srcH = 0;  // the part kept
    int64_t format = 0;
    uint64_t ms = 0;
};

inline Shot ShotOf(const float* camera, const stereo::Fov& image, const EyePlan& p, int64_t format, uint64_t ms) {
    Shot s;
    if (camera) s.cam = CameraOf(camera);
    s.image = image;
    s.imgW = p.imgW;
    s.imgH = p.imgH;
    s.srcX = p.srcX;
    s.srcY = p.srcY;
    s.srcW = p.srcW;
    s.srcH = p.srcH;
    s.format = format;
    s.ms = ms;
    return s;
}

inline double TravelM(const Shot& a, const Shot& b) {
    const double d[3] = {b.cam.p[0] - a.cam.p[0], b.cam.p[1] - a.cam.p[1], b.cam.p[2] - a.cam.p[2]};
    return std::sqrt(Dot(d, d));
}
// The whole turn between two cameras, roll included.
inline double TurnDeg(const Shot& a, const Shot& b) {
    const double c = (Dot(a.cam.r, b.cam.r) + Dot(a.cam.u, b.cam.u) + Dot(a.cam.f, b.cam.f) - 1.0) * 0.5;
    return std::acos(std::clamp(c, -1.0, 1.0)) * 57.29577951308232;
}

enum class Reset : int { None = 0, First, NoCamera, Changed, Gap, Jump };
inline constexpr int kResets = 6;

inline const char* ResetName(Reset r) {
    switch (r) {
        case Reset::None: return "none";
        case Reset::First: return "first";
        case Reset::NoCamera: return "no camera";
        case Reset::Changed: return "image changed";
        case Reset::Gap: return "gap";
        case Reset::Jump: return "jump";
    }
    return "?";
}

// Whether the eye's last image (nullptr: none) can be this one's history. The kept part may move and grow by a
// pixel (a field of view's last bit): that is worked into the constants, not a reason.
inline Reset Judge(const Shot* last, const Shot& now) {
    if (!now.cam.ok) return Reset::NoCamera;
    if (!last) return Reset::First;
    if (!last->cam.ok) return Reset::NoCamera;
    if (last->imgW != now.imgW || last->imgH != now.imgH || last->format != now.format) return Reset::Changed;
    if (!ValidFov(last->image) || !ValidFov(now.image)) return Reset::Changed;
    if (now.ms < last->ms || now.ms - last->ms > kGapMs) return Reset::Gap;
    if (!(TravelM(*last, now) <= kJumpM) || !(TurnDeg(*last, now) <= kJumpDeg)) return Reset::Jump;
    return Reset::None;
}

// --- The pass's constants (src/upscale/CalmShaders.h, cbuffer Calm) --------------------------------------------

inline constexpr uint32_t kCalmHistory = 1u << 0;  // t1 holds this eye's last result

struct CalmConstants {
    float hx[3] = {1, 0, 0};  // (x, y, 1) of an output pixel's centre -> the same place in the last kept part,
    float steady = 0;         // times its depth (hw)
    float hy[3] = {0, 1, 0};
    float soften = 0;
    float hw[3] = {0, 0, 1};
    float clipSigma = kClipSigma;
    float shift[2] = {0, 0};   // the travel's shift at `far` metres, in pixels: |shift - (at - centre) shiftZ|
    float centre[2] = {0, 0};  // straight ahead in the last kept part, in its pixels
    float shiftZ = 0;
    uint32_t flags = 0;
    float lastSize[2] = {0, 0};  // the last kept part
    int32_t corner[2] = {0, 0};  // this kept part's corner in the image
    int32_t srcMax[2] = {0, 0};  // the image's last pixel
    float histInv[2] = {1, 1};   // 1 / the history texture's size
    float pad[2] = {0, 0};
};
static_assert(sizeof(CalmConstants) == 112, "seven rows of four root constants");
inline constexpr uint32_t kCalmConstantCount = sizeof(CalmConstants) / 4;

// `last`: this eye's last image, when Judge says None; nullptr: no history this time.
inline CalmConstants MakeCalm(const Shot& now, const Shot* last, float steady, float soften, float farM, uint32_t texW,
                              uint32_t texH) {
    CalmConstants c;
    c.steady = std::clamp(steady, 0.0f, kSteadyMost);
    c.soften = std::clamp(soften, 0.0f, 1.0f);
    c.corner[0] = static_cast<int32_t>(now.srcX);
    c.corner[1] = static_cast<int32_t>(now.srcY);
    c.srcMax[0] = now.imgW ? static_cast<int32_t>(now.imgW) - 1 : 0;
    c.srcMax[1] = now.imgH ? static_cast<int32_t>(now.imgH) - 1 : 0;
    c.histInv[0] = texW ? 1.0f / static_cast<float>(texW) : 1.0f;
    c.histInv[1] = texH ? 1.0f / static_cast<float>(texH) : 1.0f;
    if (!last || !(c.steady > 0.0f) || !(farM > 0.0f)) return c;
    const Tan4 I = TanOf(now.image), J = TanOf(last->image);
    if (!ValidTan(I) || !ValidTan(J) || !now.imgW || !now.imgH || !last->imgW || !last->imgH) return c;
    // A pixel's tangents: across = ax x + bx, up = ay y + by (y goes down, so ay is negative).
    const double ax = (I.r - I.l) / now.imgW, ay = -(I.u - I.d) / now.imgH;
    const double bx = I.l + now.srcX * ax, by = I.u + now.srcY * ay;
    const double lx = (J.r - J.l) / last->imgW, ly = -(J.u - J.d) / last->imgH;
    const double cx = -J.l / lx - last->srcX, cy = -J.u / ly - last->srcY;
    // The direction (across, up, 1) of this camera along the last one's axes: m[axis][across, up, 1].
    double m[3][3];
    const double* axes[3] = {last->cam.r, last->cam.u, last->cam.f};
    for (int i = 0; i < 3; ++i) {
        m[i][0] = Dot(now.cam.r, axes[i]);
        m[i][1] = Dot(now.cam.u, axes[i]);
        m[i][2] = Dot(now.cam.f, axes[i]);
    }
    auto row = [&](double kAxis, int axis, double kDepth, float out[3]) {
        const double a = m[axis][0] * kAxis + m[2][0] * kDepth, b = m[axis][1] * kAxis + m[2][1] * kDepth,
                     d = m[axis][2] * kAxis + m[2][2] * kDepth;
        out[0] = static_cast<float>(a * ax);
        out[1] = static_cast<float>(b * ay);
        out[2] = static_cast<float>(a * bx + b * by + d);
    };
    row(1.0 / lx, 0, cx, c.hx);
    row(1.0 / ly, 1, cy, c.hy);
    row(0.0, 2, 1.0, c.hw);
    const double t[3] = {now.cam.p[0] - last->cam.p[0], now.cam.p[1] - last->cam.p[1], now.cam.p[2] - last->cam.p[2]};
    c.shift[0] = static_cast<float>(Dot(t, axes[0]) / (lx * farM));
    c.shift[1] = static_cast<float>(Dot(t, axes[1]) / (ly * farM));
    c.shiftZ = static_cast<float>(Dot(t, axes[2]) / farM);
    c.centre[0] = static_cast<float>(cx);
    c.centre[1] = static_cast<float>(cy);
    c.lastSize[0] = static_cast<float>(last->srcW);
    c.lastSize[1] = static_cast<float>(last->srcH);
    c.flags = kCalmHistory;
    return c;
}

// The new image read from a copy of a part of it (after the edges pass): `on` is the plan with that part as the whole
// image (EdgesMath.h OnArea). Everything about the camera stays the image's own.
inline void ReadFrom(CalmConstants* c, const EyePlan& on) {
    c->corner[0] = static_cast<int32_t>(on.srcX);
    c->corner[1] = static_cast<int32_t>(on.srcY);
    c->srcMax[0] = on.imgW ? static_cast<int32_t>(on.imgW) - 1 : 0;
    c->srcMax[1] = on.imgH ? static_cast<int32_t>(on.imgH) - 1 : 0;
}

// Where the shader looks in the last kept part for the output pixel at (x, y) (its centre: + 0.5). False: behind
// the last camera. `off`: the shift, in pixels, a thing `far` metres away had from the travel.
inline bool Before(const CalmConstants& c, float x, float y, float at[2], float* off) {
    const float qx = c.hx[0] * x + c.hx[1] * y + c.hx[2], qy = c.hy[0] * x + c.hy[1] * y + c.hy[2],
                qz = c.hw[0] * x + c.hw[1] * y + c.hw[2];
    if (!(qz > 1e-4f)) return false;
    at[0] = qx / qz;
    at[1] = qy / qz;
    const float ex = c.shift[0] - (at[0] - c.centre[0]) * c.shiftZ, ey = c.shift[1] - (at[1] - c.centre[1]) * c.shiftZ;
    *off = std::sqrt(ex * ex + ey * ey);
    return true;
}

// --- One pixel, as the shader does it ----------------------------------------------------------------------------

struct Rgb {
    float v[3] = {0, 0, 0};
};
struct Pixel {
    Rgb c;
    float count = 1;  // images its history holds (the result's alpha)
};

inline float Luma(const Rgb& c) { return c.v[0] * 0.25f + c.v[1] * 0.5f + c.v[2] * 0.25f; }
inline float Sat(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

// `n`: the pixel and its eight neighbours, row by row (4: itself). A pixel brighter (or darker) than both its
// neighbours across is part of a line one pixel thin, or of a gap in one: it goes towards the 3x3 average.
inline Rgb Soften(const Rgb n[9], float amount) {
    static constexpr int kPairs[4][2] = {{3, 5}, {1, 7}, {0, 8}, {2, 6}};
    float l[9], lo = 1e30f, hi = -1e30f, ridge = 0.0f;
    for (int i = 0; i < 9; ++i) {
        l[i] = Luma(n[i]);
        lo = std::min(lo, l[i]);
        hi = std::max(hi, l[i]);
    }
    for (const auto& p : kPairs) {
        const float a = l[p[0]], b = l[p[1]];
        ridge = std::max(ridge, std::max(l[4] - std::max(a, b), std::min(a, b) - l[4]));
    }
    const float t = amount * Sat(ridge / std::max(hi - lo, 1.0f / 64.0f));
    Rgb out;
    for (int k = 0; k < 3; ++k) {
        const float blur = (n[0].v[k] + n[2].v[k] + n[6].v[k] + n[8].v[k] + 2.0f * (n[1].v[k] + n[3].v[k] + n[5].v[k] + n[7].v[k]) +
                            4.0f * n[4].v[k]) / 16.0f;
        out.v[k] = n[4].v[k] + (blur - n[4].v[k]) * t;
    }
    return out;
}

// `src(x, y)`: a pixel of the image (clamped to it by the caller); `hist(x, y)`: the last result, sampled with a
// linear filter at (x, y) in its pixels; `count(x, y)`: the count of its pixel (x, y).
template <class Src, class Hist, class Count>
Pixel CalmPixel(const CalmConstants& c, int px, int py, Src&& src, Hist&& hist, Count&& count) {
    static constexpr int kFar[8][2] = {{-2, 0}, {-3, 0}, {2, 0}, {3, 0}, {0, -2}, {0, -3}, {0, 2}, {0, 3}};
    const int x0 = px + c.corner[0], y0 = py + c.corner[1];
    Rgb n[9];
    for (int i = 0; i < 9; ++i) n[i] = src(x0 + i % 3 - 1, y0 + i / 3 - 1);
    Pixel out;
    out.c = c.soften > 0.0f ? Soften(n, c.soften) : n[4];
    if (!(c.flags & kCalmHistory)) return out;
    float at[2], off = 0;
    if (!Before(c, static_cast<float>(px) + 0.5f, static_cast<float>(py) + 0.5f, at, &off)) return out;
    if (!(at[0] >= 2.0f && at[1] >= 2.0f && at[0] <= c.lastSize[0] - 2.0f && at[1] <= c.lastSize[1] - 2.0f)) return out;
    const float trust = 1.0f - Sat(off - 0.5f);
    if (!(trust > 0.0f)) return out;
    // The colours round the pixel: the 3x3 and two more on each side, along and across (a thin line drawn as
    // dashes has gaps longer than a pixel).
    float lo[3], hi[3];
    for (int k = 0; k < 3; ++k) {
        float mn = 1e30f, mx = -1e30f, sum = 0, sq = 0;
        auto add = [&](float v) {
            mn = std::min(mn, v);
            mx = std::max(mx, v);
            sum += v;
            sq += v * v;
        };
        for (const Rgb& s : n) add(s.v[k]);
        for (const auto& o : kFar) add(src(x0 + o[0], y0 + o[1]).v[k]);
        const float mean = sum / 17.0f, dev = std::sqrt(std::max(sq / 17.0f - mean * mean, 0.0f)) * c.clipSigma;
        lo[k] = std::min(std::max(mn, mean - dev), out.c.v[k]);
        hi[k] = std::max(std::min(mx, mean + dev), out.c.v[k]);
    }
    // The history, Catmull-Rom in five linear taps (a plain linear filter would blur a little more every image).
    const float tx = std::floor(at[0] - 0.5f) + 0.5f, ty = std::floor(at[1] - 0.5f) + 0.5f;
    auto weights = [](float f, float w[3], float* mid) {
        const float w1 = 1.0f + f * f * (-2.5f + 1.5f * f), w2 = f * (0.5f + f * (2.0f - 1.5f * f));
        w[0] = f * (-0.5f + f * (1.0f - 0.5f * f));
        w[1] = w1 + w2;
        w[2] = f * f * (-0.5f + 0.5f * f);
        *mid = w2 / w[1];
    };
    float wx[3], wy[3], mx = 0, my = 0;
    weights(at[0] - tx, wx, &mx);
    weights(at[1] - ty, wy, &my);
    const float sx[3] = {tx - 1.0f, tx + mx, tx + 2.0f}, sy[3] = {ty - 1.0f, ty + my, ty + 2.0f};
    static constexpr int kTaps[5][2] = {{1, 0}, {0, 1}, {1, 1}, {2, 1}, {1, 2}};
    Rgb h;
    float w = 0;
    for (const auto& t : kTaps) {
        const float k = wx[t[0]] * wy[t[1]];
        const Rgb s = hist(sx[t[0]], sy[t[1]]);
        for (int i = 0; i < 3; ++i) h.v[i] += s.v[i] * k;
        w += k;
    }
    const float had = count(static_cast<int>(at[0]), static_cast<int>(at[1]));
    // A history the clamp has to move far is of something else (a thing that moved by itself): drop it.
    float old[3], miss = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const float raw = h.v[k] / w;
        old[k] = std::min(std::max(raw, lo[k]), hi[k]);
        miss = std::max(miss, std::fabs(raw - old[k]) / (hi[k] - lo[k] + 1.0f / 16.0f));
    }
    const float keep = trust * (1.0f - Sat((miss - 0.125f) * 4.0f));
    const float share = std::min(had / (had + 1.0f), c.steady) * keep;
    for (int k = 0; k < 3; ++k) out.c.v[k] += (old[k] - out.c.v[k]) * share;
    out.count = std::min(had * trust + 1.0f, kMostCount);
    return out;
}

}  // namespace rv::upscale::calm
