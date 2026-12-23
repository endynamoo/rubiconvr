// The temporal pass on a GPU (src/upscale/TemporalPass.h, TemporalShaders.h) against the same steps in C++
// (TemporalMath.h Pixel), pixel by pixel, on WARP with the D3D12 debug layer: a camera that turns and travels with a kept
// part that moves, the AC's own near things, the mask on and off, and an image without a history. Checks as well that a
// depth-stencil texture's depth can be copied into the texture the pass reads (what xr/GameEyeSource.cpp does).
// And the whole step the headset's queue does (src/upscale/EyeTemporal.h): two eyes' images with their depths in, the
// upscaler's inputs out.
// SKIP (exit 0) without a D3D12 WARP device. Run: build\bin\temporal_pass_selftest.exe [--gpu: the PC's own card]
#include "test_gpu.h"

#include <algorithm>
#include <cstdlib>

#include "upscale/EyeTemporal.h"
#include "upscale/TemporalPass.h"
#include "xr/EyeInputsLive.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;
using namespace testgpu;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr uint32_t kW = 320, kH = 200;
constexpr double kDeg = 3.14159265358979 / 180.0;
constexpr D3D12_RESOURCE_STATES kSrvState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kUavState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

uint32_t g_seed = 12345;
uint32_t Next() { return g_seed = g_seed * 1664525u + 1013904223u, g_seed >> 8; }

struct Img {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> px;  // RGBA8
    calm::Rgb At(int x, int y) const {
        x = std::clamp(x, 0, static_cast<int>(w) - 1);
        y = std::clamp(y, 0, static_cast<int>(h) - 1);
        const uint8_t* p = &px[(static_cast<size_t>(y) * w + x) * 4];
        return {{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f}};
    }
};
// Blocks and stripes, moved by (dx, dy), with a little noise.
Img Picture(uint32_t w, uint32_t h, int dx, int dy) {
    Img m{w, h, {}};
    m.px.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            const int bx = (static_cast<int>(x) + dx + 1000) / 13, by = (static_cast<int>(y) + dy + 1000) / 9;
            const uint32_t v = static_cast<uint32_t>(bx * 7919 + by * 104729) * 2654435761u;
            uint8_t* p = &m.px[(static_cast<size_t>(y) * w + x) * 4];
            for (int k = 0; k < 3; ++k) p[k] = static_cast<uint8_t>(std::min(255u, ((v >> (8 * k)) & 0xDF) + Next() % 32));
            p[3] = 255;
        }
    return m;
}
struct DepthImg {
    uint32_t w = 0, h = 0;
    std::vector<float> d;
    float At(int x, int y) const {
        return d[static_cast<size_t>(std::clamp(y, 0, static_cast<int>(h) - 1)) * w + std::clamp(x, 0, static_cast<int>(w) - 1)];
    }
};
const temporal::DepthLens kLens{-1.0f / 9999.0f, 10000.0f / 9999.0f};
// Ground, a wall of blocks, and near things (an arm) in one corner; the far plane at the top.
DepthImg Depths(uint32_t w, uint32_t h, int dx) {
    DepthImg m{w, h, std::vector<float>(static_cast<size_t>(w) * h)};
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            float z = 8.0f + 90.0f * static_cast<float>((static_cast<int>(x + 500) + dx) / 40 % 5);
            if (y < h / 6) z = 1e6f;
            if (x > w * 2 / 3 && y > h / 2) z = 1.5f + 0.01f * static_cast<float>(x % 50);
            m.d[static_cast<size_t>(y) * w + x] = std::max(0.0f, kLens.a + kLens.b / z);
        }
    return m;
}

void World(double yaw, double pitch, double x, double y, double z, float m[16]) {
    const double cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg);
    const double v[16] = {cy, 0, -sy, 0, -sy * sp, cp, -cy * sp, 0, sy * cp, sp, cy * cp, 0, x, y, z, 1};
    for (int i = 0; i < 16; ++i) m[i] = static_cast<float>(v[i]);
}
temporal::Shot ShotAt(double yaw, double pitch, double x, double y, double z, uint32_t srcX, uint32_t srcY, uint32_t srcW, uint32_t srcH,
                      Jitter j, uint64_t frame) {
    float m[16];
    World(yaw, pitch, x, y, z, m);
    EyePlan p;
    p.ok = true;
    p.imgW = kW;
    p.imgH = kH;
    p.srcX = srcX;
    p.srcY = srcY;
    p.srcW = srcW;
    p.srcH = srcH;
    temporal::Shot s;
    s.s = calm::ShotOf(m, {-1.0f, 1.0f, 0.75f, -0.75f}, p, 28, frame * 14);
    s.jitter = j;
    s.lens = kLens;
    World(yaw * 0.5, 0, x, y - 3, z, m);
    s.body = calm::CameraOf(m);
    s.frame = frame;
    return s;
}

struct Out {
    std::vector<uint8_t> mv, mask, depth;
    bool ok = false;
};
// The pass over uploaded pictures.
Out RunPass(Gpu& g, TemporalPass& pass, const temporal::Constants& c, const DepthImg& depth, const DepthImg& lastDepth, const Img& src,
            const Img& last) {
    ID3D12Resource* in[4] = {
        Texture(g, DXGI_FORMAT_R32_FLOAT, depth.w, depth.h, D3D12_RESOURCE_FLAG_NONE),
        Texture(g, DXGI_FORMAT_R32_FLOAT, lastDepth.w, lastDepth.h, D3D12_RESOURCE_FLAG_NONE),
        Texture(g, DXGI_FORMAT_R8G8B8A8_UNORM, src.w, src.h, D3D12_RESOURCE_FLAG_NONE),
        Texture(g, DXGI_FORMAT_R8G8B8A8_UNORM, last.w, last.h, D3D12_RESOURCE_FLAG_NONE),
    };
    const uint32_t w = static_cast<uint32_t>(c.size[0]), h = static_cast<uint32_t>(c.size[1]);
    const DXGI_FORMAT of[3] = {kTemporalMvFormat, kTemporalMaskFormat, kTemporalDepthFormat};
    ID3D12Resource* out[3];
    for (int i = 0; i < 3; ++i) out[i] = Texture(g, of[i], w, h, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, kUavState);
    Out o;
    bool ok = in[0] && in[1] && in[2] && in[3] && out[0] && out[1] && out[2];
    ok = ok && Upload(g, in[0], depth.d.data(), 4) && Upload(g, in[1], lastDepth.d.data(), 4) && Upload(g, in[2], src.px.data(), 4) &&
         Upload(g, in[3], last.px.data(), 4);
    if (ok) {
        for (UINT i = 0; i < 4; ++i) Srv(g, in[i], i < 2 ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM, i);
        for (UINT i = 0; i < 3; ++i) Uav(g, out[i], of[i], 4 + i);
        Begin(g);
        for (ID3D12Resource* r : in) Barrier(g, r, D3D12_RESOURCE_STATE_COMMON, kSrvState);
        ok = pass.Run(g.list, g.At(0), c);
        ok = Finish(g) && ok;
        o.mv = Read(g, out[0], kUavState, 4);
        o.mask = Read(g, out[1], kUavState, 1);
        o.depth = Read(g, out[2], kUavState, 4);
        ok = ok && !o.mv.empty() && !o.mask.empty() && !o.depth.empty();
    }
    for (ID3D12Resource*& r : in) Release(r);
    for (ID3D12Resource*& r : out) Release(r);
    o.ok = ok;
    return o;
}

struct Diff {
    size_t pixels = 0, wrong = 0, body = 0, marked = 0, moving = 0;
    double worstMv = 0, worstMask = 0;
    bool depth = true;
};
Diff Compare(const Out& o, const temporal::Constants& c, const DepthImg& depth, const DepthImg& lastDepth, const Img& src, const Img& last) {
    Diff d;
    const int w = c.size[0], h = c.size[1];
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t at = static_cast<size_t>(y) * w + x;
            const temporal::Result r = temporal::Pixel(
                c, x, y, [&](int a, int b) { return depth.At(a, b); }, [&](int a, int b) { return lastDepth.At(a, b); },
                [&](int a, int b) { return src.At(a, b); }, [&](int a, int b) { return last.At(a, b); });
            uint16_t half[2];
            std::memcpy(half, &o.mv[at * 4], 4);
            const double gx = HalfToFloat(half[0]), gy = HalfToFloat(half[1]), len = std::hypot(r.mv[0], r.mv[1]);
            const double em = std::hypot(gx - r.mv[0], gy - r.mv[1]) / std::max(1.0, len * 0.02);
            const double ek = std::fabs(o.mask[at] / 255.0 - r.mask);
            float kept;
            std::memcpy(&kept, &o.depth[at * 4], 4);
            d.depth &= kept == depth.At(x + c.corner[0], y + c.corner[1]);
            ++d.pixels;
            d.body += r.body;
            d.marked += r.mask > 0.5f;
            d.moving += len > 1.0;
            if (em > 0.05 || ek > 0.02) {  // a tie between the two ways may fall either way
                ++d.wrong;
                continue;
            }
            d.worstMv = std::max(d.worstMv, em);
            d.worstMask = std::max(d.worstMask, ek);
        }
    return d;
}

// The game's depth is a depth-stencil texture; which copies of its depth D3D12 allows into what the pass reads.
void CopyDepth(Gpu& g) {
    struct Kind {
        const char* name;
        DXGI_FORMAT typeless, dsv, copy, view;
    } kinds[] = {
        {"D32 S8 into the same family", DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32G8X24_TYPELESS,
         DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS},
        {"D32 into R32", DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT},
        {"D32 S8's depth plane into R32", DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_TYPELESS,
         DXGI_FORMAT_R32_FLOAT},
    };
    ID3D12DescriptorHeap* dsvs = nullptr;
    const D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    g.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvs));
    for (const Kind& k : kinds) {
        ID3D12Resource* depth = Texture(g, k.typeless, 64, 32, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ID3D12Resource* copy = Texture(g, k.copy, 64, 32, D3D12_RESOURCE_FLAG_NONE);
        const uint64_t before = DebugErrors(g.device);
        bool ok = depth && copy && dsvs;
        if (ok) {
            D3D12_DEPTH_STENCIL_VIEW_DESC v{};
            v.Format = k.dsv;
            v.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            g.device->CreateDepthStencilView(depth, &v, dsvs->GetCPUDescriptorHandleForHeapStart());
            Begin(g);
            g.list->ClearDepthStencilView(dsvs->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 0.375f, 0, 0, nullptr);
            // Only the depth's plane moves: the stencil's may be in another state (D3D12: subresource 1).
            Barrier(g, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            Barrier(g, copy, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            D3D12_TEXTURE_COPY_LOCATION to{copy, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, from{depth, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            to.SubresourceIndex = from.SubresourceIndex = 0;
            g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            Barrier(g, depth, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            Barrier(g, copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
            ok = Finish(g);
        }
        // The value that arrives: every pixel the cleared one (D32's copy only: the family's plane is read by the view alone).
        if (ok && k.copy == DXGI_FORMAT_R32_TYPELESS) {
            const std::vector<uint8_t> got = Read(g, copy, D3D12_RESOURCE_STATE_COMMON, 4);
            size_t same = 0;
            for (size_t i = 0; i + 4 <= got.size(); i += 4) {
                float v;
                std::memcpy(&v, &got[i], 4);
                same += v == 0.375f;
            }
            ok = same == 64 * 32;
        }
        const bool clean = DebugErrors(g.device) == before;
        std::printf("      %s: %s\n", k.name, ok && clean ? "allowed" : "refused");
        Check(ok && clean, k.name);
        Release(depth);
        Release(copy);
    }
    Release(dsvs);
}



// One headset frame through EyeTemporal: both eyes' kept parts in, FSR's inputs out.
void Step(Gpu& g) {
    using namespace rv::upscale::eyetemporal;
    constexpr Size kRender{240, 180};
    constexpr DXGI_FORMAT kRgba = DXGI_FORMAT_R8G8B8A8_UNORM;

    constexpr int32_t kPhases = 18;
    const auto idle = [] {};
    EyeOutSettings set;
    set.mode = EyeMode::Fsr;
    Configure(set);
    Check(!Wanted() && !Prepare(g.device, kRender, kRgba, kPhases, idle) && !Colour(0) && !rv::eyeinputs::Live().WantsDepth(),
          "not asked for: nothing is made, nothing is wanted of the other threads");
    set.temporal = set.temporalJitter = set.temporalMask = true;
    Configure(set);
    Check(Wanted() && Prepare(g.device, kRender, kRgba, kPhases, idle) && Colour(0) && Colour(1) && Colour(0) != Colour(1), "asked for: textures for each eye");
    Check(rv::eyeinputs::Live().WantsDepth() && !rv::eyeinputs::Live().WantsJitter(), "... and the depth is wanted, but no jitter before the inputs come");

    rv::stereo::EyeImage pair[2];
    EyePlan plans[2];
    ID3D12Resource* depths[2] = {};
    const DepthImg depth = Depths(kW, kH, 0);
    for (int e = 0; e < 2; ++e) {
        depths[e] = Texture(g, DXGI_FORMAT_R32_TYPELESS, kW, kH, D3D12_RESOURCE_FLAG_NONE);
        Upload(g, depths[e], depth.d.data(), 4);
        plans[e].ok = true;
        plans[e].imgW = kW;
        plans[e].imgH = kH;
        plans[e].srcX = 20 + 3 * e;
        plans[e].srcY = 4;
        plans[e].srcW = 240;
        plans[e].srcH = 180;
        pair[e].view.fov = {-1.0f, 1.0f, 0.75f, -0.75f};
        pair[e].format = kRgba;
        pair[e].width = kW;
        pair[e].height = kH;
        pair[e].haveCamera = pair[e].haveBody = true;
        pair[e].depth = depths[e];
    }
    const auto frame = [&](uint64_t n, double z, bool note) {
        for (int e = 0; e < 2; ++e) {
            pair[e].gameFrame = n;
            World(5, 0, 100 + 0.5 * e, 20, z, pair[e].camera);
            World(5, 0, 100, 10, z, pair[e].body);
        }
        Jitter j;
        rv::eyeinputs::Live().JitterFor(n, &j);
        if (n == 54) j.x += 0.3f;  // the game's own on top of ours
        if (note) rv::eyeinputs::Live().NoteDrawn(n, 2 * j.x / kW, -2 * j.y / kH, kLens.a, kLens.b, kW, kH);
    };
    // Records both eyes and says what the upscaler would be told; `mv`: each eye's vectors read back.
    const auto record = [&](EyeInputs in[2], std::vector<uint8_t> mv[2]) {
        bool ok = true;
        const Img src = Picture(kRender.w, kRender.h, 0, 0);
        for (int e = 0; e < 2; ++e) {
            // The caller puts the kept part there and leaves it readable.
            Begin(g);
            Barrier(g, Colour(e), kSrvState, D3D12_RESOURCE_STATE_COMMON);
            ok &= Finish(g) && Upload(g, Colour(e), src.px.data(), 4);
        }
        Begin(g);
        for (int e = 0; e < 2; ++e) {
            Barrier(g, Colour(e), D3D12_RESOURCE_STATE_COMMON, kSrvState);
            in[e].list = g.list;
            ok &= Fill(g.list, 1, e, pair[e], &in[e]);
        }
        ok &= Finish(g);
        for (int e = 0; e < 2 && ok; ++e) mv[e] = Read(g, in[e].motionVectors, kSrvState, 4);
        return ok;
    };
    const auto longest = [](const std::vector<uint8_t>& mv) {
        double most = 0;
        for (size_t i = 0; i + 4 <= mv.size(); i += 4) {
            uint16_t h[2];
            std::memcpy(h, &mv[i], 4);
            most = std::max<double>(most, std::hypot(HalfToFloat(h[0]), HalfToFloat(h[1])));
        }
        return most;
    };
    EyeInputs a[2], b[2];
    std::vector<uint8_t> mv[2];
    for (uint64_t n = 1; n <= 40; ++n) {
        frame(n, 0.0, true);
        Pair(pair, plans, 364, 270);
        Prepare(g.device, kRender, kRgba, kPhases, idle);
        if (n == 20) Check(!rv::eyeinputs::Live().WantsJitter() && !*Missing(), "20 pairs with all inputs: not yet");
    }
    Check(rv::eyeinputs::Live().WantsJitter(), "after half a second of them the jitter is wanted too");
    pair[0].haveCamera = false;
    frame(49, 0.0, true);
    Check(!Pair(pair, plans, 364, 270) && *Missing(), "a frame whose camera is not known: without a history");
    pair[0].haveCamera = true;
    Prepare(g.device, kRender, kRgba, kPhases, idle);
    Check(rv::eyeinputs::Live().WantsDepth() && !rv::eyeinputs::Live().WantsJitter(), "... and no jitter any more: nobody would put that picture together");
    frame(50, 0.0, false);
    Check(!Pair(pair, plans, 364, 270) && *Missing(), "a frame whose lens nobody read: the same");
    rv::eyeinputs::Live().Want(true, true, kPhases, GetTickCount64());  // as if those 30 pairs had come again
    frame(51, 0.0, true);
    Check(Pair(pair, plans, 364, 270) && record(a, mv), "the first pair");
    Check(a[0].frame.gameReset && a[1].frame.gameReset && longest(mv[0]) == 0.0, "... starts both histories, without motion");
    Jitter want;
    const bool ours = rv::eyeinputs::Live().JitterFor(51, &want) && std::fabs(want.x) + std::fabs(want.y) > 0.01f;
    Check(a[0].depth && a[0].motionVectors && a[0].reactive && a[0].depth != a[1].depth && a[0].color != a[1].color && a[0].mvScale.x == 1.0f &&
              ours && std::fabs(a[0].jitter.x - want.x) < 1e-4f && std::fabs(a[0].jitter.y - want.y) < 1e-4f && std::fabs(a[0].nearM - 1.0f) < 1e-3f &&
              std::fabs(a[0].farM - 10000.0f) < 20.0f,
          "... with each eye's own textures, the jitter it was drawn with and the game's planes");
    frame(52, 0.8, true);
    Check(Pair(pair, plans, 364, 270) && record(b, mv), "the next pair, 0.8 m further");
    Check(!b[0].frame.gameReset && !b[1].frame.gameReset && longest(mv[0]) > 2.0 && longest(mv[1]) > 2.0 && b[0].color != a[0].color && b[0].depth != a[0].depth,
          "... goes on from the last, with motion, into the other textures");
    Check(!Pair(pair, plans, 364, 270) || (record(b, mv) && b[0].frame.gameReset), "the same game frame once more: not its own history");
    frame(53, 0.9, true);
    pair[1].depth = nullptr;
    Check(!Pair(pair, plans, 364, 270) && !Fill(nullptr, 1, 0, pair[0], &a[0]), "one eye without a depth: both without a history");
    pair[1].depth = depths[1];
    rv::eyeinputs::Live().Want(true, true, kPhases, GetTickCount64());
    frame(54, 1.0, true);
    Check(Pair(pair, plans, 364, 270) && record(b, mv) && b[0].frame.gameReset && b[1].frame.gameReset, "... and the pair after it starts again, both eyes together");
    Check(b[0].jitter.x == 0.0f && b[0].jitter.y == 0.0f, "a frame drawn with another jitter than ours (the game's anti-aliasing): none is told");
    // A game that does not draw with our jitter: it is given up, the history goes on.
    for (uint64_t n = 100; n < 260; ++n) {
        for (int e = 0; e < 2; ++e) pair[e].gameFrame = n;
        rv::eyeinputs::Live().NoteDrawn(n, 0, 0, kLens.a, kLens.b, kW, kH);
        if (!Pair(pair, plans, 364, 270)) break;
        Prepare(g.device, kRender, kRgba, kPhases, idle);
        if (n == 150) Check(rv::eyeinputs::Live().WantsJitter(), "wanted again, and never drawn");
    }
    Check(!*Missing() && rv::eyeinputs::Live().WantsDepth() && !rv::eyeinputs::Live().WantsJitter(), "a jitter that is never drawn is given up, the history goes on");
    Stats(1.0);
    Rest(idle);
    Check(Wanted() && !Colour(0) && !rv::eyeinputs::Live().WantsDepth(), "something else draws for now: the textures go, nothing is wanted");
    Check(Prepare(g.device, kRender, kRgba, kPhases, idle) && Colour(0), "... and it is there again when it is asked");
    Configure(EyeOutSettings{});
    Check(!Prepare(g.device, kRender, kRgba, kPhases, idle) && !Colour(0) && !rv::eyeinputs::Live().WantsDepth(), "turned off: the same");
    set.mode = EyeMode::Dlss;
    Configure(set);
    Check(Wanted(), "`dlss` takes the same history");
    set.mode = EyeMode::Spatial;
    Configure(set);
    Check(!Wanted(), "`spatial` has none");
    Release();
    testgpu::Release(depths[0]);
    testgpu::Release(depths[1]);
}
}  // namespace

int main(int argc, char** argv) {
    const bool card = argc > 1 && !std::strcmp(argv[1], "--gpu");
    const bool debug = EnableDebugLayer();
    Gpu g;
    if (!Open(g, !card)) {
        std::printf("SKIP: no D3D12 WARP device\n");
        return 0;
    }
    std::printf("      the D3D12 debug layer is %s\n", debug ? "on" : "not on this PC");
    Check(TemporalPass::Compile() && TemporalPass::Compiled(), "the shader compiles");
    {
        TemporalPass pass;
        Check(pass.Init(g.device), "its pipeline is made");
        struct Case {
            const char* name;
            bool history, mask, body;
        } cases[] = {{"travel, a turn, the AC's own things and the mask", true, true, true},
                     {"the same without the AC's place", true, true, false},
                     {"no mask", true, false, true},
                     {"no history", false, true, true}};
        for (const Case& k : cases) {
            const temporal::Shot last = ShotAt(12, -3, 100, 20, -50, 20, 4, 240, 180, {0.31f, -0.2f}, 1);
            temporal::Shot now = ShotAt(12.6, -2.8, 100.3, 20.02, -49.2, 22, 3, 241, 181, {-0.12f, 0.44f}, 2);
            if (!k.body) now.body = {};
            const temporal::Constants c = temporal::Make(now, k.history ? &last : nullptr, k.mask);
            const DepthImg depth = Depths(kW, kH, 0), lastDepth = Depths(240, 180, 1);
            const Img src = Picture(241, 181, 0, 0), was = Picture(240, 180, 4, 1);
            const Out o = RunPass(g, pass, c, depth, lastDepth, src, was);
            if (!o.ok) {
                Check(false, k.name);
                continue;
            }
            const Diff d = Compare(o, c, depth, lastDepth, src, was);
            std::printf("      %s: %zu pixels, %zu differ; worst vector %.4f px, mask %.4f; %zu moving, %zu the AC's, %zu marked\n", k.name,
                        d.pixels, d.wrong, d.worstMv, d.worstMask, d.moving, d.body, d.marked);
            char what[200];
            std::snprintf(what, sizeof(what), "%s: the GPU gives what the C++ gives", k.name);
            Check(d.wrong * 1000 <= d.pixels && d.depth, what);
            Check(k.history ? d.moving > d.pixels / 3 : (d.moving == 0 && d.marked == 0), k.history ? "... and there is motion in it" : "... which is nothing");
            if (k.body && k.history) Check(d.body > 100 && d.body < d.pixels / 2, "... and some of it is the AC's own");
            if (!k.mask) Check(d.marked == 0, "... and no mask");
        }
        Check(!pass.Run(nullptr, g.At(0), {}), "nothing to record into: refused");
    }
    CopyDepth(g);
    Step(g);
    const uint64_t errors = DebugErrors(g.device);
    std::printf("      debug layer errors in all: %llu\n", static_cast<unsigned long long>(errors));
    Check(errors == 0, "the debug layer has nothing to say");
    Close(g);
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
