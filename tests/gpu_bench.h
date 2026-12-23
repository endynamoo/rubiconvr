#pragma once

// A D3D12 device for the edges' tests and tools/edge_tune.cpp: WARP or the PC's first GPU, one list that is run and waited for, textures
// filled from and read back into plain memory. Nothing of the mod in here.

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace bench {

using Microsoft::WRL::ComPtr;

inline D3D12_RESOURCE_BARRIER Change(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

inline uint32_t BytesOf(DXGI_FORMAT f) { return f == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; }

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    HANDLE event = nullptr;
    bool debug = false;
    wchar_t name[128] = L"";

    bool Open(bool warp, bool debugLayer) {
        if (debugLayer) {
            ComPtr<ID3D12Debug> d;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) {
                d->EnableDebugLayer();
                debug = true;
            }
        }
        ComPtr<IDXGIFactory6> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IDXGIAdapter1> adapter;
        HRESULT hr = warp ? factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))
                          : factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
        if (FAILED(hr)) return false;
        DXGI_ADAPTER_DESC1 about{};
        adapter->GetDesc1(&about);
        // Without a display driver (GitHub's machines) the main adapter is Microsoft's software one WITHOUT the software flag (learn.microsoft.com, "DXGI
        // overview"): the 4K timings then took longer than the five minutes a test has (v0.1.0-rc2's first release build).
        if (!warp && ((about.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || about.VendorId == 0x1414)) return false;
        std::memcpy(name, about.Description, sizeof(name));
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        q.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;  // as the headset's queue
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
            FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))) ||
            FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
            return false;
        list->Close();
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return true;
    }

    void Begin() {
        alloc->Reset();
        list->Reset(alloc.Get(), nullptr);
    }
    // Runs the list and waits for it. False: it did not close, or the device is gone.
    bool Run() {
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence.Get(), ++value);
        if (fence->GetCompletedValue() < value) {
            fence->SetEventOnCompletion(value, event);
            WaitForSingleObject(event, 60000);
        }
        return fence->GetCompletedValue() >= value && SUCCEEDED(device->GetDeviceRemovedReason());
    }

    ComPtr<ID3D12Resource> Texture(DXGI_FORMAT f, uint32_t w, uint32_t h, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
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
        ComPtr<ID3D12Resource> r;
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
        return r;
    }
    ComPtr<ID3D12Resource> Buffer(D3D12_HEAP_TYPE type, uint64_t bytes, D3D12_RESOURCE_STATES state) {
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
        ComPtr<ID3D12Resource> r;
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r));
        return r;
    }

    // Fills `tex` (in `state`, left so) from tightly packed rows.
    bool Upload(ID3D12Resource* tex, const void* pixels, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
        const D3D12_RESOURCE_DESC d = tex->GetDesc();
        const size_t row = static_cast<size_t>(d.Width) * BytesOf(d.Format);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT at{};
        UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &at, nullptr, nullptr, &total);
        ComPtr<ID3D12Resource> up = Buffer(D3D12_HEAP_TYPE_UPLOAD, total, D3D12_RESOURCE_STATE_GENERIC_READ);
        uint8_t* to = nullptr;
        if (!up || FAILED(up->Map(0, nullptr, reinterpret_cast<void**>(&to)))) return false;
        for (uint32_t y = 0; y < d.Height; ++y)
            std::memcpy(to + at.Offset + static_cast<size_t>(y) * at.Footprint.RowPitch, static_cast<const uint8_t*>(pixels) + y * row, row);
        up->Unmap(0, nullptr);
        Begin();
        D3D12_RESOURCE_BARRIER b = Change(tex, state, D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = up.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = at;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        b = Change(tex, D3D12_RESOURCE_STATE_COPY_DEST, state);
        list->ResourceBarrier(1, &b);
        return Run();
    }

    // `tex` (in `state`, left so) as tightly packed rows; empty: it failed.
    std::vector<uint8_t> Read(ID3D12Resource* tex, D3D12_RESOURCE_STATES state) {
        const D3D12_RESOURCE_DESC d = tex->GetDesc();
        const size_t row = static_cast<size_t>(d.Width) * BytesOf(d.Format);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT at{};
        UINT64 total = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &at, nullptr, nullptr, &total);
        ComPtr<ID3D12Resource> back = Buffer(D3D12_HEAP_TYPE_READBACK, total, D3D12_RESOURCE_STATE_COPY_DEST);
        std::vector<uint8_t> out;
        if (!back) return out;
        Begin();
        D3D12_RESOURCE_BARRIER b = Change(tex, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = back.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = at;
        src.pResource = tex;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        b = Change(tex, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        list->ResourceBarrier(1, &b);
        const uint8_t* from = nullptr;
        if (!Run() || FAILED(back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&from))))) return out;
        out.resize(row * d.Height);
        for (uint32_t y = 0; y < d.Height; ++y)
            std::memcpy(out.data() + y * row, from + at.Offset + static_cast<size_t>(y) * at.Footprint.RowPitch, row);
        back->Unmap(0, nullptr);
        return out;
    }

    // Errors the debug layer has stored since the last call; the first few are printed.
    uint64_t Errors() {
        ComPtr<ID3D12InfoQueue> q;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
        uint64_t errors = 0;
        for (UINT64 i = 0, n = q->GetNumStoredMessages(); i < n; ++i) {
            SIZE_T size = 0;
            q->GetMessage(i, nullptr, &size);
            std::vector<char> buf(size);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
            if (FAILED(q->GetMessage(i, m, &size))) continue;
            if (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) continue;
            if (errors++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
        }
        q->ClearStoredMessages();
        return errors;
    }
};

struct Heap {
    ComPtr<ID3D12DescriptorHeap> heap;
    UINT step = 0;
    bool Make(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, bool shader) {
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type = type;
        d.NumDescriptors = count;
        d.Flags = shader ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        step = device->GetDescriptorHandleIncrementSize(type);
        return SUCCEEDED(device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&heap)));
    }
    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(int i) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(i) * step;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE At(int i) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(i) * step;
        return h;
    }
};

// --- Pixels ---------------------------------------------------------------------------------------------------------------------------------

inline uint16_t ToHalf(float v) {
    uint32_t x = 0;
    std::memcpy(&x, &v, 4);
    const uint32_t sign = (x >> 16) & 0x8000;
    const int exp = static_cast<int>((x >> 23) & 0xFF) - 127 + 15;
    if (exp <= 0) return static_cast<uint16_t>(sign);
    if (exp >= 31) return static_cast<uint16_t>(sign | 0x7C00);
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | ((x & 0x7FFFFF) >> 13));
}
inline float FromHalf(uint16_t h) {
    const uint32_t exp = (h >> 10) & 0x1F, man = h & 0x3FF;
    if (!exp) return 0.0f;
    const uint32_t x = (static_cast<uint32_t>(h & 0x8000) << 16) | ((exp + 112) << 23) | (man << 13);
    float v = 0;
    std::memcpy(&v, &x, 4);
    return v;
}

// One pixel in `f`, from and to red, green, blue as numbers.
inline void Put(DXGI_FORMAT f, uint8_t* p, const float c[3]) {
    auto code = [](float v, float most) { return static_cast<uint32_t>((v < 0 ? 0 : v > 1 ? 1 : v) * most + 0.5f); };
    if (f == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        const uint16_t h[4] = {ToHalf(c[0]), ToHalf(c[1]), ToHalf(c[2]), ToHalf(1.0f)};
        std::memcpy(p, h, 8);
    } else if (f == DXGI_FORMAT_R10G10B10A2_UNORM) {
        const uint32_t v = code(c[0], 1023) | code(c[1], 1023) << 10 | code(c[2], 1023) << 20 | 3u << 30;
        std::memcpy(p, &v, 4);
    } else {
        const bool bgr = f == DXGI_FORMAT_B8G8R8A8_UNORM;
        for (int k = 0; k < 3; ++k) p[bgr ? 2 - k : k] = static_cast<uint8_t>(code(c[k], 255));
        p[3] = 255;
    }
}
inline void Get(DXGI_FORMAT f, const uint8_t* p, float c[3]) {
    if (f == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        uint16_t h[3];
        std::memcpy(h, p, 6);
        for (int k = 0; k < 3; ++k) c[k] = FromHalf(h[k]);
    } else if (f == DXGI_FORMAT_R10G10B10A2_UNORM) {
        uint32_t v = 0;
        std::memcpy(&v, p, 4);
        for (int k = 0; k < 3; ++k) c[k] = static_cast<float>(v >> (10 * k) & 1023) / 1023.0f;
    } else {
        const bool bgr = f == DXGI_FORMAT_B8G8R8A8_UNORM;
        for (int k = 0; k < 3; ++k) c[k] = static_cast<float>(p[bgr ? 2 - k : k]) / 255.0f;
    }
}

// A picture of w x h from `colour(x, y, c)`.
template <class Colour>
std::vector<uint8_t> Paint(DXGI_FORMAT f, uint32_t w, uint32_t h, Colour&& colour) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * BytesOf(f));
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            float c[3] = {};
            colour(static_cast<int>(x), static_cast<int>(y), c);
            Put(f, &px[(static_cast<size_t>(y) * w + x) * BytesOf(f)], c);
        }
    return px;
}

}  // namespace bench
