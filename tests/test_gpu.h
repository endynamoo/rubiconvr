#pragma once

// A small D3D12 device for tests of GPU passes: WARP (Windows' software device, the same on every PC and on GitHub's
// machines) or the PC's own card (tools only), one queue and list, one shader-visible heap, textures filled and read back.
// The same steps as tests/spatial_pass_selftest.cpp, in one place for the tests written after it.

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace testgpu {

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

struct Gpu {
    static constexpr UINT kDescriptors = 256;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;  // shader-visible
    uint64_t value = 0;
    HANDLE event = nullptr;
    UINT step = 0;
    std::vector<ID3D12Resource*> temporary;  // uploads and readbacks, freed when the GPU is done with them

    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(UINT i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * step;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE At(UINT i) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(i) * step;
        return h;
    }
};

inline bool EnableDebugLayer() {
    ID3D12Debug* debug = nullptr;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) return false;
    debug->EnableDebugLayer();
    debug->Release();
    return true;
}

// Errors the debug layer has reported so far (the first five are printed).
inline uint64_t DebugErrors(ID3D12Device* device) {
    ID3D12InfoQueue* q = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    uint64_t errors = 0;
    for (uint64_t i = 0, n = q->GetNumStoredMessages(); i < n; ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) continue;
        if (errors++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
    }
    q->Release();
    return errors;
}

// `warp` false: the first real card.
inline bool Open(Gpu& g, bool warp) {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    IDXGIAdapter* adapter = nullptr;
    HRESULT hr = warp ? factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)) : factory->EnumAdapters(0, &adapter);
    if (SUCCEEDED(hr)) hr = D3D12CreateDevice(adapter, warp ? D3D_FEATURE_LEVEL_11_0 : D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g.device));
    Release(adapter);
    Release(factory);
    if (FAILED(hr) || !g.device) return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    const D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Gpu::kDescriptors, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) ||
        FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.alloc))) ||
        FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc, nullptr, IID_PPV_ARGS(&g.list))) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))) ||
        FAILED(g.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g.heap))))
        return false;
    g.list->Close();
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.step = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    return g.event != nullptr;
}

inline void Close(Gpu& g) {
    for (ID3D12Resource*& r : g.temporary) Release(r);
    g.temporary.clear();
    Release(g.heap);
    Release(g.fence);
    Release(g.list);
    Release(g.alloc);
    Release(g.queue);
    Release(g.device);
    if (g.event) CloseHandle(g.event);
    g.event = nullptr;
}

inline void Begin(Gpu& g) {
    g.alloc->Reset();
    g.list->Reset(g.alloc, nullptr);
    ID3D12DescriptorHeap* heaps[] = {g.heap};
    g.list->SetDescriptorHeaps(1, heaps);
}

// Runs the list and waits for it. False: not closed, not done in 30 s, or the device is gone.
inline bool Finish(Gpu& g) {
    if (FAILED(g.list->Close())) return false;
    ID3D12CommandList* lists[] = {g.list};
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence, ++g.value);
    g.fence->SetEventOnCompletion(g.value, g.event);
    WaitForSingleObject(g.event, 30000);
    return g.fence->GetCompletedValue() >= g.value && SUCCEEDED(g.device->GetDeviceRemovedReason());
}

inline void Barrier(Gpu& g, ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after, UINT sub = 0) {
    if (!r || before == after) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, sub, before, after};
    g.list->ResourceBarrier(1, &b);
}

inline ID3D12Resource* Texture(Gpu& g, DXGI_FORMAT f, uint32_t w, uint32_t h, D3D12_RESOURCE_FLAGS flags,
                               D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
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

inline ID3D12Resource* Buffer(Gpu& g, D3D12_HEAP_TYPE type, uint64_t bytes, D3D12_RESOURCE_STATES state) {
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
    return r;
}

// Fills `tex` (in COMMON, and left there) from tightly packed rows of `bpp` bytes a pixel.
inline bool Upload(Gpu& g, ID3D12Resource* tex, const void* pixels, uint32_t bpp) {
    const D3D12_RESOURCE_DESC d = tex->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g.device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* up = Buffer(g, D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!up) return false;
    uint8_t* dst = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&dst));
    for (uint32_t y = 0; y < d.Height; ++y)
        std::memcpy(dst + fp.Offset + y * fp.Footprint.RowPitch, static_cast<const uint8_t*>(pixels) + y * d.Width * bpp, d.Width * bpp);
    up->Unmap(0, nullptr);
    Begin(g);
    Barrier(g, tex, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION to{tex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    to.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION from{up, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    from.PlacedFootprint = fp;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Barrier(g, tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    const bool ok = Finish(g);
    Release(up);
    return ok;
}

// `tex` (in `state`, and left there) as tightly packed rows. Empty: it failed.
inline std::vector<uint8_t> Read(Gpu& g, ID3D12Resource* tex, D3D12_RESOURCE_STATES state, uint32_t bpp) {
    const D3D12_RESOURCE_DESC d = tex->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT64 total = 0;
    g.device->GetCopyableFootprints(&d, 0, 1, 0, &fp, nullptr, nullptr, &total);
    ID3D12Resource* rb = Buffer(g, D3D12_HEAP_TYPE_READBACK, total, D3D12_RESOURCE_STATE_COPY_DEST);
    std::vector<uint8_t> out;
    if (!rb) return out;
    Begin(g);
    Barrier(g, tex, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{rb, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
    to.PlacedFootprint = fp;
    D3D12_TEXTURE_COPY_LOCATION from{tex, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    from.SubresourceIndex = 0;
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Barrier(g, tex, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    if (Finish(g)) {
        const uint8_t* src = nullptr;
        rb->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&src)));
        if (src) {
            out.resize(static_cast<size_t>(d.Width) * d.Height * bpp);
            for (uint32_t y = 0; y < d.Height; ++y)
                std::memcpy(out.data() + y * d.Width * bpp, src + fp.Offset + y * fp.Footprint.RowPitch, d.Width * bpp);
            rb->Unmap(0, nullptr);
        }
    }
    Release(rb);
    return out;
}

inline void Srv(Gpu& g, ID3D12Resource* r, DXGI_FORMAT f, UINT at) {
    D3D12_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = f;
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    v.Texture2D.MipLevels = 1;
    g.device->CreateShaderResourceView(r, &v, g.Cpu(at));
}
inline void Uav(Gpu& g, ID3D12Resource* r, DXGI_FORMAT f, UINT at) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC v{};
    v.Format = f;
    v.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    g.device->CreateUnorderedAccessView(r, nullptr, &v, g.Cpu(at));
}

inline float HalfToFloat(uint16_t h) {
    const uint32_t exp = (h >> 10) & 0x1F, man = h & 0x3FF;
    float v = exp == 0 ? static_cast<float>(man) / 16777216.0f : static_cast<float>(man | 0x400);
    if (exp == 31) v = man ? NAN : INFINITY;
    else if (exp) v *= exp >= 25 ? static_cast<float>(1u << (exp - 25)) : 1.0f / static_cast<float>(1u << (25 - exp));
    return h & 0x8000 ? -v : v;
}

}  // namespace testgpu
