// DLSS per eye with NVIDIA's real library (only with RUBICONVR_DLSS=ON; docs/DLSS.md): the mod's own way on this PC's graphics card with the real
// add-on beside it, what NGX says when it is asked through it in spite of the wrong card, and the parameters NVIDIA's helpers write for our two
// eyes (that code is linked in here as well; into a map of ours, NGX not started: nothing is drawn).
// On a PC without an NVIDIA card this shows a clean "no", NOT that DLSS works. On one with an RTX card and nvngx_dlss.dll
// beside this program it makes the two features and records a few frames; that part has never run yet.
// Run: build\bin\dlss_ngx_selftest.exe
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <nvsdk_ngx.h>

#include <chrono>
#include <cstdio>
#include <map>
#include <string>

#include "upscale/CheckedDll.h"
#include "upscale/DlssEyes.h"
#include "upscale/DlssLoad.h"
#include "upscale/DlssNgx.h"
#include "upscale/DlssStereo.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;
using namespace rv::upscale::dlss;
using Microsoft::WRL::ComPtr;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
    if (!ok) ++g_failures;
}

double Ms(std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

// NVIDIA's parameter map, written down.
struct Map : NVSDK_NGX_Parameter {
    std::map<std::string, double> numbers;
    std::map<std::string, void*> pointers;
    template <class T>
    NVSDK_NGX_Result Read(const char* name, T* out) const {
        const auto it = numbers.find(name);
        if (it == numbers.end()) return NVSDK_NGX_Result_FAIL_UnsupportedParameter;
        *out = static_cast<T>(it->second);
        return NVSDK_NGX_Result_Success;
    }
    template <class T>
    NVSDK_NGX_Result ReadPointer(const char* name, T** out) const {
        const auto it = pointers.find(name);
        if (it == pointers.end()) return NVSDK_NGX_Result_FAIL_UnsupportedParameter;
        *out = static_cast<T*>(it->second);
        return NVSDK_NGX_Result_Success;
    }
    void Set(const char* n, unsigned long long v) override { numbers[n] = static_cast<double>(v); }
    void Set(const char* n, float v) override { numbers[n] = v; }
    void Set(const char* n, double v) override { numbers[n] = v; }
    void Set(const char* n, unsigned int v) override { numbers[n] = v; }
    void Set(const char* n, int v) override { numbers[n] = v; }
    void Set(const char* n, ID3D11Resource* v) override { pointers[n] = v; }
    void Set(const char* n, ID3D12Resource* v) override { pointers[n] = v; }
    void Set(const char* n, void* v) override { pointers[n] = v; }
    NVSDK_NGX_Result Get(const char* n, unsigned long long* o) const override { return Read(n, o); }
    NVSDK_NGX_Result Get(const char* n, float* o) const override { return Read(n, o); }
    NVSDK_NGX_Result Get(const char* n, double* o) const override { return Read(n, o); }
    NVSDK_NGX_Result Get(const char* n, unsigned int* o) const override { return Read(n, o); }
    NVSDK_NGX_Result Get(const char* n, int* o) const override { return Read(n, o); }
    NVSDK_NGX_Result Get(const char* n, ID3D11Resource** o) const override { return ReadPointer(n, o); }
    NVSDK_NGX_Result Get(const char* n, ID3D12Resource** o) const override { return ReadPointer(n, o); }
    NVSDK_NGX_Result Get(const char* n, void** o) const override { return ReadPointer(n, o); }
    void Reset() override {
        numbers.clear();
        pointers.clear();
    }
    bool Is(const char* n, double v) const {
        const auto it = numbers.find(n);
        const bool ok = it != numbers.end() && it->second == v;
        if (!ok) std::printf("      %s is %s%f, not %f\n", n, it == numbers.end() ? "not there: " : "", it == numbers.end() ? 0.0 : it->second, v);
        return ok;
    }
    bool Points(const char* n, void* v) const {
        const auto it = pointers.find(n);
        const bool ok = it != pointers.end() && it->second == v;
        if (!ok) std::printf("      %s is not our pointer\n", n);
        return ok;
    }
};

struct Card {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    UINT vendor = 0;
};
bool FirstCard(Card* card) {
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) return false;
    for (UINT i = 0; factory->EnumAdapters1(i, card->adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 about{};
        card->adapter->GetDesc1(&about);
        if (about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (FAILED(D3D12CreateDevice(card->adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&card->device)))) continue;
        card->vendor = about.VendorId;
        D3D12_COMMAND_QUEUE_DESC q{};
        return SUCCEEDED(card->device->CreateCommandQueue(&q, IID_PPV_ARGS(&card->queue)));
    }
    return false;
}

// With an RTX card only: features at a small size, four frames each, the queue waited for.
void OnNvidia(Card& card) {
    const Size out{1344, 1440}, render{896, 960};
    const InputShape shape = FinishedFrameShape(false);
    const auto get = [&] { return path::Get(out, render, shape, DlssMode::Quality, kDlssPresetK, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, nullptr); };
    Got got = get();
    for (int i = 0; i < 6000 && got == Got::NotYet; ++i) Sleep(5), got = get();
    Check(got == Got::Yes, "two features made on the card, and a first picture with each, on a thread of their own");
    ComPtr<ID3D12Resource> tex[4];
    const DXGI_FORMAT formats[4] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R10G10B10A2_UNORM};
    for (int i = 0; i < 4; ++i) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = i == 3 ? out.w : render.w;
        d.Height = i == 3 ? out.h : render.h;
        d.DepthOrArraySize = d.MipLevels = 1;
        d.Format = formats[i];
        d.SampleDesc = {1, 0};
        d.Flags = i == 3 ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        card.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
                                             i == 3 ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                             nullptr, IID_PPV_ARGS(&tex[i]));
    }
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    card.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    card.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list));
    card.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    bool ok = tex[0] && tex[1] && tex[2] && tex[3] && list && fence;
    for (int n = 0; ok && n < 8; ++n) {
        EyeInputs in;
        in.list = list.Get();
        in.color = tex[0].Get();
        in.depth = tex[1].Get();
        in.motionVectors = tex[2].Get();
        in.output = tex[3].Get();
        in.render = render;
        in.frame.nowMs = 1000 + n * 14;
        const uint32_t code = path::Dispatch(n & 1, in);
        if (code) std::printf("      %s\n", path::Refusal(n & 1).c_str());
        ok = code == 0;
    }
    if (list) list->Close();
    if (ok) {
        ID3D12CommandList* lists[] = {list.Get()};
        card.queue->ExecuteCommandLists(1, lists);
    }
    if (fence) {
        card.queue->Signal(fence.Get(), 1);
        fence->SetEventOnCompletion(1, nullptr);  // waits
    }
    Check(ok && card.device->GetDeviceRemovedReason() == S_OK, "eight frames recorded and run, the device alive");
}
}  // namespace

// This program has no version block of its own; the add-on of the same build is what it is to fit.
DllInfo DllVersionBeside() {
    CheckedDll d;
    DllRule any;
    any.any = true;
    d.Check(OwnModuleDir(), kAddonFile, any);
    return d.Info();
}

int main() {
    // --- What NVIDIA's own helpers write for each eye ---
    // NGX is not started here, so both calls must come back as "no"; the map has been written by then.
    {
        Feature f;
        f.render = {1118, 1207};
        f.out = {2236, 2414};
        f.quality = kNgxPerformance;
        f.flags = 0x0B;
        f.preset = kDlssPresetK;
        Map m;
        void* handle = reinterpret_cast<void*>(uintptr_t{1});
        const uint32_t made = ngx::Create(&m, nullptr, f, &handle);
        std::printf("      create without NGX started: 0x%08X, %s\n", made, ResultName(made));
        Check(Failed(made) && !handle, "a feature without NGX started: a clean no");
        const bool sizes = m.Is("Width", 1118) & m.Is("Height", 1207) & m.Is("OutWidth", 2236) & m.Is("OutHeight", 2414);
        Check(sizes, "Width, Height, OutWidth, OutHeight");
        const bool rest = m.Is("PerfQualityValue", 0) & m.Is("DLSS.Feature.Create.Flags", 0x0B) & m.Is("DLSS.Enable.Output.Subrects", 0) &
                          m.Is("CreationNodeMask", 1) & m.Is("VisibilityNodeMask", 1) & m.Is("FreeMemOnReleaseFeature", 1);
        Check(rest, "the mode, the flags, the node masks, the memory given back");
        const bool hints = m.Is("DLSS.Hint.Render.Preset.DLAA", 11) & m.Is("DLSS.Hint.Render.Preset.Quality", 11) &
                           m.Is("DLSS.Hint.Render.Preset.Balanced", 11) & m.Is("DLSS.Hint.Render.Preset.Performance", 11);
        Check(hints, "preset K for every mode");
        for (int e = 0; e < 2; ++e) {
            ID3D12Resource* const t = reinterpret_cast<ID3D12Resource*>(uintptr_t{0x1000} * (e + 1));
            auto at = [&](int i) { return reinterpret_cast<ID3D12Resource*>(reinterpret_cast<uintptr_t>(t) + 0x100 * i); };
            Frame w;
            w.color = at(1);
            w.depth = at(2);
            w.motion = at(3);
            w.exposure = e ? nullptr : at(4);
            w.output = at(5);
            w.render = {1118, 1207};
            w.jitter = e ? Jitter{-0.25f, 0.125f} : Jitter{0.375f, -0.5f};
            w.mvScale = e ? MvScale{} : MvScale{1118.0f, -603.5f};
            w.reset = e == 1;
            w.preExposure = e ? 1.0f : 2.0f;
            w.frameMs = 13.5f;
            const uint32_t drawn = ngx::Evaluate(&m, nullptr, nullptr, w);
            Check(Failed(drawn), "a frame without NGX started: a clean no");
            const bool textures = m.Points("Color", at(1)) & m.Points("Depth", at(2)) & m.Points("MotionVectors", at(3)) & m.Points("Output", at(5)) &
                                  m.Points("ExposureTexture", w.exposure) & m.Points("DLSS.Input.Bias.Current.Color.Mask", nullptr);
            Check(textures, e ? "right eye: its textures, no exposure, no mask" : "left eye: its textures, no mask");
            const bool numbers = m.Is("Jitter.Offset.X", w.jitter.x) & m.Is("Jitter.Offset.Y", w.jitter.y) &
                                 m.Is("MV.Scale.X", e ? 1.0 : 1118.0) & m.Is("MV.Scale.Y", e ? 1.0 : -603.5) & m.Is("Reset", e) &
                                 m.Is("DLSS.Render.Subrect.Dimensions.Width", 1118) & m.Is("DLSS.Render.Subrect.Dimensions.Height", 1207) &
                                 m.Is("DLSS.Pre.Exposure", w.preExposure) & m.Is("DLSS.Exposure.Scale", 1) & m.Is("Sharpness", 0) &
                                 m.Is("FrameTimeDeltaInMsec", 13.5);
            Check(numbers, e ? "right eye: its jitter, scale (0 becomes 1), new start, size, exposure and time"
                             : "left eye: its jitter, scale, no new start, size, exposure and time");
        }
    }

    // --- This PC ---
    Card card;
    if (!FirstCard(&card)) {
        std::printf("SKIP: no graphics card with Direct3D 12\n%s\n", g_failures ? "FAILED" : "all ok");
        return g_failures ? 1 : 0;
    }
    const bool nvidia = card.vendor == kVendorNvidia;
    std::printf("      this PC's card: vendor 0x%04X%s\n", card.vendor, nvidia ? " (NVIDIA)" : "");
    {
        // The mod's own way, as upscale/StereoUpscale.cpp calls it.
        path::Begin(card.device.Get());
        Check(!path::Available() && path::Why().find("not started") != std::string::npos, "without Find at the start: off, and it says so");
        const auto from = std::chrono::steady_clock::now();
        path::Find();
        path::Begin(card.device.Get());
        std::printf("      %s (%.1f ms)\n", path::Why().c_str(), Ms(from));
        if (path::Available()) {
            OnNvidia(card);
        } else {
            Check(nvidia || path::Why().find("not NVIDIA's") != std::string::npos, "no NVIDIA card: said so, and nothing else happened");
            Check(path::Get({1344, 1440}, {896, 960}, FinishedFrameShape(false), DlssMode::Quality, kDlssPresetK, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM,
                            nullptr) == Got::No,
                  "no features then");
            Check(path::Dispatch(0, EyeInputs{}) != 0 && !path::Show(0) && path::Stats().empty(), "and no frames");
            Check(GetModuleHandleW(L"_nvngx.dll") == nullptr && GetModuleHandleW(L"nvngx_dlss.dll") == nullptr, "nothing of NVIDIA's was loaded");
        }
        path::End();
        Check(!path::Available(), "ended");
    }
    if (!nvidia) {
        // Past our own look at the card: what NGX itself answers here, through the add-on, and that it comes back at all.
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, temp);
        const Place place{OwnModuleDir(), std::wstring(temp).substr(0, wcslen(temp) - 1)};
        Addon addon;
        const bool open = addon.Check(OwnModuleDir(), "", DllVersionBeside()) && addon.Open();
        Check(open, "rubiconvr_dlss.dll beside this program: checked, loaded, its table taken");
        std::printf("      %s\n", open ? addon.Info().description.c_str() : addon.Why().c_str());
        auto from = std::chrono::steady_clock::now();
        const Requirements r = addon.Ask(card.adapter.Get(), place);
        std::printf("      NGX asked all the same: 0x%08X (%s), support bits %u, least Windows \"%s\" (%.1f ms)\n", r.result,
                    ResultName(r.result), r.support, r.leastSystem.c_str(), Ms(from));
        Check(open && r.result != kNgxThrew && (Failed(r.result) || r.support != 0), "NGX does not call this card supported");
        from = std::chrono::steady_clock::now();
        const uint32_t started = addon.Start(card.device.Get(), place);
        std::printf("      NGX started all the same: 0x%08X, %s (%.1f ms)\n", started, ResultName(started), Ms(from));
        Check(Failed(started) && started != kNgxThrew, "NGX does not start here");
        // And the whole way with the card's vendor told wrongly: a clean no at NGX's own word.
        Runtime wrong(&addon);
        Check(!wrong.Start(card.device.Get(), {card.adapter.Get(), true, kVendorNvidia}, {true, open, addon.Why()}, place, {true, true, "-"}) && !wrong.Ready(),
              "even if we took the card for NVIDIA's: off");
        std::printf("      %s\n", wrong.Text().c_str());
        Check(card.device->GetDeviceRemovedReason() == S_OK, "the device is alive");
    }
    if (g_failures) std::printf("%d FAILED\n", g_failures);
    else std::printf("all ok%s\n", nvidia ? "" : " (no NVIDIA card here: DLSS itself did not run)");
    return g_failures ? 1 : 0;
}
