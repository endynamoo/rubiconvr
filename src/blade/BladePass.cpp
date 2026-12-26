// The energy blade drawn into a finished eye image (blade/BladePass.h). The way of it is reload/MagDraw.cpp's.
#include "blade/BladePass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

#include "blade/BladeShaders.h"
#include "common/Log.h"

namespace rv::blade {
namespace {

using Microsoft::WRL::ComPtr;

// A slot's part of the upload buffer: each arm's numbers, then each arm's trail.
constexpr UINT kConstantBytes = 512;
constexpr UINT kTrailBytes = kTrailVertices * sizeof(TrailVertex);
constexpr UINT kSlotBytes = (kArms * (kConstantBytes + kTrailBytes) + 255u) & ~255u;
static_assert(sizeof(BeamConstants) <= kConstantBytes);

std::mutex g_compileMutex;
bool g_compileTried = false;
struct Shaders {
    ID3DBlob *beamVs = nullptr, *beamPs = nullptr, *trailVs = nullptr, *trailPs = nullptr;  // kept for the process's life
    bool All() const { return beamVs && beamPs && trailVs && trailPs; }
} g_shaders;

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

// The format a depth target is read with (reload/MagDraw.cpp has the same table; Painter::DepthUsable refuses the others).
DXGI_FORMAT DepthView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

// The view that blends in linear light. A swap chain's back buffer may be written through its sRGB view (Microsoft's
// "Converting data for the color space"); the game's is R8G8B8A8_UNORM. Others are blended as they are.
DXGI_FORMAT SrgbView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        default: return DXGI_FORMAT_UNKNOWN;
    }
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

}  // namespace

bool Pass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_shaders.All()) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("blade: its shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kBladeHlsl, sizeof(kBladeHlsl) - 1, "rubiconvr_blade.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string text = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize())
                                        : std::string("no message");
        Log("blade: its %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), text.c_str());
        return false;
    };
    return one("BeamVS", "vs_5_0", &g_shaders.beamVs) && one("BeamPS", "ps_5_0", &g_shaders.beamPs) &&
           one("TrailVS", "vs_5_0", &g_shaders.trailVs) && one("TrailPS", "ps_5_0", &g_shaders.trailPs);
}

void Pass::Release() {
    made_ = linear_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    srvs_.Reset();
    rtvs_.Reset();
    readback_.Reset();
    indices_.Reset();
    upload_.Reset();
    trail_.Reset();
    beam_.Reset();
    root_.Reset();
    device_.Reset();
    mapped_ = nullptr;
    readMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool Pass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
    Release();
    if (!device || !width || !height || !Compile()) return false;
    format_ = format;
    view_ = SrgbView(format);
    linear_ = view_ != DXGI_FORMAT_UNKNOWN;
    if (!linear_) view_ = format;
    width_ = width;
    height_ = height;
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("blade: it cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool Pass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    // What a draw binds: its numbers, and the scene's depth.
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;  // the beam's corners look which part of it is seen
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 2;
    rd.pParameters = params;
    D3D12_STATIC_SAMPLER_DESC nearest{};
    nearest.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    nearest.AddressU = nearest.AddressV = nearest.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    nearest.MaxLOD = D3D12_FLOAT32_MAX;
    nearest.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rd.NumStaticSamplers = 1;
    rd.pStaticSamplers = &nearest;
    rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature",
            device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = {g_shaders.beamVs->GetBufferPointer(), g_shaders.beamVs->GetBufferSize()};
    pd.PS = {g_shaders.beamPs->GetBufferPointer(), g_shaders.beamPs->GetBufferSize()};
    // 1 - (1 - picture) * (1 - ours): never darker, never cut off.
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_ONE;
    blend.DestBlend = D3D12_BLEND_INV_SRC_COLOR;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    blend.DestBlendAlpha = D3D12_BLEND_ONE;
    blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    // The picture's own alpha stays as the game left it.
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    pd.SampleMask = 0xFFFFFFFFu;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;  // the stick's faces point inward: its far sides, also from inside it
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = view_;
    pd.SampleDesc.Count = 1;
    if (!ok("the beam's pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(beam_.GetAddressOf())))) return false;
    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(TrailVertex, p), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"GLOW", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(TrailVertex, glow), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"ALONG", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(TrailVertex, along), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"AGE", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(TrailVertex, age), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    pd.VS = {g_shaders.trailVs->GetBufferPointer(), g_shaders.trailVs->GetBufferSize()};
    pd.PS = {g_shaders.trailPs->GetBufferPointer(), g_shaders.trailPs->GetBufferSize()};
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
    if (!ok("the trail's pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(trail_.GetAddressOf())))) return false;

    if (!ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots, false, &rtvs_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots, true, &srvs_)))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    const D3D12_RANGE none{0, 0};
    void* p = nullptr;
    constexpr UINT indexBytes = kTrailIndices * sizeof(uint16_t);
    if (!ok("the trail's indices", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, indexBytes, &indices_)) ||
        !ok("the trail's indices", indices_->Map(0, &none, &p)))
        return false;
    TrailIndices(static_cast<uint16_t*>(p));
    indices_->Unmap(0, nullptr);
    ibv_ = {indices_->GetGPUVirtualAddress(), indexBytes, DXGI_FORMAT_R16_UINT};
    void* m = nullptr;
    if (!ok("the upload buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kSlotBytes} * kSlots, &upload_)) ||
        !ok("the upload buffer", upload_->Map(0, &none, &m)))
        return false;
    mapped_ = static_cast<uint8_t*>(m);

    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    void* back = nullptr;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) ||
        !ok("the readback buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, 2 * kSlots * sizeof(uint64_t), &readback_)) ||
        !ok("the readback buffer", readback_->Map(0, nullptr, &back)) ||
        !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    readMapped_ = static_cast<const uint8_t*>(back);
    for (Slot& s : slots_) {
        if (!ok("a command allocator",
                device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr,
                                                            IID_PPV_ARGS(s.list.GetAddressOf()))) ||
            !ok("a command list", s.list->Close()))
            return false;
    }
    return true;
}

// The one unused for longest.
int Pass::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool Pass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool Pass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

double Pass::GpuMs() {
    if (!made_) return 0;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return gpuMs_;
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (!s.timed || !s.value || s.value > done) continue;
        s.timed = false;
        uint64_t t[2];
        std::memcpy(t, readMapped_ + static_cast<size_t>(i) * sizeof(t), sizeof(t));
        if (!frequency_ || t[1] < t[0]) continue;
        const double ms = static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(frequency_);
        gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.95 + ms * 0.05 : ms;
    }
    return gpuMs_;
}

void Pass::Record(Slot& s, int index, const EyePicture& to, const BeamShot* shots, const Look& look, const Block* blocks, int blockCount) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);

    // The picture becomes the target; the scene's depth becomes readable, unless it is already.
    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    D3D12_RESOURCE_BARRIER bars[2];
    UINT n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (turnDepth) bars[n++] = Barrier(to.depth, to.depthState, kReadable, 0);  // its depth, not its stencil
    list->ResourceBarrier(n, bars);

    // Made anew each time: the game may have made another picture at the same address since.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
    D3D12_RENDER_TARGET_VIEW_DESC wd{};
    wd.Format = view_;
    wd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(to.image, &wd, rtv);
    D3D12_CPU_DESCRIPTOR_HANDLE srv = srvs_->GetCPUDescriptorHandleForHeapStart();
    srv.ptr += static_cast<SIZE_T>(index) * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(index) * srvStep_;
    D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    vd.Texture2D.MipLevels = 1;
    vd.Format = DXGI_FORMAT_R32_FLOAT;
    const Size picture{static_cast<float>(width_), static_cast<float>(height_)};
    Size depth = picture;
    if (to.depth) {
        const D3D12_RESOURCE_DESC dd = to.depth->GetDesc();
        vd.Format = DepthView(dd.Format);
        depth = {static_cast<float>(dd.Width), static_cast<float>(dd.Height)};
    }
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read

    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, picture.w, picture.h, 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootDescriptorTable(1, srvGpu);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    const UINT64 base = static_cast<UINT64>(index) * kSlotBytes, gpu = upload_->GetGPUVirtualAddress();
    for (int arm = 0; arm < kArms; ++arm) {
        BeamConstants k{};
        const Seen seen = MakeBeam(shots[arm], look, to.eye, to.depth ? nullptr : blocks, to.depth ? 0 : blockCount, &k);
        if (seen == Seen::Nothing) continue;
        PutPicture(&k, to.eye, to.lens, to.depth != nullptr, picture, depth, linear_);
        const UINT64 at = base + static_cast<UINT64>(arm) * kConstantBytes;
        std::memcpy(mapped_ + at, &k, sizeof(k));
        list->SetGraphicsRootConstantBufferView(0, gpu + at);
        const UINT64 ribbon = base + kArms * kConstantBytes + static_cast<UINT64>(arm) * kTrailBytes;
        const int columns = MakeTrail(shots[arm], to.eye, reinterpret_cast<TrailVertex*>(mapped_ + ribbon));
        if (columns > 1) {
            const D3D12_VERTEX_BUFFER_VIEW vbv{gpu + ribbon, kTrailBytes, sizeof(TrailVertex)};
            list->IASetVertexBuffers(0, 1, &vbv);
            list->IASetIndexBuffer(&ibv_);
            list->SetPipelineState(trail_.Get());
            list->DrawIndexedInstanced(static_cast<UINT>((columns - 1) * kTrailAcross * 6), 1, 0, 0, 0);
        }
        if (seen != Seen::All) continue;
        list->SetPipelineState(beam_.Get());
        list->DrawInstanced(kBeamVertices, 1, 0, 0);
    }

    n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (turnDepth) bars[n++] = Barrier(to.depth, kReadable, to.depthState, 0);
    list->ResourceBarrier(n, bars);
    if (to.timed) {
        list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, readback_.Get(), query * sizeof(uint64_t));
    }
}

bool Pass::Draw(ID3D12CommandQueue* queue, const EyePicture& to, const BeamShot* shots, const Look& look, const Block* blocks,
                int blockCount) {
    why_ = "";
    if (!made_ || !queue || !to.image || !shots) {
        why_ = "there is nothing to draw it with";
        return false;
    }
    const int index = FreeSlot();
    if (index < 0) {
        why_ = "the GPU is still busy with the earlier ones";
        return false;
    }
    Slot& s = slots_[index];
    s.timed = false;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) {
        why_ = "the command list was not reset";
        return false;
    }
    Record(s, index, to, shots, look, blocks, blockCount);
    if (FAILED(s.list->Close())) {
        why_ = "the command list did not close";
        return false;
    }
    if (!frequency_) queue->GetTimestampFrequency(&frequency_);
    ID3D12CommandList* lists[] = {s.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    s.value = ++lastValue_;
    queue->Signal(fence_.Get(), s.value);
    s.timed = to.timed;
    return true;
}

}  // namespace rv::blade
