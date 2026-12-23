// The spatial upscaler on a GPU (src/upscale/SpatialPass.h, SpatialShaders.h): the shaders compiled by the
// system's d3dcompiler_47.dll, then run on WARP (Windows' software D3D12 device, the same on every PC and on
// GitHub's machines) through the passes the stereo path records: EASU into the 10-bit intermediate, RCAS into an
// _SRGB swapchain-like target, EASU straight in, COPY. Checks what each must keep:
// - a flat colour stays that colour, byte for byte, through an _SRGB target (the shaders decode first);
// - a step edge upscaled by EASU stays inside its two colours and never turns back (no ringing);
// - RCAS raises the edge's contrast;
// - the kept part (srcX..) is what is drawn;
// - a BGRA image keeps its red red; a float image keeps values past 1;
// - `calm`: RCAS sharpens a strong edge less;
// - the calm pass (src/upscale/CalmPass.h) gives what the same steps in C++ give (CalmMath.h CalmPixel), pixel by pixel;
// - the D3D12 debug layer (when the PC has it) reports no error.
// SKIP (exit 0) without a D3D12 WARP device. Run: build\bin\spatial_pass_selftest.exe
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "upscale/CalmPass.h"
#include "upscale/SpatialPass.h"
#include "upscale/StereoUpscaleMath.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

float HalfToFloat(uint16_t h) {
    const uint32_t sign = (h >> 15) & 1, exp = (h >> 10) & 0x1F, man = h & 0x3FF;
    float v;
    if (exp == 0) v = std::ldexp(static_cast<float>(man), -24);
    else if (exp == 31) v = man ? NAN : INFINITY;
    else v = std::ldexp(static_cast<float>(man | 0x400), static_cast<int>(exp) - 25);
    return sign ? -v : v;
}

uint16_t FloatToHalf(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000;
    int exp = static_cast<int>((x >> 23) & 0xFF) - 127 + 15;
    uint32_t man = x & 0x7FFFFF;
    if (exp <= 0) return static_cast<uint16_t>(sign);
    if (exp >= 31) return static_cast<uint16_t>(sign | 0x7C00);
    return static_cast<uint16_t>(sign | (exp << 10) | (man >> 13));
}

struct Gpu {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    uint64_t value = 0;
    HANDLE event = nullptr;
    ID3D12DescriptorHeap* srv = nullptr;  // shader-visible, 4
    ID3D12DescriptorHeap* rtv = nullptr;  // 4
    UINT srvStep = 0, rtvStep = 0;
    std::vector<ID3D12Resource*> keep;    // uploads and readbacks until the end
};

bool EnableDebugLayer() {
    ID3D12Debug* debug = nullptr;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) return false;
    debug->EnableDebugLayer();
    debug->Release();
    return true;
}

uint64_t DebugErrors(ID3D12Device* device) {
    ID3D12InfoQueue* q = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    uint64_t errors = 0, shown = 0;
    const uint64_t n = q->GetNumStoredMessages();
    for (uint64_t i = 0; i < n; ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity == D3D12_MESSAGE_SEVERITY_ERROR || m->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
            ++errors;
            if (shown++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
        }
    }
    q->Release();
    return errors;
}

bool Open(Gpu& g) {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    IDXGIAdapter* warp = nullptr;
    HRESULT hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
    if (SUCCEEDED(hr)) hr = D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device));
    Release(warp);
    Release(factory);
    if (FAILED(hr) || !g.device) return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;  // as the headset's queue
    D3D12_DESCRIPTOR_HEAP_DESC sd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) ||
        FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.alloc))) ||
        FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc, nullptr, IID_PPV_ARGS(&g.list))) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))) ||
        FAILED(g.device->CreateDescriptorHeap(&sd, IID_PPV_ARGS(&g.srv))) ||
        FAILED(g.device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&g.rtv)))) {
        return false;
    }
    g.list->Close();
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.srvStep = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g.rtvStep = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return true;
}

void Begin(Gpu& g) {
    g.alloc->Reset();
    g.list->Reset(g.alloc, nullptr);
}

bool Finish(Gpu& g) {
    if (FAILED(g.list->Close())) return false;
    ID3D12CommandList* lists[] = {g.list};
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence, ++g.value);
    g.fence->SetEventOnCompletion(g.value, g.event);
    WaitForSingleObject(g.event, 30000);
    return g.fence->GetCompletedValue() >= g.value && SUCCEEDED(g.device->GetDeviceRemovedReason());
}

ID3D12Resource* Texture(Gpu& g, DXGI_FORMAT f, uint32_t w, uint32_t h, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = f;
    d.SampleDesc = {1, 0};
    d.Flags = flags;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    ID3D12Resource* r = nullptr;
    g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
    return r;
}

ID3D12Resource* Buffer(Gpu& g, D3D12_HEAP_TYPE type, uint64_t bytes, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc = {1, 0};
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    ID3D12Resource* r = nullptr;
    g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
    if (r) g.keep.push_back(r);
    return r;
}

// Fills `tex` (in COMMON, as the eye images are) from tightly packed rows of `bpp` bytes a pixel.
bool Upload(Gpu& g, ID3D12Resource* tex, const void* pixels, uint32_t bpp) {
    const D3D12_RESOURCE_DESC d = tex->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g.device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* up = Buffer(g, D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!up) return false;
    uint8_t* dst = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&dst));
    for (uint32_t y = 0; y < d.Height; ++y)
        std::memcpy(dst + fp.Offset + y * fp.Footprint.RowPitch, static_cast<const uint8_t*>(pixels) + y * d.Width * bpp,
                    d.Width * bpp);
    up->Unmap(0, nullptr);
    Begin(g);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex;
    b.Transition.Subresource = 0;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
    g.list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION to{tex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    to.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION from{up, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    from.PlacedFootprint = fp;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    g.list->ResourceBarrier(1, &b);
    return Finish(g);
}

// Reads `tex` (in `state`) back as tightly packed rows.
std::vector<uint8_t> Read(Gpu& g, ID3D12Resource* tex, D3D12_RESOURCE_STATES state, uint32_t bpp) {
    const D3D12_RESOURCE_DESC d = tex->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g.device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* rb = Buffer(g, D3D12_HEAP_TYPE_READBACK, total, D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<uint8_t> out;
    if (!rb) return out;
    Begin(g);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex;
    b.Transition.Subresource = 0;
    b.Transition.StateBefore = state;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    g.list->ResourceBarrier(1, &b);
    D3D12_TEXTURE_COPY_LOCATION to{rb, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    to.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION from{tex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    from.SubresourceIndex = 0;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    g.list->ResourceBarrier(1, &b);
    if (!Finish(g)) return out;
    const uint8_t* src = nullptr;
    rb->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&src)));
    out.resize(static_cast<size_t>(d.Width) * d.Height * bpp);
    for (uint32_t y = 0; y < d.Height; ++y)
        std::memcpy(out.data() + y * d.Width * bpp, src + fp.Offset + y * fp.Footprint.RowPitch, d.Width * bpp);
    rb->Unmap(0, nullptr);
    return out;
}

D3D12_CPU_DESCRIPTOR_HANDLE Cpu(ID3D12DescriptorHeap* h, UINT step, int i) {
    D3D12_CPU_DESCRIPTOR_HANDLE c = h->GetCPUDescriptorHandleForHeapStart();
    c.ptr += static_cast<SIZE_T>(i) * step;
    return c;
}
D3D12_GPU_DESCRIPTOR_HANDLE GpuH(ID3D12DescriptorHeap* h, UINT step, int i) {
    D3D12_GPU_DESCRIPTOR_HANDLE c = h->GetGPUDescriptorHandleForHeapStart();
    c.ptr += static_cast<UINT64>(i) * step;
    return c;
}

// One pass: `src` (in srcState) read through SRV slot `slot`, drawn into `dst` (in dstState) through an RTV
// of `rtvFormat`; both left in their states.
bool Pass(Gpu& g, SpatialPass& pass, SpatialKind kind, ID3D12Resource* src, int slot, ID3D12Resource* dst,
          DXGI_FORMAT rtvFormat, uint32_t w, uint32_t h, const SpatialConstants& c, D3D12_RESOURCE_STATES srcState,
          D3D12_RESOURCE_STATES dstState = D3D12_RESOURCE_STATE_RENDER_TARGET) {
    if (!pass.Ready(kind, rtvFormat)) return false;
    g.device->CreateShaderResourceView(src, nullptr, Cpu(g.srv, g.srvStep, slot));
    D3D12_RENDER_TARGET_VIEW_DESC rv{};
    rv.Format = rtvFormat;
    rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    g.device->CreateRenderTargetView(dst, &rv, Cpu(g.rtv, g.rtvStep, slot));
    Begin(g);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = src;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = srcState;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (srcState != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) g.list->ResourceBarrier(1, &b);
    D3D12_RESOURCE_BARRIER t = b;
    t.Transition.pResource = dst;
    t.Transition.StateBefore = dstState;
    t.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    if (dstState != D3D12_RESOURCE_STATE_RENDER_TARGET) g.list->ResourceBarrier(1, &t);
    ID3D12DescriptorHeap* heaps[] = {g.srv};
    g.list->SetDescriptorHeaps(1, heaps);
    const bool drawn = pass.Draw(g.list, kind, rtvFormat, GpuH(g.srv, g.srvStep, slot), Cpu(g.rtv, g.rtvStep, slot), w, h, c);
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    if (srcState != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) g.list->ResourceBarrier(1, &b);
    std::swap(t.Transition.StateBefore, t.Transition.StateAfter);
    if (dstState != D3D12_RESOURCE_STATE_RENDER_TARGET) g.list->ResourceBarrier(1, &t);
    return Finish(g) && drawn;
}

// A plan for drawing srcW x srcH of an imgW x imgH image at outW x outH.
EyePlan Plan(uint32_t imgW, uint32_t imgH, uint32_t srcX, uint32_t srcY, uint32_t srcW, uint32_t srcH, uint32_t outW,
             uint32_t outH) {
    EyePlan p;
    p.ok = true;
    p.imgW = imgW;
    p.imgH = imgH;
    p.srcX = srcX;
    p.srcY = srcY;
    p.srcW = srcW;
    p.srcH = srcH;
    p.outW = outW;
    p.outH = outH;
    return p;
}

int MaxDiff(const std::vector<uint8_t>& px, const uint8_t want[3], uint32_t bpp = 4) {
    int worst = 0;
    for (size_t i = 0; i + bpp <= px.size(); i += bpp)
        for (int c = 0; c < 3; ++c) worst = (std::max)(worst, std::abs(static_cast<int>(px[i + c]) - want[c]));
    return worst;
}

}  // namespace

int main(int argc, char** argv) {
    bool debugLayer = true;
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--no-debug-layer") == 0) debugLayer = false;

    Check(SpatialPass::Compile(), "the four shaders compile with the system's d3dcompiler_47.dll");
    if (!SpatialPass::Compiled()) {
        std::printf("      %s\n", SpatialPass::CompileError());
        std::printf("FAILED (%d failure(s))\n", g_failures);
        return 1;
    }
    const bool debug = debugLayer && EnableDebugLayer();
    Gpu g;
    if (!Open(g)) {
        std::printf("SKIP: no D3D12 WARP device on this PC\n");
        return 0;
    }
    std::printf("      WARP device; D3D12 debug layer %s\n", debug ? "on" : "not available");
    SpatialPass pass;
    Check(pass.Init(g.device), "the root signature (eleven constants, one SRV)");

    constexpr uint32_t W = 64, H = 48, OW = 150, OH = 110;
    const D3D12_RESOURCE_FLAGS rt = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ID3D12Resource* image = Texture(g, DXGI_FORMAT_R8G8B8A8_UNORM, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
    ID3D12Resource* mid = Texture(g, DXGI_FORMAT_R10G10B10A2_UNORM, OW, OH, rt | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    // The headset's swapchain images are typeless or typed _SRGB; the target is typeless here, written
    // through an _SRGB view as the stereo path does, and read back as bytes.
    ID3D12Resource* target = Texture(g, DXGI_FORMAT_R8G8B8A8_TYPELESS, OW, OH, rt, D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12Resource* plain = Texture(g, DXGI_FORMAT_R8G8B8A8_UNORM, OW, OH, rt, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (!image || !mid || !target || !plain) {
        Check(false, "the test's textures");
        return 1;
    }
    const EyePlan whole = Plan(W, H, 0, 0, W, H, OW, OH);
    const DXGI_FORMAT srgb = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, unorm = DXGI_FORMAT_R8G8B8A8_UNORM;
    const DXGI_FORMAT midF = DXGI_FORMAT_R10G10B10A2_UNORM;

    // --- A flat colour, EASU + RCAS into an _SRGB target: the same bytes ---
    {
        const uint8_t c[3] = {200, 100, 50};
        std::vector<uint8_t> px(W * H * 4);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = c[0], px[i + 1] = c[1], px[i + 2] = c[2], px[i + 3] = 255;
        Check(Upload(g, image, px.data(), 4), "a flat image uploaded");
        bool ok = Pass(g, pass, SpatialKind::Easu, image, 0, mid, midF, OW, OH, MakeConstants(whole, 1.0f, false),
                       D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        ok = ok && Pass(g, pass, SpatialKind::Rcas, mid, 1, target, srgb, OW, OH, MakeConstants(whole, 1.0f, true),
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Check(ok, "EASU into the 10-bit intermediate, RCAS (sharpness 1) into the _SRGB target");
        const std::vector<uint8_t> out = Read(g, target, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        const int d = out.empty() ? 999 : MaxDiff(out, c);
        std::printf("      flat (200, 100, 50): largest difference %d\n", d);
        Check(d <= 1, "a flat colour comes out the same bytes (within 1) through EASU, RCAS and the _SRGB view");
        Check(!out.empty() && out[3] == 255, "opaque");
        ok = Pass(g, pass, SpatialKind::Easu, image, 2, plain, unorm, OW, OH, MakeConstants(whole, 0.0f, false),
                  D3D12_RESOURCE_STATE_COMMON);
        const std::vector<uint8_t> e = Read(g, plain, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        Check(ok && !e.empty() && MaxDiff(e, c) <= 1, "EASU straight into a UNORM target (sharpness 0): the same bytes");
        ok = Pass(g, pass, SpatialKind::Copy, mid, 3, target, srgb, OW, OH, MakeConstants(whole, 0.0f, true),
                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const std::vector<uint8_t> cp = Read(g, target, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        Check(ok && !cp.empty() && MaxDiff(cp, c) <= 1, "COPY (after FSR) into the _SRGB target: the same bytes");
    }

    // --- A step edge: EASU stays between its colours and never turns back; RCAS sharpens it ---
    {
        std::vector<uint8_t> px(W * H * 4);
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const uint8_t v = x < W / 2 ? 50 : 200;
                uint8_t* p = &px[(y * W + x) * 4];
                p[0] = p[1] = p[2] = v;
                p[3] = 255;
            }
        Upload(g, image, px.data(), 4);
        bool ok = Pass(g, pass, SpatialKind::Easu, image, 0, plain, unorm, OW, OH, MakeConstants(whole, 0.0f, false),
                       D3D12_RESOURCE_STATE_COMMON);
        const std::vector<uint8_t> e = Read(g, plain, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        bool inside = !e.empty(), monotone = !e.empty();
        int lo = 255, hi = 0;
        for (uint32_t y = 0; y < OH && !e.empty(); ++y) {
            int last = 0;
            for (uint32_t x = 0; x < OW; ++x) {
                const int v = e[(y * OW + x) * 4];
                lo = (std::min)(lo, v);
                hi = (std::max)(hi, v);
                if (v < 50 - 1 || v > 200 + 1) inside = false;
                if (v + 1 < last) monotone = false;
                last = v;
            }
        }
        std::printf("      edge 50 | 200 through EASU: %d..%d\n", lo, hi);
        Check(ok && inside, "EASU: a step edge stays between its two colours (no ringing)");
        Check(monotone, "EASU: across the edge the output only rises (no halo)");
        // RCAS: the pixels next to the edge move apart.
        ok = Pass(g, pass, SpatialKind::Easu, image, 1, mid, midF, OW, OH, MakeConstants(whole, 1.0f, false),
                  D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) &&
             Pass(g, pass, SpatialKind::Rcas, mid, 2, plain, unorm, OW, OH, MakeConstants(whole, 1.0f, false),
                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const std::vector<uint8_t> r = Read(g, plain, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        int rlo = 255, rhi = 0;
        for (size_t i = 0; i < r.size(); i += 4) rlo = (std::min)(rlo, static_cast<int>(r[i])), rhi = (std::max)(rhi, static_cast<int>(r[i]));
        std::printf("      edge 50 | 200 through EASU + RCAS (1): %d..%d\n", rlo, rhi);
        Check(ok && !r.empty() && (rhi > hi || rlo < lo), "RCAS: the edge's contrast rises (sharpened)");
        // `calm` 1 on so strong an edge: nearer to what EASU gave.
        ok = Pass(g, pass, SpatialKind::Rcas, mid, 2, plain, unorm, OW, OH, MakeConstants(whole, 1.0f, false, 1.0f),
                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const std::vector<uint8_t> q = Read(g, plain, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        int most = 0, moved = 0;
        for (size_t i = 0; i < q.size() && i < e.size() && i < r.size(); i += 4) {
            most = (std::max)(most, std::abs(static_cast<int>(q[i]) - static_cast<int>(e[i])));
            moved = (std::max)(moved, std::abs(static_cast<int>(r[i]) - static_cast<int>(e[i])));
        }
        std::printf("      the edge moved by sharpening: at most %d, with `calm 1` %d\n", moved, most);
        Check(ok && !q.empty() && most < moved, "RCAS with `calm`: a strong edge is sharpened less");
        Check(ok && !r.empty() && r[(OH / 2 * OW + 2) * 4] <= 51 && r[(OH / 2 * OW + OW - 3) * 4] >= 199,
              "RCAS: far from the edge, the colours are unchanged");
    }

    // --- The kept part: the right half of a red | blue image is all that is drawn ---
    {
        std::vector<uint8_t> px(W * H * 4);
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t* p = &px[(y * W + x) * 4];
                p[0] = x < W / 2 ? 255 : 0;
                p[1] = 0;
                p[2] = x < W / 2 ? 0 : 255;
                p[3] = 255;
            }
        Upload(g, image, px.data(), 4);
        const EyePlan right = Plan(W, H, W / 2, 0, W / 2, H, OW, OH);
        const bool ok = Pass(g, pass, SpatialKind::Easu, image, 0, plain, unorm, OW, OH, MakeConstants(right, 0.0f, false),
                             D3D12_RESOURCE_STATE_COMMON);
        const std::vector<uint8_t> out = Read(g, plain, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        bool blue = !out.empty();
        for (uint32_t y = 0; y < OH && blue; ++y)
            for (uint32_t x = OW / 10; x < OW; ++x) {
                const uint8_t* p = &out[(y * OW + x) * 4];
                if (p[0] > 1 || p[2] < 254) blue = false;
            }
        Check(ok && blue, "srcX..: only the kept part (the blue half) is drawn, stretched over the whole output");
    }

    // --- A BGRA image keeps its red red ---
    {
        ID3D12Resource* bgra = Texture(g, DXGI_FORMAT_B8G8R8A8_UNORM, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
        std::vector<uint8_t> px(W * H * 4);
        for (size_t i = 0; i < px.size(); i += 4) px[i] = 50, px[i + 1] = 100, px[i + 2] = 200, px[i + 3] = 255;  // B G R A
        const uint8_t want[3] = {200, 100, 50};
        const bool ok = bgra && Upload(g, bgra, px.data(), 4) &&
                        Pass(g, pass, SpatialKind::Easu, bgra, 0, target, srgb, OW, OH, MakeConstants(whole, 0.0f, true),
                             D3D12_RESOURCE_STATE_COMMON);
        const std::vector<uint8_t> out = Read(g, target, D3D12_RESOURCE_STATE_RENDER_TARGET, 4);
        Check(ok && !out.empty() && MaxDiff(out, want) <= 1, "a BGRA image into an RGBA _SRGB target: red stays red");
        Release(bgra);
    }

    // --- A float image keeps values past 1 ---
    {
        ID3D12Resource* f16 = Texture(g, DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
        ID3D12Resource* f16out = Texture(g, DXGI_FORMAT_R16G16B16A16_FLOAT, OW, OH, rt, D3D12_RESOURCE_STATE_RENDER_TARGET);
        std::vector<uint16_t> px(W * H * 4);
        for (size_t i = 0; i < px.size(); i += 4)
            px[i] = FloatToHalf(2.5f), px[i + 1] = FloatToHalf(0.5f), px[i + 2] = FloatToHalf(0.125f), px[i + 3] = FloatToHalf(1.0f);
        const bool ok = f16 && f16out && Upload(g, f16, px.data(), 8) &&
                        Pass(g, pass, SpatialKind::Easu, f16, 0, f16out, DXGI_FORMAT_R16G16B16A16_FLOAT, OW, OH,
                             MakeConstants(whole, 0.0f, false), D3D12_RESOURCE_STATE_COMMON);
        const std::vector<uint8_t> out = f16out ? Read(g, f16out, D3D12_RESOURCE_STATE_RENDER_TARGET, 8) : std::vector<uint8_t>();
        float worst = out.empty() ? 99.0f : 0.0f;
        for (size_t i = 0; i + 8 <= out.size(); i += 8) {
            uint16_t h[3];
            std::memcpy(h, &out[i], 6);
            worst = (std::max)(worst, std::fabs(HalfToFloat(h[0]) - 2.5f));
            worst = (std::max)(worst, std::fabs(HalfToFloat(h[1]) - 0.5f));
            worst = (std::max)(worst, std::fabs(HalfToFloat(h[2]) - 0.125f));
        }
        Check(ok && worst < 0.01f, "a half-float image: 2.5 stays 2.5 (HDR values are not clipped)");
        Release(f16);
        Release(f16out);
    }

    // --- The calm pass: the shader gives what CalmPixel gives ---
    {
        Check(CalmPass::Compile(), "the calm shader compiles");
        CalmPass calmPass;
        Check(calmPass.Init(g.device), "the calm pass's root signature and pipeline");
        constexpr uint32_t T = 64;  // the two results' size
        ID3D12Resource* was = Texture(g, kCalmFormat, T, T, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
        ID3D12Resource* now = Texture(g, kCalmFormat, T, T, rt, D3D12_RESOURCE_STATE_RENDER_TARGET);
        std::vector<uint8_t> px(W * H * 4);
        std::vector<uint16_t> old(T * T * 4);
        uint32_t seed = 12345;
        auto next = [&]() { return seed = seed * 1664525u + 1013904223u, static_cast<float>(seed >> 16) / 65535.0f; };
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const bool line = (x + y * 3) % 11 == 0 || y % 9 == 4;
                for (int k = 0; k < 3; ++k) px[(y * W + x) * 4 + k] = static_cast<uint8_t>(line ? 120 + 40 * k + next() * 40 : 10 + next() * 60);
                px[(y * W + x) * 4 + 3] = 255;
            }
        for (uint32_t i = 0; i < T * T; ++i) {
            for (int k = 0; k < 3; ++k) old[i * 4 + k] = FloatToHalf(0.1f + 0.5f * next());
            old[i * 4 + 3] = FloatToHalf(1.0f + std::floor(next() * 8.0f));
        }
        bool ok = was && now && Upload(g, image, px.data(), 4) && Upload(g, was, old.data(), 8);
        const EyePlan before = Plan(W, H, 4, 2, 56, 42, OW, OH), here = Plan(W, H, 3, 3, 57, 41, OW, OH);
        rv::stereo::Fov lens{-0.7854f, 0.7854f, 0.6435f, -0.6435f};
        // Row by row: right, up, forward, position; `here` turned a degree to the right and a little on.
        const float s = 0.0174524f, c = 0.9998477f;
        const float camWas[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 8, 3, 1};
        const float camNow[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 5.8f, 8, 3.5f, 1};
        const calm::Shot a = calm::ShotOf(camWas, lens, before, kFmtRgba8Unorm, 1), b = calm::ShotOf(camNow, lens, here, kFmtRgba8Unorm, 15);
        for (const bool history : {false, true}) {
            const calm::CalmConstants k = calm::MakeCalm(b, history ? &a : nullptr, 0.9f, 0.6f, 100.0f, T, T);
            Check(((k.flags & calm::kCalmHistory) != 0) == history, history ? "with a history" : "without one");
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.Format = kCalmFormat;
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Texture2D.MipLevels = 1;
            if (ok) {
                g.device->CreateShaderResourceView(image, nullptr, Cpu(g.srv, g.srvStep, 0));
                g.device->CreateShaderResourceView(history ? was : nullptr, history ? nullptr : &none, Cpu(g.srv, g.srvStep, 1));
                g.device->CreateRenderTargetView(now, nullptr, Cpu(g.rtv, g.rtvStep, 0));
                Begin(g);
                ID3D12DescriptorHeap* heaps[] = {g.srv};
                g.list->SetDescriptorHeaps(1, heaps);
                ok = calmPass.Draw(g.list, GpuH(g.srv, g.srvStep, 0), Cpu(g.rtv, g.rtvStep, 0), here.srcW, here.srcH, k);
                ok = Finish(g) && ok;  // the textures in COMMON are read as they are (promoted)
            }
            const std::vector<uint8_t> out = ok ? Read(g, now, D3D12_RESOURCE_STATE_RENDER_TARGET, 8) : std::vector<uint8_t>();
            float worst = out.empty() ? 99.0f : 0.0f;
            int counts = 0, mixed = 0;
            for (uint32_t y = 0; y < here.srcH && !out.empty(); ++y)
                for (uint32_t x = 0; x < here.srcW; ++x) {
                    auto half = [&](int ix, int iy, int ch) {
                        ix = (std::min)((std::max)(ix, 0), static_cast<int>(T) - 1);
                        iy = (std::min)((std::max)(iy, 0), static_cast<int>(T) - 1);
                        return HalfToFloat(old[(iy * T + ix) * 4 + ch]);
                    };
                    const calm::Pixel want = calm::CalmPixel(
                        k, static_cast<int>(x), static_cast<int>(y),
                        [&](int ix, int iy) {
                            ix = (std::min)((std::max)(ix, 0), static_cast<int>(W) - 1);
                            iy = (std::min)((std::max)(iy, 0), static_cast<int>(H) - 1);
                            calm::Rgb p;
                            for (int ch = 0; ch < 3; ++ch) p.v[ch] = px[(iy * W + ix) * 4 + ch] / 255.0f;
                            return p;
                        },
                        [&](float fx, float fy) {
                            const float x0 = std::floor(fx - 0.5f), y0 = std::floor(fy - 0.5f), u = fx - 0.5f - x0, v = fy - 0.5f - y0;
                            const int ix = static_cast<int>(x0), iy = static_cast<int>(y0);
                            calm::Rgb p;
                            for (int ch = 0; ch < 3; ++ch)
                                p.v[ch] = (half(ix, iy, ch) * (1 - u) + half(ix + 1, iy, ch) * u) * (1 - v) +
                                          (half(ix, iy + 1, ch) * (1 - u) + half(ix + 1, iy + 1, ch) * u) * v;
                            return p;
                        },
                        [&](int ix, int iy) { return half(ix, iy, 3); });
                    uint16_t got[4];
                    std::memcpy(got, &out[(y * T + x) * 8], 8);
                    if (std::fabs(HalfToFloat(got[3]) - want.count) > 0.02f) {
                        ++counts;  // on the border between two of the last result's pixels, either may be read
                        continue;
                    }
                    if (want.count > 1.0f) ++mixed;
                    for (int ch = 0; ch < 3; ++ch) worst = (std::max)(worst, std::fabs(HalfToFloat(got[ch]) - want.c.v[ch]));
                }
            std::printf("      calm pass %s: largest difference %.4f; %d pixels mixed, %d with another count\n",
                        history ? "with a history" : "without one", worst, mixed, counts);
            Check(ok && worst < 0.015f && counts < 40, "the shader gives what the same steps in C++ give");
            Check(history ? mixed > 1000 : mixed == 0, history ? "most pixels are mixed with the last result" : "nothing is mixed");
        }
        calmPass.Release();
        Release(was);
        Release(now);
    }

    Check(SUCCEEDED(g.device->GetDeviceRemovedReason()), "the device is still alive");
    if (debug) {
        const uint64_t errors = DebugErrors(g.device);
        Check(errors == 0, "the D3D12 debug layer reported no error");
    }

    pass.Release();
    Release(image);
    Release(mid);
    Release(target);
    Release(plain);
    for (ID3D12Resource*& r : g.keep) Release(r);
    Release(g.srv);
    Release(g.rtv);
    Release(g.list);
    Release(g.alloc);
    Release(g.fence);
    Release(g.queue);
    Release(g.device);
    if (g.event) CloseHandle(g.event);
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
