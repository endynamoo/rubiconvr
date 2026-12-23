#pragma once

// The temporal pass's shader (HLSL, compiled at run time as upscale/CalmShaders.h's): for each pixel of an eye's kept
// part, its motion vector against that eye's own last image, the mask of what has none that fits, and its depth, kept
// for the next image and handed to the upscaler. Written new for Rubicon Eyes. What each step is for, and the same
// steps in C++ (Pixel): upscale/TemporalMath.h; keep the two alike (tests/temporal_pass_selftest.cpp compares them).

namespace rv::upscale {

inline constexpr const char kTemporalHlsl[] = R"HLSL(
cbuffer Temporal : register(b0) {
    float4 world[3];
    float4 body[3];
    float2 jitter; float2 lastJitter;
    float2 depthNow; float2 depthLast;
    int2 corner; int2 size;
    float2 lastSize; float2 toNow;
    float bodyW; uint flags; float2 pad;
};
Texture2D<float> depth : register(t0);
Texture2D<float> lastDepth : register(t1);
Texture2D<float4> src : register(t2);
Texture2D<float4> last : register(t3);
RWTexture2D<float2> outMv : register(u0);
RWTexture2D<float> outMask : register(u1);
RWTexture2D<float> outDepth : register(u2);

static const uint kHistory = 1, kBody = 2, kMask = 4;
static const float kDepthTol = 0.03, kFromRatio = 0.45, kToRatio = 0.85, kFromDiff = 0.02, kToDiff = 0.06, kNoDepthMatch = 0.35;

struct Patch { float3 mean, lo, hi; };

Patch PatchOf(Texture2D<float4> t, int2 p, int2 most) {
    Patch o;
    o.mean = 0; o.lo = 1e30; o.hi = -1e30;
    [unroll] for (int j = -1; j <= 1; ++j)
        [unroll] for (int i = -1; i <= 1; ++i) {
            float3 c = t.Load(int3(clamp(p + int2(i, j), int2(0, 0), most), 0)).rgb;
            o.mean += c / 9.0;
            o.lo = min(o.lo, c);
            o.hi = max(o.hi, c);
        }
    return o;
}

float Most(float3 v) { return max(v.x, max(v.y, v.z)); }

// x: the averages' difference over the contrast, y: the difference.
float2 Unlike(Patch a, Patch b) {
    float d = Most(abs(a.mean - b.mean));
    float range = Most(max(a.hi, b.hi) - min(a.lo, b.lo));
    return float2(d / max(range, 1.0 / 64.0), d);
}

bool Before(float4 r[3], float4 u, out float2 at, out float lastW) {
    float3 q = float3(dot(r[0], u), dot(r[1], u), dot(r[2], u));
    bool ok = q.z > 1e-4;
    float z = ok ? q.z : 1.0;
    at = q.xy / z;
    lastW = u.w / z;
    return ok;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float d = depth.Load(int3(p + corner, 0));
    outDepth[p] = d;
    float2 mv = 0;
    float mask = 0;
    [branch] if (flags & kHistory) {
        float w = max((d - depthNow.x) * depthNow.y, 0.0);
        float2 at0 = float2(p) + 0.5 - jitter;
        float4 u = float4(at0, 1.0, w);
        bool tryBody = (flags & kBody) && w > bodyW;
        bool look = tryBody || (flags & kMask);
        Patch now = (Patch)0;
        [branch] if (look) now = PatchOf(src, p, size - 1);
        float best = 1e30;
        float2 bestSaw = 0;
        bool seen = false;
        int ways = tryBody ? 2 : 1;
        [loop] for (int way = 0; way < ways; ++way) {
            float2 at;
            float lastW;
            bool ok;
            [branch] if (way) ok = Before(body, u, at, lastW);
            else ok = Before(world, u, at, lastW);
            if (!ok) continue;
            float cost = 2.0;
            float2 saw = 0;
            float2 s = at + lastJitter;
            [branch] if (look && all(s >= 0.0) && all(s < lastSize)) {
                int2 ip = int2(s), most = int2(lastSize) - 1;
                saw = Unlike(now, PatchOf(last, ip, most));
                float off = 1e30;
                [unroll] for (int j = -1; j <= 1; ++j)
                    [unroll] for (int i = -1; i <= 1; ++i)
                        off = min(off, abs((lastDepth.Load(int3(clamp(ip + int2(i, j), int2(0, 0), most), 0)) - depthLast.x) * depthLast.y - lastW));
                cost = saw.x * saturate(saw.y / kToDiff) + (off > kDepthTol * lastW ? kNoDepthMatch : 0.0);
            }
            if (seen && cost > best) continue;
            seen = true;
            best = cost;
            bestSaw = saw;
            mv = at * toNow - at0;
        }
        if (flags & kMask)
            mask = saturate((bestSaw.x - kFromRatio) / (kToRatio - kFromRatio)) * saturate((bestSaw.y - kFromDiff) / (kToDiff - kFromDiff));
    }
    outMv[p] = mv;
    outMask[p] = mask;
}
)HLSL";

}  // namespace rv::upscale
