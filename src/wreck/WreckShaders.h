#pragma once

// The pieces and the molten faces of an enemy cut apart, in a finished picture (wreck/WreckPass.cpp). Written for this mod.

namespace rv::wreck {

inline constexpr char kWreckHlsl[] = R"(
cbuffer Eye : register(b0) {
    float4 lens;    // p00, p11; the scene's depth as drawn: d = z + w / metres
    float4 size;    // the picture's, the depth's
    float4 how;     // is there a depth, is the target linear
    float4 up;      // the world's up, as the eye sees it
};
cbuffer Shot : register(b1) {
    float4 colour;  // as the game showed that body last; the age in seconds
    uint4 where;    // its first piece in `rows`
};
Texture2D<float> scene : register(t0);
StructuredBuffer<float4> rows : register(t1);

struct In { float3 at : AT; float4 n : N; float edge : EDGE; uint piece : PIECE; };
struct Out {
    float4 pos : SV_POSITION;
    float3 v : V;       // from the eye, metres
    float3 n : FACING;
    float3 own : OWN;   // from the body's origin, as it stood: what the dirt sticks to
    float edge : EDGE;
};

Out VSMain(In i) {
    const uint p = (where.x + (i.piece & 0xFFFF)) * 3;
    const float4 a = float4(i.at, 1);
    Out o;
    o.v = float3(dot(rows[p], a), dot(rows[p + 1], a), dot(rows[p + 2], a));
    o.n = float3(dot(rows[p].xyz, i.n.xyz), dot(rows[p + 1].xyz, i.n.xyz), dot(rows[p + 2].xyz, i.n.xyz));
    o.pos = float4(o.v.x * lens.x, o.v.y * lens.y, 0.05, o.v.z);
    o.own = i.at;
    o.edge = i.edge;
    return o;
}

float Hash(float3 p) {
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.x + p.y) * p.z);
}
float Noise(float3 p) {
    const float3 i = floor(p), f = p - i, u = f * f * (3 - 2 * f);
    return lerp(lerp(lerp(Hash(i), Hash(i + float3(1, 0, 0)), u.x), lerp(Hash(i + float3(0, 1, 0)), Hash(i + float3(1, 1, 0)), u.x), u.y),
                lerp(lerp(Hash(i + float3(0, 0, 1)), Hash(i + float3(1, 0, 1)), u.x), lerp(Hash(i + float3(0, 1, 1)), Hash(i + float3(1, 1, 1)), u.x), u.y), u.z);
}
float3 Linear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(abs((c + 0.055) / 1.055), 2.4); }
float3 Display(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1 / 2.4) - 0.055; }

// What of the scene is in front. `slack`: metres and a share of the way: the game's own hull lies in the same place as a face's rim.
void Hidden(float4 pos, float z, float slack) {
    if (how.x < 0.5) return;
    const float k = scene.Load(int3(pos.xy / size.xy * size.zw, 0)) - lens.z;
    const float metres = k > 1e-7 ? lens.w / k : 1e7;
    if (metres < z * (1 - 0.002 * slack) - 0.02 * slack) discard;
}

float4 BodyPS(Out i) : SV_TARGET {
    Hidden(i.pos, i.v.z, 1);
    const float3 toEye = -normalize(i.v);
    float3 n = normalize(i.n);
    if (dot(n, toEye) < 0) n = -n;
    // On the whole the colour the game had, lighter on top and to the eye, with the soot of what killed it.
    const float light = 0.55 + 0.45 * (dot(n, up.xyz) * 0.5 + 0.5) + 0.25 * saturate(dot(n, toEye));
    const float soot = lerp(0.5, 1.12, smoothstep(0.25, 0.75, Noise(i.own * 1.3) * 0.7 + Noise(i.own * 5.1) * 0.3));
    const float3 c = saturate(colour.rgb * light * soot);
    return float4(how.y > 0.5 ? Linear(c) : c, 1);
}

// The blade's cut: white-hot, orange from the middle, dark metal after some three seconds; the rim cools last.
float4 FacePS(Out i) : SV_TARGET {
    Hidden(i.pos, i.v.z, 3);
    const float rim = exp(-max(i.edge, 0) * 5);
    const float grain = Noise(i.own * 4) * 0.6 + Noise(i.own * 15) * 0.4;
    const float heat = exp(-colour.a * lerp(1.45, 0.85, saturate(rim + grain * 0.4))) * (0.78 + 0.3 * rim + 0.25 * (grain - 0.5));
    const float3 metal = (0.015 + 0.03 * grain) * float3(1, 0.97, 0.95);
    const float3 glow = float3(1.0, 0.24, 0.035) * 2.6 * pow(saturate(heat), 1.7) + float3(0.35, 0.62, 0.5) * 1.6 * pow(saturate(heat), 5);
    const float3 c = saturate(metal + glow);
    return float4(how.y > 0.5 ? c : Display(c), 1);
}
)";

}  // namespace rv::wreck
