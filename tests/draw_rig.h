#pragma once
// Direct3D 12 on the software device for a self-test: a picture and its depth in, what was drawn onto it out, and PNGs.
// The same as in blade_draw_selftest.cpp, which can use this too.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "nstereo/PngWrite.h"
#include "reload/MagMotion.h"

namespace rig {

using Microsoft::WRL::ComPtr;
using rv::camwrite::Dot;
using rv::camwrite::V3;
using rv::reload::DepthLens;
using rv::reload::Eye;
namespace reload = rv::reload;

constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

struct Gpu {
    UINT w = 960, h = 900;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> image, depth, back, up, upDepth;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print{}, depthPrint{};
    uint64_t value = 0;
};

inline bool Debug() {
    ComPtr<ID3D12Debug> d;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) return false;
    d->EnableDebugLayer();
    return true;
}
inline int Errors(ID3D12Device* device) {
    ComPtr<ID3D12InfoQueue> q;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    int errors = 0;
    for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) continue;
        if (errors++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
    }
    return errors;
}

inline bool Texture(Gpu& g, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = g.w;
    d.Height = g.h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, clear, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}
inline bool Bytes(Gpu& g, D3D12_HEAP_TYPE type, UINT64 bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = bytes;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bd, type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                       IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}

inline bool Open(Gpu& g, bool warp) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    if (warp && FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) return false;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device)))) return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) ||
        FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator))) ||
        FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list))) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))))
        return false;
    g.list->Close();
    D3D12_CLEAR_VALUE zero{};
    zero.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    // The depth as the game has it: typeless, 32 bits of depth and a stencil.
    if (!Texture(g, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, nullptr, &g.image) ||
        !Texture(g, DXGI_FORMAT_R32G8X24_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &zero, &g.depth))
        return false;
    const D3D12_RESOURCE_DESC id = g.image->GetDesc(), dd = g.depth->GetDesc();
    UINT64 total = 0, depthTotal = 0;
    g.device->GetCopyableFootprints(&id, 0, 1, 0, &g.print, nullptr, nullptr, &total);
    g.device->GetCopyableFootprints(&dd, 0, 1, 0, &g.depthPrint, nullptr, nullptr, &depthTotal);
    return Bytes(g, D3D12_HEAP_TYPE_READBACK, total, &g.back) && Bytes(g, D3D12_HEAP_TYPE_UPLOAD, total, &g.up) && Bytes(g, D3D12_HEAP_TYPE_UPLOAD, depthTotal, &g.upDepth);
}

inline void Run(Gpu& g) {
    g.list->Close();
    ID3D12CommandList* lists[] = {g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence.Get(), ++g.value);
    HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.fence->SetEventOnCompletion(g.value, e);
    WaitForSingleObject(e, 60000);
    CloseHandle(e);
}
inline void Begin(Gpu& g) {
    g.allocator->Reset();
    g.list->Reset(g.allocator.Get(), nullptr);
}
inline void Turn(Gpu& g, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, UINT sub = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, sub, from, to};
    g.list->ResourceBarrier(1, &b);
}
inline D3D12_TEXTURE_COPY_LOCATION At(ID3D12Resource* r, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* print) {
    D3D12_TEXTURE_COPY_LOCATION l{};
    l.pResource = r;
    l.Type = print ? D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT : D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    if (print) l.PlacedFootprint = *print;
    return l;
}

// A picture, and how far each of its pixels is.
struct Scene {
    std::vector<uint8_t> rgba;
    std::vector<float> metres;  // along the camera's forward axis
};
using Paint = std::function<void(V3 ray, V3 from, float rgb[3], float* metres)>;  // display values; the ray's z is 1 in the eye's axes

inline Scene Make(const Gpu& g, const Eye& eye, const Paint& paint) {
    Scene s;
    s.rgba.resize(static_cast<size_t>(g.w) * g.h * 4);
    s.metres.resize(static_cast<size_t>(g.w) * g.h);
    for (UINT y = 0; y < g.h; ++y) {
        for (UINT x = 0; x < g.w; ++x) {
            const float nx = ((static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) * 2 - 1) / eye.p00, ny = (1 - (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) * 2) / eye.p11;
            const V3 ray = eye.right * nx + eye.up * ny + eye.forward;
            float rgb[3] = {}, z = 9000;
            paint(ray, eye.pos, rgb, &z);
            const size_t i = static_cast<size_t>(y) * g.w + x;
            for (size_t k = 0; k < 3; ++k) s.rgba[i * 4 + k] = static_cast<uint8_t>(std::clamp(rgb[k], 0.0f, 1.0f) * 255 + 0.5f);
            s.rgba[i * 4 + 3] = 77;
            s.metres[i] = z;
        }
    }
    return s;
}
inline Scene Flat(const Gpu& g, float r, float gr, float b, float metres = 9000) {
    Scene s;
    s.rgba.resize(static_cast<size_t>(g.w) * g.h * 4);
    s.metres.assign(static_cast<size_t>(g.w) * g.h, metres);
    for (size_t i = 0; i < s.metres.size(); ++i) {
        s.rgba[i * 4] = static_cast<uint8_t>(r * 255 + 0.5f);
        s.rgba[i * 4 + 1] = static_cast<uint8_t>(gr * 255 + 0.5f);
        s.rgba[i * 4 + 2] = static_cast<uint8_t>(b * 255 + 0.5f);
        s.rgba[i * 4 + 3] = 77;
    }
    return s;
}

const DepthLens kLens = reload::LensFrom(-0.00001f, 0.1f);  // near 0.1 m, far 10 km

// Into the textures, which end as at a Present.
inline void Show(Gpu& g, const Scene& s) {
    uint8_t* p = nullptr;
    const D3D12_RANGE none{0, 0};
    g.up->Map(0, &none, reinterpret_cast<void**>(&p));
    for (UINT y = 0; y < g.h; ++y) std::memcpy(p + g.print.Offset + static_cast<size_t>(y) * g.print.Footprint.RowPitch, s.rgba.data() + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
    g.up->Unmap(0, nullptr);
    g.upDepth->Map(0, &none, reinterpret_cast<void**>(&p));
    std::vector<float> row(g.w);
    for (UINT y = 0; y < g.h; ++y) {
        for (UINT x = 0; x < g.w; ++x) row[x] = reload::DepthOf(kLens, s.metres[static_cast<size_t>(y) * g.w + x]);
        std::memcpy(p + g.depthPrint.Offset + static_cast<size_t>(y) * g.depthPrint.Footprint.RowPitch, row.data(), static_cast<size_t>(g.w) * 4);
    }
    g.upDepth->Unmap(0, nullptr);
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_DEST, 0);
    const D3D12_TEXTURE_COPY_LOCATION a = At(g.image.Get(), nullptr), b = At(g.up.Get(), &g.print), c = At(g.depth.Get(), nullptr), d = At(g.upDepth.Get(), &g.depthPrint);
    g.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    g.list->CopyTextureRegion(&c, 0, 0, 0, &d, nullptr);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_DEPTH_WRITE, 0);
    Run(g);
}

inline std::vector<uint8_t> Read(Gpu& g) {
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const D3D12_TEXTURE_COPY_LOCATION to = At(g.back.Get(), &g.print), from = At(g.image.Get(), nullptr);
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    Run(g);
    std::vector<uint8_t> out(static_cast<size_t>(g.w) * g.h * 4);
    uint8_t* p = nullptr;
    g.back->Map(0, nullptr, reinterpret_cast<void**>(&p));
    for (UINT y = 0; y < g.h; ++y) std::memcpy(out.data() + static_cast<size_t>(y) * g.w * 4, p + g.print.Offset + static_cast<size_t>(y) * g.print.Footprint.RowPitch, static_cast<size_t>(g.w) * 4);
    g.back->Unmap(0, nullptr);
    return out;
}

struct Px {
    double x = 0, y = 0;
};
// The maths of the test's own: where a point in the world is in an eye's picture.
inline Px Where(const Gpu& g, const Eye& e, V3 p) {
    const V3 d = p - e.pos;
    const double z = Dot(d, e.forward);
    return {(Dot(d, e.right) * e.p00 / z * 0.5 + 0.5) * g.w, (0.5 - Dot(d, e.up) * e.p11 / z * 0.5) * g.h};
}
inline int Red(const Gpu& g, const std::vector<uint8_t>& p, double x, double y) {
    const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
    if (xi < 0 || yi < 0 || xi >= static_cast<int>(g.w) || yi >= static_cast<int>(g.h)) return -1;
    return p[(static_cast<size_t>(yi) * g.w + static_cast<size_t>(xi)) * 4];
}

inline void Write(const std::string& path, UINT w, UINT h, std::vector<uint8_t> rgba) {
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    const std::string png = rv::nstereo::EncodePng(w, h, [&](uint32_t y) { return rgba.data() + static_cast<size_t>(y) * w * 4; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) {
        std::printf("      could not write %s\n", path.c_str());
        return;
    }
    std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    std::printf("      wrote %s\n", path.c_str());
}
// Pictures beside each other.
inline void WriteRow(const std::string& path, const Gpu& g, const std::vector<std::vector<uint8_t>>& all) {
    const UINT n = static_cast<UINT>(all.size()), w = g.w * n;
    std::vector<uint8_t> out(static_cast<size_t>(w) * g.h * 4);
    for (UINT i = 0; i < n; ++i)
        for (UINT y = 0; y < g.h; ++y) std::memcpy(out.data() + (static_cast<size_t>(y) * w + i * g.w) * 4, all[i].data() + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
    Write(path, w, g.h, out);
}

}  // namespace rig
