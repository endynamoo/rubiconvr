// An offline measure of each eye's temporal inputs (docs/EYE-TEMPORAL.md "The offline proof"), a tool, not a self-test: a
// small ray-traced scene with what shimmers in the game (thin floor lines, rails, cables, window rows, a fence), a moving
// enemy without vectors of its own and a gun fixed to the AC, drawn as the game draws an eye (2560 x 1440, one sample a
// pixel, reversed depth) and put through the same code the mod uses: the kept part (2082 x 1440 -> 3151 x 2161), TemporalPass,
// EyeUpscaler with FSR 4. Each way is compared with the same scene drawn with 16 samples for each output pixel: how far off
// the picture is, and how much it changes from image to image when the true one does not (the flicker).
// Needs AMD's DLL and a real card. Run: build\bin\eye_temporal_proof.exe <folder for the pictures> [frames]
#include "test_gpu.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string>

#include "proof_scene.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/SpatialPass.h"
#include "upscale/StereoUpscaleMath.h"
#include "upscale/TemporalPass.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;
using namespace testgpu;
using namespace proof;

namespace {

constexpr uint32_t kSrcX = 239, kSrcW = 2082, kOutW = 3151, kOutH = 2161;
constexpr uint32_t kCropW = 1800, kCropH = 1400, kCropX = (kOutW - kCropW) / 2, kCropY = 600;  // what is measured, of the output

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
