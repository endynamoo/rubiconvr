#pragma once
// The energy blade's shaders (HLSL, compiled at run time by the system's d3dcompiler_47.dll, as reload/MagShaders.h):
// the beam, worked out for each pixel inside a box around it (blade/BladeMesh.h has the formula), and the trail's ribbon.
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

float SceneMetres(int2 p) {
    float d = sceneDepth.Load(int3(clamp(p, int2(0, 0), int2(pixel.zw)), 0));
    float k = d - depth.x;
    return k > 1e-7 ? depth.y / k : 1e7;
}

// How much of something z metres away is in front of the game's picture: 0 hidden, 1 clear. x: something thin and sharp,
// y: a cloud of light `thick` metres deep, of which a surface in its middle hides half.
float2 Keep(float2 at, float z, float thick) {
    if (depth.z < 0.5) return float2(1.0, 1.0);
    float2 q = at * pixel.xy - 0.5;
    float2 f = frac(q);
    int2 p = int2(floor(q));
    float4 s = float4(SceneMetres(p), SceneMetres(p + int2(1, 0)), SceneMetres(p + int2(0, 1)), SceneMetres(p + int2(1, 1)));
    float4 a = saturate((s - z) / (0.06 + 0.004 * z) + 0.6);
    float4 b = saturate((s - z) / thick + 0.5);
    return float2(lerp(lerp(a.x, a.y, f.x), lerp(a.z, a.w, f.x), f.y), lerp(lerp(b.x, b.y, f.x), lerp(b.z, b.w, f.x), f.y));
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

float Hash(float n) { return frac(sin(n * 12.9898) * 43758.5453); }
float Runs(float x) {
    float i = floor(x), f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(Hash(i), Hash(i + 1.0), f) * 2.0 - 1.0;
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

float4 BeamVS(uint id : SV_VertexID) : SV_Position {
    static const uint kSides[36] = {0, 1, 2, 2, 1, 3, 4, 6, 5, 5, 6, 7, 0, 4, 1, 1, 4, 5, 2, 3, 6, 6, 3, 7, 0, 2, 4, 4, 2, 6, 1, 5, 3, 3, 5, 7};
    uint c = kSides[id];
    float most = max(reach.x, times.y > 0.0 ? reach.y : 0.0);
    float3 u = along.xyz;
    float3 v = normalize(abs(u.y) < 0.9 ? cross(u, float3(0, 1, 0)) : cross(u, float3(1, 0, 0)));
    float3 w = cross(u, v);
    float3 p = root.xyz + u * ((c & 1) ? along.w + most : -most) + v * ((c & 2) ? most : -most) + w * ((c & 4) ? most : -most);
    // No depth buffer: always inside the near and far planes, cut only where it is behind the eye.
    return float4(p.x * lens.x, p.y * lens.y, 0.5 * p.z, p.z);
}

float4 BeamPS(float4 pos : SV_Position) : SV_Target {
    float3 r = normalize(float3((pos.x * lens.z - 1.0) / lens.x, (1.0 - pos.y * lens.w) / lens.y, 1.0));
    float3 p = cross(root.xyz, r), q = cross(along.xyz, r);
    float A = dot(q, q), B = dot(p, q), length2 = dot(p, p), L = along.w;
    // The nearest the ray comes to the beam: how near, and where along it.
    float s = clamp(-B / max(A, 1e-7), 0.0, L);
    float h = length(p + q * s);
    float most = max(reach.x, times.y > 0.0 ? reach.y : 0.0);
    if (h >= most) discard;
    float3 at = root.xyz + along.xyz * s;
    float whole = s + reach.z, left = max(reach.w - whole, 0.0);
    float runs = 1.0 + core.w * (0.7 * Runs(whole * 1.6 - times.x * 21.0) + 0.5 * Runs(whole * 4.3 - times.x * 37.0));

    // The core: as wide as the weapon makes it, drawn out to a point, never thinner than a pixel.
    float size = root.w * (1.0 + 0.45 * exp(-whole / (root.w * 3.0))) * sqrt(saturate(left / (root.w * 6.0 + 0.001)));
    float px = 0.7 * at.z * lens.z / lens.x;
    float wide = sqrt(size * size + px * px);
    float x = h / (wide * 0.78);  // seen white to about its radius: it fades out over the last of it
    float hot = exp(-x * x * x * x) * saturate(size / wide * 1.3) * runs;

    // The glow: the whole line's light along this ray.
    float C = length2 + colour.w * colour.w;
    float D = sqrt(A * colour.w * colour.w + dot(cross(p, q), cross(p, q)));
    float E = C + L * B;
    float sum = D > 1e-4 ? atan2(L * D, E) / D : L / max(E, 1e-6);
    float edge = saturate(1.0 - (h * h) / (reach.x * reach.x));
    float glow = sum * colour.w * 0.3183099 * edge * edge * runs;
    glow *= lerp(0.35, 1.0, glow / (glow + 0.25));  // tighter around the core, and still a wide faint rest

    float2 keep = Keep(pos.xy, at.z, reach.x * 0.8);
    if (times.z > 0.5) {
        float u = dot(at, r);
        keep *= float2(Clear(r, u, 0.08), Clear(r, u, reach.x * 0.8));
    }
    float3 light = colour.rgb * glow * keep.y + core.rgb * hot * keep.x;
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
    float light = i.what.x * shape * thick;
    float2 keep = Keep(i.pos.xy, i.p.z, 0.5);
    if (times.z > 0.5) keep *= Clear(normalize(i.p), length(i.p), 0.3);
    // White-hot right behind the blade, then the colour, deeper as it goes.
    float young = saturate(1.0 - i.what.z * 2.5);
    float3 c = colour.rgb * (0.30 + 0.5 * along * along) + core.rgb * (0.10 * young * young * along);
    return Finish(c * light * keep.y, i.pos.xy);
}
)HLSL";

}  // namespace rv::blade
