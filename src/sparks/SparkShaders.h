#pragma once
// The sparks' shaders (HLSL), compiled behind the blade's (blade/BladeShaders.h: the picture's numbers in b0, the scene's depth in
// t0, Keep and Finish). The look is Genkō's (endynamoo/tsushimavr, MIT, same author; shaders/sparks.hlsl): a white-hot middle, a glow
// close round it, a wide faint halo in place of a bloom over the whole picture, a pop with a four-pointed star where the blade meets,
// embers that go from orange to red, all of it softly behind what stands before it, and a flash that lights the surfaces round it.
//
// New here: each spark is one strip of its own (there three in a box), its place is worked out on the card, and the light falls on a
// surface by its slope, which is read from the depth's neighbours, and brings out the surface's own colours.
//
// One colour runs through a spark's life: a hot body's light, over ten times what the picture can show, comes out white by the curve
// at the end (Finish), then yellow, orange, a dark red, as it gets less. Written for this.
namespace rv::sparks {

inline constexpr const char kSparkHlsl[] = R"HLSL(
cbuffer Sparks : register(b1) {
    float4 eyeAt;      // the eye in the world; w: the world's clock
    float4 eyeRight;   // w: glow
    float4 eyeUp;      // w: bright
    float4 eyeAhead;   // w: size
    float4 lightAt[3]; // in the eye's axes; w: how far it reaches
    float4 lightBox[3];// left, bottom, right, top in the picture, -1..1
    float4 lightHow[3];// power
    float4 lineA[4];   // the lines that are asked, in the eye's axes
    float4 lineB[4];
};

struct Spark {
    float3 at; float born;
    float3 way; float life;
    float drag, size, bright, kind;
    float floorY, lands, seed, gold;
};
StructuredBuffer<Spark> spark : register(t1);

// The same as PlaceOf in SparkMath.h (sparks_selftest holds the two against each other).
float3 Fly(float3 p, float3 v, float drag, float t) {
    float k = max(drag, 0.05), steady = -9.81 / k, gone = (1.0 - exp(-k * t)) / k;
    return p + float3(v.x * gone, steady * t + (v.y - steady) * gone, v.z * gone);
}
float3 PlaceOf(Spark s, float age) {
    float3 p;
    if (age <= s.lands) {
        p = Fly(s.at, s.way, s.drag, age);
    } else {
        float k = max(s.drag, 0.05), steady = -9.81 / k, left = exp(-k * s.lands);
        float3 v = float3(s.way.x * left, steady + (s.way.y - steady) * left, s.way.z * left);
        p = Fly(Fly(s.at, s.way, s.drag, s.lands), float3(v.x * 0.55, -v.y * 0.36, v.z * 0.55), s.drag, age - s.lands);
        p.y = max(p.y, s.floorY);
    }
    if (s.kind == 1.0) {
        float wide = 0.30 * (1.0 - exp(-0.9 * age)), a = s.seed * 6.2831853;
        p += float3(sin(2.3 * age + a) - sin(a), 0.6 * (sin(3.1 * age + 2.0 * a) - sin(2.0 * a)), cos(1.9 * age + 3.0 * a) - cos(3.0 * a)) * wide;
    }
    return p;
}
float3 View(float3 p) {
    float3 d = p - eyeAt.xyz;
    return float3(dot(d, eyeRight.xyz), dot(d, eyeUp.xyz), dot(d, eyeAhead.xyz));
}

struct SparkPixel {
    float4 pos : SV_Position;
    float3 at : AT;                        // metres across it, along it from its tail, z
    nointerpolation float4 size : SIZE;    // its length; where its light ends; its middle's radius; kind
    nointerpolation float4 light : LIGHT;  // the middle's; the glow's; how cool, 0..1; a flare's star
};

static const float2 kCorner[6] = {float2(0, -1), float2(1, -1), float2(0, 1), float2(0, 1), float2(1, -1), float2(1, 1)};

SparkPixel SparkVS(uint id : SV_VertexID, uint n : SV_InstanceID) {
    SparkPixel o;
    o.pos = float4(0, 0, 0, 1);  // nothing: a triangle without a size
    o.at = 0;
    o.size = o.light = 0;
    Spark s = spark[n];
    float2 c = kCorner[id];
    if (s.kind > 2.5) {  // a flare: a flat picture in the air
        float3 p = View(s.at);
        if (p.z < 0.3) return o;
        float most = s.life * 1.15;
        float3 q = p + float3((c.x * 2.0 - 1.0) * most, c.y * most, 0);
        o.pos = float4(q.x * lens.x, q.y * lens.y, 0.5 * q.z, q.z);
        o.at = float3(q.xy - p.xy, p.z);
        o.size = float4(0, s.life, s.life, s.kind);
        o.light = float4(s.bright, s.gold, 0, s.seed);
        return o;
    }
    float age = eyeAt.w - s.born;
    if (age < 0.0 || age >= s.life) return o;
    float h = age / s.life, left = 1.0 - h;
    bool ember = s.kind == 1.0, drop = s.kind == 2.0;
    float back = ember ? 0.014 : drop ? 0.016 : 0.030;  // seconds of its way that are seen behind it
    float3 a = View(PlaceOf(s, max(age - back, 0.0))), b = View(PlaceOf(s, age));
    if (a.z < 0.25 || b.z < 0.25) return o;  // the last hand's breadth before the eye
    float size = s.size * eyeAhead.w * (drop ? 0.55 + 0.45 * left : 1.0);
    // How hot it is: white-hot for a good part of its life; an ember comes in orange and goes out slowly.
    float heat = ember ? 4.2 * left * smoothstep(0.0, 0.04, h) : drop ? 12.0 * pow(abs(left), 1.3) : 13.0 * pow(abs(left), 1.5);
    heat += ember ? 0.0 : 16.0 * exp(-age / 0.09);  // the first tenth of a second: white
    float3 way = b - a;
    float whole = length(way);
    float3 u = whole > 1e-4 ? way / whole : float3(1, 0, 0);
    float3 v = cross(u, b);
    float off = length(v);
    v = off > 1e-4 ? v / off : normalize(cross(u, float3(0.3, 1, 0.2)));
    float3 end = c.x > 0.5 ? b : a;
    float px = end.z * lens.z / lens.x;
    // The halo: some radiuses wide, never under 7 pixels, and never over two and a half degrees: near ones would cover the view.
    float glow = eyeRight.w > 0.0 ? min(max(size * (drop ? 6.0 : 9.0), 7.0 * px), 0.045 * b.z) : 0.0;
    float most = max(glow, size * 2.6) + 1.5 * px;
    float3 p = end + u * (c.x > 0.5 ? most : -most) + v * c.y * most;
    o.pos = float4(p.x * lens.x, p.y * lens.y, 0.5 * p.z, p.z);
    o.at = float3(c.y * most, c.x > 0.5 ? whole + most : -most, p.z);
    o.size = float4(whole, glow, size, s.kind);
    // Not into the pilot's eyes: out within the last two metres.
    float open = saturate((b.z - 0.8) / 1.8) * s.bright;
    o.light = float4(heat * eyeUp.w * open, (drop ? 0.20 : 0.13) * sqrt(heat) * eyeRight.w * open, ember ? 0.35 + 0.65 * h : h, 0);
    return o;
}

// A hot body's light, from yellow-white iron to its last red.
float3 Hot(float cool) { return lerp(float3(1.0, 0.50, 0.150), float3(1.0, 0.16, 0.018), saturate(cool * 1.15 - 0.1)); }

float4 SparkPS(SparkPixel i) : SV_Target {
    float z = i.at.z;
    if (i.size.w > 2.5) {
        float2 off = i.at.xy / i.size.y;
        float d = dot(off, off);
        float2 keep = Keep(i.pos.xy, z, i.size.y * 0.9);
        float star = i.light.w * (exp(-3.4 * abs(off.x) - 900.0 * off.y * off.y) + exp(-3.4 * abs(off.y) - 900.0 * off.x * off.x));
        float edge = saturate((1.32 - d) * 1.6);  // out before the edge of its square
        float3 light = float3(1.0, 0.93, 0.82) * (i.light.x * (7.0 * exp(-55.0 * d) + 1.8 * star)) +
                       float3(1.0, 0.52, 0.17) * (i.light.y * (2.2 * exp(-38.0 * d) + 0.34 * exp(-5.5 * d) * (0.4 + 0.6 * eyeRight.w)));
        light *= keep.y * edge * saturate((z - 0.8) / 1.8);
        if (dot(light, 1.0) < 0.0015) discard;
        return Finish(light, i.pos.xy);
    }
    float whole = i.size.x, along = clamp(i.at.y, 0.0, whole), px = z * lens.z / lens.x;
    // A tail only where there is a way: a slow one is round.
    float t = whole > 1e-4 ? lerp(1.0, along / whole, saturate(whole / ((i.size.w == 2.0 ? 1.7 : 5.0) * max(i.size.z, 0.7 * px)) - 0.2)) : 1.0, over = i.at.y - along;
    float d2 = i.at.x * i.at.x + over * over;
    if (d2 > max(i.size.y * i.size.y, 7.0 * (i.size.z * i.size.z + px * px))) discard;  // the corners
    // Its middle, thinner to its tail; a drop is one with a tail, drawn out to nothing. Never thinner than a pixel: a thinner one is dimmer instead, though not by all of it.
    float core = i.size.z * (i.size.w == 2.0 ? lerp(0.12, 1.0, sqrt(t)) : lerp(0.62, 1.0, t)), wide = sqrt(core * core + 0.42 * px * px);
    float hot = i.light.x * pow(abs(core / wide), 0.8) * exp(-1.1 * d2 / (wide * wide)) * lerp(0.10, 1.0, t * t);
    float2 keep = Keep(i.pos.xy, z, max(i.size.y * 1.2, 0.10));
    float halo = 0.0;
    if (i.size.y > 0.0) {
        float g = saturate(1.0 - d2 / (i.size.y * i.size.y));
        halo = i.light.y * g * g * (0.10 + 0.90 * exp(-sqrt(d2) / (0.30 * i.size.y))) * lerp(0.35, 1.0, t);
    }
    float3 light = Hot(i.light.z) * hot * keep.x + Hot(i.light.z * 0.8 + 0.12) * halo * keep.y;
    return Finish(light, i.pos.xy);
}

// ---- The light on the scene --------------------------------------------------------------------------------------------------------

struct LightPixel {
    float4 pos : SV_Position;
    nointerpolation uint n : N;
};
LightPixel LightVS(uint id : SV_VertexID, uint n : SV_InstanceID) {
    LightPixel o;
    float2 c = kCorner[id];
    float4 b = lightBox[n];
    o.pos = float4(lerp(b.x, b.z, c.x), c.y < 0.0 ? b.y : b.w, 0.5, 1.0);
    o.n = n;
    return o;
}
float Metres(int2 q) { return depth.y / max(sceneDepth.Load(int3(clamp(q, int2(0, 0), int2(pixel.zw)), 0)) - depth.x, 1e-7); }

// How much of the light comes to what is seen at this pixel. The surface's slope is that of its nearer neighbours, so an edge has none
// of what is behind it.
float Falls(LightPixel i) {
    int2 q = int2(i.pos.xy * pixel.xy);
    float4 L = lightAt[i.n];
    float z = Metres(q);
    if (abs(z - L.z) > L.w) return 0.0;
    float2 one = 2.0 / (pixel.zw + 1.0), ndc = float2((q.x + 0.5) * one.x - 1.0, 1.0 - (q.y + 0.5) * one.y);
    float3 p = float3(ndc / lens.xy, 1.0) * z;
    float3 to = L.xyz - p;
    float d2 = dot(to, to);
    if (d2 > L.w * L.w) return 0.0;
    float zl = Metres(q - int2(1, 0)), zr = Metres(q + int2(1, 0)), zu = Metres(q - int2(0, 1)), zd = Metres(q + int2(0, 1));
    
    float3 x = abs(zr - z) < abs(z - zl) ? float3((ndc + float2(one.x, 0)) / lens.xy, 1.0) * zr - p : p - float3((ndc - float2(one.x, 0)) / lens.xy, 1.0) * zl;
    float3 y = abs(zu - z) < abs(z - zd) ? float3((ndc + float2(0, one.y)) / lens.xy, 1.0) * zu - p : p - float3((ndc - float2(0, one.y)) / lens.xy, 1.0) * zd;
    float3 n = cross(x, y);
    n = -n / max(length(n), 1e-9);  // to the eye
    float faces = saturate((dot(n, to) / sqrt(max(d2, 1e-4)) + 0.22) / 1.22);
    float fall = saturate(1.0 - d2 / (L.w * L.w)), soft = 0.30 * L.w;
    return lightHow[i.n].x * faces * fall * fall / (1.0 + d2 / (soft * soft));
}
// The surface's own colours, brighter: the picture times 1 + this.
float4 LightOwnPS(LightPixel i) : SV_Target {
    float much = Falls(i);
    if (much < 0.012) discard;  // most of the box: nothing is written there
    return float4(saturate(float3(1.0, 0.62, 0.32) * (2.4 * much)), 1.0);
}
// And the light itself, for what is nearly black.
float4 LightPS(LightPixel i) : SV_Target {
    float much = Falls(i);
    if (much < 0.004) discard;
    float2 at = i.pos.xy;
    return Finish(float3(1.0, 0.52, 0.20) * (0.17 * much), at);
}

// ---- What the picture is along the lines (SparkContact.h) -------------------------------------------------------------------------------

float4 AskVS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0); }
float4 AskPS(float4 pos : SV_Position) : SV_Target {
    uint n = uint(pos.y);
    float3 p = lerp(lineA[n].xyz, lineB[n].xyz, floor(pos.x) / 95.0);
    if (p.z < 0.3) return 0.0;
    float2 size = pixel.zw + 1.0;
    float2 at = float2(p.x * lens.x / p.z * 0.5 + 0.5, 0.5 - p.y * lens.y / p.z * 0.5) * size;
    int2 q = int2(floor(at));
    if (any(q < int2(1, 3)) || any(q > int2(size) - int2(4, 2))) return 0.0;
    return float4(Metres(q), Metres(q + int2(2, 0)), Metres(q - int2(0, 2)), 1.0);
}
)HLSL";

}  // namespace rv::sparks
