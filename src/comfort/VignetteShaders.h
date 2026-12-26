#pragma once
// The closing view's shaders (HLSL, compiled at run time by the system's d3dcompiler_47.dll). comfort/VignetteShape.h has the same sums on the
// CPU. Written for this; the idea of a ring in the view's own angles is Genkō's (shaders/vignette.hlsl, ours, MIT).
//
// Only what may be dark is drawn: a band from the clear middle's rim out past the picture's corners. So the middle is not even read, and the
// card is spared it. The band's inner rim is a polygon with its corners on the clear shape's own rim: it lies within, and leaves nothing out.
//
// It is blended in display values, not in light: half dark then looks half dark, and the ramp runs evenly to the eye.
namespace rv::comfort::view {

inline constexpr int kSegments = 96;  // of the band around; six corners each

inline constexpr const char kViewHlsl[] = R"HLSL(
cbuffer View : register(b0) {
    float4 size;
    float4 ring;
    float4 side;
    float4 edge;
    float4 down;
    float4 across;
    float4 ground;
};
static const uint kSegments = 96;

float4 ViewVS(uint id : SV_VertexID) : SV_Position {
    static const uint2 kCorner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};  // which ray; its outer end
    uint2 c = kCorner[id % 6];
    float2 way;
    sincos(float((id / 6 + c.x) % kSegments) * (6.2831853 / float(kSegments)), way.y, way.x);
    float far = 2.0 * (size.x + size.y), upright = max(abs(way.x), 1e-4);
    float hole = far;
    if (ring.z > 0.0) hole = ring.w == 1.0 ? ring.x / upright : ring.x;
    if (side.y > 0.0) hole = min(hole, side.x / upright);
    if (edge.w > 0.0) hole = 0.0;
    float2 at = way * (c.y ? far : min(hole, far));
    return float4(at / size.xy, 0.0, 1.0);
}

float Ease(float t) {
    t = saturate(t);
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

float4 ViewPS(float4 pos : SV_Position) : SV_Target {
    float2 t = float2(pos.x * size.z * 2.0 - 1.0, 1.0 - pos.y * size.w * 2.0) * size.xy;
    float wide = abs(t.x), open = 1.0 - edge.w;
    [branch] if (ring.z > 0.0) {
        float dark = ring.z * Ease(((ring.w == 1.0 ? wide : length(t)) - ring.x) / (ring.y - ring.x));
        [branch] if (ring.w == 2.0) {
            float3 d = normalize(float3(t, 1.0));
            float below = Ease((dot(d, down.xyz) - ground.x) / (ground.y - ground.x));
            dark *= 1.0 - below * (1.0 - Ease((abs(dot(d, across.xyz)) - ground.z) / (ground.w - ground.z)));
        }
        open *= 1.0 - dark;
    }
    float3 tone = edge.rgb * (1.0 - open);
    [branch] if (side.y > 0.0) {  // to black
        float keep = 1.0 - Ease((wide - side.x) / (side.y - side.x));
        open *= keep;
        tone *= keep;
    }
    float a = 1.0 - open;
    if (down.w > 0.5) {  // a target in linear light: about the same darkness there
        float b = 1.0 - pow(max(open, 0.0), 2.2);
        return float4(pow(max(tone / max(a, 1e-4), 0.0), 2.2) * b, b);
    }
    // Less than one of the display's own steps, fixed to the pixel, so that the ramps show no rings. What is added is never below nothing
    // (the card cuts that off), so where the edge's tone is too weak to carry the pattern it is up to half a step too bright instead.
    float n = frac(52.9829189 * frac(dot(floor(pos.xy), float2(0.06711056, 0.00583715))));
    float3 v = tone * side.z;
    v += (n - min(v, 0.5)) * saturate(a * 400.0) * saturate(v * 2.0 + open * side.z * 2.0);
    return float4(v / side.z, a);
}
)HLSL";

}  // namespace rv::comfort::view
