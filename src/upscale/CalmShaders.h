#pragma once

// The calm pass's shader (HLSL, compiled at run time as upscale/SpatialShaders.h's): the kept part of the game's
// image, its thin lines softened (`soften`) and mixed with this eye's last result (`steady`), into a half-float
// texture EASU then reads. Written new for Rubicon Eyes. What each step is for, and the same steps in C++
// (CalmPixel): upscale/CalmMath.h; keep the two alike (tests/calm_pass_selftest.cpp compares them on WARP).
// The Catmull-Rom filter in five linear taps and the clamp by mean and deviation are well-known published
// techniques of temporal antialiasing (Jimenez, SIGGRAPH 2016; Salvi, GDC 2016), written from their description.

namespace rv::upscale {

inline constexpr const char kCalmHlsl[] = R"HLSL(
cbuffer Calm : register(b0) {
    float3 hx; float steady;
    float3 hy; float soften;
    float3 hw; float clipSigma;
    float2 shift; float2 centre;
    float shiftZ; uint flags; float2 lastSize;
    int2 corner; int2 srcMax;
    float2 histInv; float2 pad;
};
Texture2D<float4> src : register(t0);
Texture2D<float4> last : register(t1);
SamplerState lin : register(s0);

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 Tap(int2 p) { return src.Load(int3(clamp(p, int2(0, 0), srcMax), 0)).rgb; }
float Luma(float3 c) { return c.r * 0.25 + c.g * 0.5 + c.b * 0.25; }

float Ridge(float c, float a, float b) { return max(c - max(a, b), min(a, b) - c); }

float3 Soften(float3 n[9]) {
    float l[9];
    float lo = 1e30, hi = -1e30;
    [unroll] for (int i = 0; i < 9; ++i) {
        l[i] = Luma(n[i]);
        lo = min(lo, l[i]);
        hi = max(hi, l[i]);
    }
    float ridge = max(0.0, max(max(Ridge(l[4], l[3], l[5]), Ridge(l[4], l[1], l[7])),
                               max(Ridge(l[4], l[0], l[8]), Ridge(l[4], l[2], l[6]))));
    float t = soften * saturate(ridge / max(hi - lo, 1.0 / 64.0));
    float3 blur = (n[0] + n[2] + n[6] + n[8] + 2.0 * (n[1] + n[3] + n[5] + n[7]) + 4.0 * n[4]) / 16.0;
    return n[4] + (blur - n[4]) * t;
}

void Weights(float2 f, out float2 w0, out float2 w12, out float2 w3, out float2 mid) {
    float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    w12 = w1 + w2;
    w3 = f * f * (-0.5 + 0.5 * f);
    mid = w2 / w12;
}

float3 Last(float2 at) { return last.SampleLevel(lin, at * histInv, 0).rgb; }

float4 CalmPS(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy) + corner;
    float3 n[9];
    [unroll] for (int i = 0; i < 9; ++i) n[i] = Tap(p + int2(i % 3 - 1, i / 3 - 1));
    float3 c = n[4];
    if (soften > 0.0) c = Soften(n);
    if (!(flags & 1u)) return float4(c, 1.0);
    float3 here = float3(pos.xy, 1.0);
    float depth = dot(hw, here);
    if (!(depth > 1e-4)) return float4(c, 1.0);
    float2 at = float2(dot(hx, here), dot(hy, here)) / depth;
    if (!(all(at >= 2.0) && all(at <= lastSize - 2.0))) return float4(c, 1.0);
    float trust = 1.0 - saturate(length(shift - (at - centre) * shiftZ) - 0.5);
    if (!(trust > 0.0)) return float4(c, 1.0);

    float3 mn = n[0], mx = n[0], sum = n[0], sq = n[0] * n[0];
    [unroll] for (int j = 1; j < 9; ++j) {
        mn = min(mn, n[j]);
        mx = max(mx, n[j]);
        sum += n[j];
        sq += n[j] * n[j];
    }
    static const int2 kFar[8] = {int2(-2, 0), int2(-3, 0), int2(2, 0), int2(3, 0),
                                 int2(0, -2), int2(0, -3), int2(0, 2), int2(0, 3)};
    [unroll] for (int k = 0; k < 8; ++k) {
        float3 s = Tap(p + kFar[k]);
        mn = min(mn, s);
        mx = max(mx, s);
        sum += s;
        sq += s * s;
    }
    float3 mean = sum / 17.0;
    float3 dev = sqrt(max(sq / 17.0 - mean * mean, 0.0)) * clipSigma;
    float3 lo = min(max(mn, mean - dev), c);
    float3 hi = max(min(mx, mean + dev), c);

    float2 t1 = floor(at - 0.5) + 0.5;
    float2 w0, w12, w3, mid;
    Weights(at - t1, w0, w12, w3, mid);
    float2 s0 = t1 - 1.0, s12 = t1 + mid, s3 = t1 + 2.0;
    float a = w12.x * w0.y, b = w0.x * w12.y, d = w12.x * w12.y, e = w3.x * w12.y, f = w12.x * w3.y;
    float3 h = Last(float2(s12.x, s0.y)) * a + Last(float2(s0.x, s12.y)) * b + Last(s12) * d +
               Last(float2(s3.x, s12.y)) * e + Last(float2(s12.x, s3.y)) * f;
    float3 raw = h / (a + b + d + e + f);
    h = clamp(raw, lo, hi);
    // What the clamp has to move far is of something else (a thing that moved by itself): dropped.
    float3 far3 = abs(raw - h) / (hi - lo + 1.0 / 16.0);
    float miss = max(far3.x, max(far3.y, far3.z));
    float keep = trust * (1.0 - saturate((miss - 0.125) * 4.0));
    float had = last.Load(int3(int2(at), 0)).a;
    float share = min(had / (had + 1.0), steady) * keep;
    return float4(c + (h - c) * share, min(had * trust + 1.0, 64.0));
}
)HLSL";

}  // namespace rv::upscale
