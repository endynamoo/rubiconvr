#pragma once
// Our slash's shader (HLSL), compiled behind the blade's (blade/BladeShaders.h: the picture's numbers in b0, Keep and
// Finish). No buffers but the numbers: every piece is a flat strip around a line in the eye's space, turned to the eye, and
// where each is follows from its number, the slash's seed and its age. So both eyes see the same sparks.
//
// The times and the looks are those of the game's own slash in the run65 recording (docs/SWORD-SLASH.md). Written for this.
namespace rv::slash {

inline constexpr const char kSlashHlsl[] = R"HLSL(
cbuffer Slash : register(b1) {
    float4 sCentre;
    float4 sLine;
    float4 sNormal;
    float4 sAway;
    float4 sColour;
    float4 sDown;
    float4 sSeed;
};

float Rnd(uint i, uint k) {
    uint x = i * 7919u + k * 104729u + uint(sSeed.x) * 1299709u;
    for (int n = 0; n < 2; ++n) {
        uint s = x * 747796405u + 2891336453u;
        uint w = ((s >> ((s >> 28) + 4u)) ^ s) * 277803737u;
        x = (w >> 22) ^ w;
    }
    return float(x) / 4294967295.0;
}
float Way(uint i, uint k) { return Rnd(i, k) * 2.0 - 1.0; }  // -1..1

struct Strip {
    float3 a, b;     // its line, in the eye's space
    float2 core;     // the white's radius at either end
    float glow;      // where its glow ends
    float white, green;
    float hot;       // 0 the white is green, 1 it is white
    float2 ends;     // how much of its length it takes to come up from either end: 0 blunt, over 0 drawn out
    float2 left;     // how bright either end is
};

struct Pixel {
    float4 pos : SV_Position;
    float3 at : AT;                               // metres across it, along it from a, z
    nointerpolation float4 size : SIZE;           // its length; the glow's end; the core's radius at a and b
    nointerpolation float4 light : LIGHT;         // white, green, hot, blunt
    nointerpolation float4 ends : ENDS;           // ends, left
};

static const float3 kNo = float3(0, 0, 0);

// A stab (docs/SWORD-SLASH.md "A stab"): L is the way the blade went in. A lance of light along it, a ring that opens around the
// point, and what flies goes ahead in the air, or back out of the wound.
Strip StabPiece(uint i, float t, float arm, float k, float thick, float3 C, float3 L, float3 N, float3 A) {
    Strip s;
    s.a = s.b = kNo;
    s.core = 0;
    s.glow = s.white = s.green = 0;
    s.hot = 1;
    s.ends = 0;
    s.left = 1;
    float front = lerp(-1.0, 1.0, saturate(t / 0.045)), hit = sDown.w;
    if (i == 0) {  // the lance: broad in its middle, a point ahead
        float on = 1.0 - smoothstep(0.05, 0.20, t);
        s.a = C - L * arm * 0.8;
        s.b = C + L * arm * front;
        s.core = float2(0.12, 0.30) * thick * (0.3 + 0.7 * on);
        s.glow = 1.3 * thick;
        s.white = 3.2 * on;
        s.green = 0.9 * on;
        s.ends = float2(0.55, 0.35);
        return s;
    }
    if (i == 1) {  // what stays of it: a hairline
        s.a = C - L * arm * 0.8;
        s.b = C + L * arm * front;
        s.core = thick * (0.014 + 0.10 * exp(-t / 0.09));
        s.glow = thick * (0.28 + 0.9 * exp(-t / 0.12));
        s.white = 2.6 * exp(-t / 0.36);
        s.green = 1.2 * exp(-t / 0.16) + 0.08;
        s.hot = 1.0 - 0.60 * smoothstep(0.15, 0.80, t);
        s.ends = 0.35;
        s.left = float2(1.0 - smoothstep(0.35, 0.70, t), 1.0 - smoothstep(0.62, 0.90, t));
        return s;
    }
    if (i == 2) {
        float on = hit * (1.0 - smoothstep(0.04, 0.26, t));
        s.a = s.b = C;
        s.core = 0.46 * k * (0.4 + 0.6 * on);
        s.glow = 3.6 * k;
        s.white = 4.0 * on;
        s.green = 1.3 * on;
        return s;
    }
    i -= 3;
    if (i < 26) {  // the ring: each part fades into the next over half its length, so no joint is seen
        // Plasma, not a hoop: broken, ragged, and gone before it is a circle one could look at.
        float on = (1.0 - smoothstep(0.07, 0.34, t)) * (0.12 + 1.1 * Rnd(i, 45) * Rnd(i / 4, 46)), open = 1.0 - exp(-t / 0.11);
        float r = k * (0.35 + (3.0 + 1.4 * hit) * open) * (1.0 + 0.10 * Way(i / 3, 47) * open), step1 = 6.2831853 / 26.0;
        float a0 = (float(i) - 0.5) * step1, a1 = (float(i) + 1.5) * step1;
        float3 mid = C - L * k * 0.5 * open * hit;
        s.a = mid + (N * cos(a0) + A * sin(a0)) * r;
        s.b = mid + (N * cos(a1) + A * sin(a1)) * r;
        s.core = thick * (0.03 + 0.12 * exp(-t / 0.08));
        s.glow = thick * (0.35 + 0.5 * open);
        s.white = 2.4 * on;
        s.green = 1.3 * on;
        s.hot = 0.55 * saturate(on);
        s.ends = 0.5;
        return s;
    }
    i -= 26;
    if (i < 110) {  // sparks: a narrow cone ahead, or a wide one back out of the wound
        float life = 0.18 + 0.50 * Rnd(i, 11), age = t - 0.02, on = saturate(1.0 - age / life) * step(0.0, age) * step(Rnd(i, 12), sColour.w * (0.45 + 0.55 * hit));
        float turn = 6.2831853 * Rnd(i, 15), wide = lerp(0.22, 0.85, hit) * sqrt(Rnd(i, 16));
        float3 way = normalize(L * lerp(1.0, -1.0, hit) + (N * cos(turn) + A * sin(turn)) * wide);
        float far = (5.0 + 26.0 * Rnd(i, 17)) * (1.0 - exp(-3.5 * max(age, 0.0))) / 3.5;
        float3 p = C + way * far * k + sDown.xyz * 1.6 * age * age * k;
        s.a = p - way * k * (0.15 + 1.5 * Rnd(i, 20) * Rnd(i, 33)) * (0.25 + 0.75 * on);
        s.b = p;
        s.core = k * 0.017;
        s.glow = k * 0.10;
        s.white = 3.0 * sqrt(on);
        s.green = 0.3 * on;
        s.ends = float2(0.6, 0.05);
        return s;
    }
    i -= 110;
    if (i < 70) {  // glowing balls out of the wound, falling; in the air only a few
        float life = 0.28 + 0.45 * Rnd(i, 21), age = t - 0.045, on = saturate(1.0 - age / life) * step(0.0, age) * step(Rnd(i, 22), sColour.w * (0.2 + 0.8 * hit));
        float turn = 6.2831853 * Rnd(i, 24);
        float3 way = normalize(L * lerp(1.0, -0.8, hit) + (N * cos(turn) + A * sin(turn)) * (0.3 + 0.9 * Rnd(i, 26)));
        float far = (3.0 + 30.0 * Rnd(i, 27) * Rnd(i, 28)) * (1.0 - exp(-4.0 * max(age, 0.0))) / 4.0;
        s.a = s.b = C + way * far * k + sDown.xyz * (2.6 * age * age + 0.2 * age) * k;
        s.core = k * (0.026 + 0.105 * Rnd(i, 30) * Rnd(i, 31)) * sqrt(on);
        s.glow = s.core.x * 2.6 + 0.10 * k;
        s.white = 3.0 * (on > 0.0 ? 1.0 : 0.0);
        s.green = 0.9 * on;
        return s;
    }
    return s;  // no lightning: the ring is enough
}

Strip Piece(uint i) {
    Strip s;
    float t = sNormal.w, arm = sCentre.w, k = sSeed.y, thick = sLine.w;  // arm: half its length
    float3 C = sCentre.xyz, L = sLine.xyz, N = sNormal.xyz, A = sAway.xyz;
    if (sSeed.z > 0.5) return StabPiece(i, t, arm, k, thick, C, L, N, A);
    // It runs along its line in the first moment.
    float front = lerp(-1.0, 1.0, saturate(t / 0.055));
    s.a = s.b = kNo;
    s.core = 0;
    s.glow = s.white = s.green = 0;
    s.hot = 1;
    s.ends = 0;
    s.left = 1;
    if (i == 0) {  // the sheet: broad, nearly white, a blunt front
        float on = 1.0 - smoothstep(0.045, 0.13, t);
        s.a = C - L * arm;
        s.b = C + L * arm * front;
        s.core = float2(1.25, 0.36) * thick * (0.35 + 0.65 * on);
        s.glow = 1.9 * thick;
        s.white = 3.4 * on;
        s.green = 0.7 * on;
        s.ends = float2(0.25, 0.0);
        return s;
    }
    if (i == 1) {  // the line: soon thin, white in its middle, green further out; its far end goes first
        s.a = C - L * arm;
        s.b = C + L * arm * front;
        s.core = thick * (0.016 + 0.16 * exp(-t / 0.085));
        s.glow = thick * (0.30 + 1.2 * exp(-t / 0.12));
        s.white = 3.0 * exp(-t / 0.42);
        s.green = 1.5 * exp(-t / 0.14) + 0.10;
        s.hot = 1.0 - 0.60 * smoothstep(0.15, 0.80, t);
        s.ends = float2(0.30, front < 1.0 ? 0.06 : 0.30);
        s.left = float2(1.0 - smoothstep(0.62, 0.90, t), 1.0 - smoothstep(0.42, 0.80, t));
        return s;
    }
    if (i == 2) {  // the flash of a touch
        float on = sDown.w * (1.0 - smoothstep(0.04, 0.26, t));
        s.a = s.b = C;
        s.core = 0.42 * k * (0.4 + 0.6 * on);
        s.glow = 3.4 * k;
        s.white = 4.0 * on;
        s.green = 1.3 * on;
        return s;
    }
    i -= 3;
    if (i < 26) {  // fine threads that drift apart
        float life = 0.16 + 0.34 * Rnd(i, 1), age = t - 0.03, on = saturate(1.0 - age / life) * step(0.0, age);
        float at = Way(i, 2) * abs(Way(i, 3)) * 0.75;
        float open = k * (0.08 + 0.42 * sqrt(max(age, 0.0) / 0.35));
        float3 way = normalize(L + N * Way(i, 4) * 0.035 + A * Way(i, 5) * 0.035);
        float3 mid = C + L * arm * at + (N * Way(i, 6) + A * Way(i, 7) * 0.6) * open;
        float reach = k * (0.8 + 5.0 * Rnd(i, 8) * Rnd(i, 10));
        s.a = mid - way * reach;
        s.b = mid + way * reach;
        s.core = thick * (0.010 + 0.022 * Rnd(i, 9));
        s.glow = thick * 0.16;
        s.white = (0.7 + 1.6 * Rnd(i, 9)) * on * step(at, front);
        s.green = 0.35 * on * step(at, front);
        s.ends = 0.45;
        return s;
    }
    i -= 26;
    if (i < 110) {  // long thin sparks along it
        float at = Way(i, 13) * 0.75;
        float life = 0.16 + 0.48 * Rnd(i, 11), age = t - 0.02, on = saturate(1.0 - age / life) * step(0.0, age) * step(Rnd(i, 12), sColour.w) * step(at, front);
        float3 way = normalize(L * (Rnd(i, 14) < 0.7 ? 1.0 : -1.0) + N * Way(i, 15) * abs(Way(i, 32)) * 0.7 + A * Way(i, 16) * 0.4);
        float far = (4.0 + 24.0 * Rnd(i, 17)) * (1.0 - exp(-3.5 * max(age, 0.0))) / 3.5;
        float3 p = C + L * arm * at + (N * Way(i, 18) + A * Way(i, 19)) * 0.45 * k + way * far * k + sDown.xyz * 1.6 * age * age * k;
        s.a = p - way * k * (0.15 + 1.5 * Rnd(i, 20) * Rnd(i, 33)) * (0.25 + 0.75 * on);
        s.b = p;
        s.core = k * 0.017;
        s.glow = k * 0.10;
        s.white = 3.0 * sqrt(on);
        s.green = 0.3 * on;
        s.ends = float2(0.6, 0.05);
        return s;
    }
    i -= 110;
    if (i < 70) {  // glowing balls out of its middle, falling
        float life = 0.25 + 0.42 * Rnd(i, 21), age = t - 0.045, on = saturate(1.0 - age / life) * step(0.0, age) * step(Rnd(i, 22), sColour.w);
        float side = Rnd(i, 23) < 0.6 ? 1.0 : -1.0;
        float3 way = N * side * (0.35 + 0.65 * Rnd(i, 24)) + L * Way(i, 25) * 0.55 + A * Way(i, 26) * 0.5;
        float far = (4.0 + 42.0 * Rnd(i, 27) * Rnd(i, 28)) * (1.0 - exp(-4.0 * max(age, 0.0))) / 4.0;
        float3 p = C + L * Way(i, 29) * 1.2 * k + way * far * k + sDown.xyz * (2.6 * age * age + 0.2 * age) * k;
        s.a = s.b = p;
        s.core = k * (0.026 + 0.105 * Rnd(i, 30) * Rnd(i, 31)) * sqrt(on);
        s.glow = s.core.x * 2.6 + 0.10 * k;
        s.white = 3.0 * (on > 0.0 ? 1.0 : 0.0);
        s.green = 0.9 * on;
        return s;
    }
    i -= 70;
    {  // two bolts of lightning beside it, another shape thirty times a second
        uint bolt = i / 24, part = i % 24, beat = uint(t * 30.0);
        float on = (1.0 - smoothstep(0.10, 0.30, t)) * step(0.03, t) * (0.55 + 0.45 * Rnd(bolt + 2 * beat, 41));
        float side = bolt == 0 ? 1.0 : -1.0, from = bolt == 0 ? -0.36 : 0.08, to = bolt == 0 ? 0.06 : 0.42;
        float3 p[2];
        for (uint e = 0; e < 2; ++e) {
            uint n = part + e, id = bolt * 64 + n + beat * 257;
            float x = float(n) / 24.0, turn = float(n % 6) / 6.0;
            // A slow wandering, from one of five places to the next, and a quick jitter on it.
            float slow = lerp(Way(bolt * 64 + n / 6, 42), Way(bolt * 64 + n / 6 + 1, 42), turn);
            p[e] = C + L * arm * lerp(from, to, x) + N * k * (side * 0.16 + 0.50 * slow + 0.10 * Way(id, 43)) + A * k * 0.16 * Way(id, 44);
        }
        s.a = p[0];
        s.b = p[1];
        s.core = thick * 0.013;
        s.glow = thick * 0.17;
        s.white = 1.6 * on;
        s.green = 0.7 * on;
        s.hot = 0.45;
        return s;
    }
}

Pixel SlashVS(uint id : SV_VertexID, uint piece : SV_InstanceID) {
    static const float2 kCorner[6] = {float2(0, -1), float2(1, -1), float2(0, 1), float2(0, 1), float2(1, -1), float2(1, 1)};
    Strip s = Piece(piece);
    Pixel o;
    o.pos = float4(0, 0, 0, 1);  // nothing: a triangle without a size
    o.at = 0;
    o.size = o.light = o.ends = 0;
    if (s.white + s.green <= 0.002) return o;
    float3 way = s.b - s.a;
    float whole = length(way);
    float3 u = whole > 1e-4 ? way / whole : float3(1, 0, 0);
    // Across the line and across the way one looks at it: the same at both ends.
    float3 v = cross(u, s.a);
    float off = length(v);
    v = off > 1e-4 ? v / off : normalize(cross(u, float3(0.3, 1, 0.2)));
    // Never thinner than a pixel and its edges, wherever it is.
    float2 c = kCorner[id];
    float3 end = c.x > 0.5 ? s.b : s.a;
    float px = max(end.z, 0.0) * lens.z / lens.x;
    float most = max(s.glow, max(s.core.x, s.core.y) * 2.4) + 1.5 * px;
    float3 p = end + u * (c.x > 0.5 ? most : -most) + v * c.y * most;
    o.pos = float4(p.x * lens.x, p.y * lens.y, 0.5 * p.z, p.z);
    o.at = float3(c.y * most, c.x > 0.5 ? whole + most : -most, p.z);
    o.size = float4(whole, s.glow, s.core);
    o.light = float4(s.white, s.green, s.hot, piece == 0 && sSeed.z < 0.5 ? 1.0 : 0.0);
    o.ends = float4(s.ends, s.left);
    return o;
}

float4 SlashPS(Pixel i) : SV_Target {
    float whole = i.size.x, along = clamp(i.at.y, 0.0, whole), z = i.at.z;
    float x = whole > 1e-4 ? along / whole : 0.5, px = z * lens.z / lens.x;
    float over = i.at.y - along;
    float d = length(float2(i.at.x, over));
    float core = lerp(i.size.z, i.size.w, x);
    // Never thinner than a pixel: a thinner one is dimmer instead, though not by all of it, or it would be gone too soon.
    float size = sqrt(core * core + 0.45 * px * px);
    float white = i.light.x * sqrt(core / size) * exp(-1.3 * d * d / (size * size));
    float g = saturate(1.0 - d * d / (i.size.y * i.size.y));
    float green = i.light.y * g * g * (0.12 + 0.88 * exp(-d / (0.22 * i.size.y)));
    if (i.light.w > 0.5) {  // the sheet: flat, streaked along, its edges sharp and its front cut off straight
        float q = i.at.x / size;
        float runs = 0.72 + 0.16 * sin(q * 7.0 + 1.1 * sin(i.at.y * 0.5)) + 0.12 * sin(q * 19.0 + i.at.y * 0.3);
        white = i.light.x * runs * (1.0 - smoothstep(0.80, 1.0, abs(q))) * saturate(0.5 - over / max(px, 0.01));
        float e = max(abs(i.at.x) - size, 0.0) + max(over, 0.0) * 2.0;
        green = i.light.y * g * exp(-e / 0.30);
    }
    float bright = lerp(i.ends.z, i.ends.w, x);
    // Drawn out to nothing at its ends, or blunt there.
    if (i.ends.x > 0.0) bright *= smoothstep(0.0, i.ends.x, x);
    if (i.ends.y > 0.0) bright *= smoothstep(0.0, i.ends.y, 1.0 - x);
    // White in its middle, green further out.
    float mid = 1.0 - abs(2.0 * x - 1.0);
    float hot = saturate(i.light.z + (1.0 - i.light.z) * mid * 0.6);
    float2 keep = Keep(i.pos.xy, z, max(i.size.y, 0.05) * 0.8);
    float3 light = lerp(sColour.rgb * 1.5, float3(1.0, 1.0, 1.0), hot) * white * keep.x + sColour.rgb * green * keep.y;
    light *= bright * sAway.w * saturate((z - 0.4) / 0.8);  // not into the pilot's eyes
    return Finish(light, i.pos.xy);
}
)HLSL";

}  // namespace rv::slash
