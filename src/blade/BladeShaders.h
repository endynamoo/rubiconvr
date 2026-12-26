#pragma once
// The energy blade's shaders (HLSL, compiled at run time by the system's d3dcompiler_47.dll, as reload/MagShaders.h):
// the beam, worked out for each pixel inside a stick around it (blade/BladeMesh.h has the formula), and the trail's ribbon.
//
// The light is added up in linear light and laid over the picture as 1 - (1 - picture) * (1 - ours): with
// ours = 1 - exp(-light) that is the same as adding both lights before the tone curve, so nothing is ever darker than it
// was and nothing is cut off hard at white. A pattern of less than one step of the display, fixed to the pixel, keeps a
// wide faint glow from showing rings. Written for this; nothing of anybody else's.
#include <cstddef>

namespace rv::blade {

inline constexpr const char kBladeHlsl[] = R"HLSL(
cbuffer Beam : register(b0) {
    float4 root;
    float4 along;
    float4 colour;
    float4 core;
    float4 reach;
    float4 times;
    float4 lens;
    float4 depth;
    float4 pixel;
    float4 block[8];
};
Texture2D<float> sceneDepth : register(t0);
SamplerState nearest : register(s0);  // held at the edges

// How much of something z metres away is in front of the game's picture: 0 hidden, 1 clear. x: something thin and sharp,
// y: a cloud of light `thick` metres deep, of which a surface in its middle hides half.
float2 Keep(float2 at, float z, float thick) {
    if (depth.z < 0.5) return float2(1.0, 1.0);
    float2 q = at * pixel.xy - 0.5;
    float2 f = frac(q);
    // The four around the pixel in one read, in the order (0,1) (1,1) (1,0) (0,0); then their distances.
    float4 d = sceneDepth.Gather(nearest, (floor(q) + 1.0) / (pixel.zw + 1.0)) - depth.x;
    float4 s = depth.y / max(d, 1e-7);
    float4 share = float4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
    float4 a = saturate((s - z) / (0.06 + 0.004 * z) + 0.6);
    float4 b = saturate((s - z) / thick + 0.5);
    return float2(dot(a, share), dot(b, share));
}

// The same against the AC's own arms, for a picture without a depth: `r` the pixel's ray, `u` how far along it ours is.
float Clear(float3 r, float u, float soft) {
    float keep = 1.0;
    for (int i = 0; i < int(times.z); ++i) {
        float3 a = block[2 * i].xyz, e = block[2 * i + 1].xyz - a;
        float3 p = cross(a, r), q = cross(e, r);
        float t = saturate(-dot(p, q) / max(dot(q, q), 1e-6));
        float rad = block[2 * i].w;
        float h = length(p + q * t);
        float front = dot(a + e * t, r) - sqrt(max(rad * rad - h * h, 0.0));
        keep = min(keep, max(smoothstep(rad * 0.85, rad, h), saturate((front - u) / soft + 0.5)));
    }
    return keep;
}

// What runs along the beam: waves of lengths that never meet again, -1..1.
float Runs(float along, float time) {
    float3 w = sin(float3(along * 2.1 - time * 29.0, along * 5.3 - time * 61.0 + 1.7, along * 0.83 - time * 13.0 + 4.0));
    return dot(w, float3(0.40, 0.30, 0.30));
}

// `shape flame`, the game's sword: how wide it is at `x` of its length, 0..1: full in the first third, then soon a long
// thin tail that ends in a point.
float Flame(float x) {
    return (0.45 + 0.55 * smoothstep(0.0, 0.15, x)) * (1.0 - 0.62 * smoothstep(0.26, 0.58, x)) * pow(saturate((1.0 - x) / 0.4), 0.6);
}

float4 Finish(float3 light, float2 at) {
    float3 m = 1.0 - exp(-light);
    float n = frac(52.9829189 * frac(dot(floor(at), float2(0.06711056, 0.00583715)))) - 0.5;
    // About the display's own steps: a square root is near enough for the size of the pattern.
    float3 e = sqrt(m);
    e = saturate(e + n * saturate(e * 64.0) / 255.0);
    m = e * e;
    if (times.w < 0.5) m = m <= 0.0031308 ? m * 12.92 : 1.055 * pow(m, 1.0 / 2.4) - 0.055;
    return float4(m, 1.0);
}

// ---- The beam -------------------------------------------------------------------------------------------------------

// How far the scene is at a place of the picture (pixels), metres along the look. No depth: far off.
float SceneAt(float2 at) {
    if (depth.z < 0.5) return 1e6;
    return depth.y / max(sceneDepth.Load(int3(clamp(floor(at * pixel.xy), 0.0, pixel.zw), 0)) - depth.x, 1e-7);
}

// Which parts of the blade are seen, metres from its root: each place by the scene at its own pixel. At most two: the first, and the last.
float4 SeenOf() {
    float L = along.w;
    if (depth.z < 0.5) return float4(0.0, L, 0.0, 0.0);
    static const int kSteps = 64;
    float4 runs = 0.0;
    int count = 0;
    float before = 0.0, from = 0.0;
    bool open = false;
    for (int k = 0; k <= kSteps; ++k) {
        float s = L * float(k) / float(kSteps);
        float3 p = root.xyz + along.xyz * s;
        // Behind the eye, or right before it: nothing is before that. A hand's breadth of the ground hides nothing yet.
        float free = 1.0;
        if (p.z > 0.4) free = SceneAt(float2((p.x * lens.x / p.z + 1.0) / lens.z, (1.0 - p.y * lens.y / p.z) / lens.w)) - p.z + 0.12;
        free = clamp(free, -1.0, 1.0);
        float cross0 = k ? L * (float(k) - free / (abs(free - before) > 1e-5 ? free - before : 1.0)) / float(kSteps) : 0.0;
        if (free > 0.0 && !open) {
            open = true;
            from = cross0;
        } else if (free <= 0.0 && open) {
            open = false;
            if (count++ == 0) runs.xy = float2(from, cross0);
            else runs.zw = float2(from, cross0);
        }
        before = free;
    }
    if (open) {
        if (count == 0) runs.xy = float2(from, L);
        else runs.zw = float2(from, L);
    }
    return runs;
}

struct BeamOut {
    float4 pos : SV_Position;
    nointerpolation float4 seen : SEEN;
};

// A stick with eight sides around it, its faces turned inward: its far sides are drawn, each pixel once, also from inside.
BeamOut BeamVS(uint id : SV_VertexID) {
    static const uint kSide[6] = {0, 1, 2, 2, 1, 3};
    float most = max(max(reach.x, root.w * 1.5), times.y > 0.0 ? reach.y : 0.0);  // the core is whole also where the glow is narrow
    uint side = id / 12, n = id % 12;
    float2 at;    // the corner of the eight
    float far;    // 0 the root's end, 1 the tip's
    if (n < 6) {  // a side
        uint c = kSide[n];
        sincos(float(side + (c >> 1)) * 0.78539816, at.y, at.x);
        far = float(c & 1);
    } else {      // a piece of either end, from its middle
        uint c = (n - 6) % 3;
        far = n < 9 ? 0.0 : 1.0;
        uint turn = c == 0 ? 0 : (n < 9) == (c == 1) ? 0 : 1;
        sincos(float(side + turn) * 0.78539816, at.y, at.x);
        if (c == 0) at = 0.0;
    }
    at *= most * 1.0823922;  // the sides, not the corners, touch the round one
    float3 u = along.xyz;
    float3 v = normalize(abs(u.y) < 0.9 ? cross(u, float3(0, 1, 0)) : cross(u, float3(1, 0, 0)));
    float3 w = cross(u, v);
    float3 p = root.xyz + u * lerp(-most, along.w + most, far) + v * at.x + w * at.y;
    // No depth buffer: always inside the near and far planes, cut only where it is behind the eye.
    BeamOut o;
    o.pos = float4(p.x * lens.x, p.y * lens.y, 0.5 * p.z, p.z);
    o.seen = SeenOf();
    return o;
}

float4 BeamPS(BeamOut i) : SV_Target {
    float4 pos = i.pos;
    float3 r = normalize(float3((pos.x * lens.z - 1.0) / lens.x, (1.0 - pos.y * lens.w) / lens.y, 1.0));
    float3 p = cross(root.xyz, r), q = cross(along.xyz, r);
    float A = dot(q, q), B = dot(p, q), length2 = dot(p, p), L = along.w;
    // The nearest the ray comes to the beam: how near, and where along it.
    float s = clamp(-B / max(A, 1e-7), 0.0, L);
    float h = length(p + q * s);
    float most = max(max(reach.x, root.w * 1.5), times.y > 0.0 ? reach.y : 0.0);  // the core is whole also where the glow is narrow
    if (h >= most) discard;
    float3 at = root.xyz + along.xyz * s;
    float whole = s + reach.z, left = max(reach.w - whole, 0.0);
    float runs = 1.0 + core.w * Runs(whole, times.x);

    // The core: as wide as the weapon makes it, drawn out to a point, never thinner than a pixel.
    float flare = root.w * 2.0 / (root.w * 2.0 + whole);
    float size = root.w * (1.0 + 0.45 * flare * flare) * sqrt(saturate(left / (root.w * 6.0 + 0.001)));
    float flame = depth.w > 0.5 ? Flame(saturate(whole / max(reach.w, 0.001))) : 1.0;
    if (depth.w > 0.5) size = root.w * flame;
    float px = 0.7 * at.z * lens.z / lens.x;
    float wide = sqrt(size * size + px * px);
    float x = h / (wide * 0.78);  // seen white to about its radius: it fades out over the last of it
    float hot = exp(-x * x * x * x) * saturate(size / wide * 1.3) * runs;

    // The glow: the light along this ray of what is seen of the blade (Runs that BeamVS found). It falls on everything around it, also on the
    // ground before the place it goes in, by how near that is; a pillar metres before the blade gets nothing.
    float D = sqrt(A * colour.w * colour.w + dot(cross(p, q), cross(p, q))), Z = SceneAt(pos.xy), glow = 0.0;
    for (int part = 0; part < 2; ++part) {
        float s0 = part ? i.seen.z : i.seen.x, s1 = part ? i.seen.w : i.seen.y;
        if (s1 - s0 < 1e-4) continue;
        float x0 = A * s0 + B, x1 = A * s1 + B;
        float sum = D > 1e-4 ? atan2(A * (s1 - s0) * D, D * D + x0 * x1) / D : (s1 - s0) * A / max(x0 * x1, 1e-6);
        float place = clamp(s, s0, s1), beside = length(p + q * place), gap = 0.45 * max(root.z + along.z * place - Z, 0.0);  // the ground runs away from under one: less than its metres
        float far2 = beside * beside + gap * gap, edge = saturate(1.0 - far2 / (reach.x * reach.x)), near2 = beside * beside + colour.w * colour.w;
        float lit = depth.w > 0.5 ? Flame(saturate((place + reach.z) / max(reach.w, 0.001))) : 1.0;
        glow += sum * near2 / (near2 + gap * gap) * edge * edge * (1.0 + core.w * Runs(place + reach.z, times.x)) * (0.3 + 0.7 * lit);
    }
    glow *= colour.w * 0.3183099;
    glow *= lerp(0.35, 1.0, glow / (glow + 0.25));  // tighter around the core, and still a wide faint rest

    float2 keep = float2(Keep(pos.xy, at.z, reach.x * 0.8).x, 1.0);  // the glow has looked at the scene above
    if (times.z > 0.5) {
        float u = dot(at, r);
        keep *= float2(Clear(r, u, 0.08), Clear(r, u, reach.x * 0.8));
    }
    float3 white = depth.w > 0.5 ? lerp(colour.rgb * 2.2, core.rgb, saturate(flame * 1.6 - 0.35)) : core.rgb;  // its tail is green
    float3 light = colour.rgb * glow * keep.y + white * hot * keep.x;
    if (times.y > 0.0) {
        float d2 = length2 / (reach.y * reach.y);
        float ball = saturate(1.0 - d2);
        float2 open = Keep(pos.xy, root.z, 1.2);
        light += (colour.rgb * 1.5 + core.rgb * 0.35) * (times.y * ball * ball * ball * 0.05 / (0.05 + d2 * 3.0)) * open.y;
    }
    return Finish(light, pos.xy);
}

// ---- The trail -----------------------------------------------------------------------------------------------------

struct TrailIn {
    float3 p : POSITION;
    float glow : GLOW;
    float along : ALONG;
    float age : AGE;
};
struct TrailMid {
    float4 pos : SV_Position;
    float3 p : PLACE;
    float3 what : WHAT;
};

TrailMid TrailVS(TrailIn i) {
    TrailMid o;
    o.pos = float4(i.p.x * lens.x, i.p.y * lens.y, 0.5 * i.p.z, i.p.z);
    o.p = i.p;
    o.what = float3(i.glow, i.along, i.age);
    return o;
}

float4 TrailPS(TrailMid i) : SV_Target {
    float along = i.what.y;
    // A thin sheet of light: seen on edge there is more of it along the ray.
    float3 n = cross(ddx(i.p), ddy(i.p));
    float across = abs(dot(normalize(n + 1e-12), normalize(i.p)));
    float thick = min(1.0 / (across + 0.2), 3.0);
    float shape = smoothstep(0.0, 0.5, along) * (1.0 - smoothstep(0.94, 1.0, along));
    float light = i.what.x * shape * thick * smoothstep(0.5, 3.0, length(i.p));  // no sheet over the whole picture from close by
    float2 keep = Keep(i.pos.xy, i.p.z, 0.5);
    if (times.z > 0.5) keep *= Clear(normalize(i.p), length(i.p), 0.3);
    // White-hot right behind the blade, then the colour, deeper as it goes.
    float young = saturate(1.0 - i.what.z * 2.5);
    float3 c = colour.rgb * (0.30 + 0.5 * along * along) + core.rgb * (0.10 * young * young * along);
    return Finish(c * light * keep.y, i.pos.xy);
}
)HLSL";

}  // namespace rv::blade
