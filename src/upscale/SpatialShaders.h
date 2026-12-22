#pragma once

// The spatial upscaler's shaders (HLSL, compiled at run time by the system's d3dcompiler_47.dll:
// upscale/SpatialPass.h). Three full-screen pixel passes:
// - EASU: edge-adaptive upscaling of the kept part of the game's image to the eye's output size;
// - RCAS: robust contrast-adaptive sharpening of EASU's output;
// - COPY: an image as it is (after FSR, which sharpens itself).
// Each writes one render target: our intermediate texture or the headset's swapchain image. Through an
// _SRGB view the value is decoded first (kPassSrgbOut), so the stored bytes are the image's own encoding.
//
// The algorithms are AMD's FidelityFX Super Resolution 1 (EASU and RCAS; FidelityFX SDK, MIT, Copyright (c)
// 2021-2024 Advanced Micro Devices, Inc.; THIRD_PARTY_NOTICES.md), written again here in plain HLSL from
// their published description: EASU's 12 taps around the sample point, its direction and edge length from
// the four nearest pixels' luma gradients (weighted bilinearly), the kernel rotated along the edge,
// stretched across it, its window narrowed on strong edges (lobe 0.5 to 0.21), the Lanczos-2-like weight
// (25/16 (2/5 x^2 - 1)^2 - 9/16) (lob x^2 - 1)^2, and the result clamped to the four nearest pixels (no
// ringing); RCAS's 5-tap cross, the lobe limited so no channel leaves 0..1, -(1/4 - 1/16) at most,
// times 2^-stops, halved on lone noisy pixels. All float32; luma as FSR 1's (R/2 + G + B/2).
// Pure data: the self-test (tests/spatial_pass_selftest.cpp) compiles and runs it on WARP.

namespace rv::upscale {

inline constexpr const char kSpatialHlsl[] = R"HLSL(
cbuffer Spatial : register(b0) {
    float2 srcScale;   // source pixels per output pixel
    float2 srcOrigin;  // the kept part's corner in the source
    int2 srcMax;       // the source's last pixel
    int2 outMax;       // the output's last pixel
    float sharp;       // RCAS: 2^-stops
    uint flags;        // 1: the target is an _SRGB view
    float calm;        // RCAS: how much less a strong edge is sharpened (0: not at all less)
};
Texture2D<float4> src : register(t0);

static const float kRcasLimit = 0.25 - 1.0 / 16.0;

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 SrcTap(int2 p) { return src.Load(int3(clamp(p, int2(0, 0), srcMax), 0)).rgb; }
float3 OutTap(int2 p) { return src.Load(int3(clamp(p, int2(0, 0), outMax), 0)).rgb; }
float Luma2(float3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }

float3 SrgbToLinear(float3 c) {
    c = saturate(c);
    float3 lo = c / 12.92;
    float3 hi = pow((c + 0.055) / 1.055, 2.4);
    return float3(c.r <= 0.04045 ? lo.r : hi.r, c.g <= 0.04045 ? lo.g : hi.g, c.b <= 0.04045 ? lo.b : hi.b);
}

float4 Finish(float3 c) {
    if (flags & 1u) c = SrgbToLinear(c);
    return float4(c, 1.0);
}

// One of the four nearest pixels' contribution to the edge's direction and length: its cross of lumas
// (a above, b left, c itself, d right, e below), weighted by its bilinear weight w.
void EasuEdge(inout float2 dir, inout float len, float w, float a, float b, float c, float d, float e) {
    float lenX = max(abs(d - c), abs(c - b));
    lenX = lenX > 0.0 ? 1.0 / lenX : 0.0;
    float dirX = d - b;
    dir.x += dirX * w;
    lenX = saturate(abs(dirX) * lenX);
    len += lenX * lenX * w;
    float lenY = max(abs(e - c), abs(c - a));
    lenY = lenY > 0.0 ? 1.0 / lenY : 0.0;
    float dirY = e - a;
    dir.y += dirY * w;
    lenY = saturate(abs(dirY) * lenY);
    len += lenY * lenY * w;
}

void EasuTap(inout float3 sum, inout float wsum, float2 off, float2 dir, float2 len2, float lob, float clp, float3 c) {
    float2 v = float2(off.x * dir.x + off.y * dir.y, off.y * dir.x - off.x * dir.y) * len2;
    float d2 = min(dot(v, v), clp);
    float wB = 0.4 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = 1.5625 * wB - 0.5625;
    float w = wB * wA;
    sum += c * w;
    wsum += w;
}

float4 EasuPS(float4 pos : SV_Position) : SV_Target {
    float2 pp = pos.xy * srcScale + srcOrigin - 0.5;
    float2 fp = floor(pp);
    pp -= fp;
    int2 p = int2(fp);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    float3 b = SrcTap(p + int2(0, -1)), c = SrcTap(p + int2(1, -1));
    float3 e = SrcTap(p + int2(-1, 0)), f = SrcTap(p), g = SrcTap(p + int2(1, 0)), h = SrcTap(p + int2(2, 0));
    float3 i = SrcTap(p + int2(-1, 1)), j = SrcTap(p + int2(0, 1)), k = SrcTap(p + int2(1, 1)), l = SrcTap(p + int2(2, 1));
    float3 n = SrcTap(p + int2(0, 2)), o = SrcTap(p + int2(1, 2));
    float bL = Luma2(b), cL = Luma2(c), eL = Luma2(e), fL = Luma2(f), gL = Luma2(g), hL = Luma2(h);
    float iL = Luma2(i), jL = Luma2(j), kL = Luma2(k), lL = Luma2(l), nL = Luma2(n), oL = Luma2(o);

    float2 dir = float2(0.0, 0.0);
    float len = 0.0;
    EasuEdge(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
    EasuEdge(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    EasuEdge(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
    EasuEdge(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);

    float dirR = dot(dir, dir);
    bool flat = dirR < (1.0 / 32768.0);
    dir = flat ? float2(1.0, 0.0) : dir * rsqrt(dirR);
    len = len * 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;

    float3 sum = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    EasuTap(sum, wsum, float2(0.0, -1.0) - pp, dir, len2, lob, clp, b);
    EasuTap(sum, wsum, float2(1.0, -1.0) - pp, dir, len2, lob, clp, c);
    EasuTap(sum, wsum, float2(-1.0, 1.0) - pp, dir, len2, lob, clp, i);
    EasuTap(sum, wsum, float2(0.0, 1.0) - pp, dir, len2, lob, clp, j);
    EasuTap(sum, wsum, float2(0.0, 0.0) - pp, dir, len2, lob, clp, f);
    EasuTap(sum, wsum, float2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);
    EasuTap(sum, wsum, float2(1.0, 1.0) - pp, dir, len2, lob, clp, k);
    EasuTap(sum, wsum, float2(2.0, 1.0) - pp, dir, len2, lob, clp, l);
    EasuTap(sum, wsum, float2(2.0, 0.0) - pp, dir, len2, lob, clp, h);
    EasuTap(sum, wsum, float2(1.0, 0.0) - pp, dir, len2, lob, clp, g);
    EasuTap(sum, wsum, float2(1.0, 2.0) - pp, dir, len2, lob, clp, o);
    EasuTap(sum, wsum, float2(0.0, 2.0) - pp, dir, len2, lob, clp, n);

    float3 lo = min(min(f, g), min(j, k));
    float3 hi = max(max(f, g), max(j, k));
    float3 pix = wsum > 0.0 ? sum / wsum : f;
    return Finish(min(hi, max(lo, pix)));
}

float4 RcasPS(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    //    b
    //  d e f
    //    h
    float3 b = OutTap(p + int2(0, -1));
    float3 d = OutTap(p + int2(-1, 0));
    float3 e = OutTap(p);
    float3 f = OutTap(p + int2(1, 0));
    float3 h = OutTap(p + int2(0, 1));
    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));
    // The most negative lobe that keeps each channel at or above 0, and at or below 1.
    float3 hitMin = min(mn4, e) / max(4.0 * mx4, 1.0 / 65536.0);
    float3 hitMax = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, -1.0 / 65536.0);
    float3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-kRcasLimit, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * sharp;
    // A lone pixel unlike all four neighbours (noise) is sharpened up to half as much.
    float bL = Luma2(b), dL = Luma2(d), eL = Luma2(e), fL = Luma2(f), hL = Luma2(h);
    float nz = 0.25 * (bL + dL + fL + hL) - eL;
    float range = max(max(max(bL, dL), max(eL, fL)), hL) - min(min(min(bL, dL), min(eL, fL)), hL);
    nz = saturate(abs(nz) / max(range, 1.0 / 65536.0));
    lobe *= 1.0 - 0.5 * nz;
    if (calm > 0.0) {  // `calm` (ours, not FSR 1's): thin bright lines shimmer the more the harder they are sharpened
        float3 across = max(mx4, e) - min(mn4, e);
        lobe *= 1.0 - calm * saturate(2.0 * max(across.r, max(across.g, across.b)));
    }
    float3 c = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    return Finish(c);
}

float4 CopyPS(float4 pos : SV_Position) : SV_Target {
    return Finish(OutTap(int2(pos.xy)));
}
)HLSL";

}  // namespace rv::upscale
