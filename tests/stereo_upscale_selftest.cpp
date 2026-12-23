// The stereo path's upscaling as the XR thread calls it (src/upscale/StereoUpscale.cpp), on a Direct3D device with the debug
// layer: both eyes from the game's images into the swapchains' textures, with the words `spatial`, `fsr` and `dlss`, the way
// back to spatial, and the one place where an eye's own depth, motion and jitter come in (SetSceneInputs).
// DLSS is a stand-in here (this file's dlss::path, in place of upscale/DlssStereo.cpp): it paints the output one colour and
// binds a descriptor heap of its own, as NGX does. So this shows that the way there and back is right, NOT what DLSS draws.
// `fsr` runs for real when amd_fidelityfx_dx12.dll lies beside this program. Needs no NVIDIA file. Run:
//   build\bin\stereo_upscale_selftest.exe [--warp]
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "upscale/DlssStereo.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/StereoUpscale.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv;
using namespace rv::upscale;
using Microsoft::WRL::ComPtr;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
    if (!ok) ++g_failures;
}

// ---- The stand-in for DLSS ------------------------------------------------------------------------------------
struct StandIn {
    bool can = false;
    uint32_t code = 0;
    int finds = 0, begins = 0, ends = 0, makes = 0;
    Size out, render;
    InputShape shape;
    DlssMode mode = DlssMode::Auto;
    uint32_t preset = 0;
    bool made = false;
    uint64_t done[2] = {};
    std::vector<EyeInputs> seen[2];
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12DescriptorHeap> visible, plain;
} g_dlss;

ComPtr<ID3D12DescriptorHeap> Heap(ID3D12Device* device, bool visible) {
    D3D12_DESCRIPTOR_HEAP_DESC d{};
    d.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    d.NumDescriptors = 2;
    d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    ComPtr<ID3D12DescriptorHeap> h;
    device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&h));
    return h;
}
}  // namespace

namespace rv::depthprobe {
void SetOn(bool) {}
}  // namespace rv::depthprobe

namespace rv::upscale::dlss::path {
void Find() { ++g_dlss.finds; }
void Begin(ID3D12Device* device, ID3D12CommandQueue*) {
    ++g_dlss.begins;
    g_dlss.device = device;
    g_dlss.visible = Heap(device, true);
    g_dlss.plain = Heap(device, false);
}
void End() {
    ++g_dlss.ends;
    g_dlss.made = false;
    g_dlss.visible.Reset();
    g_dlss.plain.Reset();
    g_dlss.device.Reset();
}
bool Available() { return g_dlss.can && g_dlss.device; }
std::string Why() { return "a stand-in that says no"; }
bool Fits(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset) {
    return g_dlss.made && out == g_dlss.out && render == g_dlss.render && CreateFlags(shape) == CreateFlags(g_dlss.shape) &&
           mode == g_dlss.mode && preset == g_dlss.preset;
}
bool Make(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset) {
    ++g_dlss.makes;
    g_dlss.out = out;
    g_dlss.render = render;
    g_dlss.shape = shape;
    g_dlss.mode = mode;
    g_dlss.preset = preset;
    g_dlss.made = true;
    g_dlss.done[0] = g_dlss.done[1] = 0;
    return true;
}
uint32_t Dispatch(int eye, const EyeInputs& in) {
    g_dlss.seen[eye].push_back(in);
    if (g_dlss.code) return g_dlss.code;
    ID3D12DescriptorHeap* heaps[] = {g_dlss.visible.Get()};
    in.list->SetDescriptorHeaps(1, heaps);
    const UINT step = g_dlss.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE a = g_dlss.visible->GetCPUDescriptorHandleForHeapStart(), b = g_dlss.plain->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE g = g_dlss.visible->GetGPUDescriptorHandleForHeapStart();
    a.ptr += static_cast<SIZE_T>(eye) * step;
    b.ptr += static_cast<SIZE_T>(eye) * step;
    g.ptr += static_cast<UINT64>(eye) * step;
    g_dlss.device->CreateUnorderedAccessView(in.output, nullptr, nullptr, a);
    g_dlss.device->CreateUnorderedAccessView(in.output, nullptr, nullptr, b);
    const float blue[4] = {0.0f, eye ? 0.5f : 0.0f, 1.0f, 1.0f};
    in.list->ClearUnorderedAccessViewFloat(g, b, in.output, blue, 0, nullptr);
    ++g_dlss.done[eye];
    return 0;
}
bool Show(int eye) { return g_dlss.done[eye] > 1; }
std::string Refusal(int) { return "a stand-in's refusal"; }
std::string Stats() { return "a stand-in"; }
}  // namespace rv::upscale::dlss::path

namespace {
// ---- The PC -------------------------------------------------------------------------------------------------------
struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtv;
    ComPtr<ID3D12Resource> readback;
    uint64_t value = 0;
    std::string name;

    bool Open(bool warp) {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; !warp && !device && factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 about{};
            adapter->GetDesc1(&about);
            if (!(about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
                name = "the graphics card";
        }
        if (!device && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
            SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            name = "WARP";
        if (!device) return false;
        D3D12_COMMAND_QUEUE_DESC q{};
        D3D12_DESCRIPTOR_HEAP_DESC h{};
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        h.NumDescriptors = 1;
        D3D12_RESOURCE_DESC b{};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = 1024;
        b.Height = b.DepthOrArraySize = b.MipLevels = 1;
        b.SampleDesc = {1, 0};
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        return SUCCEEDED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))) &&
               SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
               SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
               SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) &&
               SUCCEEDED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&rtv))) &&
               SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                         IID_PPV_ARGS(&readback)));
    }
    bool Run() {
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        fence->SetEventOnCompletion(value, nullptr);
        allocator->Reset();
        list->Reset(allocator.Get(), nullptr);
        return device->GetDeviceRemovedReason() == S_OK;
    }
    ComPtr<ID3D12Resource> Texture(uint32_t w, uint32_t h, DXGI_FORMAT format, D3D12_RESOURCE_STATES state) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = w;
        d.Height = h;
        d.DepthOrArraySize = d.MipLevels = 1;
        d.Format = format;
        d.SampleDesc = {1, 0};
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        ComPtr<ID3D12Resource> t;
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&t));
        return t;
    }
    void Barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    }
    // One colour, then COMMON, as the game's copies come.
    ComPtr<ID3D12Resource> Image(uint32_t w, uint32_t h, const float (&colour)[4]) {
        ComPtr<ID3D12Resource> t = Texture(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const D3D12_CPU_DESCRIPTOR_HANDLE at = rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(t.Get(), nullptr, at);
        list->ClearRenderTargetView(at, colour, 0, nullptr);
        Barrier(t.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
        Run();
        return t;
    }
    // The pixel in the middle, 0xBBGGRR. The texture is in RENDER_TARGET, as Record must leave it.
    uint32_t Middle(ID3D12Resource* t) {
        const D3D12_RESOURCE_DESC d = t->GetDesc();
        Barrier(t, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = readback.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, 256};
        from.pResource = t;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const UINT x = static_cast<UINT>(d.Width / 2), y = d.Height / 2;
        const D3D12_BOX box{x, y, 0, x + 1, y + 1, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
        Barrier(t, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Run();
        uint32_t* p = nullptr;
        uint32_t v = 0xFFFFFFFF;
        if (SUCCEEDED(readback->Map(0, nullptr, reinterpret_cast<void**>(&p)))) {
            v = p[0] & 0xFFFFFF;
            readback->Unmap(0, nullptr);
        }
        return v;
    }
};
Gpu g;

uint64_t DebugErrors() {
    ComPtr<ID3D12InfoQueue> q;
    if (FAILED(g.device.As(&q))) return 0;
    uint64_t errors = 0;
    for (UINT64 i = 0, n = q->GetNumStoredMessages(); i < n; ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buffer(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (FAILED(q->GetMessage(i, m, &size)) || m->Severity > D3D12_MESSAGE_SEVERITY_ERROR) continue;
        if (errors++ < 5) std::printf("      debug layer: %s\n", m->pDescription);
    }
    q->ClearStoredMessages();
    return errors;
}

bool Close(uint32_t a, uint32_t b) {
    for (int i = 0; i < 24; i += 8) {
        if (std::abs(static_cast<int>(a >> i & 0xFF) - static_cast<int>(b >> i & 0xFF)) > 3) return false;
    }
    return true;
}
constexpr uint32_t kRed = 0x0000FF, kGreen = 0x00FF00, kBlue = 0xFF0000, kBlueRight = 0xFF8000;

std::wstring g_dir;
void WriteWords(const char* text) {
    HANDLE f = CreateFileW((g_dir + kUpscaleFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(f, text, static_cast<DWORD>(strlen(text)), &wrote, nullptr);
    CloseHandle(f);
}
void NewWords(const char* text) {
    Sleep(30);  // another time on the file
    WriteWords(text);
    Sleep(1100);  // it is looked at once a second
    eyes::Poll();
}

constexpr float kDeg = 3.14159265358979f / 180.0f;
ComPtr<ID3D12Resource> g_image[2];
ComPtr<ID3D12Resource> g_target[2];
EyePlan g_plans[2];
int g_slot = 0;

// One pair, from the game's images to the swapchains' textures. The colours that came out.
struct Out {
    bool ok = false;
    uint32_t left = 0, right = 0;
};
Out Pair(uint32_t imgW, uint32_t imgH) {
    Out r;
    stereo::EyeImage pair[2];
    const double tanH = 1.4;
    for (int e = 0; e < 2; ++e) {
        pair[e].texture = g_image[e].Get();
        pair[e].width = imgW;
        pair[e].height = imgH;
        pair[e].format = kFmtRgba8Unorm;
        pair[e].view.fov.angleRight = static_cast<float>(std::atan(tanH));
        pair[e].view.fov.angleLeft = -pair[e].view.fov.angleRight;
        pair[e].view.fov.angleUp = static_cast<float>(std::atan(tanH * 9 / 16));
        pair[e].view.fov.angleDown = -pair[e].view.fov.angleUp;
    }
    const stereo::Fov headset[2] = {{-45 * kDeg, 35 * kDeg, 36 * kDeg, -36 * kDeg}, {-35 * kDeg, 45 * kDeg, 36 * kDeg, -36 * kDeg}};
    if (!eyes::Plan(pair, headset, 1200, 1026, g_plans)) return r;
    for (int e = 0; e < 2; ++e) {
        const bool fits = g_target[e] && g_target[e]->GetDesc().Width == g_plans[0].outW && g_target[e]->GetDesc().Height == g_plans[0].outH;
        if (!fits) g_target[e] = g.Texture(g_plans[0].outW, g_plans[0].outH, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    if (!eyes::Prepare(g_plans, kFmtRgba8Unorm, kFmtRgba8Unorm)) return r;
    ID3D12Resource* targets[2] = {g_target[0].Get(), g_target[1].Get()};
    eyes::Record(g.list.Get(), g_slot, pair, g_plans, targets);
    if (!g.Run()) return r;
    eyes::ListDone(g_slot);
    g_slot = (g_slot + 1) % eyes::kListSlots;
    r.left = g.Middle(targets[0]);
    r.right = g.Middle(targets[1]);
    r.ok = true;
    return r;
}
bool Shows(const Out& o, uint32_t left, uint32_t right) {
    const bool ok = o.ok && Close(o.left, left) && Close(o.right, right);
    if (!ok) std::printf("      left 0x%06X, right 0x%06X, wanted 0x%06X and 0x%06X\n", o.left, o.right, left, right);
    return ok;
}

// An eye's own scene, as the part of the mod that will know it gives it.
bool g_haveScene = true;
int g_asked = 0;
ComPtr<ID3D12Resource> g_depth[2], g_motion[2];
bool Fill(ID3D12GraphicsCommandList*, int eye, const stereo::EyeImage& image, const EyePlan& plan, EyeInputs* x) {
    ++g_asked;
    if (!g_haveScene || image.texture != g_image[eye].Get() || x->render.w != plan.srcW) return false;
    x->depth = g_depth[eye].Get();
    x->motionVectors = g_motion[eye].Get();
    x->jitter = eye ? Jitter{0.25f, 0.125f} : Jitter{-0.25f, 0.375f};
    x->mvScale = {static_cast<float>(x->render.w), static_cast<float>(x->render.h)};
    x->frame.gameFrameMs = 13.9f;
    return true;
}
}  // namespace

int main(int argc, char** argv) {
    const bool warp = argc > 1 && !strcmp(argv[1], "--warp");
    // Folders of our own: the switch file, and no launcher.ini of the player's.
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"rubiconvr_stereo_upscale_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", g_dir.substr(0, g_dir.size() - 1).c_str());

    ComPtr<ID3D12Debug> debug;
    const bool layer = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    if (layer) debug->EnableDebugLayer();
    if (!g.Open(warp)) {
        std::printf("SKIP: no Direct3D 12 device\n");
        return 0;
    }
    std::printf("      on %s, debug layer %s\n", g.name.c_str(), layer ? "on" : "not installed");

    constexpr uint32_t kW = 1280, kH = 720;
    g_image[0] = g.Image(kW, kH, {1.0f, 0.0f, 0.0f, 1.0f});
    g_image[1] = g.Image(kW, kH, {0.0f, 1.0f, 0.0f, 1.0f});
    for (int e = 0; e < 2; ++e) {
        g_depth[e] = g.Texture(kW, kH, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        g_motion[e] = g.Texture(kW, kH, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    // --- spatial ---
    WriteWords("spatial\nsharpness 1\n");
    eyes::Configure(g_dir);
    Check(g_dlss.finds == 0, "`spatial`: NVIDIA's file is not looked for");
    eyes::Begin(g.device.Get(), g.queue.Get(), g.fence.Get(), &g.value);
    Check(eyes::On() && g_dlss.begins == 0, "and DLSS is not started");
    Check(Shows(Pair(kW, kH), kRed, kGreen), "spatial: each eye its own image");
    const EyePlan spatial = g_plans[0];
    std::printf("      each eye keeps %ux%u, drawn at %ux%u\n", spatial.srcW, spatial.srcH, spatial.outW, spatial.outH);
    Check(DebugErrors() == 0, "no error from the debug layer");
    // Live, without having been there at the start.
    NewWords("dlss\ndlss_single on\nsharpness 1\n");
    g_dlss.can = true;
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.makes == 0, "`dlss` only now: spatial until the game is started again");
    g_dlss.can = false;
    eyes::End();

    // --- dlss, not available ---
    WriteWords("dlss\nsharpness 1\n");
    eyes::Configure(g_dir);
    eyes::Begin(g.device.Get(), g.queue.Get(), g.fence.Get(), &g.value);
    Check(g_dlss.finds == 1 && g_dlss.begins == 1, "`dlss` at the start: looked for and started");
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.makes == 0 && g_plans[0].outW == spatial.outW && g_plans[0].outH == spatial.outH &&
              g_plans[0].srcW == spatial.srcW,
          "not available: spatial, the very same plan");
    // --- available, but no depth and motion ---
    g_dlss.can = true;
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.makes == 0 && g_dlss.seen[0].empty(), "available, without depth and motion: spatial, DLSS not asked");

    // --- each eye's own scene ---
    eyes::SceneInputs scene;
    scene.shape = FinishedFrameShape(false);
    scene.shape.autoExposure = true;
    scene.fill = &Fill;
    eyes::SetSceneInputs(scene);
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.makes == 1 && g_dlss.done[0] == 1 && g_dlss.done[1] == 1,
          "with them: two features, and their very first pictures not shown (EASU for those)");
    Check(Shows(Pair(kW, kH), kBlue, kBlueRight) && g_dlss.makes == 1, "then DLSS's, each eye its own, through RCAS");
    {
        const EyeInputs &l = g_dlss.seen[0].back(), &r = g_dlss.seen[1].back();
        Check(l.depth == g_depth[0].Get() && r.depth == g_depth[1].Get() && l.motionVectors == g_motion[0].Get() &&
                  r.motionVectors == g_motion[1].Get() && l.color && l.color != r.color && l.output != r.output,
              "each eye its own depth, vectors, colour and output");
        Check(l.jitter.x == -0.25f && r.jitter.x == 0.25f && l.mvScale.x == static_cast<float>(g_plans[0].srcW) && !l.frame.gameReset &&
                  !r.frame.gameReset && l.frame.gameFrameMs == 13.9f,
              "its jitter and scale, and no forced new start");
        Check(l.render.w == g_plans[0].srcW && l.render == r.render && g_dlss.render == l.render, "one render size for both");
        Check(g_dlss.preset == kDlssPresetK && g_dlss.mode == DlssMode::Auto && ScaleX(g_plans[0]) <= 2.0, "preset K, at most 2x");
        std::printf("      %ux%u to %ux%u\n", l.render.w, l.render.h, g_dlss.out.w, g_dlss.out.h);
    }
    g_haveScene = false;
    const size_t before = g_dlss.seen[0].size();
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.seen[0].size() == before, "nothing for one pair: EASU for it, DLSS not asked");
    g_haveScene = true;
    Check(Shows(Pair(kW, kH), kBlue, kBlueRight) && g_dlss.makes == 1, "and DLSS again for the next");
    Check(DebugErrors() == 0, "no error from the debug layer");

    // --- DLAA ---
    NewWords("dlss\ndlss_mode dlaa\ndlss_preset L\ndlss_flip y\nsharpness 0\n");
    Pair(kW, kH);
    Check(g_dlss.seen[0].back().jitter.x == -0.25f && g_dlss.seen[0].back().jitter.y == -0.375f, "dlss_flip y: only the jitter's y has the other sign");
    Check(Shows(Pair(kW, kH), kBlue, kBlueRight) && g_dlss.makes == 2 && g_dlss.out == g_dlss.render && g_dlss.preset == kDlssPresetL,
          "DLAA and another preset, live: made again, the output the render's size, no RCAS");

    // --- a refusal ---
    g_dlss.code = 0xBAD00005u;
    Check(Shows(Pair(kW, kH), kRed, kGreen), "refused: EASU for these eyes");
    const size_t asked = g_dlss.seen[0].size();
    Check(Shows(Pair(kW, kH), kRed, kGreen) && g_dlss.seen[0].size() == asked, "and spatial from the next pair on, DLSS not asked again");
    g_dlss.code = 0;
    NewWords("dlss\nsharpness 1\n");
    Pair(kW, kH);
    Check(Shows(Pair(kW, kH), kBlue, kBlueRight), "until the file changes");

    // --- the single-frame test ---
    eyes::SetSceneInputs({});
    Check(Shows(Pair(kW, kH), kRed, kGreen), "the inputs taken away: spatial");
    NewWords("dlss\ndlss_single on\nsharpness 0.5\n");
    Pair(kW, kH);
    Check(Shows(Pair(kW, kH), kBlue, kBlueRight) && g_dlss.seen[0].back().frame.gameReset && g_dlss.seen[1].back().frame.gameReset &&
              g_dlss.seen[0].back().depth && !g_dlss.shape.hdr && g_dlss.shape.nonLinear,
          "dlss_single on: DLSS on the finished image, a new start every frame");
    Check(DebugErrors() == 0, "no error from the debug layer");
    const int ends = g_dlss.ends;
    eyes::End();
    Check(g_dlss.ends > ends && !eyes::On(), "the session's end takes DLSS with it");

    // --- fsr, the real one, if it is here ---
    if (GetFileAttributesW((OwnModuleDir() + L"\\" + kFfxDllName).c_str()) == INVALID_FILE_ATTRIBUTES || g.name == "WARP") {
        std::printf("SKIP: `fsr`: no amd_fidelityfx_dx12.dll beside this program, or no graphics card\n");
    } else {
        WriteWords("fsr\nsharpness 0.5\n");
        eyes::Configure(g_dir);
        eyes::Begin(g.device.Get(), g.queue.Get(), g.fence.Get(), &g.value);
        bool ok = true;
        for (int i = 0; i < 3; ++i) ok = Shows(Pair(kW, kH), kRed, kGreen) && ok;
        Check(ok, "fsr as before: each eye its own image");
        eyes::SetSceneInputs(scene);
        g_asked = 0;
        ok = true;
        for (int i = 0; i < 4; ++i) ok = Shows(Pair(kW, kH), kRed, kGreen) && ok;
        Check(ok && g_asked == 8, "fsr with each eye's own depth and motion, through the same place");
        eyes::SetSceneInputs({});
        eyes::End();
        Check(DebugErrors() == 0, "no error from the debug layer");
    }

    DeleteFileW((g_dir + kUpscaleFile).c_str());
    RemoveDirectoryW(g_dir.c_str());
    if (g_failures) std::printf("%d FAILED\n", g_failures);
    else std::printf("all ok (DLSS was a stand-in)\n");
    return g_failures ? 1 : 0;
}
