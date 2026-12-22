// The magazines drawn into a finished eye image (reload/MagDraw.h). The way shaders are compiled follows
// upscale/SpatialPass.cpp; the rest is written for this.
#include "reload/MagDraw.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "common/Log.h"

namespace rv::reload {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kConstantBytes = 256;  // an item's, as a constant buffer view wants them
constexpr float kOutline = 0.032f;    // metres: half a degree at the hips
constexpr UINT kPatchRow = 256;       // a copied row, as a texture copy wants it
constexpr UINT kPatchBytes = 1024;    // kPatch rows, on a multiple of 512
static_assert(kPatch * kPatchRow <= kPatchBytes && kPatchBytes % 512 == 0);
constexpr UINT kTimesAt = kMostLights * kRing * kPatchBytes;
constexpr UINT kReadbackBytes = kTimesAt + 2 * sizeof(uint64_t);

std::mutex g_compileMutex;
bool g_compileTried = false;
ID3DBlob* g_vs = nullptr;  // kept for the process's life
ID3DBlob* g_ps = nullptr;

D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r, uint32_t before, uint32_t after,
                               UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = subresource;
    b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(before);
    b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(after);
    return b;
}

// The format a depth target is read with; UNKNOWN: it cannot be.
DXGI_FORMAT DepthView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

// One pixel of the picture, 0..1. False: a format not known here (the light then stays the default).
bool PixelOf(DXGI_FORMAT f, const uint8_t* p, V3* out) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            *out = V3{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
            return true;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            *out = V3{p[2] / 255.0f, p[1] / 255.0f, p[0] / 255.0f};
            return true;
        case DXGI_FORMAT_R10G10B10A2_UNORM: {
            uint32_t v;
            std::memcpy(&v, p, 4);
            *out = V3{static_cast<float>(v & 1023) / 1023.0f, static_cast<float>((v >> 10) & 1023) / 1023.0f,
                      static_cast<float>((v >> 20) & 1023) / 1023.0f};
            return true;
        }
        default: return false;
    }
}
bool PixelsKnown(DXGI_FORMAT f) {
    const uint8_t none[4] = {};
    V3 c;
    return PixelOf(f, none, &c);
}

HRESULT Buffer(ID3D12Device* device, D3D12_HEAP_TYPE heap, UINT64 bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heap;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return device->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_NONE, &d,
        heap == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

HRESULT Heap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible, ComPtr<ID3D12DescriptorHeap>* out) {
    D3D12_DESCRIPTOR_HEAP_DESC d{};
    d.Type = type;
    d.NumDescriptors = n;
    d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    return device->CreateDescriptorHeap(&d, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

struct Size {
    float w = 0, h = 0;
};

ItemConstants ConstantsOf(const DrawItem& it, const EyeImage& to, const Light& light, Size picture, Size depth) {
    ItemConstants k{};
    const V3 o = ToView(to.eye, it.at.pos);
    const V3 axes[3] = {DirToView(to.eye, it.at.x), DirToView(to.eye, it.at.y), DirToView(to.eye, it.at.z)};
    const float scale[3] = {it.scale.x, it.scale.y, it.scale.z};
    for (int c = 0; c < 3; ++c) {
        const float a[3] = {axes[c].x, axes[c].y, axes[c].z};
        for (int r = 0; r < 3; ++r) {
            k.toView[r][c] = a[r] * scale[c];
            k.normal[r][c] = a[r] / std::max(scale[c], 1e-4f);  // a stretched side leans the other way
        }
    }
    k.toView[0][3] = o.x;
    k.toView[1][3] = o.y;
    k.toView[2][3] = o.z;
    k.normal[0][3] = to.eye.p00;
    k.normal[1][3] = to.eye.p11;
    k.light[0] = light.colour.x;
    k.light[1] = light.colour.y;
    k.light[2] = light.colour.z;
    k.light[3] = it.solid;
    k.from[0] = light.from.x;
    k.from[1] = light.from.y;
    k.from[2] = light.from.z;
    k.from[3] = it.shines;
    k.depth[0] = to.lens.a;
    k.depth[1] = to.lens.b;
    k.depth[2] = to.depth ? 1.0f : 0.0f;
    k.depth[3] = std::max(to.hidden, it.hidden);
    k.pixel[0] = depth.w / picture.w;
    k.pixel[1] = depth.h / picture.h;
    k.pixel[2] = depth.w - 1;
    k.pixel[3] = depth.h - 1;
    k.glow[0] = static_cast<float>(it.layer);
    k.glow[1] = it.glow;
    k.glow[2] = it.stretch;
    return k;
}

}  // namespace

const Mesh& Painter::MeshOf(Shape s) {
    static const std::array<Mesh, kShapes> meshes = [] {
        std::array<Mesh, kShapes> m;
        for (int i = 0; i < kShapes; ++i) m[static_cast<size_t>(i)] = MakeMesh(static_cast<Shape>(i));
        return m;
    }();
    const int i = static_cast<int>(s);
    return meshes[static_cast<size_t>(i >= 0 && i < kShapes ? i : 0)];
}

bool Painter::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_vs && g_ps) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("reload: the magazine's shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)",
            GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kMagazineHlsl, sizeof(kMagazineHlsl) - 1, "rubiconvr_magazine.hlsl", nullptr, nullptr, entry,
                                   target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string text = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize())
                                        : std::string("no message");
        Log("reload: the magazine's %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), text.c_str());
        return false;
    };
    return one("VSMain", "vs_5_0", &g_vs) && one("PSMain", "ps_5_0", &g_ps);
}

bool Painter::DepthUsable(const D3D12_RESOURCE_DESC& d, const char** why) {
    *why = "";
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.DepthOrArraySize != 1) *why = "it is no plain 2D texture";
    else if (d.SampleDesc.Count != 1) *why = "it is multisampled";
    else if (d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) *why = "the game made it unreadable for shaders";
    else if (DepthView(d.Format) == DXGI_FORMAT_UNKNOWN) *why = "its format cannot be read by a shader";
    return !**why;
}

void Painter::Release() {
    made_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    srvs_.Reset();
    dsv_.Reset();
    rtvs_.Reset();
    vertices_.Reset();
    constants_.Reset();
    depth_.Reset();
    pso_.Reset();
    depthOnly_.Reset();
    outline_.Reset();
    glow_.Reset();
    root_.Reset();
    device_.Reset();
    constantsMapped_ = nullptr;
    lastValue_ = takenDraw_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool Painter::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
    Release();
    if (!device || !width || !height || !Compile()) return false;
    format_ = format;
    width_ = width;
    height_ = height;
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("reload: the magazine cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool Painter::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    // What a draw binds: its constants, and the scene's depth.
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 2;
    rd.pParameters = params;
    rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())))
        return false;
    if (!ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MagVertex, p), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MagVertex, n), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MagVertex, c), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"METAL", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(MagVertex, metal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
    pd.PS = {g_ps->GetBufferPointer(), g_ps->GetBufferSize()};
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    blend.DestBlendAlpha = D3D12_BLEND_ONE;
    blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    // The picture's own alpha stays as the game left it.
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    pd.SampleMask = 0xFFFFFFFFu;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    pd.RasterizerState.FrontCounterClockwise = FALSE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    pd.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = format_;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.SampleDesc.Count = 1;
    if (!ok("the pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(pso_.GetAddressOf())))) return false;
    // The outline: the larger shape after the shape itself, all at one depth behind it, so each of its pixels once.
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
    if (!ok("the outline's pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(outline_.GetAddressOf())))) return false;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    // The glow is behind nothing of its own and hides nothing.
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    if (!ok("the glow's pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(glow_.GetAddressOf())))) return false;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    // Only its depth: a magazine seen through is drawn twice, or its pieces would show through each other.
    pd.PS = {};
    blend.BlendEnable = FALSE;
    blend.RenderTargetWriteMask = 0;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    if (!ok("the depth pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(depthOnly_.GetAddressOf())))) return false;

    // Our own depth, for the magazine's pieces among themselves.
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = width_;
    td.Height = height_;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = DXGI_FORMAT_D32_FLOAT;
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = DXGI_FORMAT_D32_FLOAT;
    if (!ok("the depth buffer", device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                                IID_PPV_ARGS(depth_.GetAddressOf()))) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false, &dsv_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots, false, &rtvs_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots, true, &srvs_)))
        return false;
    device->CreateDepthStencilView(depth_.Get(), nullptr, dsv_->GetCPUDescriptorHandleForHeapStart());
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // The meshes, a few thousand corners: read from the CPU's memory, no copy.
    std::vector<MagVertex> all;
    for (int i = 0; i < 2 * kShapes; ++i) {
        const Shape s = static_cast<Shape>(i % kShapes);
        first_[i] = static_cast<UINT>(all.size());
        if (i >= kShapes && (s == Shape::Spark || s == Shape::Halo)) continue;  // these have none
        const Mesh larger = i < kShapes ? Mesh{} : MakeMesh(s, kOutline);
        const Mesh& m = i < kShapes ? MeshOf(s) : larger;
        count_[i] = static_cast<UINT>(m.v.size());
        all.insert(all.end(), m.v.begin(), m.v.end());
    }
    const UINT bytes = static_cast<UINT>(all.size() * sizeof(MagVertex));
    const D3D12_RANGE none{0, 0};
    void* p = nullptr;
    if (!ok("the mesh's buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, bytes, &vertices_)) ||
        !ok("the mesh's buffer", vertices_->Map(0, &none, &p)))
        return false;
    std::memcpy(p, all.data(), bytes);
    vertices_->Unmap(0, nullptr);
    vbv_ = {vertices_->GetGPUVirtualAddress(), bytes, sizeof(MagVertex)};
    void* k = nullptr;
    if (!ok("the constants' buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kConstantBytes} * kMostItems * kSlots, &constants_)) ||
        !ok("the constants' buffer", constants_->Map(0, &none, &k)))
        return false;
    constantsMapped_ = static_cast<uint8_t*>(k);

    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) ||
        !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    for (Slot& s : slots_) {
        void* mapped = nullptr;
        if (!ok("a command allocator",
                device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr,
                                                            IID_PPV_ARGS(s.list.GetAddressOf()))) ||
            !ok("a command list", s.list->Close()) ||
            !ok("the readback buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, kReadbackBytes, &s.readback)) ||
            !ok("the readback buffer", s.readback->Map(0, nullptr, &mapped)))
            return false;
        s.mapped = static_cast<const uint8_t*>(mapped);
    }
    return true;
}

// The one unused for longest.
int Painter::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool Painter::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool Painter::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

// The picture around each light's first thing, before anything of ours is in it.
void Painter::CopyPatches(Slot& s, const EyeImage& to, const DrawItem* items, int count, int lightCount, uint32_t* state) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    s.lights = std::min(lightCount, kMostLights);
    for (int l = 0; l < s.lights; ++l) {
        s.have[static_cast<size_t>(l)] = {};
        const DrawItem* it = nullptr;
        for (int i = 0; i < count && !it; ++i)
            if (items[i].light == l && items[i].shines <= 0 && items[i].layer == Layer::Itself) it = &items[i];
        if (!it) continue;
        const Mesh& m = MeshOf(it->shape);
        const V3 c = m.Centre();
        const V3 centre = PointOf(it->at, {c.x * it->scale.x, c.y * it->scale.y, c.z * it->scale.z});
        const float radius = m.Radius() * std::max({it->scale.x, it->scale.y, it->scale.z});
        OnScreen on;
        if (!Project(to.eye, centre, radius, static_cast<float>(width_), static_cast<float>(height_), &on)) continue;
        for (int k = 0; k < kRing; ++k) {
            uint32_t x = 0, y = 0;
            if (!PatchAt(on, k, width_, height_, &x, &y)) continue;
            if (*state != D3D12_RESOURCE_STATE_COPY_SOURCE) {
                const D3D12_RESOURCE_BARRIER b = Barrier(to.image, *state, D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->ResourceBarrier(1, &b);
                *state = D3D12_RESOURCE_STATE_COPY_SOURCE;
            }
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = s.readback.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Offset = static_cast<UINT64>(l * kRing + k) * kPatchBytes;
            dst.PlacedFootprint.Footprint = {format_, kPatch, kPatch, 1, kPatchRow};
            src.pResource = to.image;
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            const D3D12_BOX box{x, y, 0, x + kPatch, y + kPatch, 1};
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            s.have[static_cast<size_t>(l)][static_cast<size_t>(k)] = true;
        }
    }
}

void Painter::Record(Slot& s, int index, const EyeImage& to, const DrawItem* items, int count, const Light* lights,
                     int lightCount) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const Size picture{static_cast<float>(width_), static_cast<float>(height_)};
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);
    uint32_t state = D3D12_RESOURCE_STATE_PRESENT;
    s.lights = 0;
    if (to.readLight && PixelsKnown(format_)) CopyPatches(s, to, items, count, lightCount, &state);

    // The picture becomes the target; the scene's depth becomes readable, unless it is already.
    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    D3D12_RESOURCE_BARRIER bars[2];
    UINT n = 0;
    bars[n++] = Barrier(to.image, state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (turnDepth) bars[n++] = Barrier(to.depth, to.depthState, kReadable, 0);  // its depth, not its stencil
    list->ResourceBarrier(n, bars);

    // Made anew each time: the game may have made another picture at the same address since.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
    device_->CreateRenderTargetView(to.image, nullptr, rtv);
    D3D12_CPU_DESCRIPTOR_HANDLE srv = srvs_->GetCPUDescriptorHandleForHeapStart();
    srv.ptr += static_cast<SIZE_T>(index) * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(index) * srvStep_;
    D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    vd.Texture2D.MipLevels = 1;
    vd.Format = DXGI_FORMAT_R32_FLOAT;
    Size depth = picture;
    if (to.depth) {
        const D3D12_RESOURCE_DESC dd = to.depth->GetDesc();
        vd.Format = DepthView(dd.Format);
        depth = {static_cast<float>(dd.Width), static_cast<float>(dd.Height)};
    }
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read

    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_->GetCPUDescriptorHandleForHeapStart();
    list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, picture.w, picture.h, 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootDescriptorTable(1, srvGpu);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->IASetVertexBuffers(0, 1, &vbv_);
    const UINT64 base = static_cast<UINT64>(index) * kMostItems * kConstantBytes;
    const Light plain;
    ID3D12PipelineState* now = nullptr;
    auto draw = [&](ID3D12PipelineState* pso, int mesh) {
        if (pso != now) list->SetPipelineState(pso);
        now = pso;
        list->DrawInstanced(count_[mesh], 1, first_[mesh], 0);
    };
    for (int i = 0; i < count; ++i) {
        const DrawItem& it = items[i];
        const bool outline = it.layer == Layer::Outline;
        const int shape = static_cast<int>(it.shape) + (outline ? kShapes : 0);
        if (!it.at.ok || static_cast<int>(it.shape) >= kShapes || !count_[shape]) continue;
        const Light& light = lightCount <= 0 ? plain : lights[it.light >= 0 && it.light < lightCount ? it.light : 0];
        const ItemConstants k = ConstantsOf(it, to, light, picture, depth);
        const UINT64 at = base + static_cast<UINT64>(i) * kConstantBytes;
        std::memcpy(constantsMapped_ + at, &k, sizeof(k));
        list->SetGraphicsRootConstantBufferView(0, constants_->GetGPUVirtualAddress() + at);
        if (it.layer == Layer::Glow || it.layer == Layer::Hole) {
            draw(it.layer == Layer::Glow ? glow_.Get() : depthOnly_.Get(), shape);
            continue;
        }
        if (it.shines <= 0 && !outline && (it.solid < 1 || std::max(to.hidden, it.hidden) > 0)) draw(depthOnly_.Get(), shape);
        draw(outline ? outline_.Get() : pso_.Get(), shape);
    }

    n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (turnDepth) bars[n++] = Barrier(to.depth, kReadable, to.depthState, 0);
    list->ResourceBarrier(n, bars);
    if (to.timed) {
        list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, s.readback.Get(), kTimesAt);
    }
}

bool Painter::Draw(ID3D12CommandQueue* queue, const EyeImage& to, const DrawItem* items, int count, const Light* lights,
                   int lightCount) {
    why_ = "";
    if (!made_ || !queue || !to.image || !items || count <= 0) {
        why_ = "there is nothing to draw, or nothing to draw it with";
        return false;
    }
    count = std::min(count, kMostItems);
    const int index = FreeSlot();
    if (index < 0) {
        why_ = "the GPU is still busy with the earlier ones";
        return false;
    }
    Slot& s = slots_[index];
    s.patches = s.timed = false;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) {
        why_ = "the command list was not reset";
        return false;
    }
    Record(s, index, to, items, count, lights, lightCount);
    if (FAILED(s.list->Close())) {
        why_ = "the command list did not close";
        return false;
    }
    if (!frequency_) queue->GetTimestampFrequency(&frequency_);
    ID3D12CommandList* lists[] = {s.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    s.value = ++lastValue_;
    queue->Signal(fence_.Get(), s.value);
    s.draw = ++drawn_;
    s.patches = s.lights > 0;
    s.timed = to.timed;
    return true;
}

bool Painter::TakePatches(Patches* out) {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    const Slot* newest = nullptr;
    for (Slot& s : slots_) {
        if (!s.value || s.value > done) continue;
        if (s.timed) {
            uint64_t t[2];
            std::memcpy(t, s.mapped + kTimesAt, sizeof(t));
            s.timed = false;
            if (frequency_ && t[1] >= t[0]) {
                const double ms = static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(frequency_);
                gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.95 + ms * 0.05 : ms;
            }
        }
        if (s.patches && s.draw > takenDraw_ && (!newest || s.draw > newest->draw)) newest = &s;
    }
    if (!newest) return false;
    takenDraw_ = newest->draw;
    *out = Patches{};
    out->lights = newest->lights;
    for (int l = 0; l < newest->lights; ++l) {
        for (int k = 0; k < kRing; ++k) {
            const size_t li = static_cast<size_t>(l), ki = static_cast<size_t>(k);
            if (!newest->have[li][ki]) continue;
            const uint8_t* at = newest->mapped + static_cast<size_t>(l * kRing + k) * kPatchBytes;
            V3 sum;
            for (int y = 0; y < kPatch; ++y) {
                for (int x = 0; x < kPatch; ++x) {
                    V3 c;
                    PixelOf(format_, at + y * static_cast<int>(kPatchRow) + x * 4, &c);
                    sum = sum + c;
                }
            }
            out->have[li][ki] = true;
            out->rgb[li][ki] = sum * (1.0f / static_cast<float>(kPatch * kPatch));
        }
    }
    return true;
}

}  // namespace rv::reload
