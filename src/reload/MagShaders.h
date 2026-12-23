#pragma once
// Manual reloads: the magazine's shader (HLSL, compiled at run time by the system's d3dcompiler_47.dll, as
// upscale/SpatialShaders.h). One vertex and one pixel shader; every number an item needs is in its own 256 bytes.
//
// The game's depth decides what is in front, pixel by pixel, with a soft edge over a few centimetres; our own depth
// buffer sorts the magazine's own pieces. The soft edge and lighting a mesh from the finished picture are Genkō: Fallen
// Tsushima's (endynamoo/tsushimavr, MIT, same author; src/render/shaders/gadget_mesh.hlsl and MeshOcclusion.h SoftKeep,
// branch test/next at 7ea0ca333), written anew here for this game's depth and a mesh with no textures.
// magazine_draw_selftest compiles and runs it.
#include <cstdint>

namespace rv::reload {

// One item's constants, as the shader's cbuffer below.
struct ItemConstants {
    float toView[3][4];  // the mesh's point to the eye's axes: each row (x, y, z, place)
    float normal[3][4];  // its normals', and in w: the lens's P00, P11, 0
    float light[4];      // the light's colour; w: how solid the item is
    float from[4];       // toward the light, in the eye's axes; w: over 0, it shines by itself this much
    float depth[4];      // the game's depth a, b (d = a + b / z); z: 1 look at it; w: how solid a hidden pixel stays
    float pixel[4];      // the depth's pixels to one of the picture's; zw: its last pixel
    float glow[4];       // x: 0 the thing itself, 1 its outline, 2 the soft glow round it (Layer, MagScene.h); y: how bright;
                         // z: a glow round a line and not a point: half the line's length, in glow widths
};
static_assert(sizeof(ItemConstants) == 176);

inline constexpr const char kMagazineHlsl[] = R"HLSL(
cbuffer Item : register(b0) {
    float4 toView[3];
    float4 turn[3];
    float4 light;
    float4 from;
    float4 lens;
    float4 pixel;
    float4 glow;
};
Texture2D<float> sceneDepth : register(t0);

struct VsIn {
    float3 p : POSITION;
    float3 n : NORMAL;
    float3 c : COLOR;
    float m : METAL;
};
struct PsIn {
    float4 pos : SV_Position;
    float3 view : VIEWPOS;
    float3 n : NORMAL;
    float3 c : COLOR;
    float3 local : LOCALPOS;
    float m : METAL;
};

// Our own depth buffer: reversed, 5 cm to 2 km.
static const float kOwnA = -0.0000250006;
static const float kOwnB = 0.0500012501;

PsIn VSMain(VsIn i) {
    PsIn o;
    float4 p = float4(i.p, 1.0);
    float3 v = float3(dot(toView[0], p), dot(toView[1], p), dot(toView[2], p));
    o.pos = float4(v.x * turn[0].w, v.y * turn[1].w, kOwnA * v.z + kOwnB, v.z);
    // The outline lies behind all that is ours: seen beside the thing alone, not in its gaps, and laid over itself only once.
    if (glow.x > 0.5 && glow.x < 1.5) o.pos.z = 1e-6 * v.z;
    o.view = v;
    o.n = float3(dot(turn[0].xyz, i.n), dot(turn[1].xyz, i.n), dot(turn[2].xyz, i.n));
    o.c = i.c;
    o.local = i.p;
    o.m = i.m;
    return o;
}

float SceneMetres(int2 p) {
    float d = sceneDepth.Load(int3(clamp(p, int2(0, 0), int2(pixel.zw)), 0));
    float k = d - lens.x;
    return k > 1e-7 ? lens.y / k : 1e7;
}

// How much of a pixel z metres away is in front of the game's: 0 hidden, 1 clear, soft where they meet.
float Keep(float2 at, float z, float soft) {
    float2 q = at * pixel.xy - 0.5;
    float2 f = frac(q);
    int2 p = int2(floor(q));
    float fade = soft + 0.003 * z;
    float4 s = float4(SceneMetres(p), SceneMetres(p + int2(1, 0)), SceneMetres(p + int2(0, 1)), SceneMetres(p + int2(1, 1)));
    float4 k = saturate((s + 0.01 - z) / fade + 0.5);
    return lerp(lerp(k.x, k.y, f.x), lerp(k.z, k.w, f.x), f.y);
}

float Hash(float3 p) {
    p = frac(p * float3(0.1031, 0.1137, 0.1369));
    p += dot(p, p.yzx + 19.19);
    return frac((p.x + p.y) * p.z);
}
float Noise(float3 p) {
    float3 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float4 a = float4(Hash(i), Hash(i + float3(1, 0, 0)), Hash(i + float3(0, 1, 0)), Hash(i + float3(1, 1, 0)));
    float4 b = float4(Hash(i + float3(0, 0, 1)), Hash(i + float3(1, 0, 1)), Hash(i + float3(0, 1, 1)), Hash(i + float3(1, 1, 1)));
    float4 c = lerp(a, b, f.z);
    float2 d = lerp(c.xy, c.zw, f.y);
    return lerp(d.x, d.y, f.x);
}

// The one colour of everything that is to be found: linear.
static const float3 kOrange = float3(1.0, 0.34, 0.025);

float4 PSMain(PsIn i) : SV_Target {
    float solid = light.w;
    if (glow.x > 1.5) {  // the soft glow: round, gone at the square's edge, a little denser in the middle
        float2 q = float2(max(abs(i.local.x) * (1.0 + glow.z) - glow.z, 0.0), i.local.y);
        float r = saturate(1.0 - dot(q, q));
        solid *= glow.y * r * r * (0.35 + 0.35 * r);
    }
    if (lens.z > 0.5) solid *= lerp(lens.w, 1.0, Keep(i.pos.xy, i.view.z, glow.x > 1.5 ? 0.6 : 0.03));
    if (solid < 0.004) discard;
    if (glow.x > 1.5) return float4(sqrt(kOrange), solid);
    if (glow.x > 0.5) return float4(sqrt(kOrange * (0.45 + 0.55 * glow.y)), solid * saturate(0.25 + glow.y));
    if (from.w > 0.0) return float4(sqrt(saturate(i.c * from.w)), solid);  // a spark
    float3 n = normalize(i.n);
    float3 v = normalize(-i.view);
    float3 l = normalize(from.xyz);
    float3 h = normalize(l + v);
    // Worn paint: broad patches, and scratches along the way it slides.
    float worn = Noise(i.local * float3(9.0, 9.0, 5.0) + 40.0);
    float scratch = Noise(i.local * float3(90.0, 90.0, 6.0) + 90.0);
    float3 c = i.c * (0.82 + 0.36 * worn) * (0.92 + 0.16 * scratch);
    float lit = i.m > 1.5 ? 1.0 : 0.0;  // a mark: paint that shines a little by itself
    float metal = lit > 0.5 ? 0.0 : i.m;
    float nl = saturate(dot(n, l));
    float3 around = light.rgb * lerp(0.26, 0.62, 0.5 + 0.5 * n.y);
    float3 direct = light.rgb * nl;
    float power = lerp(14.0, 38.0, metal) * (0.7 + 0.6 * scratch);
    float shine = pow(saturate(dot(n, h)), power) * (power + 8.0) * 0.04 * nl;
    float edge = pow(1.0 - saturate(dot(n, v)), 5.0);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), c, metal);
    float3 sum = c * (1.0 - 0.7 * metal) * (around + direct) + (f0 + (1.0 - f0) * edge * 0.35) * (shine * light.rgb + around * 0.8);
    sum += lit * kOrange * (0.22 + 0.78 * glow.y);
    // Glowing, its turned edges catch the orange too, so its form is there in the dark.
    float rim = 1.0 - saturate(dot(n, v));
    sum += kOrange * glow.y * (0.035 + 0.40 * rim * rim * rim);
    return float4(sqrt(saturate(sum)), solid);
}
)HLSL";

}  // namespace rv::reload
