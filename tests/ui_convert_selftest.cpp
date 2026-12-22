// The VR UI's converter on the GPU (src/ui/UiConvert.h) against its maths (src/ui/UiMath.h ToLayer). Run:
//   build\bin\ui_convert_selftest.exe
// A D3D12 device on the first hardware adapter; SKIP (exit 0), not FAIL, without one (GitHub's machines). Each
// case: a UI image of known texels (display code, premultiplied, transmittance alpha) drawn into an _SRGB render
// target as the HUD quad's swapchain is, read back and compared with ToLayer's linear texel, encoded.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "ui/UiConvert.h"
#include "ui/UiMath.h"

using namespace rv;
using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
template <typename T> void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

ID3D12Device* MakeDevice() {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    ID3D12Device* device = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        adapter->GetDesc1(&d);
        const bool ok = !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                        SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
        Release(adapter);
        if (ok) break;
    }
    Release(factory);
    return device;
}

struct Gpu {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    uint64_t value = 0;
    HANDLE event = nullptr;

    void Run() {
        list->Close();
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++value);
        fence->SetEventOnCompletion(value, event);
        WaitForSingleObject(event, 5000);
        alloc->Reset();
        list->Reset(alloc, nullptr);
    }
};

ID3D12Resource* Buffer(ID3D12Device* d, uint64_t size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{type};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* r = nullptr;
    d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

ID3D12Resource* Texture(ID3D12Device* d, uint32_t w, uint32_t h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags,
                        D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = f;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ID3D12Resource* r = nullptr;
    d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

uint8_t ToByte(float v) {
    v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    return static_cast<uint8_t>(v * 255.0f + 0.5f);
}

// Draws a `sw` x `sh` UI image of RGBA8 texels (row-major) into a `dw` x `dh` RGBA8_SRGB target; returns its
// texels as stored (encoded light, alpha).
std::vector<uint8_t> Convert(Gpu& g, Converter& c, const std::vector<uint8_t>& texels, uint32_t sw, uint32_t sh,
                             uint32_t dw, uint32_t dh, AlphaMode mode, Part part = Part::Whole, const Mask& mask = Mask{}) {
    ID3D12Device* d = g.device;
    ID3D12Resource* src = Texture(d, sw, sh, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D12_RESOURCE_FLAG_NONE,
                                  D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* dst = Texture(d, dw, dh, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                  D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* up = Buffer(d, 256 * sh, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource* down = Buffer(d, 256 * dh, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<uint8_t> out;
    if (!src || !dst || !up || !down) return out;
    uint8_t* p = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&p));
    for (uint32_t y = 0; y < sh; ++y) std::memcpy(p + 256 * y, texels.data() + 4 * sw * y, 4 * sw);
    up->Unmap(0, nullptr);
    D3D12_TEXTURE_COPY_LOCATION to{src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    D3D12_TEXTURE_COPY_LOCATION from{up, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    from.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_TYPELESS, sw, sh, 1, 256};
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = src;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    g.list->ResourceBarrier(1, &b);

    ID3D12DescriptorHeap* rtvHeap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    d->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    d->CreateRenderTargetView(dst, nullptr, rtv);
    c.Record(g.list, src, SampledFormat(DXGI_FORMAT_R8G8B8A8_TYPELESS, 28), rtv, dw, dh, mode, 0, part, mask);

    b.Transition.pResource = dst;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    g.list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION rb{down, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    rb.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, dw, dh, 1, 256};
    D3D12_TEXTURE_COPY_LOCATION fromDst{dst, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    g.list->CopyTextureRegion(&rb, 0, 0, 0, &fromDst, nullptr);
    g.Run();
    down->Map(0, nullptr, reinterpret_cast<void**>(&p));
    out.resize(4 * dw * dh);
    for (uint32_t y = 0; y < dh; ++y) std::memcpy(out.data() + 4 * dw * y, p + 256 * y, 4 * dw);
    down->Unmap(0, nullptr);
    Release(rtvHeap);
    Release(src);
    Release(dst);
    Release(up);
    Release(down);
    return out;
}

// The expected stored texel: ToLayer's linear light, sRGB-encoded by the target; its alpha as is.
void Expected(const Px& ui, AlphaMode mode, uint8_t out[4]) {
    const Px l = ToLayer(ui, mode);
    out[0] = ToByte(LinearToSrgb(l.r));
    out[1] = ToByte(LinearToSrgb(l.g));
    out[2] = ToByte(LinearToSrgb(l.b));
    out[3] = ToByte(l.a);
}

int MaxDiff(const uint8_t* a, const uint8_t* b) {
    int m = 0;
    for (int i = 0; i < 4; ++i) {
        const int d = a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
        if (d > m) m = d;
    }
    return m;
}

// What the draws cost on this GPU at the headset's sizes (printed, no judgement).
void PrintCost(Gpu& g, Converter& c) {
    ID3D12Device* d = g.device;
    constexpr uint32_t w = 2560, h = 1440, pw = 1272, ph = 716;
    ID3D12Resource* src = Texture(d, w, h, DXGI_FORMAT_R8G8B8A8_TYPELESS, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12Resource* head = Texture(d, w, h, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* panel = Texture(d, pw, ph, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* down = Buffer(d, 256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12DescriptorHeap* rtvs = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 2;
    d->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs));
    ID3D12QueryHeap* times = nullptr;
    D3D12_QUERY_HEAP_DESC qh{};
    qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qh.Count = 3;
    d->CreateQueryHeap(&qh, IID_PPV_ARGS(&times));
    UINT64 hz = 0;
    if (src && head && panel && down && rtvs && times && SUCCEEDED(g.queue->GetTimestampFrequency(&hz)) && hz) {
        D3D12_CPU_DESCRIPTOR_HANDLE toPanel = rtvs->GetCPUDescriptorHandleForHeapStart(), toHead = toPanel;
        toHead.ptr += d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        d->CreateRenderTargetView(panel, nullptr, toPanel);
        d->CreateRenderTargetView(head, nullptr, toHead);
        const Mask m = MakeMask(ReticleConfig{}, w, h, {});
        const PxRect only = HeadBounds(m, w, h);
        const DXGI_FORMAT f = SampledFormat(DXGI_FORMAT_R8G8B8A8_TYPELESS, 28);
        std::vector<double> a, b;
        for (int i = 0; i < 60; ++i) {
            g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, 0);
            c.Record(g.list, src, f, toPanel, pw, ph, AlphaMode::Transmittance, 0, Part::Panel, m);
            g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, 1);
            c.Record(g.list, src, f, toHead, w, h, AlphaMode::Transmittance, 0, Part::Head, m, &only);
            g.list->EndQuery(times, D3D12_QUERY_TYPE_TIMESTAMP, 2);
            g.list->ResolveQueryData(times, D3D12_QUERY_TYPE_TIMESTAMP, 0, 3, down, 0);
            g.Run();
            UINT64* t = nullptr;
            down->Map(0, nullptr, reinterpret_cast<void**>(&t));
            a.push_back(static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(hz));
            b.push_back(static_cast<double>(t[2] - t[1]) * 1000.0 / static_cast<double>(hz));
            down->Unmap(0, nullptr);
        }
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        std::printf("      GPU ms, median of 60: the panel %.4f, the reticle's layer %.4f (%d x %d px); worst %.4f, %.4f\n", a[30], b[30], only.w, only.h, a.back(), b.back());
    }
    Release(times);
    Release(rtvs);
    Release(down);
    Release(panel);
    Release(head);
    Release(src);
}

}  // namespace

int main() {
    Gpu g;
    g.device = MakeDevice();
    if (!g.device) {
        std::printf("SKIP: no D3D12 GPU\n");
        return 0;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue));
    g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.alloc));
    g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc, nullptr, IID_PPV_ARGS(&g.list));
    g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence));
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    Converter c;
    const bool init = c.Init(g.device, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 3);
    Check(init, "the converter's pipeline (shader compiled by Windows' d3dcompiler_47.dll)");
    if (!init) {
        std::printf("      (%s)\n", c.Error());
        std::printf("ui_convert_selftest: %d failure(s)\n", g_failures);
        return 1;
    }

    // Uniform images (the filter cannot change them): each texel kind against ToLayer.
    struct Case {
        uint8_t texel[4];
        AlphaMode mode;
        const char* what;
    };
    const Case cases[] = {
        {{0, 0, 0, 255}, AlphaMode::Transmittance, "the game's clear (0,0,0,1): fully transparent"},
        {{204, 102, 51, 0}, AlphaMode::Transmittance, "an opaque panel: its colour, alpha 1"},
        {{128, 128, 128, 128}, AlphaMode::Transmittance, "half-covered white: the black/white fit"},
        {{0, 0, 0, 128}, AlphaMode::Transmittance, "a half-black veil"},
        {{26, 13, 0, 191}, AlphaMode::Transmittance, "a dim orange quarter"},
        {{51, 153, 179, 77}, AlphaMode::Transmittance, "a cyan HUD element at 70 %"},
        {{128, 128, 128, 128}, AlphaMode::Coverage, "coverage mode: the same texel read with alpha = cov"},
    };
    for (const Case& k : cases) {
        std::vector<uint8_t> img(4 * 4 * 4);
        for (size_t i = 0; i < img.size(); i += 4) std::memcpy(&img[i], k.texel, 4);
        const std::vector<uint8_t> got = Convert(g, c, img, 4, 4, 4, 4, k.mode);
        uint8_t want[4];
        const Px ui{k.texel[0] / 255.0f, k.texel[1] / 255.0f, k.texel[2] / 255.0f, k.texel[3] / 255.0f};
        Expected(ui, k.mode, want);
        const int diff = got.size() == 64 ? MaxDiff(got.data() + 4 * 5, want) : 999;
        if (diff > 1) {
            std::printf("      got %u %u %u %u, want %u %u %u %u\n", got.size() == 64 ? got[20] : 0,
                        got.size() == 64 ? got[21] : 0, got.size() == 64 ? got[22] : 0, got.size() == 64 ? got[23] : 0,
                        want[0], want[1], want[2], want[3]);
        }
        Check(diff <= 1, k.what);
    }

    // The filter: a 4x4 checker of opaque white and empty, halved to 2x2: each output averages its 2x2 block (the
    // four taps land on the four source texels' centres), so every texel is half-covered white.
    {
        std::vector<uint8_t> img(4 * 4 * 4);
        for (uint32_t y = 0; y < 4; ++y)
            for (uint32_t x = 0; x < 4; ++x) {
                const bool on = ((x + y) & 1) == 0;
                const uint8_t t[4] = {static_cast<uint8_t>(on ? 255 : 0), static_cast<uint8_t>(on ? 255 : 0),
                                      static_cast<uint8_t>(on ? 255 : 0), static_cast<uint8_t>(on ? 0 : 255)};
                std::memcpy(&img[4 * (4 * y + x)], t, 4);
            }
        const std::vector<uint8_t> got = Convert(g, c, img, 4, 4, 2, 2, AlphaMode::Transmittance);
        uint8_t want[4];
        Expected(Px{0.5f, 0.5f, 0.5f, 0.5f}, AlphaMode::Transmittance, want);
        int worst = 0;
        for (int i = 0; i < 4 && got.size() == 16; ++i) worst = (std::max)(worst, MaxDiff(got.data() + 4 * i, want));
        Check(got.size() == 16 && worst <= 2, "halved: each output texel is the 2x2 block's average (premultiplied)");
    }

    // The reticle's own layer (ui/ReticleSplit.h): the head's part and the panel's are HeadShare's of the whole, texel by texel,
    // and add up to it. In linear light, as the headset blends them.
    {
        constexpr uint32_t w = 64, h = 36;
        std::vector<uint8_t> img(4 * w * h);
        for (uint32_t i = 0; i < w * h; ++i) {
            const uint8_t t[4] = {static_cast<uint8_t>(40 + i * 7 % 90), static_cast<uint8_t>(60 + i * 13 % 70), static_cast<uint8_t>(30 + i * 5 % 100), 90};
            std::memcpy(&img[4 * i], t, 4);
        }
        Mask m = MakeMask(ReticleConfig{}, w, h, {true, 0.45f, 0.8f});
        m.soft = 0.06f;  // a few of this small image's texels wide
        const std::vector<uint8_t> whole = Convert(g, c, img, w, h, w, h, AlphaMode::Transmittance);
        const std::vector<uint8_t> head = Convert(g, c, img, w, h, w, h, AlphaMode::Transmittance, Part::Head, m);
        const std::vector<uint8_t> panel = Convert(g, c, img, w, h, w, h, AlphaMode::Transmittance, Part::Panel, m);
        const bool there = whole.size() == img.size() && head.size() == img.size() && panel.size() == img.size();
        float share = 0, sum = 0;
        int edge = 0, all = 0, none = 0;
        const auto light = [](const std::vector<uint8_t>& v, size_t i) {
            const float x = static_cast<float>(v[i]) / 255.0f;
            return i % 4 == 3 ? x : SrgbToLinear(x);
        };
        for (size_t i = 0; there && i < img.size(); ++i) {
            const uint32_t x = static_cast<uint32_t>(i / 4) % w, y = static_cast<uint32_t>(i / 4) / w;
            const float s = HeadShare(m, (static_cast<float>(x) + 0.5f) / w, (static_cast<float>(y) + 0.5f) / h);
            share = (std::max)(share, std::fabs(light(head, i) - s * light(whole, i)));
            sum = (std::max)(sum, std::fabs(light(head, i) + light(panel, i) - light(whole, i)));
            (s <= 0 ? none : s >= 1 ? all : edge) += i % 4 == 0;
        }
        std::printf("      %d texels on the head's layer, %d on the panel, %d on the edge; worst: share %.4f, sum %.4f\n", all, none, edge, share, sum);
        Check(there && edge > 100 && all > 100 && none > 100 && share < 0.008f, "the head's part is HeadShare of the whole");
        Check(there && sum < 0.010f, "the two parts add up to the whole");
    }
    PrintCost(g, c);

    Release(g.list);
    Release(g.alloc);
    Release(g.queue);
    Release(g.fence);
    CloseHandle(g.event);
    c.Reset();
    Release(g.device);
    std::printf("ui_convert_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
