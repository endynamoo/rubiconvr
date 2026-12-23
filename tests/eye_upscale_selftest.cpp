// The whole way of an eye pair to the headset (src/upscale/StereoUpscale.cpp), on made-up images: the switch file read and changed while it
// runs, plans, passes, descriptors, states and timestamps, as xr/XrStereo.cpp calls them, on WARP with the D3D12 debug layer.
// - `edges off`, and a file that does not say the word: byte for byte what EASU and RCAS alone make of the image;
// - `edges smaa`: another picture at the slanted edges, the same one away from them; both eyes, their own kept parts;
// - together with sharpness 0, calm, soften, steady, a picture drawn 1:1, and in every image format;
// - `fsr` without AMD's DLL: spatial, with the edges; with the DLL and `--gpu` (the PC's first GPU instead of WARP, which cannot run FSR)
//   through FSR itself;
// - the log says that the pass runs and what it costs; the debug layer finds no error.
// SKIP (exit 0) without a device. Run: build\bin\eye_upscale_selftest.exe [--gpu]
#include "gpu_bench.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <string>

#include "render/DepthProbe.h"
#include "upscale/EdgesMath.h"
#include "upscale/FfxLoader.h"
#include "upscale/SpatialPass.h"
#include "upscale/StereoUpscale.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

namespace {
std::vector<std::string> g_log;
}
// The mod's log, kept here (common/Log.cpp writes a file), and the depth probe, which has nothing to look at.
namespace rv {
void Log(const char* fmt, ...) {
    char line[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    g_log.push_back(line);
}
namespace depthprobe {
void SetOn(bool) {}
}  // namespace depthprobe
namespace frameprobe {
void SetOn(bool) {}
}  // namespace frameprobe
}  // namespace rv

using namespace rv;
using namespace rv::upscale;
using namespace bench;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
bool Logged(const char* words, size_t from) {
    for (size_t i = from; i < g_log.size(); ++i)
        if (g_log[i].find(words) != std::string::npos) return true;
    return false;
}

constexpr uint32_t W = 512, H = 288, kEyeW = 420, kEyeH = 440;
constexpr DXGI_FORMAT kChain = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
constexpr D3D12_RESOURCE_STATES kTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;

// Slanted edges in the upper three quarters, one plain colour below.
void Scene(int eye, int x, int y, float c[3]) {
    const double at = std::fmod(y + 0.17 * x + 11.0 * eye + 1000.0, 40.0);
    const bool lit = y < 210 && at < 18.0;
    c[0] = lit ? 0.70f : 0.10f;
    c[1] = lit ? 0.62f : 0.11f;
    c[2] = lit ? 0.35f : 0.16f;
}

std::wstring g_dir;
bool WriteSwitch(const std::string& text) {
    HANDLE f = CreateFileW((g_dir + kUpscaleFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &n, nullptr) && n == text.size();
    CloseHandle(f);
    return ok;
}

struct Out {
    EyePlan plan[2];
    std::vector<uint8_t> px[2];
    bool ok = false;
};

struct Path {
    Gpu gpu;
    Heap srvs, rtvs;
    SpatialPass plain;
    ComPtr<ID3D12Resource> image[2], target[2];
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t outW = 0, outH = 0;
    int li = 0;
    uint64_t frame = 0;
    float turn = 0;  // the camera's, in radians

    bool Images(DXGI_FORMAT f) {
        format = f;
        for (int e = 0; e < 2; ++e) {
            image[e] = gpu.Texture(f, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
            const std::vector<uint8_t> px = Paint(f, W, H, [&](int x, int y, float c[3]) { Scene(e, x, y, c); });
            if (!image[e] || !gpu.Upload(image[e].Get(), px.data())) return false;
        }
        return true;
    }

    bool Targets(uint32_t w, uint32_t h) {
        if (target[0] && w == outW && h == outH) return true;
        outW = w;
        outH = h;
        for (auto& t : target) {
            t = gpu.Texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kTarget);
            if (!t) return false;
        }
        return true;
    }

    // One headset frame with a new pair, as XrStereo.cpp Frame does it.
    Out Frame() {
        Out out;
        eyes::Poll();
        eyes::ListDone(li);
        stereo::EyeImage pair[2];
        const float half = 0.9f, up = std::atan(std::tan(half) * H / W);
        const stereo::Fov whole{-half, half, up, -up};
        const stereo::Fov seen[2] = {{-0.8f, 0.45f, 0.7f, -0.7f}, {-0.45f, 0.8f, 0.7f, -0.7f}};  // an eye sees farther outwards
        for (int e = 0; e < 2; ++e) {
            pair[e].frameId = ++frame;
            pair[e].view.fov = whole;
            pair[e].texture = image[e].Get();
            pair[e].width = W;
            pair[e].height = H;
            pair[e].format = format;
            pair[e].haveCamera = true;
            const float cam[16] = {std::cos(turn), 0, -std::sin(turn), 0, 0, 1, 0, 0, std::sin(turn), 0, std::cos(turn), 0, 0, 0, 0, 1};
            std::memcpy(pair[e].camera, cam, sizeof(cam));
        }
        if (!eyes::Plan(pair, seen, kEyeW, kEyeH, out.plan)) return out;
        if (!Targets(out.plan[0].outW, out.plan[0].outH) || !eyes::Prepare(out.plan, format, kChain)) return out;
        ID3D12Resource* const to[2] = {target[0].Get(), target[1].Get()};
        gpu.Begin();
        eyes::Record(gpu.list.Get(), li, pair, out.plan, to);
        if (!gpu.Run()) return out;
        li = (li + 1) % eyes::kListSlots;
        for (int e = 0; e < 2; ++e) out.px[e] = gpu.Read(target[e].Get(), kTarget);
        out.ok = !out.px[0].empty() && !out.px[1].empty();
        return out;
    }

    // The switch file changed, and the look at it a second later.
    Out With(const std::string& text) {
        Sleep(1100);
        if (!WriteSwitch(text)) return {};
        return Frame();
    }

    // What the image looks like by EASU and RCAS alone, straight from SpatialPass: the path before the edges were in it.
    std::vector<uint8_t> Before(int e, const EyePlan& p, float sharpness) {
        const DXGI_FORMAT midFormat = static_cast<DXGI_FORMAT>(IntermediateFormat(format));
        const auto mid = gpu.Texture(midFormat, p.outW, p.outH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kTarget);
        const auto end = gpu.Texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, p.outW, p.outH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kTarget);
        const bool rcas = sharpness > 0;
        if (!mid || !end || !plain.Ready(SpatialKind::Easu, rcas ? midFormat : kChain) || !plain.Ready(SpatialKind::Rcas, kChain)) return {};
        gpu.device->CreateShaderResourceView(image[e].Get(), nullptr, srvs.Cpu(0));
        gpu.device->CreateShaderResourceView(mid.Get(), nullptr, srvs.Cpu(1));
        gpu.device->CreateRenderTargetView(mid.Get(), nullptr, rtvs.Cpu(0));
        D3D12_RENDER_TARGET_VIEW_DESC r{};
        r.Format = kChain;
        r.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        gpu.device->CreateRenderTargetView(end.Get(), &r, rtvs.Cpu(1));
        gpu.Begin();
        ID3D12DescriptorHeap* heaps[] = {srvs.heap.Get()};
        gpu.list->SetDescriptorHeaps(1, heaps);
        if (rcas) {
            plain.Draw(gpu.list.Get(), SpatialKind::Easu, midFormat, srvs.At(0), rtvs.Cpu(0), p.outW, p.outH, MakeConstants(p, sharpness, false));
            const D3D12_RESOURCE_BARRIER b = Change(mid.Get(), kTarget, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            gpu.list->ResourceBarrier(1, &b);
            plain.Draw(gpu.list.Get(), SpatialKind::Rcas, kChain, srvs.At(1), rtvs.Cpu(1), p.outW, p.outH, MakeConstants(p, sharpness, true));
        } else {
            plain.Draw(gpu.list.Get(), SpatialKind::Easu, kChain, srvs.At(0), rtvs.Cpu(1), p.outW, p.outH, MakeConstants(p, 0.0f, true));
        }
        if (!gpu.Run()) return {};
        return gpu.Read(end.Get(), kTarget);
    }
};

struct Differs {
    int edges = 0, plain = 0;  // pixels changed by more than 1 of 255: in the scene's upper part, in its plain lower one
    int most = 0;
};
// `rim`: pixels at the picture's border not looked at.
Differs Compare(const Out& a, const Out& b, int e, uint32_t rim = 0) {
    Differs d;
    if (!a.ok || !b.ok || a.px[e].size() != b.px[e].size()) return {-1, -1, 999};
    const EyePlan& p = a.plan[e];
    for (uint32_t y = rim; y + rim < p.outH; ++y)
        for (uint32_t x = rim; x + rim < p.outW; ++x) {
            int off = 0;
            for (int k = 0; k < 3; ++k) {
                const size_t i = (static_cast<size_t>(y) * p.outW + x) * 4 + k;
                off = std::max(off, std::abs(static_cast<int>(a.px[e][i]) - static_cast<int>(b.px[e][i])));
            }
            d.most = std::max(d.most, off);
            if (off <= 1) continue;
            const double from = p.srcY + (y + 0.5) * p.srcH / p.outH;
            (from < 216 ? d.edges : d.plain)++;
        }
    return d;
}
}  // namespace

int main(int argc, char** argv) {
    bool hardware = false, debugLayer = true;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--gpu") == 0) hardware = true;
        if (std::strcmp(argv[i], "--no-debug-layer") == 0) debugLayer = false;
    }
    // A folder of our own for the switch file and for launcher.ini, so that the player's choices on this PC have no say.
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"rubiconvr_eye_upscale_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    if (!CreateDirectoryW(g_dir.c_str(), nullptr)) {
        std::printf("FAILED: no folder for the switch file\n");
        return 1;
    }
    SetEnvironmentVariableW(L"LOCALAPPDATA", g_dir.c_str());
    WriteSwitch("spatial\nsharpness 1\nedges off\n");
    eyes::Configure(g_dir);

    Path path;
    if (!path.gpu.Open(!hardware, debugLayer)) {
        std::printf("SKIP: no D3D12 device\n");
        return 0;
    }
    std::printf("      %ls; D3D12 debug layer %s\n", path.gpu.name, path.gpu.debug ? "on" : "not available");
    eyes::Begin(path.gpu.device.Get(), path.gpu.queue.Get(), path.gpu.fence.Get(), &path.gpu.value);
    bool ok = path.srvs.Make(path.gpu.device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true) &&
              path.rtvs.Make(path.gpu.device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, false) && path.plain.Init(path.gpu.device.Get()) &&
              path.Images(DXGI_FORMAT_R8G8B8A8_UNORM);
    Check(ok && eyes::On(), "the path is ready");

    // --- With `edges off`: the picture as it was ---
    const Out unsaid = path.Frame();
    Check(unsaid.ok && unsaid.plan[1].srcX > kEdgeBorder && unsaid.plan[0].srcX < kEdgeBorder && unsaid.plan[0].srcW < W,
          "each eye keeps its own part: the right one's begins far inside the image, the left one's near its border");
    Check(unsaid.ok && unsaid.px[0] == path.Before(0, unsaid.plan[0], 1) && unsaid.px[1] == path.Before(1, unsaid.plan[1], 1),
          "`edges off`: byte for byte EASU and RCAS of the image, both eyes");
    size_t at = g_log.size();
    const Out off = path.With("spatial\nsharpness 1\nedges off\n");
    Check(off.ok && off.px[0] == unsaid.px[0] && off.px[1] == unsaid.px[1], "`edges off`: the same bytes");
    Check(!Logged("edges: smaa runs", 0), "... and nothing of the pass was made");

    // --- With it ---
    at = g_log.size();
    const Out smaa = path.With("spatial\nsharpness 1\n");  // a file from before the word
    Check(Logged("edges: smaa, from a step of 0.050", at) && Logged("edges: smaa runs on each eye's image", at), "`edges smaa`, live: the log says so");
    for (int e = 0; e < 2; ++e) {
        const Differs d = Compare(smaa, off, e);
        std::printf("      the %s eye: %d pixels changed at the edges (by up to %d), %d off them\n", e ? "right" : "left", d.edges, d.most, d.plain);
        Check(d.edges > 500 && d.plain == 0, "the edges changed, nothing else");
    }
    at = g_log.size();
    for (int i = 0; i < 4; ++i) path.Frame();
    Sleep(1050);
    path.Frame();
    Check(Logged("; of that edges (smaa 0.050)", at), "the line a second says what the edges cost");
    for (size_t i = at; i < g_log.size(); ++i)
        if (g_log[i].find("per second") != std::string::npos) std::printf("      %s\n", g_log[i].c_str());

    // --- Together with the other words ---
    const Out soft = path.With("spatial\nsharpness 0\nedges smaa\n");
    Check(soft.ok && soft.px[0] != path.Before(0, soft.plan[0], 0), "with sharpness 0: straight into the headset's image");
    at = g_log.size();
    path.With("spatial\nsharpness 0.8\ncalm 0.5\nsoften 0.5\nsteady 0.85\nedges smaa\n");
    Out both;
    for (int i = 0; i < 5; ++i) {
        path.turn += 0.002f;
        both = path.Frame();
    }
    Sleep(1050);
    path.Frame();
    Check(both.ok && Logged("calmer lines: per second", at) && Logged("of that edges", at) && !Logged("history in 0 of", at),
          "with calm, soften and steady: all of them run, with a history");
    {
        path.With("spatial\nsharpness 1\nsteady 0.85\nedges off\n");
        for (int i = 0; i < 3; ++i) path.Frame();
        const Out still = path.Frame();
        // The calm pass knows no pixels beyond the kept part (as before the edges came): not at the rim.
        const Differs d = Compare(still, off, 1, 6);
        std::printf("      `steady` alone on a still image: at most %d from the image without it (%d at the rim)\n", d.most, Compare(still, off, 1).most);
        Check(still.ok && d.most <= 3, "the edges switched off while `steady` runs: the image as it is again");
    }
    const Out same = path.With("spatial\nsharpness 1\nedges smaa\nout 64x64\n");
    Check(same.ok && same.plan[0].outW == same.plan[0].srcW && same.plan[0].outH == same.plan[0].srcH && same.px[0] != path.Before(0, same.plan[0], 1),
          "a picture that is not enlarged (1:1): smoothed too");

    // --- Every image format ---
    path.With("spatial\nsharpness 1\nedges smaa\n");
    for (const DXGI_FORMAT f : {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT}) {
        ok = path.Images(f);
        const Out o = path.Frame();
        const Differs d = Compare(o, smaa, 1);
        std::printf("      image format %d against 8 bits: at most %d apart\n", static_cast<int>(f), d.most);
        // A float image is light: what is written is not the same number, so only that it runs is checked here.
        Check(ok && o.ok && (f == DXGI_FORMAT_R16G16B16A16_FLOAT || d.most <= 6), "the same picture from another image format");
    }
    path.Images(DXGI_FORMAT_R8G8B8A8_UNORM);
    const Out again = path.Frame();
    Check(again.ok && again.px[0] == smaa.px[0] && again.px[1] == smaa.px[1], "back to the first: the same bytes as then");

    // --- fsr --- (WARP crashes inside when it runs AMD's shaders: with the DLL beside this program only on a card)
    path.With("off\n");
    eyes::End();
    const bool dll = GetFileAttributesW((OwnModuleDir() + L"\\" + kFfxDllName).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (dll && !hardware) {
        std::printf("SKIP: `fsr`: AMD's DLL is beside this program, and WARP cannot run it (--gpu)\n");
        if (path.gpu.debug) Check(path.gpu.Errors() == 0, "the debug layer found no error");
        path.plain.Release();
        DeleteFileW((g_dir + kUpscaleFile).c_str());
        RemoveDirectoryW(g_dir.c_str());
        std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
        return g_failures ? 1 : 0;
    }
    WriteSwitch("fsr\nsharpness 0.5\nedges smaa\n");
    eyes::Configure(g_dir);
    eyes::Begin(path.gpu.device.Get(), path.gpu.queue.Get(), path.gpu.fence.Get(), &path.gpu.value);
    at = g_log.size();
    // Its contexts are made aside (upscale/MadeAside.h); spatial draws until they are there.
    Out fsr = path.Frame();
    for (int i = 0; i < 3000 && eyes::Settling(); ++i) Sleep(5), fsr = path.Frame();
    fsr = path.Frame();
    const bool real = Logged("fsr: the FidelityFX API is loaded", 0) && !Logged("spatial (EASU + RCAS) instead", at);
    Check(fsr.ok, real ? "`fsr` with AMD's DLL and the edges" : "`fsr` without AMD's DLL: spatial, with the edges");
    if (real) {
        const Out bare = path.With("fsr\nsharpness 0.5\nedges off\n");
        for (int e = 0; e < 2; ++e) {
            const Differs d = Compare(fsr, bare, e);
            std::printf("      FSR, the %s eye: %d pixels changed at the edges, %d off them, by up to %d\n", e ? "right" : "left", d.edges, d.plain, d.most);
            Check(bare.ok && d.edges > 500 && d.edges > d.plain * 20, "FSR's picture changes with the word, at the edges");
        }
        Check(!Logged("FSR refused", at), "FSR refused no dispatch");
        for (const std::string& line : g_log)
            if (line.find("context made") != std::string::npos) std::printf("      %s\n", line.c_str());
    }
    if (path.gpu.debug) Check(path.gpu.Errors() == 0, "the debug layer found no error");
    eyes::End();
    path.plain.Release();
    DeleteFileW((g_dir + kUpscaleFile).c_str());
    RemoveDirectoryW(g_dir.c_str());
    if (g_failures)
        for (const std::string& line : g_log) std::printf("      log: %s\n", line.c_str());
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
