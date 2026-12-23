#pragma once

// The edges pass's own part of its shaders (HLSL, compiled at run time as upscale/SpatialShaders.h's): what stands before and after the SMAA
// reference (third_party/smaa/SMAA.hlsl, unchanged; the build puts it into the program as bytes, smaa_hlsl.h).
// - Before it: the settings as root constants, how its textures are read (SMAA_CUSTOM_SL is the reference's own way to ask for that).
//   The eye's image is read by whole pixels, at the work area's corner in it, so the pixels beyond the kept part are the real ones. A
//   half-float image is linear and may pass 1: the edges are looked for in its square root, cut at 1.
// - After it: one entry point per pass. Edge detection by colour, not by luma: the test arena's blue lines have little luma. The blending is
//   the reference's (SMAANeighborhoodBlendingPS), written again: it wants an _SRGB view to mix light and not code values, which the game's
//   10-bit and typed 8-bit images do not have. So the two pixels it mixes are read as they are, decoded, mixed and encoded. A pixel
//   without a weight goes through as it was read.

namespace rv::upscale {

inline constexpr const char kEdgesBefore[] = R"HLSL(
cbuffer Edges : register(b0) {
    float4 edgeMetrics;    // 1 / the work textures' size, their size
    int2 edgeCorner;       // the work area's corner in the eye's image
    int2 edgeLast;         // the image's last pixel
    float edgeThreshold;   // a step between two pixels below this is no edge
    float edgeSteps;       // how far an edge is followed, in steps of two pixels
    uint edgeFlags;        // 1: a linear (half-float) image
    float edgePad;
};
Texture2D<float4> eyeImage : register(t0);
Texture2D<float4> edgesTex : register(t1);
Texture2D<float4> weightsTex : register(t2);
Texture2D<float4> areaTex : register(t3);
Texture2D<float4> searchTex : register(t4);
SamplerState edgeLinear : register(s0);

float4 EyeAt(int2 p) { return eyeImage.Load(int3(clamp(p + edgeCorner, int2(0, 0), edgeLast), 0)); }
float4 EyeSeen(float2 uv) {
    float4 c = EyeAt(int2(floor(uv * edgeMetrics.zw)));
    if (edgeFlags & 1u) c.rgb = sqrt(saturate(c.rgb));
    return c;
}

#define SMAA_CUSTOM_SL
#define SMAA_RT_METRICS edgeMetrics
#define SMAA_THRESHOLD edgeThreshold
#define SMAA_MAX_SEARCH_STEPS edgeSteps
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
#define SMAATexture2D(tex) Texture2D<float4> tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(edgeLinear, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(edgeLinear, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(edgeLinear, coord, 0, offset)
#define SMAASample(tex, coord) tex.SampleLevel(edgeLinear, coord, 0)
#define SMAASamplePoint(tex, coord) EyeSeen(coord)
#define SMAASampleOffset(tex, coord, offset) tex.SampleLevel(edgeLinear, coord, 0, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
)HLSL";

inline constexpr const char kEdgesAfter[] = R"HLSL(
float4 EdgesVS(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 FindPS(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * edgeMetrics.xy;
    float4 offset[3];
    SMAAEdgeDetectionVS(uv, offset);
    return float4(SMAAColorEdgeDetectionPS(uv, offset, eyeImage), 0.0, 0.0);
}

float4 WeighPS(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy * edgeMetrics.xy, pixel;
    float4 offset[3];
    SMAABlendingWeightCalculationVS(uv, pixel, offset);
    return SMAABlendingWeightCalculationPS(uv, pixel, offset, edgesTex, areaTex, searchTex, float4(0.0, 0.0, 0.0, 0.0));
}

float3 ToLight(float3 c) {
    if (edgeFlags & 1u) return c;
    float3 lo = c / 12.92, hi = pow((max(c, 0.0) + 0.055) / 1.055, 2.4);
    return float3(c.r <= 0.04045 ? lo.r : hi.r, c.g <= 0.04045 ? lo.g : hi.g, c.b <= 0.04045 ? lo.b : hi.b);
}
float3 FromLight(float3 c) {
    if (edgeFlags & 1u) return c;
    float3 lo = c * 12.92, hi = 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? lo.r : hi.r, c.g <= 0.0031308 ? lo.g : hi.g, c.b <= 0.0031308 ? lo.b : hi.b);
}

float4 BlendPS(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    float3 here = EyeAt(p).rgb;
    // How far this pixel's colour is taken from its neighbour to the right, below, to the left and above.
    float right = weightsTex.Load(int3(p + int2(1, 0), 0)).a;
    float below = weightsTex.Load(int3(p + int2(0, 1), 0)).g;
    float2 own = weightsTex.Load(int3(p, 0)).xz;
    float left = own.y, above = own.x;
    [branch]
    if (right + below + left + above < 1e-5) return float4(here, 1.0);
    bool across = max(right, left) > max(below, above);
    float2 share = across ? float2(right, left) : float2(below, above);
    int2 next = across ? int2(1, 0) : int2(0, 1);
    float2 weight = share / (share.x + share.y);
    float3 c = ToLight(here);
    float3 mixed = weight.x * lerp(c, ToLight(EyeAt(p + next).rgb), share.x) + weight.y * lerp(c, ToLight(EyeAt(p - next).rgb), share.y);
    return float4(FromLight(mixed), 1.0);
}
)HLSL";

}  // namespace rv::upscale
