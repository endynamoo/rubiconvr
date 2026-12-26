#pragma once
// Comfort, the anchors' shaders (HLSL, compiled at run time by the system's d3dcompiler_47.dll, as slash/SlashShaders.h). Four things, all of them flat
// pieces with smooth edges of their own, since the picture they go into has one sample a pixel:
//   the cockpit   faces of comfort/AnchorsShape.h; where a face ends against the outside, a strip one pixel wide carries it on and out
//   the marks     the horizon's line and ticks, the crosses: a hairline of a constant width in pixels, light with a dark rim
//   the visor     a rim fixed to the head
// Paint, screws and the thin light are worked out for each pixel in the pilot's metres; whatever is finer than a pixel fades out instead of glittering.
// The colours are linear and multiplied by how solid they are. Written for this.
namespace rv::comfort::anchors {

inline constexpr const char kAnchorsHlsl[] = R"HLSL(
cbuffer Eye : register(b0) {
    float4 toView[3];
    float4 lens;
    float4 depth;
    float4 pixel;
    float4 eye;
    float4 show;
    float4 sky[3];
    float4 sun;
    float4 visor;
    float4 gleam;
};
struct Face {
    float3 corner[4];
    float3 normal;
    float3 beside[4];
    float along, skin, kind, seed, whole;
};
struct Mark {
    float3 at;
    float kind;
    float3 half_;
    float seed;
};
Texture2D<float> sceneDepth : register(t0);
StructuredBuffer<Face> faces : register(t1);
StructuredBuffer<Mark> marks : register(t2);
Texture2D<float4> wear : register(t3);  // a quarter of a metre of it, over and over: patches, spots, grain, scratches (comfort/AnchorsShape.h Wear)
SamplerState nearest : register(s0);    // held at the edges
SamplerState smooth_ : register(s1);    // round and round, between its sizes

static const float3 kCool = float3(0.30, 0.74, 1.0);

float3 View(float3 p) {
    float4 q = float4(p, 1.0);
    return float3(dot(toView[0], q), dot(toView[1], q), dot(toView[2], q));
}
float4 Clip(float3 v) { return float4(v.xy * lens.xy, v.z - 0.04, v.z); }

// How much of something z metres away is in front of the game's picture. Before the game's near plane (1 m) nothing of the game's can be.
float Keep(float2 at, float z) {
    [branch] if (depth.z < 0.5 || z * (1.0 - depth.x) < depth.y) return 1.0;
    float2 q = at * pixel.xy - 0.5;
    float2 f = frac(q);
    float4 d = sceneDepth.Gather(nearest, (floor(q) + 1.0) / (pixel.zw + 1.0)) - depth.x;
    float4 s = depth.y / max(d, 1e-7);
    float4 share = float4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
    return dot(saturate((s - z) / (0.02 + 0.006 * z) + 0.6), share);
}

// How solid something is that is seen this clearly. Light is laid over in linear light, where a fifth of a bright picture still shines through black: so half
// clear is metal, with its lamps low, and not glass.
float Solid(float clear_) {
    float open_ = 1.0 - smoothstep(0.0, 0.6, clear_);
    return 1.0 - open_ * open_ * sqrt(open_);
}

// Degrees between where the pilot looks and this, from the middle between the eyes: the same for both.
float Aside(float3 v) {
    v.x -= eye.w;
    return degrees(acos(clamp(v.z / max(length(v), 1e-4), -1.0, 1.0)));
}

float Hash(float3 p) {
    p = frac(p * float3(0.1031, 0.1137, 0.1369));
    p += dot(p, p.yzx + 19.19);
    return frac((p.x + p.y) * p.z);
}

// `light` is linear and already multiplied by `a`. A pattern of less than one step of the display keeps dark slopes from showing rings.
float4 Finish(float3 light, float a, float2 at) {
    float n = frac(52.9829189 * frac(dot(floor(at), float2(0.06711056, 0.00583715)))) - 0.5;
    float3 e = sqrt(saturate(light));
    e = saturate(e + n * saturate(e * 64.0) / 255.0);
    float3 m = e * e;
    if (depth.w < 0.5) {  // laid over the display's own values
        m = m / max(a, 1e-3);
        m = saturate(m <= 0.0031308 ? m * 12.92 : 1.055 * pow(abs(m), 1.0 / 2.4) - 0.055) * a;
    }
    return float4(m, a);
}

float3 SkyAt(float3 n) { return max(float3(dot(sky[0].xyz, n) + sky[0].w, dot(sky[1].xyz, n) + sky[1].w, dot(sky[2].xyz, n) + sky[2].w), 0.0); }

// ---- The cockpit ------------------------------------------------------------------------------------------------------------

struct FrameIn {
    float4 pos : SV_Position;
    float3 p : PLACE;                             // in the seat
    float4 side : SIDES;                          // metres to each of the face's four sides
    float z : AHEAD;
    noperspective float cover : COVER;
    nointerpolation uint face : FACE;
};

static const uint kQuad[6] = {0, 1, 2, 0, 2, 3};

FrameIn FrameVS(uint id : SV_VertexID, uint inst : SV_InstanceID) {
    FrameIn o;
    o.pos = float4(0, 0, 0, 1);
    o.p = 0;
    o.side = 0;
    o.z = 0;
    o.cover = 0;
    o.face = inst;
    Face f = faces[inst];
    float3 middle = (f.corner[0] + f.corner[1] + f.corner[2] + f.corner[3]) * 0.25;
    if (dot(f.normal, eye.xyz - middle) <= 0.0) return o;  // its back
    uint c;
    float2 push = 0.0;
    o.cover = 1.0;
    if (id < 6) {
        c = kQuad[id];
    } else {
        // The strip beyond a side behind which nothing of this solid is seen.
        uint s = (id - 6) / 6, k = (id - 6) % 6, next = (s + 1) & 3;
        float3 a = f.corner[s], b = f.corner[next], n = f.beside[s];
        if (dot(n, n) < 0.5 || dot(n, eye.xyz - (a + b) * 0.5) > 0.0) {
            o.cover = 0.0;
            return o;
        }
        bool far = k == 1 || k == 2 || k == 4;  // at b
        bool over = k == 2 || k == 4 || k == 5;
        c = far ? next : s;
        if (over) {
            // Which way is out, in pixels: at the end that is farther ahead of the eye, since a line stays a line in the picture.
            float3 va = View(a), vb = View(b), at = va.z > vb.z ? va : vb;
            float3 edge = b - a, away = (a + b) * 0.5 - middle;
            away -= edge * (dot(away, edge) / max(dot(edge, edge), 1e-9));
            float3 ve = float3(dot(toView[0].xyz, edge), dot(toView[1].xyz, edge), dot(toView[2].xyz, edge));
            float3 vo = float3(dot(toView[0].xyz, away), dot(toView[1].xyz, away), dot(toView[2].xyz, away));
            float2 size = lens.xy / lens.zw;
            float2 de = (ve.xy * at.z - at.xy * ve.z) * size, dn = (vo.xy * at.z - at.xy * vo.z) * size;
            float2 across = normalize(float2(-de.y, de.x) + 1e-12);
            push = across * (dot(across, dn) < 0.0 ? -1.0 : 1.0) * lens.zw;
            o.cover = 0.0;
        }
    }
    float3 p = f.corner[c], v = View(p);
    o.pos = Clip(v);
    o.pos.xy += push * v.z;
    o.p = p;
    o.z = v.z;
    float4 d;
    for (uint j = 0; j < 4; ++j) {
        float3 a = f.corner[j], e = normalize(f.corner[(j + 1) & 3] - a), t = p - a;
        d[j] = length(t - e * dot(t, e));
    }
    o.side = d;
    return o;
}

// A line `x` metres from its middle, never glittering: thinner than a pixel it is dimmer instead.
float Line(float x, float halfWide, float fw) { return saturate((halfWide - abs(x)) / fw + 0.5) * saturate(2.0 * halfWide / fw + 0.15); }
float Box(float2 q, float2 halfSize, float2 fw) {
    float2 s = saturate((halfSize - abs(q)) / fw + 0.5);
    return s.x * s.y;
}
float Every(float s, float step) { return (frac(s / step) - 0.5) * step; }

struct Stuff {
    float3 paint;
    float metal, gloss;
    float3 glow;
    float dark;   // how much of the light from outside comes to it
    float2 lean;  // its surface leans along u and s
};

// A round screw head: q metres from its middle.
void Screw(inout Stuff m, float2 q, float r, float fw, float turn) {
    float d = length(q), on = saturate((r - d) / fw + 0.5) * saturate(r / fw);
    float ring = saturate(1.0 - abs(d - r) / max(0.0012, fw));
    float2 slot = float2(q.x * cos(turn) + q.y * sin(turn), q.y * cos(turn) - q.x * sin(turn));
    m.paint = lerp(m.paint, float3(0.16, 0.165, 0.17), on);
    m.metal = lerp(m.metal, 0.7, on);
    m.lean += on * q / r * 0.6;
    m.dark *= 1.0 - 0.6 * ring * saturate(r / fw);
    m.dark *= 1.0 - 0.75 * on * saturate(1.0 - max(max(abs(slot.x), abs(slot.y) * 0.58 + abs(slot.x) * 0.5) - r * 0.36, 0.0) / fw);
}

Stuff StuffOf(Face f, float3 p, float u, float s, float halfWide, float edge, float2 fw, float px) {
    Stuff m;
    uint skin = uint(f.skin + 0.5), kind = uint(f.kind + 0.5) & 7u;
    float left = f.whole - s;
    float4 worn = wear.Sample(smooth_, float2(s, u + kind * 0.071) * 4.0 + float2(f.seed * 0.137, f.seed * 0.311));
    float broad = worn.x, small = worn.y;
    m.paint = float3(0.052, 0.057, 0.063);
    m.metal = 0.0;
    m.gloss = 0.50;
    m.glow = 0.0;
    m.dark = 1.0;
    m.lean = 0.0;
    if (skin == 1) m.paint = float3(0.036, 0.039, 0.043);
    if (skin == 2) m.paint = float3(0.006, 0.008, 0.010), m.gloss = 1.0;
    if (skin == 3) m.paint = float3(0.17, 0.175, 0.18), m.metal = 0.55, m.gloss = 0.7;
    if (skin == 4) m.paint = float3(0.013, 0.013, 0.014), m.gloss = 0.16;
    if (skin == 5) m.paint = float3(0.088, 0.094, 0.098);
    // Worn paint: hardly darker here and lighter there, rubbed bare along the edges, a flake gone near some of them, a scratch now and then.
    bool painted = skin != 2 && skin != 3 && skin != 4;
    m.paint *= (0.86 + 0.28 * broad) * (0.94 + 0.12 * small);
    if (painted) {
        float rub = saturate(1.0 - edge / max(0.0026, 1.8 * px));
        rub *= rub * (0.25 + 0.75 * broad);
        float flake = smoothstep(0.0, 0.05, 0.62 * small + 0.38 * broad + 0.10 * (worn.z - 0.5) - 0.70 - edge / 0.030);
        float chip = max(max(0.75 * rub, flake), worn.w * smoothstep(0.4, 0.7, broad) * 0.5);
        m.paint = lerp(m.paint, float3(0.20, 0.20, 0.205), chip);
        m.metal = chip * 0.7;
        m.gloss = lerp(m.gloss * (0.8 + 0.4 * small), 0.6, chip);
    }
    if (f.whole > 0.3) m.dark *= 0.40 + 0.60 * saturate(min(s, left) / 0.045);  // where it goes into another
    float bright = lerp(0.24, 0.62, saturate(sky[1].w * 3.5)) * lerp(0.35, 1.0, show.x);  // the thin light: calm in a dark hall, still there under a bright sky

    // Panels end somewhere: a dark seam with a light lip, all round the solid.
    [branch] if ((skin <= 1 || skin == 6) && f.whole > 0.4) {
        float q = Every(s + 0.05, 0.31);
        m.dark *= 1.0 - 0.85 * Line(q, 0.0011, fw.y);
        m.lean.y += 0.5 * Line(q - 0.0022, 0.0011, fw.y);
    }
    [branch] if (skin == 0 && kind == 0) {
        // The strut's face: a channel with the light in it, and bridges with two screws over it.
        float b = Every(s, 0.155), bridge = saturate((0.0125 - abs(b)) / fw.y + 0.5), run = 1.0 - bridge;
        float in_ = saturate((0.0042 - abs(u)) / fw.x + 0.5) * run;
        m.paint = lerp(m.paint, float3(0.010, 0.011, 0.012), in_);
        m.metal *= 1.0 - in_;
        m.dark *= 1.0 - 0.6 * in_;
        m.lean.x += run * (Line(u - 0.0047, 0.0010, fw.x) - Line(u + 0.0047, 0.0010, fw.x)) * 0.9;
        m.glow += kCool * bright * run * (1.15 * Line(u, 0.00095, fw.x) + 0.035 * exp(-abs(u) / 0.0045));
        m.dark *= 1.0 - 0.7 * Line(abs(b) - 0.0130, 0.0009, fw.y);
        m.paint = lerp(m.paint, m.paint * 1.5, bridge * (1.0 - m.metal));
        Screw(m, float2(abs(u) - halfWide * 0.60, b), 0.0030, px, f.seed + floor(s / 0.155));
    }
    [branch] if (skin == 6 && kind == 0) {
        // The rails: a long shallow recess, open at each seam.
        float b = Every(s + 0.05, 0.31), wide = halfWide * 0.46;
        float in_ = saturate((wide - abs(u)) / fw.x + 0.5) * saturate((abs(b) - 0.016) / fw.y + 0.5);
        m.paint *= 1.0 - 0.45 * in_ * (1.0 - m.metal);
        m.dark *= 1.0 - 0.45 * in_;
        m.lean.x += saturate((abs(b) - 0.016) / fw.y + 0.5) * (Line(u - wide, 0.0010, fw.x) - Line(u + wide, 0.0010, fw.x)) * 0.8;
        Screw(m, float2(u, abs(b) - 0.0075), 0.0030, px, f.seed);
    }
    [branch] if ((skin == 0 || skin == 6) && kind == 2) {
        // Its side: lightened by holes, as a girder is.
        float b = Every(s + 0.02, 0.068), r = halfWide * 0.50, d = length(float2(u, b * 0.72)) , hole = saturate((r - d) / px + 0.5);
        if (f.whole > 0.5) {
            m.paint = lerp(m.paint, float3(0.006, 0.0065, 0.007), hole);
            m.metal *= 1.0 - hole;
            m.dark *= 1.0 - 0.8 * hole;
            m.lean += (1.0 - hole) * saturate(1.0 - (d - r) / 0.0035) * normalize(float2(u, b) + 1e-6) * -0.7;
        }
    }
    [branch] if (skin == 1 && kind == 0) {
        // The rim's lit face: the light along its upper edge, a scale under it, small lamps that never blink.
        float up = halfWide - 0.0065;
        float in_ = saturate((0.0034 - abs(u - up)) / fw.x + 0.5);
        m.paint = lerp(m.paint, float3(0.010, 0.011, 0.012), in_);
        m.metal *= 1.0 - in_;
        m.glow += kCool * bright * (1.0 * Line(u - up, 0.0010, fw.x) + 0.045 * exp(-abs(u - up) / 0.0055));
        float mid = s - 0.5 * f.whole, step_ = 0.0125, n = round(mid / step_), q = mid - n * step_;
        bool tenth = fmod(abs(n), 5.0) < 0.5;
        float tall = tenth ? 0.0036 : 0.0018;
        m.glow += float3(0.55, 0.66, 0.72) * bright * (tenth ? 0.42 : 0.22) * Box(float2(u - (up - 0.0068 - tall), q), float2(tall, 0.00055), fw) * saturate(0.0022 / fw.y);
        float cell = 0.041, c = floor(mid / cell), h = Hash(float3(c, f.seed, 3.7));
        float2 l = float2(u + halfWide * 0.52, mid - (c + 0.5) * cell);
        float slot = Box(l, float2(0.0027, 0.0125), fw), lamp = Box(l - float2(0, -0.0075), float2(0.0015, 0.0032), fw);
        m.paint = lerp(m.paint, float3(0.008, 0.0085, 0.009), slot);
        m.dark *= 1.0 - 0.5 * slot;
        m.lean.x -= 0.8 * Line(l.x + 0.0030, 0.0007, fw.x) * step(abs(l.y), 0.0125);
        float3 hue = h < 0.16 ? float3(1.0, 0.42, 0.06) : h < 0.24 ? float3(0.95, 0.12, 0.05) : h < 0.62 ? kCool : float3(0, 0, 0);
        m.glow += hue * lamp * bright * 0.6;
    }
    [branch] if (skin == 2 && kind == 0) {
        // A small screen, at rest: a frame, bars, a ring. Nothing on it moves, nothing on it is asked to be read.
        float t = s - 0.5 * f.whole;
        float2 q = float2(t, u), half_ = float2(0.5 * f.whole, halfWide);
        float2 fq = fw.yx;
        float rim = 1.0 - Box(q, half_ - 0.0045, fq);
        m.paint = lerp(m.paint, float3(0.055, 0.060, 0.064), rim);
        m.gloss = lerp(m.gloss, 0.4, rim);
        float3 ink = kCool * bright * 0.32;
        float line_ = Box(q, half_ - 0.0095, fq) - Box(q, half_ - 0.0107, fq);
        m.glow += ink * 0.7 * saturate(line_);
        m.glow += ink * 0.05 * (1.0 - rim) * (0.6 + 0.4 * saturate(q.y / half_.y));
        float2 r = q - float2(0.032, 0.0);
        float d = length(r);
        m.glow += ink * (Line(d - 0.0190, 0.0006, px) + 0.6 * Line(d - 0.0125, 0.0005, px));
        m.glow += ink * 0.8 * (Box(r - float2(0, 0), float2(0.0150, 0.0005), fq) + Box(float2(abs(r.x) - 0.0225, r.y), float2(0.0022, 0.0006), fq));
        float row = floor((q.y + 0.021) / 0.0085), y = q.y + 0.021 - (row + 0.5) * 0.0085;
        if (row >= 0.0 && row < 5.0) {
            float long_ = 0.012 + 0.030 * Hash(float3(row, 5.0, 2.0));
            float x = q.x + 0.055;
            m.glow += ink * 1.1 * Box(float2(x - long_ * 0.5, y), float2(long_ * 0.5, 0.0015), fq) * (0.35 + 0.65 * step(0.0, 0.0024 - abs(Every(x, 0.0056))));
            m.glow += ink * 0.25 * Box(float2(x - 0.023, y - 0.0030), float2(0.023, 0.0004), fq);
        }
    }
    if (skin == 4) {
        float rib = Every(s, 0.0105);
        float seen = saturate(0.0045 / fw.y - 0.4);
        if (kind < 1.5) m.lean.y += seen * 0.55 * rib / 0.0053;
        m.dark *= 1.0 - 0.45 * seen * Line(abs(rib) - 0.0052, 0.0009, fw.y);
    }
    [branch] if (skin == 5 && kind == 0 && halfWide > 0.013) {
        // A plate: a groove round it, a screw in each corner, a strip of warning paint and three marks along one side.
        float2 q = float2(u, s - 0.5 * f.whole), h = float2(halfWide, 0.5 * f.whole);
        float inset = min(h.x - abs(q.x), h.y - abs(q.y)) - 0.0042;
        m.dark *= 1.0 - 0.75 * Line(inset, 0.0007, px);
        m.lean += 0.45 * Line(inset - 0.0014, 0.0007, px) * (h.x - abs(q.x) < h.y - abs(q.y) ? float2(-sign(q.x), 0) : float2(0, -sign(q.y)));
        if (f.whole > 0.05) {
            Screw(m, float2(abs(q.x) - h.x + 0.0115, abs(q.y) - h.y + 0.0115), 0.0036, px, f.seed + sign(q.x) + 2.0 * sign(q.y));
            float room = step(0.018, halfWide);
            float band = room * Box(float2(q.x, q.y + h.y - 0.0255), float2(h.x - 0.0085, 0.0034), fw);
            float stripe = saturate((abs(Every(u + s, 0.0095)) - 0.0024) / max(fw.x, fw.y) + 0.5);
            float3 warn = lerp(float3(0.012, 0.012, 0.012), float3(0.30, 0.155, 0.018), stripe) * (0.7 + 0.4 * broad);
            m.paint = lerp(m.paint, warn, band * (1.0 - m.metal) * (0.55 + 0.45 * smoothstep(0.30, 0.42, small)));
            float mark = room * Box(float2(Every(q.x, 0.0062), q.y - h.y + 0.0225), float2(0.0019, 0.0024), fw) * step(abs(q.x + 0.004), 0.0093);
            m.paint = lerp(m.paint, float3(0.34, 0.35, 0.35), 0.7 * mark * (1.0 - m.metal));
        }
    }
    return m;
}

float4 FramePS(FrameIn i) : SV_Target {
    Face f = faces[i.face];
    float u = 0.5 * (i.side.w - i.side.y), halfWide = 0.5 * (i.side.w + i.side.y), s = f.along + i.side.x;
    float px = i.z * lens.z / lens.x;  // metres of a pixel
    float2 fw = max(float2(fwidth(u), fwidth(s)), px * 0.8);
    float3 to = eye.xyz - i.p;
    float far = length(to);
    float3 V = to / far;
    float a = Solid(show.x) * i.cover * lerp(0.12, 1.0, smoothstep(18.0, 30.0, Aside(View(i.p)))) * smoothstep(0.14, 0.30, far) * Keep(i.pos.xy, i.z);
    if (a < 0.002) return 0.0;

    // Its edges are broken, not sharp: toward a side its normal turns to the one across it.
    float round_ = f.skin > 2.5 && f.skin < 3.5 ? 0.006 : 0.0022, reach = max(round_, 1.4 * px);
    float4 w = saturate(1.0 - i.side / reach);
    w *= w * (3.0 - 2.0 * w);
    float3 n = f.normal + f.beside[0] * w.x + f.beside[1] * w.y + f.beside[2] * w.z + f.beside[3] * w.w;
    // The nearest side that is an edge: all but those the next face goes on from nearly in line.
    float4 lies = i.side + float4((uint(f.kind + 0.5).xxxx >> uint4(3, 4, 5, 6)) & 1u);
    float2 two = min(lies.xy, lies.zw);
    float edge = min(two.x, two.y);
    Stuff m = StuffOf(f, i.p, u, s, halfWide, edge, fw, px);
    float3 ux = normalize(f.corner[1] - f.corner[0]), sx = normalize(f.corner[3] - f.corner[0]);
    n = normalize(n + ux * m.lean.x + sx * m.lean.y);

    float nv = saturate(dot(n, V));
    float3 back = reflect(-V, n);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), m.paint * 1.6, m.metal);
    float edgeOn = (1.0 - nv) * (1.0 - nv);
    edgeOn *= edgeOn * m.gloss;
    // What is turned to the pilot looks into the cabin, where it is dark; what is turned out has the light.
    float3 around = SkyAt(n) * m.dark * lerp(0.30, 1.25, smoothstep(-0.95, 0.30, n.z)), mirror = SkyAt(back) * m.dark * lerp(0.20, 1.2, smoothstep(-0.6, 0.35, back.z));
    float3 light = m.paint * (1.0 - m.metal) * around;
    light += (f0 + (1.0 - f0) * edgeOn * 0.5) * mirror * (0.6 + 0.9 * m.gloss);
    // Where most of the light comes from, as a glint on what is turned to it.
    float3 h = normalize(V + sun.xyz);
    float power = lerp(10.0, 70.0, m.gloss);
    light += f0 * gleam.rgb * m.dark * pow(saturate(dot(n, h)), power) * (power + 8.0) * 0.045 * saturate(dot(n, sun.xyz) * 3.0);
    // The rim's own light on everything near it, and as much as keeps the dark from being a hole.
    float3 lamp = float3(clamp(i.p.x, -0.45, 0.45), -0.47, 0.76) - i.p;
    float near2 = dot(lamp, lamp);
    light += (m.paint + f0 * 0.5) * kCool * m.dark * 0.034 * saturate(dot(n, lamp) * rsqrt(near2 + 1e-5) + 0.25) / (near2 + 0.09);
    light += m.paint * 0.06;
    light += m.glow / (1.0 + 0.35 * m.glow);
    return Finish(light * a, a, i.pos.xy);
}

// ---- The horizon and the crosses ---------------------------------------------------------------------------------------------

struct MarkOut {
    float4 pos : SV_Position;
    noperspective float2 at : AT;               // a line: pixels across and along it from its middle
    float2 q : ACROSS;                           // a cross: metres
    float3 v : VIEW;
    nointerpolation float4 how : HOW;            // kind, its length or its arm, how clearly
};

MarkOut MarkVS(uint id : SV_VertexID, uint inst : SV_InstanceID) {
    static const float2 kCorner[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    MarkOut o;
    o.pos = float4(0, 0, 0, 1);
    o.at = o.q = 0;
    o.v = 0;
    o.how = 0;
    Mark m = marks[inst];
    float clear_ = m.kind > 1.5 ? show.y : show.z;
    if (clear_ < 0.004) return o;
    float2 c = kCorner[id];
    float margin = 2.2 * visor.w + 1.5;  // pixels
    float2 size = lens.xy / lens.zw;     // pixels for a tangent
    if (m.kind > 1.5) {
        float3 mid = View(m.at);
        if (mid.z < 0.2) return o;
        float3 out_ = normalize(m.at), side = normalize(cross(float3(0, 1, 0), out_)), up = cross(out_, side);
        float arm = m.half_.x, grow = arm + margin * length(mid) / size.x;
        o.q = c * grow;
        o.v = View(m.at + side * o.q.x + up * o.q.y);
        o.pos = Clip(o.v);
        o.how = float4(2.0, arm, clear_, 0.0);
        return o;
    }
    float3 a = View(m.at - m.half_), b = View(m.at + m.half_);
    if (min(a.z, b.z) < 0.5) return o;
    float2 pa = a.xy / a.z * size, pb = b.xy / b.z * size, d = pb - pa;
    float long_ = max(length(d), 1e-3);
    d /= long_;
    // The horizon's parts end square where the next begins; a tick has a margin there as well.
    float ends = m.kind > 0.5 ? margin : 0.0;
    float3 v = c.x > 0.0 ? b : a;
    float2 off = d * c.x * ends + float2(-d.y, d.x) * c.y * margin;
    o.v = v;
    o.pos = Clip(v);
    o.pos.xy += off * lens.zw * v.z;
    o.at = float2(c.y * margin, c.x * (0.5 * long_ + ends));
    o.how = float4(m.kind, 0.5 * long_, clear_, m.seed);
    return o;
}

float4 MarkPS(MarkOut i) : SV_Target {
    float hair = 0.55 * visor.w, rim = hair + 1.15 * visor.w;  // half their widths, pixels
    float d;
    float2 fq = float2(length(float2(ddx(i.q.x), ddy(i.q.x))), length(float2(ddx(i.q.y), ddy(i.q.y))));
    if (i.how.x > 1.5) {
        float2 q = abs(i.q) / max(fq, 1e-6), arm = i.how.y / max(fq, 1e-6);
        d = min(max(q.y, q.x - arm.x + hair), max(q.x, q.y - arm.y + hair));
    } else {
        d = abs(i.at.x);
        if (i.how.x > 0.5) d = max(d, abs(i.at.y) - i.how.y + hair);
    }
    float core = saturate(hair + 0.5 - d), dark = saturate((rim + 0.5 - d) / (0.6 * visor.w + 0.5));
    float a = i.how.z * smoothstep(20.0, 29.0, Aside(i.v)) * Keep(i.pos.xy, i.v.z);
    float light = 0.66 * core, shade = 0.58 * dark;
    float solid = (light + shade * (1.0 - light)) * a;
    if (solid < 0.002) return 0.0;
    return Finish(float3(0.66, 0.86, 0.98) * light * a, solid, i.pos.xy);
}

// ---- The visor -----------------------------------------------------------------------------------------------------------------

static const float kVisorFar = 1.2, kVisorRound = 3.4;
static const uint kVisorParts = 160;
static const float kVisorDark = 0.0014, kVisorSolid = 0.9990;  // a hundredth of a bright sky would still be seen to move in the rim

struct VisorOut {
    float4 pos : SV_Position;
    float out_ : OUT;     // metres beyond the opening's edge
    float3 v : VIEW;      // from the middle between the eyes
    float2 way : WAY;     // away from the opening, across the view
};

VisorOut VisorRing(uint id, uint band) {
    static const float2 kCorner[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1)};
    static const float kRing[3] = {-0.085, 0.16, 1.5};
    uint part = id / 6;
    float2 c = kCorner[id % 6];
    float t = 6.28318531 * (float(part) + c.x) / float(kVisorParts);
    float2 w = float2(cos(t), sin(t));
    float2 half_ = float2(visor.x, w.y > 0.0 ? visor.y : visor.z) * kVisorFar;
    float2 k = pow(max(abs(w), 1e-5), 2.0 / kVisorRound) * (w < 0.0 ? -1.0 : 1.0);
    float2 way = pow(max(abs(k), 1e-5), kVisorRound - 1.0) / half_ * (w < 0.0 ? -1.0 : 1.0);
    way /= max(length(way), 1e-6);
    VisorOut o;
    o.out_ = kRing[band + (c.y > 0.5 ? 1 : 0)];
    float2 p = k * half_ + way * o.out_;
    o.v = float3(p, kVisorFar);
    o.way = way;
    o.pos = Clip(o.v + float3(eye.w, 0, 0));
    return o;
}

VisorOut VisorVS(uint id : SV_VertexID) { return VisorRing(id, 0); }
VisorOut DarkVS(uint id : SV_VertexID) { return VisorRing(id, 1); }

float4 VisorPS(VisorOut i) : SV_Target {
    float px = kVisorFar * lens.z / lens.x;
    float2 way = normalize(i.way);
    float o = i.out_;
    // The shadow at its edge, then the edge itself: out of focus, as something close to the eye is.
    float body = smoothstep(-0.008, 0.010, o), shadow = 0.30 * smoothstep(-0.080, 0.0, o);
    // Its lip turns from the pilot to the opening and catches the light from across.
    float turn = saturate(1.0 - o / 0.034);
    float3 nv = normalize(float3(-way * (0.15 + 0.85 * turn), -1.0 + 0.55 * turn));
    float3 n = toView[0].xyz * nv.x + toView[1].xyz * nv.y + toView[2].xyz * nv.z;
    float3 to = normalize(-i.v);
    float3 V = toView[0].xyz * to.x + toView[1].xyz * to.y + toView[2].xyz * to.z;
    float3 lit = SkyAt(n) * (0.060 + 0.16 * turn * turn) + SkyAt(reflect(-V, n)) * 0.12 * turn;
    lit *= 1.0 - smoothstep(0.03, 0.155, o);
    lit += kVisorDark;
    // A faint line round it, open here and there, and a small scale to either side.
    float bright = lerp(0.34, 0.80, saturate(sky[1].w * 3.5)), wide = max(0.0018, 0.75 * visor.w * px);
    float az = degrees(atan2(i.v.x, kVisorFar)), el = degrees(atan2(i.v.y, kVisorFar)), side = step(visor.x * kVisorFar * 0.90, abs(i.v.x));
    float gap = side > 0.5 ? smoothstep(0.35, 0.60, abs(abs(el) - 13.0) / 1.0) : smoothstep(0.35, 0.60, abs(abs(az) - 16.0) / 1.0);
    float ring = saturate((wide - abs(o - 0.026)) / px + 0.5) * gap;
    float e5 = (frac(el / 2.5 + 0.5) - 0.5) * 2.5, deg = 0.0175 * kVisorFar * (1.0 + i.v.y * i.v.y / (kVisorFar * kVisorFar));
    float five = fmod(abs(round(el / 2.5)), 4.0) < 0.5 ? 1.0 : 0.0;
    float tick = side * saturate((wide - abs(e5) * deg) / px + 0.5) * saturate((0.007 + 0.007 * five - abs(o - 0.044 - 0.007 * five)) / px + 0.5) * step(abs(el), 11.3);
    float3 ink = kCool * bright * (0.55 * ring + (0.35 + 0.35 * five) * tick);
    float a = 1.0 - (1.0 - body * 0.998571) * (1.0 - shadow);
    float seen = 1.0 - (1.0 - show.w) * (1.0 - show.w);
    a *= seen;
    if (a < 0.002) return 0.0;
    return Finish((lit + ink * show.w) * body * seen, a, i.pos.xy);
}

// All that is beyond the rim: one dark, and most of the visor's pixels.
float4 DarkPS(VisorOut i) : SV_Target {
    float seen = 1.0 - (1.0 - show.w) * (1.0 - show.w), a = kVisorSolid * seen;
    float m = depth.w < 0.5 ? kVisorDark * 12.92 * a : kVisorDark * a;
    return float4(m, m, m, a);
}
)HLSL";

}  // namespace rv::comfort::anchors
