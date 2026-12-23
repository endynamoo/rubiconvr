#pragma once

// Smooth edges (docs/UPSCALE.md "Smooth edges"), the pure parts: which part of an eye's image the pass (upscale/EdgesPass.h) works on, and
// its constants. No Windows or D3D code: tests/stereo_upscale_math_selftest.cpp.
//
// The kept part alone would show a seam: an edge that crosses its border is followed along its whole length to know how to blend it, and
// would seem to end there. So the pass works on the kept part and a border of real pixels round it, as wide as it ever follows an edge, and
// what comes next reads the kept part out of the result. Where the kept part ends with the image there is nothing beyond, as before.

#include <algorithm>
#include <cstdint>

#include "upscale/StereoUpscaleMath.h"

namespace rv::upscale {

inline constexpr int kEdgeSteps = 16;                          // SMAA's "high": 16 steps of two pixels each way
inline constexpr uint32_t kEdgeBorder = kEdgeSteps * 2 + 8;     // ... and what it reads at an edge's end

// The work area, in the image's pixels.
struct EdgeArea {
    uint32_t x = 0, y = 0, w = 0, h = 0;
};

inline EdgeArea EdgeAreaOf(const EyePlan& p) {
    EdgeArea a;
    a.x = p.srcX > kEdgeBorder ? p.srcX - kEdgeBorder : 0;
    a.y = p.srcY > kEdgeBorder ? p.srcY - kEdgeBorder : 0;
    a.w = std::min(p.srcX + p.srcW + kEdgeBorder, p.imgW) - a.x;
    a.h = std::min(p.srcY + p.srcH + kEdgeBorder, p.imgH) - a.y;
    return a;
}

// The plan with the work area as the whole image: for what reads the result, whose first pixel is the area's corner.
inline EyePlan OnArea(EyePlan p, const EdgeArea& a) {
    p.srcX -= a.x;
    p.srcY -= a.y;
    p.imgW = a.w;
    p.imgH = a.h;
    return p;
}

inline constexpr uint32_t kEdgesLinear = 1u << 0;  // a half-float image: linear light

// Twelve root constants, in the order of the shaders' cbuffer (upscale/EdgesShaders.h).
struct EdgesConstants {
    float metrics[4] = {1, 1, 1, 1};  // 1 / the work textures' size, their size
    int32_t corner[2] = {0, 0};
    int32_t last[2] = {0, 0};  // the image's last pixel
    float threshold = 0;
    float steps = kEdgeSteps;
    uint32_t flags = 0;
    float pad = 0;
};
static_assert(sizeof(EdgesConstants) == 48, "three rows of four root constants");
inline constexpr uint32_t kEdgesConstantCount = sizeof(EdgesConstants) / 4;

inline EdgesConstants MakeEdges(const EyePlan& p, const EdgeArea& a, float threshold, bool floatImage, uint32_t texW, uint32_t texH) {
    EdgesConstants c;
    if (texW && texH) {
        c.metrics[0] = 1.0f / static_cast<float>(texW);
        c.metrics[1] = 1.0f / static_cast<float>(texH);
        c.metrics[2] = static_cast<float>(texW);
        c.metrics[3] = static_cast<float>(texH);
    }
    c.corner[0] = static_cast<int32_t>(a.x);
    c.corner[1] = static_cast<int32_t>(a.y);
    c.last[0] = p.imgW ? static_cast<int32_t>(p.imgW) - 1 : 0;
    c.last[1] = p.imgH ? static_cast<int32_t>(p.imgH) - 1 : 0;
    c.threshold = threshold;
    c.flags = floatImage ? kEdgesLinear : 0u;
    return c;
}

}  // namespace rv::upscale
