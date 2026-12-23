#pragma once

// The made-up scene of the offline proofs (docs/EYE-TEMPORAL.md "The offline proof"; tests/eye_temporal_proof.cpp, eye_path_proof.cpp),
// ray-traced on the graphics card: what shimmers in the game (thin floor lines, rails, cables, window rows, a fence), a moving enemy
// and a gun fixed to the AC; drawn as the game draws an eye, one sample a pixel with its reversed depth, or with 16 samples a pixel
// as the true picture. Nothing of the game in it.

#include "test_gpu.h"

#include <d3dcompiler.h>

#include <cmath>
#include <cstdlib>
#include <string>

#include "nstereo/PngWrite.h"
#include "upscale/TemporalMath.h"

#pragma comment(lib, "d3dcompiler.lib")

namespace proof {

using namespace testgpu;

constexpr uint32_t kImgW = 2560, kImgH = 1440;
constexpr double kDeg = 3.14159265358979 / 180.0;
constexpr D3D12_RESOURCE_STATES kSrvState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kUavState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                kPs = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
const rv::upscale::temporal::DepthLens kLens{-1.0f / 9999.0f, 10000.0f / 9999.0f};
constexpr float kTanX = 1.597f, kTanY = 0.898f;  // the game's lens as it ships (docs/GPU-COST.md)

constexpr char kSceneHlsl[] = R"HLSL(
struct Cam { float4 r, u, f, p; };
cbuffer S : register(b0) {
    Cam cam, was, body, bodyWas;
    float4 enemy, enemyWas;
    float4 tans;             // left, right, up, down
    float2 img; float2 jitter;
    float2 origin; float2 scale;
    int2 size; int samples; float lensA;
    float lensB; float3 pad;
};
RWTexture2D<unorm float4> outColour : register(u0);
RWTexture2D<float> outDepth : register(u1);
RWTexture2D<float2> outMv : register(u2);

struct Hit { float t; float3 n; float3 c; int id; };

void Box(float3 o, float3 d, float3 lo, float3 hi, inout Hit h, float3 a, float3 b, float2 tile, int id) {
    float3 inv = 1.0 / (abs(d) < 1e-7 ? 1e-7 : d), t0 = (lo - o) * inv, t1 = (hi - o) * inv;
    float3 mn = min(t0, t1), mx = max(t0, t1);
    float n = max(mn.x, max(mn.y, mn.z)), f = min(mx.x, min(mx.y, mx.z));
    if (n > f || n < 0.05 || n >= h.t) return;
    h.t = n; h.id = id;
    float3 p = o + d * n - lo;
    float2 q;
    if (n == mn.x) { h.n = float3(-sign(d.x), 0, 0); q = p.zy; }
    else if (n == mn.y) { h.n = float3(0, -sign(d.y), 0); q = p.xz; }
    else { h.n = float3(0, 0, -sign(d.z)); q = p.xy; }
    float2 g = frac(q / tile);
    h.c = all(g > 0.12) ? a : b;  // rows of panels with thin seams
}
// A thin bar along x (axis 0) or z (axis 2), from `a`, `len` long.
void Bar(float3 o, float3 d, float3 a, int axis, float len, float r, inout Hit h, float3 c) {
    float3 rel = o - a;
    float2 oo = axis == 0 ? rel.yz : rel.yx, dd = axis == 0 ? d.yz : d.yx;
    float A = dot(dd, dd), B = dot(oo, dd), C = dot(oo, oo) - r * r, D = B * B - A * C;
    if (D < 0) return;
    float t = (-B - sqrt(D)) / A;
    if (t < 0.05 || t >= h.t) return;
    float along = axis == 0 ? rel.x + d.x * t : rel.z + d.z * t;
    if (along < 0 || along > len) return;
    float2 n = (oo + dd * t) / r;
    h.t = t; h.id = 0; h.c = c;
    h.n = axis == 0 ? float3(0, n.x, n.y) : float3(n.y, n.x, 0);
}

Hit Trace(float3 o, float3 d) {
    Hit h;
    h.t = 1e9; h.n = float3(0, 1, 0); h.c = 0; h.id = 0;
    if (d.y < -1e-5) {  // the floor: plates, and thin lines that glow
        h.t = -o.y / d.y;
        float3 p = o + d * h.t;
        float2 plate = floor(p.xz / 8.0), line4 = abs(frac(p.xz / 4.0) - 0.5) * 4.0;
        h.c = 0.10 + 0.05 * frac(dot(plate, float2(0.37, 0.71)));
        if (any(line4 > 1.96)) h.c = float3(0.10, 0.35, 1.0);
    }
    for (int i = 0; i < 6; ++i) {  // towers with window rows
        float x = (i % 2 ? 26.0 : -44.0) + 5.0 * (i / 2), z = 50.0 + 55.0 * (i / 2) + 9.0 * (i % 2);
        Box(o, d, float3(x, 0, z), float3(x + 18, 30 + 11 * i, z + 16), h, float3(0.10, 0.12, 0.15) * (1 + 0.2 * i), float3(0.6, 0.58, 0.5), float2(1.6, 2.2), 0);
    }
    Box(o, d, float3(-300, 0, 420), float3(300, 60, 430), h, float3(0.2, 0.2, 0.22), float3(0.45, 0.45, 0.45), float2(6, 6), 0);
    for (int k = 0; k < 4; ++k) Bar(o, d, float3(-24, 2.0 + 1.1 * k, 34), 0, 48, 0.05, h, float3(0.75, 0.7, 0.55));   // rails
    for (int m = 0; m < 5; ++m) Bar(o, d, float3(-20, 24 + 1.3 * m, 62 + 20 * m), 0, 48, 0.06, h, float3(0.02, 0.02, 0.02));  // cables
    for (int s = 0; s < 3; ++s) Bar(o, d, float3(9 + 1.5 * s, 7.0 + s, 12), 2, 90, 0.05, h, float3(0.9, 0.85, 0.2));  // pipes that run away
    {   // a fence of upright bars, a plane with holes
        float t = (30.0 - o.x) / (abs(d.x) < 1e-7 ? 1e-7 : d.x);
        float3 p = o + d * t;
        if (t > 0.05 && t < h.t && p.y > 0 && p.y < 9 && p.z > 5 && p.z < 160 && frac(p.z / 0.7) < 0.12) {
            h.t = t; h.n = float3(-sign(d.x), 0, 0); h.c = 0.55; h.id = 0;
        }
    }
    // The enemy, moving by itself.
    Box(o, d, enemy.xyz - float3(2.5, 4, 2), enemy.xyz + float3(2.5, 4, 2), h, float3(0.55, 0.09, 0.06), float3(0.9, 0.8, 0.7), float2(0.9, 1.3), 2);
    // The AC's gun, fixed to the AC.
    float3 ro = o - body.p.xyz, lo = float3(dot(ro, body.r.xyz), dot(ro, body.u.xyz), dot(ro, body.f.xyz)),
           ld = float3(dot(d, body.r.xyz), dot(d, body.u.xyz), dot(d, body.f.xyz));
    Hit g = h;
    Box(lo, ld, float3(1.1, 8.1, 2.2), float3(1.7, 8.7, 6.4), g, float3(0.22, 0.25, 0.2), float3(0.8, 0.5, 0.1), float2(0.35, 0.35), 1);
    if (g.t < h.t) { h = g; h.n = body.r.xyz * g.n.x + body.u.xyz * g.n.y + body.f.xyz * g.n.z; }
    return h;
}

float2 ToImage(Cam c, float3 p, bool dir) {
    float3 v = dir ? p : p - c.p.xyz;
    float z = dot(v, c.f.xyz);
    float2 t = float2(dot(v, c.r.xyz), dot(v, c.u.xyz)) / max(z, 1e-3);
    return float2((t.x - tans.x) / (tans.y - tans.x), (tans.z - t.y) / (tans.z - tans.w)) * img;
}
float3 Encode(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055; }

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    if (any(int2(id.xy) >= size)) return;
    float3 sum = 0;
    int kind = 0;
    for (int i = 0; i < samples; ++i) {
        float2 s = samples == 1 ? 0.5 : (float2(i % 4, i / 4) + 0.5) / 4.0;
        float2 px = origin + (float2(id.xy) + s) * scale - jitter;
        float2 t = float2(tans.x + px.x / img.x * (tans.y - tans.x), tans.z - px.y / img.y * (tans.z - tans.w));
        float3 d = cam.r.xyz * t.x + cam.u.xyz * t.y + cam.f.xyz;  // t along it is the distance ahead
        Hit h = Trace(cam.p.xyz, d);
        float3 c;
        if (h.t > 1e8) c = lerp(float3(0.32, 0.36, 0.42), float3(0.10, 0.16, 0.30), saturate(normalize(d).y * 2));
        else {
            c = h.c * (0.35 + 0.75 * saturate(dot(h.n, normalize(float3(-0.45, 0.8, -0.35)))));
            c = lerp(c, float3(0.32, 0.36, 0.42), 1 - exp(-h.t / 600));
        }
        sum += c;
        if (i == (samples == 1 ? 0 : 5)) {
            kind = h.id;
            if (samples == 1) {
                outDepth[id.xy] = h.t > 1e8 ? 0.0 : max(0.0, lensA + lensB / h.t);
                float2 prev;
                if (h.t > 1e8) prev = ToImage(was, d, true);
                else {
                    float3 p = cam.p.xyz + d * h.t;
                    if (h.id == 1) {
                        float3 q = p - body.p.xyz;
                        q = float3(dot(q, body.r.xyz), dot(q, body.u.xyz), dot(q, body.f.xyz));
                        p = bodyWas.p.xyz + bodyWas.r.xyz * q.x + bodyWas.u.xyz * q.y + bodyWas.f.xyz * q.z;
                    }
                    if (h.id == 2) p += enemyWas.xyz - enemy.xyz;
                    prev = ToImage(was, p, false);
                }
                outMv[id.xy] = prev - px;
            }
        }
    }
    outColour[id.xy] = float4(saturate(Encode(sum / samples)), kind / 2.0);
}
)HLSL";

struct Pose {
    float m[16] = {};  // rows right, up, forward, position
};
inline Pose At(double yaw, double pitch, double x, double y, double z) {
    const double cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg);
    const double v[16] = {cy, 0, -sy, 0, -sy * sp, cp, -cy * sp, 0, sy * cp, sp, cy * cp, 0, x, y, z, 1};
    Pose p;
    for (int i = 0; i < 16; ++i) p.m[i] = static_cast<float>(v[i]);
    return p;
}

struct SceneConstants {
    Pose cam, was, body, bodyWas;
    float enemy[4], enemyWas[4];
    float tans[4];
    float img[2], jitter[2], origin[2], scale[2];
    int32_t size[2], samples;
    float lensA, lensB, pad[3];
};
static_assert(sizeof(SceneConstants) % 16 == 0);

struct Moment {
    Pose cam, body;
    float enemy[4] = {};
};
enum Move { kStand = 0, kTurn, kBoost, kMoves };
const char* const kMoveNames[kMoves] = {"standing, the head's small sway", "turning the head 40 degrees a second", "boosting ahead at 80 m/s"};
inline Moment When(Move move, int frame) {
    const double t = frame / 72.0;
    // The sway of a head that holds still: a few hundredths of a degree and a fraction of a millimetre (eight times that in the AC's metres).
    double yaw = 4 + 0.10 * std::sin(t * 2.1) + 0.03 * std::sin(t * 9.7), pitch = -2 + 0.08 * std::sin(t * 1.7 + 1) + 0.02 * std::sin(t * 11.3);
    double x = 0.012 * std::sin(t * 1.9), z = 0, y = 10 + 0.01 * std::sin(t * 2.6);
    if (move == kTurn) yaw += 40.0 * (t - 0.4);
    if (move == kBoost) z = 80.0 * t - 60.0;
    Moment m;
    m.cam = At(yaw, pitch, x, y, z);
    m.body = At(0, 0, 0, 0, z);
    m.enemy[0] = static_cast<float>(-14 + 16.0 * t);
    m.enemy[1] = static_cast<float>(9 + 2 * std::sin(t * 3));
    m.enemy[2] = static_cast<float>(44 + (move == kBoost ? z : 0.0));
    return m;
}

inline ID3D12PipelineState* g_scenePso = nullptr;
inline ID3D12RootSignature* g_sceneRoot = nullptr;
inline ID3D12Resource* g_constants = nullptr;
inline uint8_t* g_constantsAt = nullptr;
inline UINT g_constantsNext = 0;

inline bool MakeScene(Gpu& g) {
    ID3DBlob *cs = nullptr, *errors = nullptr, *blob = nullptr;
    if (FAILED(D3DCompile(kSceneHlsl, sizeof(kSceneHlsl) - 1, "scene", nullptr, nullptr, "CSMain", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cs, &errors))) {
        std::printf("the scene did not compile: %s\n", errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
        return false;
    }
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    D3D12_ROOT_SIGNATURE_DESC d{};
    d.NumParameters = 2;
    d.pParameters = params;
    if (FAILED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g_sceneRoot))))
        return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
    p.pRootSignature = g_sceneRoot;
    p.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
    const HRESULT hr = g.device->CreateComputePipelineState(&p, IID_PPV_ARGS(&g_scenePso));
    cs->Release();
    blob->Release();
    g_constants = Buffer(g, D3D12_HEAP_TYPE_UPLOAD, 512 * 64, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (FAILED(hr) || !g_constants) return false;
    g_constants->Map(0, nullptr, reinterpret_cast<void**>(&g_constantsAt));
    return true;
}

inline void DrawScene(Gpu& g, const SceneConstants& c, UINT table) {
    const UINT at = g_constantsNext++ % 64;
    std::memcpy(g_constantsAt + at * 512, &c, sizeof(c));
    g.list->SetComputeRootSignature(g_sceneRoot);
    g.list->SetPipelineState(g_scenePso);
    g.list->SetComputeRootConstantBufferView(0, g_constants->GetGPUVirtualAddress() + at * 512);
    g.list->SetComputeRootDescriptorTable(1, g.At(table));
    g.list->Dispatch((c.size[0] + 7) / 8, (c.size[1] + 7) / 8, 1);
}

inline SceneConstants Constants(const Moment& now, const Moment& was) {
    SceneConstants c{};
    c.cam = now.cam;
    c.was = was.cam;
    c.body = now.body;
    c.bodyWas = was.body;
    std::memcpy(c.enemy, now.enemy, sizeof(c.enemy));
    std::memcpy(c.enemyWas, was.enemy, sizeof(c.enemyWas));
    const float tans[4] = {-kTanX, kTanX, kTanY, -kTanY};
    std::memcpy(c.tans, tans, sizeof(tans));
    c.img[0] = kImgW;
    c.img[1] = kImgH;
    c.scale[0] = c.scale[1] = 1;
    c.size[0] = kImgW;
    c.size[1] = kImgH;
    c.samples = 1;
    c.lensA = kLens.a;
    c.lensB = kLens.b;
    return c;
}

// A box of `from` (in `state`) read back.
struct Reader {
    ID3D12Resource* buffer = nullptr;
    UINT pitch = 0;
};
inline void ReadBox(Gpu& g, Reader& r, ID3D12Resource* from, D3D12_RESOURCE_STATES state, DXGI_FORMAT f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    r.pitch = (w * 4 + 255) & ~255u;
    if (!r.buffer) r.buffer = Buffer(g, D3D12_HEAP_TYPE_READBACK, static_cast<uint64_t>(r.pitch) * h, D3D12_RESOURCE_STATE_COPY_DEST);
    Barrier(g, from, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{r.buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}}, src{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    to.PlacedFootprint.Footprint = {f, w, h, 1, r.pitch};
    const D3D12_BOX box{x, y, 0, x + w, y + h, 1};
    g.list->CopyTextureRegion(&to, 0, 0, 0, &src, &box);
    Barrier(g, from, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
}
inline std::vector<uint8_t> Take(const Reader& r, uint32_t w, uint32_t h) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    const uint8_t* p = nullptr;
    r.buffer->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&p)));
    for (uint32_t y = 0; y < h; ++y) std::memcpy(&out[static_cast<size_t>(y) * w * 4], p + static_cast<size_t>(y) * r.pitch, w * 4);
    r.buffer->Unmap(0, nullptr);
    return out;
}

inline void SavePng(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> flat = rgba;
    for (size_t i = 3; i < flat.size(); i += 4) flat[i] = 255;
    const std::string png = rv::nstereo::EncodePng(w, h, [&](uint32_t y) { return &flat[static_cast<size_t>(y) * w * 4]; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return;
    fwrite(png.data(), 1, png.size(), f);
    fclose(f);
    std::printf("      wrote %s\n", path.c_str());
}

}  // namespace proof
