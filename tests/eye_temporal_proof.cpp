// An offline measure of each eye's temporal inputs (docs/EYE-TEMPORAL.md "The offline proof"), a tool, not a self-test: a
// small ray-traced scene with what shimmers in the game (thin floor lines, rails, cables, window rows, a fence), a moving
// enemy without vectors of its own and a gun fixed to the AC, drawn as the game draws an eye (2560 x 1440, one sample a
// pixel, reversed depth) and put through the same code the mod uses: the kept part (2082 x 1440 -> 3151 x 2161), TemporalPass,
// EyeUpscaler with FSR 4. Each way is compared with the same scene drawn with 16 samples for each output pixel: how far off
// the picture is, and how much it changes from image to image when the true one does not (the flicker).
// Needs AMD's DLL and a real card. Run: build\bin\eye_temporal_proof.exe <folder for the pictures> [frames]
#include "test_gpu.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>

#include "nstereo/PngWrite.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/SpatialPass.h"
#include "upscale/StereoUpscaleMath.h"
#include "upscale/TemporalPass.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using namespace rv::upscale;
using namespace testgpu;

namespace {

constexpr uint32_t kImgW = 2560, kImgH = 1440, kSrcX = 239, kSrcW = 2082, kOutW = 3151, kOutH = 2161;
constexpr uint32_t kCropW = 1800, kCropH = 1400, kCropX = (kOutW - kCropW) / 2, kCropY = 600;  // what is measured, of the output
constexpr double kDeg = 3.14159265358979 / 180.0;
constexpr D3D12_RESOURCE_STATES kSrvState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kUavState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                kPs = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
const temporal::DepthLens kLens{-1.0f / 9999.0f, 10000.0f / 9999.0f};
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
Pose At(double yaw, double pitch, double x, double y, double z) {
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
Moment When(Move move, int frame) {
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

enum Way { kSpatial = 0, kSingle, kNoJitter, kPlain, kMasked, kWrongJitter, kTrue, kAllMarked, kWays };
const char* const kWayNames[kWays] = {
    "spatial (EASU + RCAS): what ships",        "FSR 4, one frame at a time (today's `fsr`)", "FSR 4 temporal, no jitter",
    "FSR 4 temporal + jitter",                  "FSR 4 temporal + jitter + mask",             "... with the jitter told the wrong way round",
    "... with true vectors for everything",     "... with every pixel marked in the mask"};

struct Chain {  // one way's own textures
    ID3D12Resource *colour[2] = {}, *depth[2] = {}, *mv = nullptr, *mask = nullptr, *out = nullptr;
    temporal::Shot last;
    bool have = false;
    int turn = 0;
    std::vector<uint8_t> before;  // its last output (the crop)
    double err[3] = {}, flick[3] = {};
    size_t resets = 0;
};

ID3D12PipelineState* g_scenePso = nullptr;
ID3D12RootSignature* g_sceneRoot = nullptr;
ID3D12Resource* g_constants = nullptr;
uint8_t* g_constantsAt = nullptr;
UINT g_constantsNext = 0;

bool MakeScene(Gpu& g) {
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

void DrawScene(Gpu& g, const SceneConstants& c, UINT table) {
    const UINT at = g_constantsNext++ % 64;
    std::memcpy(g_constantsAt + at * 512, &c, sizeof(c));
    g.list->SetComputeRootSignature(g_sceneRoot);
    g.list->SetPipelineState(g_scenePso);
    g.list->SetComputeRootConstantBufferView(0, g_constants->GetGPUVirtualAddress() + at * 512);
    g.list->SetComputeRootDescriptorTable(1, g.At(table));
    g.list->Dispatch((c.size[0] + 7) / 8, (c.size[1] + 7) / 8, 1);
}

SceneConstants Constants(const Moment& now, const Moment& was) {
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
void ReadBox(Gpu& g, Reader& r, ID3D12Resource* from, D3D12_RESOURCE_STATES state, DXGI_FORMAT f, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    r.pitch = (w * 4 + 255) & ~255u;
    if (!r.buffer) r.buffer = Buffer(g, D3D12_HEAP_TYPE_READBACK, static_cast<uint64_t>(r.pitch) * h, D3D12_RESOURCE_STATE_COPY_DEST);
    Barrier(g, from, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{r.buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}}, src{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    to.PlacedFootprint.Footprint = {f, w, h, 1, r.pitch};
    const D3D12_BOX box{x, y, 0, x + w, y + h, 1};
    g.list->CopyTextureRegion(&to, 0, 0, 0, &src, &box);
    Barrier(g, from, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
}
std::vector<uint8_t> Take(const Reader& r, uint32_t w, uint32_t h) {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    const uint8_t* p = nullptr;
    r.buffer->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&p)));
    for (uint32_t y = 0; y < h; ++y) std::memcpy(&out[static_cast<size_t>(y) * w * 4], p + static_cast<size_t>(y) * r.pitch, w * 4);
    r.buffer->Unmap(0, nullptr);
    return out;
}

void SavePng(const std::string& path, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> flat = rgba;
    for (size_t i = 3; i < flat.size(); i += 4) flat[i] = 255;
    const std::string png = rv::nstereo::EncodePng(w, h, [&](uint32_t y) { return &flat[static_cast<size_t>(y) * w * 4]; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return;
    fwrite(png.data(), 1, png.size(), f);
    fclose(f);
    std::printf("      wrote %s\n", path.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("eye_temporal_proof <folder for the pictures> [frames]\n");
        return 2;
    }
    const std::string folder = argv[1];
    const int frames = argc > 2 ? std::max(24, atoi(argv[2])) : 60, warm = 16;
    Gpu g;
    if (!Open(g, false) || !MakeScene(g)) {
        std::printf("no D3D12 card, or the scene was not made\n");
        return 1;
    }
    FfxLoader ffx;
    if (!ffx.Load(L"C:\\Apps\\_tools\\fidelityfx-sdk-1.1.4") && !ffx.Load(OwnModuleDir())) {
        std::printf("no FidelityFX DLL\n");
        return 1;
    }
    TemporalPass pass;
    SpatialPass spatial;
    if (!TemporalPass::Compile() || !pass.Init(g.device) || !SpatialPass::Compile() || !spatial.Init(g.device)) return 1;

    EyeUpscalerConfig single;
    single.eye = {kOutW, kOutH};
    single.shape = FinishedFrameShape(false);
    single.maxRender = {kSrcW, kImgH};
    EyeUpscalerConfig timed = single;
    timed.shape.infiniteFar = false;
    EyeUpscaler one(ffx), a(ffx), b(ffx), c(ffx);
    if (!one.Create(g.device, single) || !a.Create(g.device, timed) || !b.Create(g.device, timed) || !c.Create(g.device, timed)) return 1;
    std::printf("upscalers: %s (single frame), %s (temporal); %d jitter phases\n", one.Provider(0), a.Provider(0), a.PhaseCount());
    struct Use {
        EyeUpscaler* up;
        int eye;
    } uses[kWays] = {{nullptr, 0}, {&one, 0}, {&a, 0}, {&a, 1}, {&b, 0}, {&b, 1}, {&c, 0}, {&c, 1}};

    const auto uaf = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    constexpr DXGI_FORMAT kRgba = DXGI_FORMAT_R8G8B8A8_UNORM, kMid = DXGI_FORMAT_R10G10B10A2_UNORM;
    ID3D12Resource* gColour = Texture(g, kRgba, kImgW, kImgH, uaf, kUavState);
    ID3D12Resource* gDepth = Texture(g, DXGI_FORMAT_R32_FLOAT, kImgW, kImgH, uaf, kUavState);
    ID3D12Resource* gTrue = Texture(g, DXGI_FORMAT_R16G16_FLOAT, kImgW, kImgH, uaf, kUavState);
    ID3D12Resource* gRef = Texture(g, kRgba, kCropW, kCropH, uaf, kUavState);
    ID3D12Resource* gTrueKept = Texture(g, DXGI_FORMAT_R16G16_FLOAT, kSrcW, kImgH, D3D12_RESOURCE_FLAG_NONE);
    ID3D12Resource* zeroDepth = Texture(g, DXGI_FORMAT_R32_FLOAT, kSrcW, kImgH, D3D12_RESOURCE_FLAG_NONE);
    ID3D12Resource* zeroMv = Texture(g, DXGI_FORMAT_R16G16_FLOAT, kSrcW, kImgH, D3D12_RESOURCE_FLAG_NONE);
    {
        const std::vector<uint8_t> zero(static_cast<size_t>(kSrcW) * kImgH * 4);
        if (!Upload(g, zeroDepth, zero.data(), 4) || !Upload(g, zeroMv, zero.data(), 4)) return 1;
    }
    ID3D12Resource* ones = Texture(g, kTemporalMaskFormat, kSrcW, kImgH, D3D12_RESOURCE_FLAG_NONE);
    if (!Upload(g, ones, std::vector<uint8_t>(static_cast<size_t>(kSrcW) * kImgH, 255).data(), 1)) return 1;
    // Descriptors: 0..2 the scene's outputs, 3..5 the reference's, then ten for each way.
    Uav(g, gColour, kRgba, 0);
    Uav(g, gDepth, DXGI_FORMAT_R32_FLOAT, 1);
    Uav(g, gTrue, DXGI_FORMAT_R16G16_FLOAT, 2);
    Uav(g, gRef, kRgba, 3);
    Uav(g, gDepth, DXGI_FORMAT_R32_FLOAT, 4);
    Uav(g, gTrue, DXGI_FORMAT_R16G16_FLOAT, 5);
    ID3D12DescriptorHeap* rtvs = nullptr;
    const D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    g.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtvs));
    const auto rtv = [&](int i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtvs->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        return h;
    };
    ID3D12Resource* mid = Texture(g, kMid, kOutW, kOutH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* sharp = Texture(g, kRgba, kOutW, kOutH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    g.device->CreateRenderTargetView(mid, nullptr, rtv(0));
    g.device->CreateRenderTargetView(sharp, nullptr, rtv(1));
    Srv(g, gColour, kRgba, 240);
    Srv(g, mid, kMid, 241);
    if (!spatial.Ready(SpatialKind::Easu, kMid) || !spatial.Ready(SpatialKind::Rcas, kRgba)) return 1;

    // The timer.
    ID3D12QueryHeap* times = nullptr;
    const D3D12_QUERY_HEAP_DESC qh{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 4 * kWays, 0};
    g.device->CreateQueryHeap(&qh, IID_PPV_ARGS(&times));
    ID3D12Resource* timesRead = Buffer(g, D3D12_HEAP_TYPE_READBACK, 8 * 4 * kWays, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 hz = 1;
    g.queue->GetTimestampFrequency(&hz);

    EyePlan plan;
    plan.ok = true;
    plan.imgW = kImgW;
    plan.imgH = kImgH;
    plan.srcX = kSrcX;
    plan.srcW = kSrcW;
    plan.srcH = kImgH;
    plan.outW = kOutW;
    plan.outH = kOutH;
    const float halfX = std::atan(kTanX), halfY = std::atan(kTanY);
    const rv::stereo::Fov fov{-halfX, halfX, halfY, -halfY};

    Reader refRead, wayRead[kWays];
    double passMs = 0, fsrMs = 0, singleMs = 0;
    size_t timedFrames = 0;
    for (int mv = 0; mv < kMoves; ++mv) {
        const Move move = static_cast<Move>(mv);
        Chain chains[kWays];
        for (int w = 0; w < kWays; ++w) {
            Chain& h = chains[w];
            if (w == kSpatial) continue;
            h.out = Texture(g, kRgba, kOutW, kOutH, uaf, kUavState);
            for (int i = 0; i < 2; ++i) {
                h.colour[i] = Texture(g, kRgba, kSrcW, kImgH, D3D12_RESOURCE_FLAG_NONE, kSrvState);
                h.depth[i] = Texture(g, kTemporalDepthFormat, kSrcW, kImgH, uaf, kSrvState);
            }
            h.mv = Texture(g, kTemporalMvFormat, kSrcW, kImgH, uaf, kSrvState);
            h.mask = Texture(g, kTemporalMaskFormat, kSrcW, kImgH, uaf, kSrvState);
        }
        std::vector<uint8_t> refBefore;
        size_t measured = 0, pixels[3] = {};
        std::vector<uint8_t> keepRef, keepWay[kWays];
        for (int frame = 0; frame < frames; ++frame) {
            const Moment now = When(move, frame), was = When(move, std::max(0, frame - 1));
            // The true picture: 16 samples for each output pixel.
            Begin(g);
            {
                SceneConstants k = Constants(now, was);
                k.samples = 16;
                k.size[0] = kCropW;
                k.size[1] = kCropH;
                k.scale[0] = static_cast<float>(kSrcW) / kOutW;
                k.scale[1] = static_cast<float>(kImgH) / kOutH;
                k.origin[0] = kSrcX + kCropX * k.scale[0];
                k.origin[1] = kCropY * k.scale[1];
                DrawScene(g, k, 3);
                ReadBox(g, refRead, gRef, kUavState, kRgba, 0, 0, kCropW, kCropH);
            }
            for (int w = 0; w < kWays; ++w) {
                Chain& h = chains[w];
                const bool jittered = w >= kPlain, timedWay = w >= kNoJitter;
                const Jitter j = jittered ? uses[w].up->JitterFor(frame) : Jitter{};
                SceneConstants k = Constants(now, was);
                k.jitter[0] = j.x;
                k.jitter[1] = j.y;
                DrawScene(g, k, 0);
                if (w == kSpatial) {
                    Barrier(g, gColour, kUavState, kPs);
                    spatial.Draw(g.list, SpatialKind::Easu, kMid, g.At(240), rtv(0), kOutW, kOutH, MakeConstants(plan, 0.6f, false));
                    Barrier(g, mid, D3D12_RESOURCE_STATE_RENDER_TARGET, kPs);
                    spatial.Draw(g.list, SpatialKind::Rcas, kRgba, g.At(241), rtv(1), kOutW, kOutH, MakeConstants(plan, 0.6f, false));
                    Barrier(g, mid, kPs, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    Barrier(g, gColour, kPs, kUavState);
                    ReadBox(g, wayRead[w], sharp, D3D12_RESOURCE_STATE_RENDER_TARGET, kRgba, kCropX, kCropY, kCropW, kCropH);
                    continue;
                }
                ID3D12Resource *colour = h.colour[h.turn], *lastColour = h.colour[1 - h.turn], *depth = h.depth[h.turn], *lastDepth = h.depth[1 - h.turn];
                const auto copyKept = [&](ID3D12Resource* from, ID3D12Resource* to, D3D12_RESOURCE_STATES toState) {
                    Barrier(g, from, kUavState, D3D12_RESOURCE_STATE_COPY_SOURCE);
                    Barrier(g, to, toState, D3D12_RESOURCE_STATE_COPY_DEST);
                    D3D12_TEXTURE_COPY_LOCATION d{to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, s{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
                    const D3D12_BOX box{kSrcX, 0, 0, kSrcX + kSrcW, kImgH, 1};
                    g.list->CopyTextureRegion(&d, 0, 0, 0, &s, &box);
                    Barrier(g, to, D3D12_RESOURCE_STATE_COPY_DEST, toState);
                    Barrier(g, from, D3D12_RESOURCE_STATE_COPY_SOURCE, kUavState);
                };
                copyKept(gColour, colour, kSrvState);
                temporal::Shot shot;
                shot.s = calm::ShotOf(now.cam.m, fov, plan, kRgba, 1000 + frame * 14);
                shot.jitter = j;
                shot.lens = kLens;
                shot.body = calm::CameraOf(now.body.m);
                shot.outW = kOutW;
                shot.outH = kOutH;
                shot.frame = static_cast<uint64_t>(frame) + 1;
                const temporal::Reset why = temporal::Judge(h.have ? &h.last : nullptr, shot);
                if (timedWay) {
                    const bool mask = w == kMasked || w == kWrongJitter;
                    const UINT table = 10 + static_cast<UINT>(w) * 10;
                    Srv(g, gDepth, DXGI_FORMAT_R32_FLOAT, table);
                    Srv(g, lastDepth, DXGI_FORMAT_R32_FLOAT, table + 1);
                    Srv(g, colour, kRgba, table + 2);
                    Srv(g, lastColour, kRgba, table + 3);
                    Uav(g, h.mv, kTemporalMvFormat, table + 4);
                    Uav(g, h.mask, kTemporalMaskFormat, table + 5);
                    Uav(g, depth, kTemporalDepthFormat, table + 6);
                    Barrier(g, gDepth, kUavState, kSrvState);
                    for (ID3D12Resource* r : {h.mv, h.mask, depth}) Barrier(g, r, kSrvState, kUavState);
                    g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, w * 4);
                    pass.Run(g.list, g.At(table), temporal::Make(shot, why == temporal::Reset::None ? &h.last : nullptr, mask));
                    g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, w * 4 + 1);
                    for (ID3D12Resource* r : {h.mv, h.mask, depth}) Barrier(g, r, kUavState, kSrvState);
                    Barrier(g, gDepth, kSrvState, kUavState);
                    if (w == kTrue) copyKept(gTrue, gTrueKept, D3D12_RESOURCE_STATE_COMMON);
                }
                EyeInputs in;
                in.list = g.list;
                in.color = colour;
                in.depth = timedWay ? depth : zeroDepth;
                in.motionVectors = w == kTrue ? gTrueKept : timedWay ? h.mv : zeroMv;
                in.reactive = w == kMasked || w == kWrongJitter ? h.mask : w == kAllMarked ? ones : nullptr;
                in.transparency = w == kAllMarked ? ones : nullptr;
                in.output = h.out;
                in.render = {kSrcW, kImgH};
                in.jitter = w == kWrongJitter ? Jitter{-j.x, -j.y} : j;
                in.mvScale = {1, 1};
                temporal::PlanesOf(kLens, &in.nearM, &in.farM);
                if (!timedWay) in.nearM = 0.1f, in.farM = 0;
                in.fovYRad = halfY * 2;
                in.dispatchFlags = FinishedFrameDispatchFlags(false);
                in.frame.gameReset = !timedWay || why != temporal::Reset::None;
                in.frame.gameFrameMs = 1000.0f / 72;
                in.frame.nowMs = 1000 + static_cast<uint64_t>(frame) * 14;
                if (in.frame.gameReset) ++h.resets;
                if (w == kTrue) Barrier(g, gTrueKept, D3D12_RESOURCE_STATE_COMMON, kSrvState);
                if (w == kAllMarked) Barrier(g, ones, D3D12_RESOURCE_STATE_COMMON, kSrvState);
                if (!timedWay)
                    for (ID3D12Resource* r : {zeroDepth, zeroMv}) Barrier(g, r, D3D12_RESOURCE_STATE_COMMON, kSrvState);
                g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, w * 4 + 2);
                const uint32_t code = uses[w].up->Dispatch(uses[w].eye, in);
                g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, w * 4 + 3);
                if (code) {
                    std::printf("the dispatch of \"%s\" was refused: code %u\n", kWayNames[w], code);
                    return 1;
                }
                ID3D12DescriptorHeap* heaps[] = {g.heap};
                g.list->SetDescriptorHeaps(1, heaps);
                if (w == kTrue) Barrier(g, gTrueKept, kSrvState, D3D12_RESOURCE_STATE_COMMON);
                if (w == kAllMarked) Barrier(g, ones, kSrvState, D3D12_RESOURCE_STATE_COMMON);
                if (!timedWay)
                    for (ID3D12Resource* r : {zeroDepth, zeroMv}) Barrier(g, r, kSrvState, D3D12_RESOURCE_STATE_COMMON);
                ReadBox(g, wayRead[w], h.out, kUavState, kRgba, kCropX, kCropY, kCropW, kCropH);
                h.last = shot;
                h.have = true;
                h.turn = 1 - h.turn;
            }
            g.list->ResolveQueryData(times, D3D12_QUERY_TYPE_TIMESTAMP, 4 * kMasked, 4, timesRead, 0);
            g.list->ResolveQueryData(times, D3D12_QUERY_TYPE_TIMESTAMP, 4 * kSingle + 2, 2, timesRead, 32);
            if (!Finish(g)) {
                std::printf("the GPU did not finish, or its device is gone (0x%08X)\n", static_cast<unsigned>(g.device->GetDeviceRemovedReason()));
                return 1;
            }
            const std::vector<uint8_t> ref = Take(refRead, kCropW, kCropH);
            const bool count = frame >= warm;
            if (count) {
                ++measured;
                const uint64_t* q = nullptr;
                timesRead->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint64_t**>(&q)));
                passMs += 1000.0 * static_cast<double>(q[1] - q[0]) / static_cast<double>(hz);
                fsrMs += 1000.0 * static_cast<double>(q[3] - q[2]) / static_cast<double>(hz);
                singleMs += 1000.0 * static_cast<double>(q[5] - q[4]) / static_cast<double>(hz);
                timesRead->Unmap(0, nullptr);
                ++timedFrames;
                for (size_t i = 3; i < ref.size(); i += 4) ++pixels[ref[i] < 64 ? 0 : ref[i] < 192 ? 1 : 2];
            }
            for (int w = 0; w < kWays; ++w) {
                Chain& h = chains[w];
                std::vector<uint8_t> out = Take(wayRead[w], kCropW, kCropH);
                if (count) {
                    for (size_t i = 0; i < ref.size(); i += 4) {
                        const int kind = ref[i + 3] < 64 ? 0 : ref[i + 3] < 192 ? 1 : 2;
                        int e = 0, f = 0;
                        for (int k = 0; k < 3; ++k) {
                            e += std::abs(out[i + k] - ref[i + k]);
                            f += std::abs((out[i + k] - h.before[i + k]) - (ref[i + k] - refBefore[i + k]));
                        }
                        h.err[kind] += e / 3.0;
                        h.flick[kind] += f / 3.0;
                    }
                }
                if (frame == frames - 1) keepWay[w] = out;
                h.before = std::move(out);
            }
            if (frame == frames - 1) keepRef = ref;
            refBefore = ref;
        }
        std::printf("\n%s: %zu images measured; error and flicker in steps of 255 (the world | the AC's gun | the enemy)\n", kMoveNames[move], measured);
        for (int w = 0; w < kWays; ++w) {
            const Chain& h = chains[w];
            const auto of = [&](const double* v, int k) { return pixels[k] ? v[k] / static_cast<double>(pixels[k]) : 0.0; };
            std::printf("  %-46s error %5.2f | %5.2f | %5.2f   flicker %5.2f | %5.2f | %5.2f   resets %zu\n", kWayNames[w], of(h.err, 0), of(h.err, 1), of(h.err, 2),
                        of(h.flick, 0), of(h.flick, 1), of(h.flick, 2), h.resets);
        }
        {   // What the mask marked in the last image, by what is there.
            const std::vector<uint8_t> m = Read(g, chains[kMasked].mask, kSrvState, 1), kind = Read(g, gColour, kUavState, 4);
            double sum[3] = {};
            size_t n[3] = {};
            for (uint32_t y = 0; y < kImgH && !m.empty() && !kind.empty(); ++y)
                for (uint32_t x = 0; x < kSrcW; ++x) {
                    const uint8_t k = kind[(static_cast<size_t>(y) * kImgW + x + kSrcX) * 4 + 3];
                    const int i = k < 64 ? 0 : k < 192 ? 1 : 2;
                    sum[i] += m[static_cast<size_t>(y) * kSrcW + x] / 255.0;
                    ++n[i];
                }
            std::printf("  the mask marks %.1f%% of the world, %.1f%% of the gun, %.1f%% of the enemy\n", n[0] ? 100 * sum[0] / n[0] : 0, n[1] ? 100 * sum[1] / n[1] : 0,
                        n[2] ? 100 * sum[2] / n[2] : 0);
        }
        // Side by side: the true picture, what ships, today's `fsr`, the new way (with the mask), each a part of the last image.
        const int order[4] = {-1, kSpatial, kSingle, kMasked};
        const struct {
            const char* name;
            uint32_t x, y;
        } spots[2] = {{"world", 250, 60}, {"enemy", 760, 260}};
        for (const auto& spot : spots) {
            constexpr uint32_t w = 480, hgt = 480;
            std::vector<uint8_t> sheet(static_cast<size_t>(w) * 4 * hgt * 4);
            for (int t = 0; t < 4; ++t) {
                const std::vector<uint8_t>& from = order[t] < 0 ? keepRef : keepWay[order[t]];
                for (uint32_t y = 0; y < hgt; ++y)
                    std::memcpy(&sheet[(static_cast<size_t>(y) * w * 4 + t * w) * 4], &from[(static_cast<size_t>(y + spot.y) * kCropW + spot.x) * 4], (w - 4) * 4);
            }
            SavePng(folder + "\\" + (move == kStand ? "stand" : move == kTurn ? "turn" : "boost") + "_" + spot.name + "__true_spatial_single_temporal.png", w * 4, hgt, sheet);
        }
        for (Chain& h : chains) {
            Release(h.colour[0]), Release(h.colour[1]), Release(h.depth[0]), Release(h.depth[1]);
            Release(h.mv), Release(h.mask), Release(h.out);
        }
    }
    std::printf("\nGPU time an eye at %ux%u -> %ux%u: the temporal pass %.3f ms, FSR temporal %.3f ms (one frame at a time: %.3f ms)\n", kSrcW, kImgH, kOutW, kOutH,
                passMs / timedFrames, fsrMs / timedFrames, singleMs / timedFrames);
    // What one copy of a whole screen-sized texture costs: the eye's depth beside its image, and the game's own memories of the
    // last frame (docs/EYE-TEMPORAL.md "The game's own TAA").
    const struct {
        const char* name;
        DXGI_FORMAT from, to;
        bool depth;
    } copies[] = {{"the depth's plane (D32 S8 -> R32)", DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_TYPELESS, true},
                  {"the TAA's colour (R11G11B10F)", DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT, false},
                  {"its vectors (RG16F)", DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, false},
                  {"its stencil (R8)", DXGI_FORMAT_R8_UINT, DXGI_FORMAT_R8_UINT, false}};
    std::printf("GPU time of one copy at %ux%u (from an empty texture, which the card keeps compressed: a floor, not the game's):", kImgW, kImgH);
    for (const auto& k : copies) {
        const auto flags = k.depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        const auto drawn = k.depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12Resource* from = Texture(g, k.from, kImgW, kImgH, flags, drawn);
        ID3D12Resource* to = Texture(g, k.to, kImgW, kImgH, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
        Begin(g);
        constexpr int kTimes = 64;
        for (int i = 0; i <= kTimes; ++i) {
            if (i == 1) g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, 0);  // the first one alone, not counted
            Barrier(g, from, drawn, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION d{to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, s{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            g.list->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr);
            Barrier(g, from, D3D12_RESOURCE_STATE_COPY_SOURCE, drawn);
            D3D12_RESOURCE_BARRIER twice[2]{};  // each copy waits for the one before, as in a frame
            for (D3D12_RESOURCE_BARRIER& x : twice) x.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            twice[0].Transition = {to, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON};
            twice[1].Transition = {to, 0, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST};
            g.list->ResourceBarrier(1, &twice[0]);
            g.list->ResourceBarrier(1, &twice[1]);
        }
        g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, 1);
        g.list->ResolveQueryData(times, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, timesRead, 0);
        if (!Finish(g)) return 1;
        const uint64_t* q = nullptr;
        timesRead->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint64_t**>(&q)));
        std::printf(" %s %.3f ms;", k.name, 1000.0 * static_cast<double>(q[1] - q[0]) / static_cast<double>(hz) / kTimes);
        timesRead->Unmap(0, nullptr);
        Release(from);
        Release(to);
    }
    std::printf("\n");
    for (EyeUpscaler* u : {&one, &a, &b, &c}) u->Destroy();
    pass.Release();
    spatial.Release();
    ffx.Unload();
    return 0;
}
