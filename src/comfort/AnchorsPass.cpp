// Comfort, the anchors drawn into a finished eye image (comfort/AnchorsPass.h). The way of it is slash/SlashPass.cpp's.
#include "comfort/AnchorsPass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "comfort/AnchorsShaders.h"
#include "common/Log.h"

namespace rv::comfort::anchors {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kNumbersBytes = (sizeof(EyeNumbers) + 255u) & ~255u;
// A slot's part of the readback buffer: the patches, then its two times.
constexpr UINT kPatchRow = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, kPatchBytes = kPatchRow * kPatchSide;
constexpr UINT kTimesAt = kPatchBytes * kPatches, kReadBytes = kTimesAt + 512;
static_assert(kPatchBytes % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0 && kReadBytes % 512 == 0);

std::mutex g_compileMutex;
bool g_compileTried = false;
struct Shaders {
    ID3DBlob *frameVs = nullptr, *framePs = nullptr, *markVs = nullptr, *markPs = nullptr, *visorVs = nullptr, *visorPs = nullptr, *darkVs = nullptr, *darkPs = nullptr;  // kept for the process's life
    bool All() const { return frameVs && framePs && markVs && markPs && visorVs && visorPs && darkVs && darkPs; }
} g_shaders;

D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r, uint32_t before, uint32_t after, UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = subresource;
    b.Transition.StateBefore = static_cast<D3D12_RESOURCE_STATES>(before);
    b.Transition.StateAfter = static_cast<D3D12_RESOURCE_STATES>(after);
    return b;
}

// The format a depth target is read with (as slash/SlashPass.cpp; reload::Painter::DepthUsable refuses the others).
DXGI_FORMAT DepthView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

// The view that blends in linear light (as slash/SlashPass.cpp).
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

// One pixel of the picture, 0..1 as the display has it. False: a format not known here (the light then stays the default).
bool PixelOf(DXGI_FORMAT f, const uint8_t* p, float out[3]) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(p[i]) / 255.0f;
            return true;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(p[2 - i]) / 255.0f;
            return true;
        case DXGI_FORMAT_R10G10B10A2_UNORM: {
            uint32_t v;
            std::memcpy(&v, p, 4);
            for (int i = 0; i < 3; ++i) out[i] = static_cast<float>((v >> (10 * i)) & 1023) / 1023.0f;
            return true;
        }
        default: return false;
    }
}
bool PixelsKnown(DXGI_FORMAT f) {
    const uint8_t none[4] = {};
    float c[3];
    return PixelOf(f, none, c);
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
    const D3D12_RESOURCE_STATES state = heap == D3D12_HEAP_TYPE_READBACK  ? D3D12_RESOURCE_STATE_COPY_DEST
                                        : heap == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_STATE_COMMON
                                                                          : D3D12_RESOURCE_STATE_GENERIC_READ;
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

HRESULT Heap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible, ComPtr<ID3D12DescriptorHeap>* out) {
    D3D12_DESCRIPTOR_HEAP_DESC d{};
    d.Type = type;
    d.NumDescriptors = n;
    d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    return device->CreateDescriptorHeap(&d, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

}  // namespace

bool AnchorsPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_shaders.All()) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("comfort: anchors: the shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kAnchorsHlsl, sizeof(kAnchorsHlsl) - 1, "rubiconvr_comfort_anchors.hlsl", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out,
                                   errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string said = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message");
        Log("comfort: anchors: %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), said.c_str());
        return false;
    };
    return one("FrameVS", "vs_5_0", &g_shaders.frameVs) && one("FramePS", "ps_5_0", &g_shaders.framePs) && one("MarkVS", "vs_5_0", &g_shaders.markVs) &&
           one("MarkPS", "ps_5_0", &g_shaders.markPs) && one("VisorVS", "vs_5_0", &g_shaders.visorVs) && one("VisorPS", "ps_5_0", &g_shaders.visorPs) && one("DarkVS", "vs_5_0", &g_shaders.darkVs) &&
           one("DarkPS", "ps_5_0", &g_shaders.darkPs);
}

void AnchorsPass::Release() {
    made_ = linear_ = filled_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    srvs_.Reset();
    rtvs_.Reset();
    readback_.Reset();
    shapesUp_.Reset();
    shapes_.Reset();
    wear_.Reset();
    upload_.Reset();
    dark_.Reset();
    visor_.Reset();
    marks_.Reset();
    frame_.Reset();
    root_.Reset();
    device_.Reset();
    mapped_ = nullptr;
    readMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool AnchorsPass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
    Release();
    if (!device || width < 64 || height < 64 || !Compile()) return false;
    format_ = format;
    view_ = SrgbView(format);
    linear_ = view_ != DXGI_FORMAT_UNKNOWN;
    if (!linear_) view_ = format;
    width_ = width;
    height_ = height;
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("comfort: anchors: they cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool AnchorsPass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    D3D12_DESCRIPTOR_RANGE ranges[2]{};  // the scene's depth, the wear
    for (UINT i = 0; i < 2; ++i) {
        ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[i].NumDescriptors = 1;
        ranges[i].BaseShaderRegister = i * 3;
        ranges[i].OffsetInDescriptorsFromTableStart = i;
    }
    D3D12_ROOT_PARAMETER params[4]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    for (UINT i = 1; i < 3; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[i].Descriptor.ShaderRegister = i;
    }
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable.NumDescriptorRanges = 2;
    params[3].DescriptorTable.pDescriptorRanges = ranges;
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[0].AddressU = samplers[0].AddressV = samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[1].AddressU = samplers[1].AddressV = samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[1].ShaderRegister = 1;
    for (D3D12_STATIC_SAMPLER_DESC& d : samplers) {
        d.MaxLOD = D3D12_FLOAT32_MAX;
        d.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 4;
    rd.pParameters = params;
    rd.NumStaticSamplers = 2;
    rd.pStaticSamplers = samplers;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    // Ours over the picture, already multiplied by how solid it is; the picture's own alpha stays.
    D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
    blend.BlendEnable = TRUE;
    blend.SrcBlend = D3D12_BLEND_ONE;
    blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
    blend.DestBlendAlpha = D3D12_BLEND_ONE;
    blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    pd.SampleMask = 0xFFFFFFFFu;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = view_;
    pd.SampleDesc.Count = 1;
    auto pipeline = [&](ID3DBlob* vs, ID3DBlob* ps, ComPtr<ID3D12PipelineState>* out) {
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        return ok("a pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
    };
    if (!pipeline(g_shaders.frameVs, g_shaders.framePs, &frame_) || !pipeline(g_shaders.markVs, g_shaders.markPs, &marks_) || !pipeline(g_shaders.visorVs, g_shaders.visorPs, &visor_) ||
        !pipeline(g_shaders.darkVs, g_shaders.darkPs, &dark_))
        return false;

    if (!ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots, false, &rtvs_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * kSlots, true, &srvs_)))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // The shapes never change: written once, copied into the card's own memory by the first draw.
    const std::vector<Face> faces = Cockpit();
    int horizon = 0;
    const std::vector<Mark> marks = Marks(&horizon);
    faceCount_ = static_cast<UINT>(faces.size());
    horizonCount_ = static_cast<UINT>(horizon);
    crossCount_ = static_cast<UINT>(marks.size()) - horizonCount_;
    marksAt_ = (faces.size() * sizeof(Face) + 255) & ~UINT64{255};
    shapesBytes_ = marksAt_ + marks.size() * sizeof(Mark);
    // The wear stands behind them in the same upload.
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = td.Height = kWear;
    td.DepthOrArraySize = 1;
    td.MipLevels = kWearSizes;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    UINT64 wearBytes = 0;
    device->GetCopyableFootprints(&td, 0, kWearSizes, (shapesBytes_ + 511) & ~UINT64{511}, wearAt_, nullptr, nullptr, &wearBytes);
    D3D12_HEAP_PROPERTIES local{};
    local.Type = D3D12_HEAP_TYPE_DEFAULT;
    if (!ok("the wear's picture", device->CreateCommittedResource(&local, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(wear_.ReleaseAndGetAddressOf())))) return false;
    const D3D12_RANGE none{0, 0};
    void *m = nullptr, *back = nullptr, *shapes = nullptr;
    if (!ok("the shapes' buffer", Buffer(device, D3D12_HEAP_TYPE_DEFAULT, shapesBytes_, &shapes_)) || !ok("the shapes' buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, ((shapesBytes_ + 511) & ~UINT64{511}) + wearBytes, &shapesUp_)) ||
        !ok("the shapes' buffer", shapesUp_->Map(0, &none, &shapes)))
        return false;
    std::memcpy(shapes, faces.data(), faces.size() * sizeof(Face));
    std::memcpy(static_cast<uint8_t*>(shapes) + marksAt_, marks.data(), marks.size() * sizeof(Mark));
    const std::vector<uint8_t> wear = Wear();
    size_t from = 0;
    for (int i = 0; i < kWearSizes; ++i) {
        const size_t side = static_cast<size_t>(kWear >> i);
        for (size_t y = 0; y < side; ++y, from += side * 4)
            std::memcpy(static_cast<uint8_t*>(shapes) + wearAt_[i].Offset + y * wearAt_[i].Footprint.RowPitch, wear.data() + from, side * 4);
    }
    shapesUp_->Unmap(0, nullptr);

    if (!ok("the upload buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kNumbersBytes} * 2 * kSlots, &upload_)) || !ok("the upload buffer", upload_->Map(0, &none, &m))) return false;
    mapped_ = static_cast<uint8_t*>(m);
    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) || !ok("the readback buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, UINT64{kReadBytes} * kSlots, &readback_)) ||
        !ok("the readback buffer", readback_->Map(0, nullptr, &back)) || !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    readMapped_ = static_cast<const uint8_t*>(back);
    for (Slot& s : slots_) {
        if (!ok("a command allocator", device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(s.list.GetAddressOf()))) || !ok("a command list", s.list->Close()))
            return false;
    }
    return true;
}

// The one unused for longest.
int AnchorsPass::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool AnchorsPass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool AnchorsPass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

double AnchorsPass::GpuMs() {
    if (!made_) return 0;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return gpuMs_;
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (!s.timed || !s.value || s.value > done) continue;
        s.timed = false;
        uint64_t t[2];
        std::memcpy(t, readMapped_ + static_cast<size_t>(i) * kReadBytes + kTimesAt, sizeof(t));
        if (!frequency_ || t[1] < t[0]) continue;
        const double ms = static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(frequency_);
        gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.8 + ms * 0.2 : ms;
    }
    return gpuMs_;
}

bool AnchorsPass::TakeLight(Daylight* out) {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int newest = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].patches && slots_[i].value && slots_[i].value <= done && (newest < 0 || slots_[i].value > slots_[newest].value)) newest = i;
    if (newest < 0) return false;
    const EyeNumbers& k = slots_[newest].numbers;
    V3 way[kPatches], colour[kPatches];
    for (int i = 0; i < kPatches; ++i) {
        const uint8_t* at = readMapped_ + static_cast<size_t>(newest) * kReadBytes + static_cast<size_t>(i) * kPatchBytes;
        for (int y = 0; y < kPatchSide; y += 2) {
            for (int x = 0; x < kPatchSide; x += 2) {
                float c[3] = {};
                PixelOf(format_, at + static_cast<size_t>(y) * kPatchRow + static_cast<size_t>(x) * 4, c);
                colour[i] = colour[i] + V3{FromDisplay(c[0]), FromDisplay(c[1]), FromDisplay(c[2])} * (4.0f / static_cast<float>(kPatchSide * kPatchSide));
            }
        }
        float px = 0, py = 0;
        PatchAt(i, &px, &py);
        const V3 v = Unit({px / k.lens[0], py / k.lens[1], 1});
        way[i] = V3{k.toView[0][0], k.toView[0][1], k.toView[0][2]} * v.x + V3{k.toView[1][0], k.toView[1][1], k.toView[1][2]} * v.y + V3{k.toView[2][0], k.toView[2][1], k.toView[2][2]} * v.z;
    }
    for (Slot& s : slots_)
        if (s.value <= done) s.patches = false;
    *out = LightFrom(way, colour, kPatches);
    return true;
}

void AnchorsPass::CopyPatches(Slot& s, int index, ID3D12Resource* image) {
    for (int i = 0; i < kPatches; ++i) {
        float px = 0, py = 0;
        PatchAt(i, &px, &py);
        const UINT x = static_cast<UINT>(std::clamp((px * 0.5f + 0.5f) * static_cast<float>(width_), 0.0f, static_cast<float>(width_ - kPatchSide)));
        const UINT y = static_cast<UINT>(std::clamp((0.5f - py * 0.5f) * static_cast<float>(height_), 0.0f, static_cast<float>(height_ - kPatchSide)));
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = readback_.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = static_cast<UINT64>(index) * kReadBytes + static_cast<UINT64>(i) * kPatchBytes;
        dst.PlacedFootprint.Footprint = {format_, kPatchSide, kPatchSide, 1, kPatchRow};
        src.pResource = image;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{x, y, 0, x + kPatchSide, y + kPatchSide, 1};
        s.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    }
}

void AnchorsPass::Record(Slot& s, int index, const EyePicture& to) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);
    if (!filled_) {
        D3D12_RESOURCE_BARRIER b = Barrier(shapes_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(1, &b);
        list->CopyBufferRegion(shapes_.Get(), 0, shapesUp_.Get(), 0, shapesBytes_);
        for (UINT i = 0; i < kWearSizes; ++i) {
            D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
            dst.pResource = wear_.Get();
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = i;
            src.pResource = shapesUp_.Get();
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint = wearAt_[i];
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        const D3D12_RESOURCE_BARRIER done[2] = {
            Barrier(shapes_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            Barrier(wear_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        list->ResourceBarrier(2, done);
    }

    // The picture becomes the target; the scene's depth becomes readable, unless it is already.
    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    uint32_t imageState = D3D12_RESOURCE_STATE_PRESENT;
    s.patches = to.readLight && PixelsKnown(format_);
    if (s.patches) {
        const D3D12_RESOURCE_BARRIER b = Barrier(to.image, imageState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        imageState = D3D12_RESOURCE_STATE_COPY_SOURCE;
        CopyPatches(s, index, to.image);
    }
    D3D12_RESOURCE_BARRIER bars[2];
    UINT n = 0;
    bars[n++] = Barrier(to.image, imageState, D3D12_RESOURCE_STATE_RENDER_TARGET);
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
    srv.ptr += static_cast<SIZE_T>(index) * 2 * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(index) * 2 * srvStep_;
    D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    vd.Texture2D.MipLevels = 1;
    vd.Format = DXGI_FORMAT_R32_FLOAT;
    const float w = static_cast<float>(width_), h = static_cast<float>(height_);
    float dw = w, dh = h;
    if (to.depth) {
        const D3D12_RESOURCE_DESC dd = to.depth->GetDesc();
        vd.Format = DepthView(dd.Format);
        dw = static_cast<float>(dd.Width);
        dh = static_cast<float>(dd.Height);
    }
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read
    srv.ptr += srvStep_;
    device_->CreateShaderResourceView(wear_.Get(), nullptr, srv);

    EyeNumbers& k = s.numbers;
    k = EyeNumbers{};
    Place(to.eye, TurnedSeat(to.seat, to.turned), to.reference, &k);
    k.lens[2] = 2 / w;
    k.lens[3] = 2 / h;
    k.depth[0] = to.depthA;
    k.depth[1] = to.depthB / (to.eye.scale > 0.01f ? to.eye.scale : 1.0f);
    k.depth[2] = to.depth ? 1.0f : 0.0f;
    k.depth[3] = linear_ ? 1.0f : 0.0f;
    k.pixel[0] = dw / w;
    k.pixel[1] = dh / h;
    k.pixel[2] = dw - 1;
    k.pixel[3] = dh - 1;
    k.show[0] = to.levels.cockpit;
    k.show[1] = to.levels.crosses;
    k.show[2] = to.levels.horizon;
    k.show[3] = to.levels.visor;
    PutLight(to.light, &k);
    const VisorSize v = VisorFor(1 / k.lens[0], 1 / k.lens[1]);
    k.visor[0] = v.side;
    k.visor[1] = v.top;
    k.visor[2] = v.below;
    k.visor[3] = std::max(1.0f, k.lens[0] * w * 0.5f / 800.0f);  // about 0.07 degrees, and at least a pixel
    // Two sets: the cockpit's, turned with the mech, and that of what stays with the room.
    const UINT64 at = static_cast<UINT64>(index) * 2 * kNumbersBytes, room = at + kNumbersBytes;
    std::memcpy(mapped_ + at, &k, sizeof(k));
    EyeNumbers still = k;
    Place(to.eye, to.seat, to.reference, &still);
    std::memcpy(mapped_ + room, &still, sizeof(still));

    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, w, h, 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootConstantBufferView(0, upload_->GetGPUVirtualAddress() + at);
    const UINT64 shapes = shapes_->GetGPUVirtualAddress();
    list->SetGraphicsRootShaderResourceView(1, shapes);
    list->SetGraphicsRootShaderResourceView(2, shapes + marksAt_);
    list->SetGraphicsRootDescriptorTable(3, srvGpu);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // The farthest first.
    if (to.levels.horizon > 0 || to.levels.crosses > 0) {
        list->SetPipelineState(marks_.Get());
        list->SetGraphicsRootConstantBufferView(0, upload_->GetGPUVirtualAddress() + room);
        if (to.levels.horizon > 0) list->DrawInstanced(6, horizonCount_, 0, 0);
        if (to.levels.crosses > 0) {
            list->SetGraphicsRootShaderResourceView(2, shapes + marksAt_ + horizonCount_ * sizeof(Mark));
            list->DrawInstanced(6, crossCount_, 0, 0);
        }
        list->SetGraphicsRootConstantBufferView(0, upload_->GetGPUVirtualAddress() + at);
    }
    if (to.levels.cockpit > 0) {
        list->SetPipelineState(frame_.Get());
        list->DrawInstanced(30, faceCount_, 0, 0);
    }
    if (to.levels.visor > 0) {
        list->SetPipelineState(visor_.Get());
        list->DrawInstanced(6 * kVisorParts, 1, 0, 0);
        list->SetPipelineState(dark_.Get());
        list->DrawInstanced(6 * kVisorParts, 1, 0, 0);
    }

    n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (turnDepth) bars[n++] = Barrier(to.depth, kReadable, to.depthState, 0);
    list->ResourceBarrier(n, bars);
    if (to.timed) {
        list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, readback_.Get(), static_cast<UINT64>(index) * kReadBytes + kTimesAt);
    }
}

bool AnchorsPass::Draw(ID3D12CommandQueue* queue, const EyePicture& to) {
    why_ = "";
    if (!made_ || !queue || !to.image) {
        why_ = "there is nothing to draw them with";
        return false;
    }
    if (!to.levels.Any()) {
        why_ = "none of them is seen";
        return false;
    }
    const int index = FreeSlot();
    if (index < 0) {
        why_ = "the GPU is still busy with the earlier ones";
        return false;
    }
    Slot& s = slots_[index];
    s.timed = s.patches = false;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) {
        why_ = "the command list was not reset";
        return false;
    }
    Record(s, index, to);
    if (FAILED(s.list->Close())) {
        s.patches = false;
        why_ = "the command list did not close";
        return false;
    }
    if (!frequency_) queue->GetTimestampFrequency(&frequency_);
    ID3D12CommandList* lists[] = {s.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    filled_ = true;
    s.value = ++lastValue_;
    queue->Signal(fence_.Get(), s.value);
    s.timed = to.timed;
    return true;
}

}  // namespace rv::comfort::anchors
