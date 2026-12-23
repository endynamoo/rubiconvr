#pragma once

// The spectator view's shader (spectator/SpectatorPass.h), compiled by Windows' own d3dcompiler_47.dll. One triangle over the window's
// picture; the numbers are SpectatorMath.h's Constants, row by row. Pure data: spectator_pass_selftest runs it on WARP.
//
// - The picture is read with a Catmull-Rom filter of 4 x 4 pixels, in display code (at its own size the pixels come out as they are).
// - The screen, the display and the reticle: four rays a pixel, a quarter of a pixel from its middle, each a bilinear tap. That is the
//   filter of ui/UiConvert.cpp, which draws the same image for the headset, and it smooths the screen's own edge.
// - The marks are small and their texture is finer than the window: sixteen rays.
// - The display's light and what shines through it: UiMath.h ToLayer. Which part goes on which layer: ReticleSplit.h HeadShare.

namespace rv::spectator {

inline constexpr const char kSpectatorHlsl[] = R"HLSL(
struct Surface { float4 row[3]; float kind; float radius2; float perAngle; float perHeight; };
cbuffer C : register(b0) {
    float4 outAt;      // the tangents at the upper left corner, a pixel's; the base: 0 black, 1 the picture, 2 the screen
    float4 rect;
    float4 pic[3];
    float4 cover;
    float4 lastPx;     // the texture's last pixel; its pixels in one of the window's; linear light
    Surface screenAt, hudAt, reticleAt, markAt[4];
    float4 cell[4];
    float4 flags;      // the display is there, cut, marks, its alpha is what shines through
    float4 region, messages, hints, hide;
    float4 markMask;   // u, v, radius, aspect
    float4 soft;
};
Texture2D<float4> image : register(t0);
Texture2D<float4> hud : register(t1);
Texture2D<float4> atlas : register(t2);
SamplerState linearClamp : register(s0);

float4 WindowVS(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}

float3 Lin(float3 c) {
    c = saturate(c);
    float3 lo = c / 12.92, hi = pow((c + 0.055) / 1.055, 2.4);
    return float3(c.r <= 0.04045 ? lo.r : hi.r, c.g <= 0.04045 ? lo.g : hi.g, c.b <= 0.04045 ? lo.b : hi.b);
}
float3 Code(float3 c) {
    c = saturate(c);
    float3 lo = c * 12.92, hi = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? lo.r : hi.r, c.g <= 0.0031308 ? lo.g : hi.g, c.b <= 0.0031308 ? lo.b : hi.b);
}
float3 Light(float3 c) { return lastPx.w > 0.5 ? max(c, 0) : Lin(c); }

float3 RayAt(float2 px) { return float3(outAt.x + px.x * outAt.z, outAt.y - px.y * outAt.z, 1); }

// Where a ray meets a layer, 0 to 1 from its left and its top; far outside: nowhere.
float2 On(Surface s, float3 ray) {
    const float2 nowhere = float2(-9, -9);
    float3 d = float3(dot(s.row[0].xyz, ray), dot(s.row[1].xyz, ray), dot(s.row[2].xyz, ray));
    if (s.kind < 1.5) return s.kind < 0.5 || d.z <= 1e-6 ? nowhere : d.xy / d.z;
    float3 o = float3(s.row[0].w, s.row[1].w, s.row[2].w);
    // The far crossing: the cylinder is seen from inside.
    float a = dot(d.xz, d.xz), b = dot(o.xz, d.xz), c = dot(o.xz, o.xz) - s.radius2, q = b * b - a * c;
    if (a < 1e-9 || q < 0) return nowhere;
    float t = (sqrt(q) - b) / a;
    if (t <= 0) return nowhere;
    float3 at = o + d * t;
    return float2(atan2(at.x, -at.z) * s.perAngle + 0.5, 0.5 - at.y * s.perHeight);
}
bool Within(float2 p) { return all(p >= 0) && all(p <= 1); }

float4 Weights(float t) {
    float t2 = t * t, t3 = t2 * t;
    return float4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1, -1.5 * t3 + 2 * t2 + 0.5 * t, 0.5 * t3 - 0.5 * t2);
}
float3 Picture(float2 at) {
    float2 p = at - 0.5, f = floor(p);
    float4 wx = Weights(p.x - f.x), wy = Weights(p.y - f.y);
    int2 most = int2(lastPx.xy), i = int2(f);
    float3 sum = 0;
    [unroll] for (int y = 0; y < 4; ++y) {
        float3 row = 0;
        [unroll] for (int x = 0; x < 4; ++x) row += wx[x] * image.Load(int3(clamp(i + int2(x - 1, y - 1), int2(0, 0), most), 0)).rgb;
        sum += wy[y] * row;
    }
    return sum;
}

float Ramp(float inside) { return saturate(inside / (2 * soft.x) + 0.5); }
float Inside(float4 r, float2 p) {
    float2 a = min(p - r.xy, r.zw - p);
    return min(a.x * markMask.w, a.y);
}
float HeadShare(float2 p) {
    float w = Ramp(Inside(region, p)) * (1 - Ramp(Inside(messages, p))) * (1 - Ramp(Inside(hints, p)));
    if (markMask.z > 0) w = max(w, Ramp(markMask.z - length((p - markMask.xy) * float2(markMask.w, 1))));
    return w;
}

static const float2 kTap[4] = {float2(-0.25, -0.25), float2(0.25, -0.25), float2(-0.25, 0.25), float2(0.25, 0.25)};

// The display's light on one of its layers: premultiplied, linear.
float4 Display(Surface s, float2 px, float part) {  // part: 0 all of it, 1 the reticle's layer, 2 the rest
    float2 mid = On(s, RayAt(px));
    if (any(mid < -0.02) || any(mid > 1.02)) return 0;
    float share = part < 0.5 ? 1 : part < 1.5 ? HeadShare(mid) : 1 - HeadShare(mid);
    if (share <= 0) return 0;
    const float4 empty = float4(0, 0, 0, flags.w > 0.5 ? 1 : 0);
    float4 t = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        float2 p = On(s, RayAt(px + kTap[i]));
        t += Within(p) ? hud.SampleLevel(linearClamp, p, 0) : empty;
    }
    t *= 0.25;
    float covered = saturate(flags.w > 0.5 ? 1 - t.a : t.a);
    if (covered <= 0.5 / 255.0) return 0;
    float3 u = saturate(t.rgb), l = Lin(u), k = Lin(min(u + (1 - covered), 1)) - l;
    return share * float4(l, saturate(1 - (k.r + k.g + k.b) / 3));
}

float4 MarkLight(int i, float2 px) {
    float2 mid = On(markAt[i], RayAt(px));
    if (any(mid < -0.5) || any(mid > 1.5)) return 0;
    float4 t = 0;
    [unroll] for (int y = 0; y < 4; ++y)
        [unroll] for (int x = 0; x < 4; ++x) {
            float2 p = On(markAt[i], RayAt(px + float2(x - 1.5, y - 1.5) * 0.25));
            if (Within(p)) t += atlas.SampleLevel(linearClamp, cell[i].xy + p * cell[i].zw, 0);
        }
    return t / 16;
}

float3 Over(float3 under, float4 layer) { return layer.rgb + under * (1 - layer.a); }

float4 WindowPS(float4 pos : SV_Position) : SV_Target {
    float2 px = pos.xy;
    if (any(px < rect.xy) || any(px > rect.zw)) return float4(0, 0, 0, 1);
    float3 c = 0;
    if (outAt.w > 1.5) {
        [unroll] for (int i = 0; i < 4; ++i) {
            float2 p = On(screenAt, RayAt(px + kTap[i]));
            bool left = p.x >= hide.x && p.x < hide.z && p.y >= hide.y && p.y < hide.w;
            if (Within(p) && !left) c += 0.25 * Light(image.SampleLevel(linearClamp, p, 0).rgb);
        }
    } else if (outAt.w > 0.5) {
        float3 ray = RayAt(px);
        float3 q = float3(dot(pic[0].xyz, ray), dot(pic[1].xyz, ray), dot(pic[2].xyz, ray));
        if (q.z > 1e-6) {
            float2 at = q.xy / q.z;
            float2 a = min(at - cover.xy, cover.zw - at);
            float there = saturate(min(a.x, a.y) / lastPx.z + 0.5);
            if (there > 0) c = there * Light(Picture(at));
        }
    }
    [loop] for (int m = 0; m < int(flags.z); ++m) c = Over(c, MarkLight(m, px));
    if (flags.x > 0.5) {
        if (flags.y > 0.5) c = Over(c, Display(reticleAt, px, 1));
        c = Over(c, Display(hudAt, px, flags.y > 0.5 ? 2 : 0));
    }
    return float4(lastPx.w > 0.5 ? c : Code(c), 1);
}
)HLSL";

}  // namespace rv::spectator
