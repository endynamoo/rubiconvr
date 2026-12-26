#pragma once
// The explosion's shaders (HLSL), compiled behind the blade's and the sparks' (blade/BladeShaders.h: the picture's numbers in b0, the scene's
// depth in t0, Finish; sparks/SparkShaders.h: the eye and the lights in b1, how a splinter flies, its look, a light's fall on the scene).
//
// The fire is no flat card: for each pixel the ray is walked through a field of smoke that stands in the world, the balls of
// BoomStory.h run into one another and roughened by a cube of noise (BoomNoise.h). Its folds have their depth in both eyes, it stays where it
// is as the head turns, and the scene stands in it softly because the walk ends where the scene begins. One field, one walk: however
// many balls there are, each pixel is painted once.
//
// The smoke is painted OVER the picture and its light added to it, in one go: picture * hidden * (1 - light) + light, with light = 1 -
// exp(-what burns): never cut off at white. Written for this.
namespace rv::boom {

inline constexpr const char kBoomHlsl[] = R"HLSL(
struct Ball {
    float4 from;    // the eye, seen from the blast's own place, in the world's axes; w: how far round `mid` there is anything
    float4 mid;     // the same; w: how dense it is, 1/m
    float4 box;     // left, bottom, right, top in the picture, -1..1
    float4 grain;   // where the noise's cube is; w: how many of it to a metre
    float4 shape;   // metres the noise swells it; of its soft skin; that it has worn away; how closely the balls join, 1/m
    float4 fire;    // how bright; how stained; the fire's light on its smoke; how many balls
    float4 veil;    // the most it may hide; metres before the eyes: none of it, all of it; steps at most
    float4 lobe[12];
    float4 heat[3];
};
struct RingOf {
    float4 from;    // the eye, seen from its middle on the ground; w: radius
    float4 box;
    float4 grain;   // w: a metre's share of the noise's cube
    float4 how;     // half its width; its height; how much; how warm
};
cbuffer Boom : register(b2) {
    float4 count;       // balls, rings, a pixel's width at one metre, times as long a step
    float4 lightMore[3];// how much of the light is in the air
    float4 join;        // the box around all fires
    Ball ball[6];
    RingOf ring[6];
};
Texture3D<float2> rough : register(t2);
SamplerState around : register(s1);  // smooth, and round again at its edges

struct Two {  // light, and what is left of the picture behind it
    float4 light : SV_Target0;
    float4 keep : SV_Target1;
};
Two Over(float3 light, float hides, float2 at) {
    Two o;
    o.light = Finish(light, at);
    o.keep = float4((1.0 - hides) * (1.0 - o.light.rgb), 1.0);
    return o;
}

// The light of what burns: 0 out, 0.35 a last dark red, 0.6 orange, 1 a yellow white.
float3 Burns(float t) {
    t = clamp(t, 0.0, 1.3);
    float t2 = t * t, t4 = t2 * t2;
    return float3(6.5 * t2 * t, 2.7 * t4 * t, 0.55 * t4 * t4 * t);
}

// How far `p` is from the balls run together, metres, below 0 inside; how hot they are there; which way is out. `those`: the balls that are
// near this ray at all, a bit each.
float Field(uint b, uint those, float3 p, out float hot, out float3 way) {
    float sum = 1e-30, k = ball[b].shape.w;
    hot = 0.0;
    way = 0.0;
    [loop] for (uint m = those; m != 0; m &= m - 1) {
        uint i = firstbitlow(m);
        float4 l = ball[b].lobe[i];
        float3 d = p - l.xyz;
        float far = length(d), w = exp(-k * (far - l.w));
        sum += w;
        hot += w * ball[b].heat[i >> 2][i & 3];
        way += d * (w / max(far, 1e-3));
    }
    hot /= sum;
    way /= sum;
    return -log(sum) / k;
}

struct BoxPixel {
    float4 pos : SV_Position;
    nointerpolation uint n : N;
};
BoxPixel BoxAt(float4 b, uint id, uint n) {
    BoxPixel o;
    float2 c = kCorner[id];
    o.pos = float4(lerp(b.x, b.z, c.x), c.y < 0.0 ? b.y : b.w, 0.5, 1.0);
    o.n = n;
    return o;
}
BoxPixel BallVS(uint id : SV_VertexID, uint n : SV_InstanceID) { return BoxAt(ball[n].box, id, n); }
BoxPixel RingVS(uint id : SV_VertexID, uint n : SV_InstanceID) { return BoxAt(ring[n].box, id, n); }

// The ray of a pixel in the world's axes, one metre long along the look.
float3 RayOf(float2 at) { return eyeRight.xyz * ((at.x * lens.z - 1.0) / lens.x) + eyeUp.xyz * ((1.0 - at.y * lens.w) / lens.y) + eyeAhead.xyz; }
float Dither(float2 at) { return frac(52.9829189 * frac(dot(floor(at), float2(0.06711056, 0.00583715)))); }

// Through fire `b` at the picture's pixel `at`: its light, and how much it hides. False: it is not there.
bool March(uint b, float2 at, float pixelWide, out float3 sum, out float hides) {
    sum = 0.0;
    hides = 0.0;
    float3 r = RayOf(at);
    float whole = length(r);
    float3 u = r / whole, o = ball[b].from.xyz;
    float open = ball[b].veil.y, all = ball[b].veil.z;
    float swell = ball[b].shape.x, soft = ball[b].shape.y, worn = ball[b].shape.z, dense = ball[b].mid.w, tiles = ball[b].grain.w;
    // Which balls this ray comes near, and from where to where: most of the box around them all is empty.
    float s = 1e6, end = -1.0, skin = swell + 1.2 / ball[b].shape.w;
    uint those = 0, n = uint(ball[b].fire.w);
    [loop] for (uint j = 0; j < n; ++j) {
        float4 l = ball[b].lobe[j];
        float3 c = l.xyz - o;
        float t = dot(c, u), R = l.w + skin, h2 = R * R - dot(c, c) + t * t;
        if (h2 <= 0.0) continue;
        float reach = sqrt(h2);
        s = min(s, t - reach);
        end = max(end, t + reach);
        those |= 1u << j;
    }
    s = max(s, open);
    end = min(end, SceneAt(at) * whole);
    if (s >= end) return false;
    float clear = 1.0, outside = 0.0, over = 0.0, before = s;
    int steps = int(ball[b].veil.w);
    float least = 0.16 * (soft + swell);  // along a rim the way is long and every step short: not shorter than this
    s += Dither(at / pixelWide) * 0.2 * least;  // hardly: a pattern that stands still before a moving head is seen
    [loop] for (int k = 0; k < steps; ++k) {
        if (s >= end || clear < 0.02) break;
        float3 p = o + u * s, way;
        float hot, d = Field(b, those, p, hot, way) + worn;
        if (d > swell) {  // the noise does not reach out so far
            outside = d;
            before = s;
            s += max(d - 0.6 * swell, least * (1.0 + 0.05 * float(k)));
            continue;
        }
        float3 q = p * tiles + ball[b].grain.xyz;
        float lod = log2(max(64.0 * tiles * count.z * pixelWide * s, 0.02));
        float2 grit = rough.SampleLevel(around, q, lod);
        float fine = rough.SampleLevel(around, q * 2.90 + float3(0.31, 0.17, 0.53), lod + 1.5).x;
        float lump = grit.x * 0.62 + fine * 0.38;  // 1 on a lump, 0 in a fold
        float e = d - swell * (2.0 * lump - 1.0);
        if (e >= 0.0) {
            if (over > 0.0) {  // back to its skin was too far: on from where it was inside
                s = over;
                over = outside = 0.0;
                continue;
            }
            outside = e;
            before = s;
            s += max(0.8 * e, least * (1.0 + 0.05 * float(k)));
            continue;
        }
        if (outside > 0.0) {  // the last step went over its skin: back to it, or the steps' ends show as lines on it
            over = s;
            s = lerp(before, s, outside / (outside - e)) + 0.03 * soft;
            outside = 0.0;
            continue;
        }
        over = 0.0;
        float deep = -e / soft, step = min(soft * (0.45 + 0.60 * saturate(deep)) * count.w, end - s);
        float a = 1.0 - exp(-dense * saturate(deep) * smoothstep(open, all, s) * step);
        // Hot inside, cooler on its skin; the folds go dark first.
        float folds = 1.0 - smoothstep(0.22, 0.72, 0.5 * (lump + fine));
        float t = hot + ball[b].fire.y * (grit.y - 0.5) - 0.42 * folds + 0.10 * saturate(0.35 * deep) + 0.05 * way.y;
        float3 light = Burns(t) * ball[b].fire.x;
        // The smoke itself: nearly black, a little lighter on top, and lit by the fire it hides.
        float top = 0.55 + 0.45 * way.y, fold = 0.30 + 0.70 * lump;
        light += float3(0.058, 0.053, 0.050) * (top * fold);
        light += float3(1.0, 0.30, 0.075) * (ball[b].fire.z * fold * (0.35 + 0.35 * saturate(-way.y) + 0.3 * grit.y));
        sum += light * (clear * a);
        clear *= 1.0 - a;
        s += step;
    }
    hides = (1.0 - clear) * ball[b].veil.x;
    sum *= ball[b].veil.x;
    return hides >= 0.002;
}
Two BallPS(BoxPixel i) {
    float3 sum;
    float hides;
    if (!March(i.n, i.pos.xy, 1.0, sum, hides)) discard;
    return Over(sum, hides, i.pos.xy);
}

// A fire that fills much of the view is walked through for every second pixel of every second row, into a picture of its own: its folds are
// wide there. Then that is laid over the eye's picture, evened out, but never across an edge of the scene: of the four places around a pixel
// those count that see the scene about as far off.
Texture2D<float4> halved : register(t3);
float4 BallHalfPS(BoxPixel i) : SV_Target {
    float3 sum;
    float hides;
    if (!March(i.n, i.pos.xy * 2.0, 2.0, sum, hides)) discard;
    return float4(sum, hides);
}
float4 JoinVS(uint id : SV_VertexID) : SV_Position {
    float2 c = kCorner[id];
    return float4(lerp(join.x, join.z, c.x), c.y < 0.0 ? join.y : join.w, 0.5, 1.0);
}
Two JoinPS(float4 pos : SV_Position) {
    float2 q = pos.xy * 0.5 - 0.5, f = frac(q);
    int2 a = int2(floor(q));
    float z = SceneAt(pos.xy), all = 0.0;
    float4 sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        int2 c = clamp(a + int2(k & 1, k >> 1), 0, int2(1.0 / lens.zw) - 1);
        float share = (k & 1 ? f.x : 1.0 - f.x) * (k >> 1 ? f.y : 1.0 - f.y);
        share *= 0.002 + saturate(1.5 - 12.0 * abs(SceneAt((float2(c) + 0.5) * 2.0) / z - 1.0));
        sum += halved.Load(int3(c, 0)) * share;
        all += share;
    }
    sum /= all;
    if (sum.a < 0.002) discard;
    return Over(sum.rgb, sum.a, pos.xy);
}

// ---- The dust along the ground ---------------------------------------------------------------------------------------------------------

Two RingPS(BoxPixel i) {
    RingOf g = ring[i.n];
    float3 r = RayOf(i.pos.xy);
    float whole = length(r);
    float3 u = r / whole, o = g.from.xyz;
    float far = SceneAt(i.pos.xy) * whole, W = g.how.x, H = g.how.y;
    // Between the ground and the top of the dust ...
    float iy = 1.0 / (abs(u.y) > 1e-5 ? u.y : 1e-5), y0 = -o.y * iy, y1 = (H - o.y) * iy;
    float lo = max(min(y0, y1), 1.2), hi = min(max(y0, y1), far);
    // ... within the outer edge, and not within the inner one: twice, before the middle and behind it.
    float A = max(dot(u.xz, u.xz), 1e-6), B = dot(o.xz, u.xz) / A, C = dot(o.xz, o.xz), Ro = g.from.w + W, Ri = max(g.from.w - W, 0.0);
    float D = B * B - (C - Ro * Ro) / A;
    if (D <= 0.0 || lo >= hi) discard;
    D = sqrt(D);
    float E = B * B - (C - Ri * Ri) / A;
    E = E > 0.0 ? sqrt(E) : 0.0;
    float sum = 0.0, light = 0.0;
    float jitter = Dither(i.pos.xy);
    for (int part = 0; part < 2; ++part) {
        float a = max(lo, part ? -B + E : -B - D), z = min(hi, part ? -B + D : -B - E);
        if (a >= z) continue;
        float step = (z - a) / 4.0;
        for (int k = 0; k < 4; ++k) {
            float3 p = o + u * (a + step * (float(k) + 0.25 + 0.5 * jitter));
            float off = (length(p.xz) - g.from.w) / W, up = saturate(p.y / H);
            float shape = saturate(1.0 - off * off);
            float2 n = rough.SampleLevel(around, p * g.grain.w + g.grain.xyz, 0.5);
            // It rolls: high at its front, thin behind.
            float d = shape * saturate(1.5 * (0.55 * n.x + 0.45 * n.y) + 0.35 * shape - 0.35 - 1.1 * up);
            sum += d * step;
        }
    }
    float a = (1.0 - exp(-sum * 2.2 / W)) * saturate(g.how.z);
    a *= smoothstep(1.5, 9.0, lo);
    if (a < 0.003) discard;
    float3 dust = float3(0.125, 0.112, 0.097) + float3(1.0, 0.44, 0.15) * (0.75 * g.how.w);
    return Over(dust * a, a, i.pos.xy);
}

// ---- Splinters and the smoke behind them ---------------------------------------------------------------------------------------------------

// How much of what is at `p` comes to the eye through the fires' smoke: by the way through each ball before it.
float Through(float3 p) {
    float3 d = p - eyeAt.xyz;
    float L = length(d), sum = 0.0;
    d /= max(L, 1e-3);
    [loop] for (uint b = 0; b < uint(count.x); ++b) {
        float3 m = ball[b].mid.xyz - ball[b].from.xyz;
        float along = dot(m, d), R = ball[b].from.w;
        if (dot(m, m) - along * along > R * R || along - R > L) continue;
        int n = int(ball[b].fire.w);
        float way = 0.0;
        [loop] for (int i = 0; i < n; ++i) {
            float4 l = ball[b].lobe[i];
            float3 c = l.xyz - ball[b].from.xyz;
            float t = dot(c, d), h2 = l.w * l.w - dot(c, c) + t * t;
            if (h2 <= 0.0) continue;
            float reach = sqrt(h2);
            way += max(min(t + reach, L) - max(t - reach, 0.0), 0.0);
        }
        sum += 0.5 * way * ball[b].mid.w * ball[b].veil.x;
    }
    return exp(-min(sum, 20.0));
}

SparkPixel SplinterVS(uint id : SV_VertexID, uint n : SV_InstanceID) {
    SparkPixel o = SparkVS(id, n);
    if (o.light.x + o.light.y > 0.0) o.light.xy *= Through(PlaceOf(spark[n], eyeAt.w - spark[n].born));
    return o;
}

static const int kParts = 20;
static const float kBack = 0.95, kStays = 1.3;  // seconds of its way that smoke, and how long a puff of it stays

struct TrailPixel {
    float4 pos : SV_Position;
    float3 at : AT;          // across it, -1..1; its half width; z
    float3 world : WORLD;    // where it is in the noise
    float4 what : WHAT;      // how old the puff is; how much of it; how hot; how much of it comes through
};
TrailPixel TrailVS(uint id : SV_VertexID, uint n : SV_InstanceID) {
    TrailPixel o;
    o.pos = float4(0, 0, 0, 1);
    o.at = o.world = 0;
    o.what = 0;
    Spark s = spark[n];
    float age = eyeAt.w - s.born, last = min(age, s.life);
    if (age <= 0.02 || s.gold <= 0.0) return o;
    float2 c = kCorner[id % 6];
    float x = (float(id / 6) + c.x) / float(kParts);
    // Finer near its head, where it bends.
    float then = last - min(last, kBack) * x * x, puff = age - then;
    float drift = 0.55 * puff;
    float3 p = PlaceOf(s, then), before = PlaceOf(s, max(then - 0.02, 0.0));
    float3 a = View(p + float3(0, drift, 0)), way = a - View(before + float3(0, 0.55 * (puff + 0.02), 0));
    if (a.z < 1.0) return o;
    float wide = s.gold * (0.42 + 2.1 * sqrt(max(puff, 0.0))) * saturate(then * 14.0 + 0.15);
    float3 v = cross(way, a);
    float off = length(v);
    v = off > 1e-5 ? v / off : float3(1, 0, 0);
    float3 q = a + v * (c.y * wide);
    o.pos = float4(q.x * lens.x, q.y * lens.y, 0.5 * q.z, q.z);
    o.at = float3(c.y, wide, q.z);
    o.world = (p - s.at) * 0.55 / max(s.gold * 3.2, 0.3) + v.x * eyeRight.xyz * (c.y * 0.10) + v.y * eyeUp.xyz * (c.y * 0.10) + s.seed * 7.0;
    float fade = saturate(1.0 - puff / kStays);
    o.what = float4(puff, fade * fade * s.bright * saturate((a.z - 1.0) / 5.0), exp(-puff / 0.30) * saturate(1.25 - age / s.life), Through(p));
    return o;
}
Two TrailPS(TrailPixel i) {
    float x2 = i.at.x * i.at.x;
    float2 n = rough.Sample(around, i.world);
    // Lumps strung on its way, thinner as they age.
    float a = saturate((1.0 - x2) * 1.7 - 0.75 * (1.0 - n.x) - 0.75 * (1.0 - n.y) - 0.25 * i.what.x) * i.what.y * 0.85;
    a *= i.what.w * Keep(i.pos.xy, i.at.z, i.at.y * 1.6).y;
    if (a < 0.004) discard;
    float3 light = Burns(i.what.z * 0.80 + 0.30 * (n.y - 0.4) * i.what.z) * (1.3 * eyeUp.w) + float3(0.060, 0.052, 0.047) * (0.4 + 0.6 * n.x) + float3(1.0, 0.28, 0.07) * (0.10 * i.what.z);
    return Over(light * a, a, i.pos.xy);
}

// ---- Its light -----------------------------------------------------------------------------------------------------------------------------

// On what is dark, and in the air between: the light of a small ball of glowing haze, added up along the ray as far as the scene.
float4 GlowPS(LightPixel i) : SV_Target {
    float much = Falls(i);
    float4 L = lightAt[i.n];
    float3 r = float3((i.pos.x * lens.z - 1.0) / lens.x, (1.0 - i.pos.y * lens.w) / lens.y, 1.0);
    float whole = length(r);
    r /= whole;
    float S = SceneAt(i.pos.xy) * whole, b = dot(L.xyz, r), h2 = max(dot(L.xyz, L.xyz) - b * b, 0.0), core = 0.10 * L.w, D = sqrt(h2 + core * core);
    float edge = saturate(1.0 - h2 / (L.w * L.w));
    float air = lightMore[i.n].x * core / D * (atan((S - b) / D) + atan(b / D)) * 0.3183 * edge * edge;
    float3 light = float3(1.0, 0.50, 0.19) * (0.20 * much) + float3(1.0, 0.34, 0.10) * max(air, 0.0) + float3(0.5, 0.5, 0.4) * max(air * air - 0.02, 0.0);
    if (dot(light, 1.0) < 0.003) discard;
    return Finish(light, i.pos.xy);
}
)HLSL";

}  // namespace rv::boom
