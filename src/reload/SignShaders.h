#pragma once
// The signs' shader (HLSL, compiled at run time by the system's d3dcompiler_47.dll, as comfort/AnchorsShaders.h). A sign is one square in the world;
// what is on it is worked out for each pixel from distances to lines and boxes, so it is sharp at any size and there is no texture.
//
// The language of it, so that it needs no word and no colour alone:
//   amber and HOLLOW   something is missing: an outline with nothing in it, inside a thick ring that breathes
//   blue and SOLID     what to do: the filled thing is the one to move, and it shows its way
// The gun's side is seen as its pilot sees it: the barrel to the middle of the view, the stock outward (`mirror`).
//
// The colours are linear and multiplied by how solid they are. Written for this.
#include <cstdint>

namespace rv::reload::sign {

inline constexpr int kMostSigns = 2;

// The shader's cbuffer.
struct SignConstants {
    float lens[4];   // the lens's P00, P11; the game's depth a, b (d = a + b / z)
    float pixel[4];  // the depth's pixels to one of the picture's; its last pixel
    float how[4];    // x: 1 look at the depth; y: 1 the target takes linear light; z: how solid a hidden pixel stays; w: bright
    struct One {
        float at[4];    // its middle in the eye's axes; w: half its size
        float x[4];     // its own axes there; w: how solid
        float y[4];     // ... w: from the picture before to the one now
        float what[4];  // the picture before, the one now, s it is shown, the wave
        float much[4];  // the magazine's share, the rounds left (under 0: no number), 1 or -1: the barrel to the left or to the right
    } sign[kMostSigns];
};
static_assert(sizeof(SignConstants) == 3 * 16 + kMostSigns * 5 * 16);

inline constexpr const char kSignHlsl[] = R"HLSL(
cbuffer Signs : register(b0) {
    float4 lens;
    float4 pixel;
    float4 how;
    struct { float4 at, x, y, what, much; } sign[2];
};
Texture2D<float> sceneDepth : register(t0);

static const float3 kBlue = float3(0.30, 0.74, 1.0);
static const float3 kAmber = float3(1.0, 0.36, 0.03);
static const float3 kPale = float3(0.62, 0.80, 0.92);
static const float3 kDark = float3(0.006, 0.012, 0.020);
static const float2 kMag = float2(0.145, 0.285);  // half a magazine, under the gun
static const float kEdge = 1.12;  // the square reaches past the sign: its glow ends there

struct Pixel {
    float4 pos : SV_Position;
    float2 q : PLACE;
    float z : AWAY;
    nointerpolation uint n : WHICH;
};
Pixel SignVS(uint id : SV_VertexID, uint n : SV_InstanceID) {
    static const float2 kCorner[6] = {float2(-1, -1), float2(-1, 1), float2(1, -1), float2(1, -1), float2(-1, 1), float2(1, 1)};
    Pixel o;
    float2 c = kCorner[id] * kEdge;
    float3 p = sign[n].at.xyz + (sign[n].x.xyz * c.x + sign[n].y.xyz * c.y) * sign[n].at.w;
    // No depth buffer: always between the near and far planes, cut only where it is behind the eye.
    o.pos = float4(p.x * lens.x, p.y * lens.y, 0.5 * p.z, p.z);
    if (sign[n].at.z < 0.3) o.pos = float4(0, 0, 0, 1);  // a square without a size
    o.q = c;
    o.z = p.z;
    o.n = n;
    return o;
}

float Metres(int2 q) { return lens.w / max(sceneDepth.Load(int3(clamp(q, int2(0, 0), int2(pixel.zw)), 0)) - lens.z, 1e-7); }
// How much of a pixel z metres away is in front of the game's: 0 hidden, 1 clear, soft where they meet.
float Keep(float2 at, float z) {
    float2 q = at * pixel.xy - 0.5, f = frac(q);
    int2 p = int2(floor(q));
    float4 s = float4(Metres(p), Metres(p + int2(1, 0)), Metres(p + int2(0, 1)), Metres(p + int2(1, 1)));
    float4 k = saturate((s - z) / (0.05 + 0.003 * z) + 0.5);
    return lerp(lerp(k.x, k.y, f.x), lerp(k.z, k.w, f.x), f.y);
}

// ---- Shapes: the distance to each, under 0 inside -----------------------------------------------------------------------------

float Box(float2 p, float2 h, float r) {
    float2 d = abs(p) - h + r;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
}
float Line(float2 p, float2 a, float2 b) {
    float2 e = b - a, d = p - a;
    return length(d - e * saturate(dot(d, e) / dot(e, e)));
}
float2 Turned(float2 p, float a) {
    float s = sin(a), c = cos(a);
    return float2(c * p.x + s * p.y, c * p.y - s * p.x);
}
// A magazine, its mouth up: a box that leans, with a wider lip.
float Mag(float2 p, float2 h) {
    p = Turned(p, 0.16);
    return min(Box(p, h, 0.05), Box(p - float2(0, h.y - 0.045), float2(h.x + 0.035, 0.045), 0.03));
}
// The gun from its side, the barrel to the left, without its magazine and without the part on top.
float Gun(float2 p) {
    float d = Box(p - float2(0.10, 0.20), float2(0.46, 0.135), 0.05);
    d = min(d, Box(p - float2(-0.56, 0.235), float2(0.26, 0.055), 0.03));
    d = min(d, Box(p - float2(-0.79, 0.235), float2(0.055, 0.085), 0.025));
    d = min(d, Box(p - float2(0.69, 0.15), float2(0.17, 0.125), 0.05));
    d = min(d, Box(Turned(p - float2(0.36, -0.08), 0.30), float2(0.075, 0.20), 0.045));
    return d;
}
// Two arrow heads that point up, one after the other; the light runs up them.
float2 Heads(float2 p, float wide, float t, float px, float bold) {
    float lit = 0.0, all = 0.0;
    [unroll] for (int i = 0; i < 2; ++i) {
        float2 q = p - float2(0, (i - 0.5) * wide * 1.15);
        float d = min(Line(q, float2(-wide, -0.5 * wide), float2(0, 0.5 * wide)), Line(q, float2(wide, -0.5 * wide), float2(0, 0.5 * wide))) - bold;
        float a = saturate(0.5 - d / px);
        all = max(all, a);
        lit = max(lit, a * (0.55 + 0.45 * smoothstep(0.55, 1.0, cos(6.2831853 * (t - i * 0.18)) * 0.5 + 0.5)));
    }
    return float2(all, lit);
}
// Seven strokes, a little leaning.
float Digit(float2 p, int n, float2 h, float bold) {
    static const int kStrokes[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    int on = kStrokes[clamp(n, 0, 9)];
    p.x -= p.y * 0.12;
    float g = bold * 1.25, d = 9.0;
    float2 a = float2(h.x, h.y);
    if (on & 1) d = min(d, Line(p, float2(-a.x + g, a.y), float2(a.x - g, a.y)));
    if (on & 2) d = min(d, Line(p, float2(a.x, a.y - g), float2(a.x, g)));
    if (on & 4) d = min(d, Line(p, float2(a.x, -g), float2(a.x, -a.y + g)));
    if (on & 8) d = min(d, Line(p, float2(-a.x + g, -a.y), float2(a.x - g, -a.y)));
    if (on & 16) d = min(d, Line(p, float2(-a.x, -g), float2(-a.x, -a.y + g)));
    if (on & 32) d = min(d, Line(p, float2(-a.x, a.y - g), float2(-a.x, g)));
    if (on & 64) d = min(d, Line(p, float2(-a.x + g, 0), float2(a.x - g, 0)));
    return d - bold;
}

// ---- Putting them on each other ---------------------------------------------------------------------------------------------------

float Fill(float d, float px) { return saturate(0.5 - d / px); }
// A line along a shape's edge, never thinner than a pixel and a half: thinner ones shimmer.
float Rim(float d, float half_, float px) { return Fill(abs(d) - max(half_, 0.75 * px), px); }
void Over(inout float4 c, float3 rgb, float a) {
    a = saturate(a);
    c = float4(rgb * a, a) + c * (1.0 - a);
}
// Light in the air round a thing: it adds, and covers nothing.
void Glow(inout float4 c, float3 rgb, float d, float reach, float much) {
    float g = saturate(1.0 - max(d, 0.0) / reach);
    c.rgb += rgb * (much * g * g * g);
}
// Dark glass, so that it can be read before a white sky.
void Glass(inout float4 c, float d, float px, float much) { Over(c, kDark, much * saturate(0.5 - d / max(px, 0.06))); }

// The pictures. `p`: -1 to 1; `t`: s since it came.
float4 Low(float2 p, float px, float share, float left) {
    float4 c = 0.0;
    bool number = left >= 0.0;
    bool two = left > 9.5;
    float wide = number ? two ? 0.98 : 0.80 : 0.50;
    Glass(c, Box(p, float2(wide, 0.80), 0.30), px, 0.72);
    float2 m = p - float2(number ? two ? -0.58 : -0.38 : 0.0, 0.0);
    float d = Mag(m, float2(0.20, 0.56));
    Over(c, kPale, Rim(d + 0.03, 0.036, px));
    // Five rows of rounds; the ones that are left stand at the bottom.
    float2 r = Turned(m, 0.16);
    [unroll] for (int i = 0; i < 5; ++i) {
        float row = Box(r - float2(0, -0.42 + i * 0.19), float2(0.105, 0.058), 0.025);
        if (i < max(1, int(ceil(share * 5.0 - 0.01)))) Over(c, kBlue, Fill(row, px));
    }
    if (number) {
        int n = int(min(left, 99.0) + 0.5);
        float2 h = float2(0.17, 0.33);
        float e = two ? min(Digit(p - float2(0.10, 0), n / 10, h, 0.058), Digit(p - float2(0.62, 0), n % 10, h, 0.058)) : Digit(p - float2(0.34, 0), n, h, 0.062);
        Over(c, kBlue, Fill(e, px));
    }
    return c;
}

// The gun, and the magazine on its way into it. `empty`: 1 nobody has one yet, 0 it is coming.
float4 Load(float2 p, float px, float t, float wave, float empty) {
    float4 c = 0.0;
    float plate = Box(p, float2(1.0, 1.0), 0.34);
    Glass(c, plate, px, 0.78);
    float breath = 0.62 + 0.38 * wave;
    float3 gone = kAmber * breath;
    Over(c, gone, empty * Rim(plate + 0.065, 0.048, px));
    p.y -= 0.17;
    float gun = Gun(p);
    float3 body = lerp(kPale * 0.80, kAmber * (0.85 + 0.15 * wave), empty);
    Over(c, body, Rim(gun + 0.028, 0.030, px));
    // Its way: from under the gun up into it, a short rest there, and out of sight. Two seconds.
    float u = frac(t / 2.0), up = smoothstep(0.10, 0.52, u), seen = smoothstep(0.0, 0.08, u) * (1.0 - smoothstep(0.86, 0.97, u));
    float2 m = p - float2(-0.13 - 0.05 * (1.0 - up), lerp(-0.74, -0.17, up));
    float mag = Mag(m, kMag);
    float inside = saturate(0.5 + (gun + 0.028 - 0.030) / px);  // in the gun it is out of sight
    Over(c, kBlue, Fill(mag, px) * seen * inside);
    // Where it goes, whatever moves: its place under the gun, and the arrow beside it.
    float home = Mag(p - float2(-0.13, -0.17), kMag);
    Over(c, kBlue * 0.8, 0.60 * Rim(home + 0.02, 0.018, px) * inside * (1.0 - seen * smoothstep(0.15, 0.7, up)));
    float2 arrow = Heads(p - float2(-0.60, -0.40), 0.165, t / 1.0, px, 0.048);
    Over(c, kBlue * (0.4 + 0.6 * arrow.y), arrow.x);
    return c;
}

// The magazine is in; the part on top. `pull`: back and let go; else down onto the gun.
float4 Part(float2 p, float px, float t, bool pull) {
    float4 c = 0.0;
    Glass(c, Box(p, float2(1.0, 1.0), 0.34), px, 0.78);
    p.y += 0.12;
    float gun = Gun(p);
    float mag = Mag(p - float2(-0.13, -0.17), kMag);
    Over(c, kPale * 0.55, Fill(mag, px) * saturate(0.5 + (gun - 0.002) / px));
    Over(c, kPale * 0.80, Rim(gun + 0.028, 0.030, px));
    // Back in half a second, a moment there, home at once: as the hand does it.
    float u = frac(t / 1.6);
    float way = smoothstep(0.08, 0.42, u) * (pull ? 1.0 - smoothstep(0.55, 0.60, u) : 1.0 - smoothstep(0.90, 0.99, u));
    float2 q = p - float2(-0.02, 0.455);
    q -= pull ? float2(0.36 * way, 0.0) : float2(0.0, 0.27 * (1.0 - way));
    float place = Box(p - float2(-0.02, 0.455), float2(0.32, 0.095), 0.035);
    Over(c, kBlue * 0.8, 0.60 * Rim(place + 0.02, 0.018, px) * (pull ? way : 1.0 - way));
    float slab = Box(q, float2(0.32, 0.095), 0.035);
    slab = max(slab, -Box(q - float2(0.17, 0), float2(0.020, 0.052), 0.01));  // the grip's notches
    slab = max(slab, -Box(q - float2(0.08, 0), float2(0.020, 0.052), 0.01));
    Glow(c, kBlue, slab, 0.16, 0.30);
    Over(c, kBlue, Fill(slab, px));
    float2 h = pull ? float2(p.y - 0.82, p.x - 0.32) : float2(p.x + 0.62, -(p.y - 0.62));
    float2 arrow = Heads(h, 0.145, t / 1.0, px, 0.048);
    Over(c, kBlue * (0.4 + 0.6 * arrow.y), arrow.x);
    return c;
}

float4 Spent(float2 p, float px) {
    float4 c = 0.0;
    Glass(c, Box(p, float2(0.74, 0.88), 0.30), px, 0.66);
    float d = Mag(p, float2(0.24, 0.56));
    Over(c, kAmber * 0.8, Rim(d + 0.035, 0.040, px));
    float bar = Line(p, float2(-0.50, -0.52), float2(0.50, 0.52));
    Over(c, kDark, Fill(bar - 0.12, px));
    Over(c, kAmber * 0.8, Fill(bar - 0.055, px));
    return c;
}

float4 Paint(int what, float2 p, float px, uint n) {
    float2 m = float2(p.x * sign[n].much.z, p.y);  // the gun's side
    float t = sign[n].what.z, wave = sign[n].what.w;
    [branch] switch (what) {
        case 1: return Low(p, px, sign[n].much.x, sign[n].much.y);
        case 2: return Load(m, px, t, wave, 1.0);
        case 3: return Load(m, px, t, wave, 0.0);
        case 4: return Part(m, px, t, true);
        case 5: return Part(m, px, t, false);
        case 6: return Spent(p, px);
        default: return 0.0;
    }
}

float4 SignPS(Pixel i) : SV_Target {
    uint n = i.n;
    float2 a = ddx(i.q), b = ddy(i.q);
    float px = max(length(float2(a.x, b.x)), length(float2(a.y, b.y))) * 1.1;
    int now = int(sign[n].what.y + 0.5), before = int(sign[n].what.x + 0.5);
    float4 c = Paint(now, i.q, px, n);
    if (sign[n].y.w < 0.999) c = lerp(Paint(before, i.q, px, n), c, sign[n].y.w);
    float solid = sign[n].x.w;
    if (how.x > 0.5) solid *= lerp(how.z, 1.0, Keep(i.pos.xy, i.z));
    c *= solid;
    if (max(c.a, max(c.r, max(c.g, c.b))) < 0.002) discard;
    c.rgb *= how.w;
    c.rgb /= max(1.0, max(c.r, max(c.g, c.b)));
    if (how.y < 0.5) c.rgb = c.a > 1e-4 ? sqrt(saturate(c.rgb / c.a)) * c.a : sqrt(saturate(c.rgb));  // no view that takes linear light
    return c;
}
)HLSL";

}  // namespace rv::reload::sign
