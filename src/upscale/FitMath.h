#pragma once

// How large an eye is drawn when an upscaler has a mode (`fsr_mode`, `dlss_mode`). The game draws at one size whatever the mode, so here
// a mode sets the size of the OUTPUT: the part each eye keeps times the mode's stretch, never more than the headset's own density. The
// headset stretches the rest. Pure (no Windows or D3D code): tests/dlss_math_selftest.cpp, stereo_upscale_math_selftest.cpp.

#include <cmath>
#include <cstdint>

#include "upscale/StereoUpscaleMath.h"
#include "upscale/UpscaleMath.h"

namespace rv::upscale {

// A kept part made `w` x `h` by taking more of the game's image around it, the angles following the pixels.
inline void GrowKept(EyePlan& p, uint32_t w, uint32_t h) {
    if (!p.srcW || !p.srcH) return;
    if (w > p.imgW) w = p.imgW;
    if (h > p.imgH) h = p.imgH;
    if (w <= p.srcW && h <= p.srcH) return;
    const Tan4 t = TanOf(p.fov);
    const double tx = (t.r - t.l) / p.srcW, ty = (t.u - t.d) / p.srcH;  // tangent per pixel
    if (w > p.srcW) {
        const uint32_t more = w - p.srcW, room = p.imgW - (p.srcX + p.srcW);
        const uint32_t right = more < room ? more : room, left = more - right;
        p.fov.angleLeft = static_cast<float>(std::atan(t.l - left * tx));
        p.fov.angleRight = static_cast<float>(std::atan(t.r + right * tx));
        p.srcX -= left;
        p.srcW = w;
    }
    if (h > p.srcH) {
        const uint32_t more = h - p.srcH, room = p.imgH - (p.srcY + p.srcH);
        const uint32_t down = more < room ? more : room, up = more - down;
        p.fov.angleUp = static_cast<float>(std::atan(t.u + up * ty));
        p.fov.angleDown = static_cast<float>(std::atan(t.d - down * ty));
        p.srcY -= up;
        p.srcH = h;
    }
}

// The shape of the picture: the render's sides against the output's, within a percent (DLSS's guide 3.2.2.1). FitStretch keeps it far closer.
inline bool SameAspect(Size render, Size out) {
    if (!render.w || !render.h || !out.w || !out.h) return false;
    const double a = static_cast<double>(render.w) * out.h, b = static_cast<double>(render.h) * out.w;
    return std::fabs(a - b) <= 0.01 * (a > b ? a : b);
}

// How much larger the headset wants the kept part, on the denser of its two sides. 0: the plans are not usable.
inline double WantedStretch(const EyePlan p[2]) {
    if (!p[0].ok || !p[1].ok || !p[0].srcW || !p[0].srcH || !p[1].srcW || !p[1].srcH) return 0.0;
    const uint32_t w = p[0].srcW > p[1].srcW ? p[0].srcW : p[1].srcW, h = p[0].srcH > p[1].srcH ? p[0].srcH : p[1].srcH;
    const double sx = static_cast<double>(p[0].outW) / w, sy = static_cast<double>(p[0].outH) / h;
    return sx > sy ? sx : sy;
}

// Both eyes' plans at most `limit` times their kept part each way (1: exactly it), after UnifyOut and in place of HoldOut (`have`: the size
// the swapchains have now). The two kept parts become the same size (they differ by a pixel), so one render size serves both eyes.
inline void FitStretch(double limit, uint32_t haveW, uint32_t haveH, EyePlan p[2]) {
    const double most = WantedStretch(p);
    if (!(most > 0) || !(limit >= 1.0)) return;
    const uint32_t w = p[0].srcW > p[1].srcW ? p[0].srcW : p[1].srcW;
    const uint32_t h = p[0].srcH > p[1].srcH ? p[0].srcH : p[1].srcH;
    for (int e = 0; e < 2; ++e) GrowKept(p[e], w, h);
    if (limit == 1.0) {
        // The swapchains' size held through a pixel's wobble, the render following it (HoldOut's rule).
        const bool hold = CloseSize(haveW, w) && CloseSize(haveH, h) && haveW >= w && haveH >= h && haveW <= p[0].imgW &&
                          haveH <= p[0].imgH && haveW <= p[1].imgW && haveH <= p[1].imgH;
        for (int e = 0; e < 2; ++e) {
            if (hold) GrowKept(p[e], haveW, haveH);
            p[e].outW = p[e].srcW;
            p[e].outH = p[e].srcH;
        }
        return;
    }
    // Both sides of the RENDER by the same factor: the output must have its shape. The headset's own density is not the same both ways (a
    // Quest 3: 1.513 across, 1.501 up-down), so its size times one factor was 0.9 % off the render's shape, and DLSS's inputs were refused
    // (dlss::LookAtInputs). The layer is told the angles, so nothing looks stretched.
    const double by = (most < limit ? most : limit) + 1e-7;
    const uint32_t ow = static_cast<uint32_t>(w * by), oh = static_cast<uint32_t>(h * by);
    for (int e = 0; e < 2; ++e) {
        p[e].outW = ow < w ? w : ow;
        p[e].outH = oh < h ? h : oh;
    }
    // Held through a wobble, as HoldOut, but not at a stretch beyond the mode's, nor in another shape.
    if (haveW <= w * limit && haveH <= h * limit && SameAspect({w, h}, {haveW, haveH})) HoldOut(haveW, haveH, p);
}

// FSR's modes: AMD's ratios (UpscaleMath.h Ratio). `auto`: the headset's own size, however far that is.
inline double Stretch(FsrMode m) {
    switch (m) {
        case FsrMode::Auto: return 0.0;
        case FsrMode::Native: return 1.0;
        case FsrMode::Quality: return 1.5;
        case FsrMode::Balanced: return 1.7;
        case FsrMode::Performance: return 2.0;
    }
    return 0.0;
}
// The mode a stretch is, by its name (for the log: what `auto` came to).
inline FsrMode NearestFsr(double stretch) {
    constexpr double kSlack = 1.02;
    for (FsrMode m : {FsrMode::Native, FsrMode::Quality, FsrMode::Balanced})
        if (stretch <= Stretch(m) * kSlack) return m;
    return FsrMode::Performance;
}

}  // namespace rv::upscale
