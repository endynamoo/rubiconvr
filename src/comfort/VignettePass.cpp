// The closing view drawn into a finished eye image (comfort/VignettePass.h). The way of it is slash/SlashPass.cpp's.
#include "comfort/VignettePass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

#include "comfort/VignetteShaders.h"
#include "common/Log.h"

namespace rv::comfort::view {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kConstants = sizeof(Constants) / 4;
static_assert(kConstants <= 60, "they go into the root signature itself");

// The look at the picture's colours: short rows of pixels copied out from a grid over its middle, where the pilot sees it whatever is closed.
constexpr int kAcross = 6, kDown = 4, kSpots = kAcross * kDown;
constexpr UINT kSpotPixels = 32, kSpotBytes = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
constexpr UINT kSlotBytes = kSpots * kSpotBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;  // and the two timestamps behind them

std::mutex g_compileMutex;
bool g_compileTried = false;
struct Shaders {
    ID3DBlob *vs = nullptr, *ps = nullptr;  // kept for the process's life
} g_shaders;

D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

// The view that blends display values as they are stored; `linear`: this format has none, the card blends in light.
DXGI_FORMAT StoredView(DXGI_FORMAT f, bool* linear) {
    *linear = false;
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R11G11B10_FLOAT: *linear = true; return f;
        default: return f;
    }
}

// One pixel of the look, display values. False: not a format it reads.
bool Texel(DXGI_FORMAT f, const uint8_t* p, Rgb* c) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: *c = {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])}; break;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: *c = {static_cast<float>(p[2]), static_cast<float>(p[1]), static_cast<float>(p[0])}; break;
        default: return false;
    }
    c->r /= 255, c->g /= 255, c->b /= 255;
    return true;
}
bool Readable(DXGI_FORMAT f) {
    constexpr uint8_t zero[4] = {};
    Rgb c;
    return Texel(f, zero, &c);
}

}  // namespace

bool VignettePass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_shaders.vs && g_shaders.ps) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("comfort view: its shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kViewHlsl, std::strlen(kViewHlsl), "rubiconvr_comfort_view.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string said = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize())
                                        : std::string("no message");
        Log("comfort view: its %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), said.c_str());
        return false;
    };
    return one("ViewVS", "vs_5_0", &g_shaders.vs) && one("ViewPS", "ps_5_0", &g_shaders.ps);
}

void VignettePass::Release() {
    made_ = linear_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    rtvs_.Reset();
    readback_.Reset();
    pipeline_.Reset();
    root_.Reset();
    device_.Reset();
    readMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = lookMs_ = 0;
}

bool VignettePass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
    Release();
    if (!device || !width || !height || !Compile()) return false;
    format_ = format;
    view_ = StoredView(format, &linear_);
    width_ = width;
    height_ = height;
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("comfort view: it cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool VignettePass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    D3D12_ROOT_PARAMETER param{};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants.Num32BitValues = kConstants;
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 1;
    rd.pParameters = &param;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature",
            device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = {g_shaders.vs->GetBufferPointer(), g_shaders.vs->GetBufferSize()};
    pd.PS = {g_shaders.ps->GetBufferPointer(), g_shaders.ps->GetBufferSize()};
    // Ours over the picture; where ours is nothing, the picture as it was. Its own alpha stays.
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
    if (!ok("its pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(pipeline_.GetAddressOf())))) return false;

    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = kSlots;
    if (!ok("a descriptor heap", device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(rtvs_.GetAddressOf())))) return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = UINT64{kSlotBytes} * kSlots;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    void* back = nullptr;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) ||
        !ok("the readback buffer", device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                                   IID_PPV_ARGS(readback_.GetAddressOf()))) ||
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
int VignettePass::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool VignettePass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool VignettePass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

double VignettePass::GpuMs() {
    if (!made_) return 0;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return gpuMs_;
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (!s.timed || !s.value || s.value > done) continue;
        s.timed = false;
        uint64_t t[2];
        std::memcpy(t, readMapped_ + static_cast<size_t>(i) * kSlotBytes + kSpots * kSpotBytes, sizeof(t));
        if (!frequency_ || t[1] < t[0]) continue;
        const double ms = static_cast<double>(t[1] - t[0]) * 1000.0 / static_cast<double>(frequency_);
        if (s.withLook) lookMs_ = ms;
        else gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.8 + ms * 0.2 : ms;
    }
    return gpuMs_;
}

bool VignettePass::Mean(Rgb* out) {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int newest = -1;
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (!s.looked || !s.value || s.value > done) continue;
        s.looked = false;
        if (newest < 0 || s.value > slots_[newest].value) newest = i;
    }
    if (newest < 0) return false;
    Rgb sum;
    for (int i = 0; i < kSpots; ++i) {
        const uint8_t* row = readMapped_ + static_cast<size_t>(newest) * kSlotBytes + static_cast<size_t>(i) * kSpotBytes;
        for (UINT x = 0; x < kSpotPixels; ++x) {
            Rgb c;
            Texel(format_, row + x * 4, &c);
            sum.r += c.r, sum.g += c.g, sum.b += c.b;
        }
    }
    constexpr float n = static_cast<float>(kSpots * kSpotPixels);
    *out = {sum.r / n, sum.g / n, sum.b / n};
    return true;
}

void VignettePass::Record(Slot& s, int index, const Eye& to, const Look& k) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    const UINT64 base = static_cast<UINT64>(index) * kSlotBytes;
    list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PRESENT;
    auto turn = [&](D3D12_RESOURCE_STATES next) {
        const D3D12_RESOURCE_BARRIER b = Barrier(to.image, state, next);
        list->ResourceBarrier(1, &b);
        state = next;
    };
    s.looked = to.look && width_ >= 4 * kSpotPixels && height_ >= 64 && Readable(format_);
    if (s.looked) {
        turn(D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION out{}, in{};
        in.pResource = to.image;
        in.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        out.pResource = readback_.Get();
        out.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        out.PlacedFootprint.Footprint = {view_, kSpotPixels, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
        // Within 40 degrees of straight ahead, or the picture if it is less.
        const float across = std::min(0.95f, 0.84f / to.tanH), up = std::min(0.95f, 0.7f / to.tanV);
        for (int i = 0; i < kSpots; ++i) {
            const float u = 0.5f + 0.5f * across * (2 * (static_cast<float>(i % kAcross) + 0.5f) / kAcross - 1);
            const float v = 0.5f + 0.5f * up * (2 * (static_cast<float>(i / kAcross) + 0.5f) / kDown - 1);
            D3D12_BOX box{};
            box.left = std::min(static_cast<UINT>(u * static_cast<float>(width_)), width_ - kSpotPixels);
            box.top = std::min(static_cast<UINT>(v * static_cast<float>(height_)), height_ - 1);
            box.right = box.left + kSpotPixels;
            box.bottom = box.top + 1;
            box.back = 1;
            out.PlacedFootprint.Offset = base + static_cast<UINT64>(i) * kSpotBytes;
            list->CopyTextureRegion(&out, 0, 0, 0, &in, &box);
        }
    }
    if (k.Any()) {
        turn(D3D12_RESOURCE_STATE_RENDER_TARGET);
        // Made anew each time: the game may have made another picture at the same address since.
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
        D3D12_RENDER_TARGET_VIEW_DESC wd{};
        wd.Format = view_;
        wd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device_->CreateRenderTargetView(to.image, &wd, rtv);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
        const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &whole);
        list->SetGraphicsRootSignature(root_.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->SetPipelineState(pipeline_.Get());
        const Constants c = Fill(k, to.tanH, to.tanV, width_, height_, view_ == DXGI_FORMAT_R10G10B10A2_UNORM ? 1023.0f : 255.0f, linear_);
        list->SetGraphicsRoot32BitConstants(0, kConstants, &c, 0);
        list->DrawInstanced(static_cast<UINT>(kSegments) * 6, 1, 0, 0);
    }
    if (state != D3D12_RESOURCE_STATE_PRESENT) turn(D3D12_RESOURCE_STATE_PRESENT);
    list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
    list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, readback_.Get(), base + kSpots * kSpotBytes);
}

bool VignettePass::Draw(ID3D12CommandQueue* queue, const Eye& to, const Look& k) {
    why_ = "";
    if (!made_ || !queue || !to.image) {
        why_ = "there is nothing to draw it with";
        return false;
    }
    if (!k.Any() && !to.look) return true;
    const int index = FreeSlot();
    if (index < 0) {
        why_ = "the GPU is still busy with the earlier ones";
        return false;
    }
    Slot& s = slots_[index];
    s.timed = s.looked = false;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) {
        why_ = "the command list was not reset";
        return false;
    }
    Record(s, index, to, k);
    if (FAILED(s.list->Close())) {
        s.looked = false;
        why_ = "the command list did not close";
        return false;
    }
    if (!frequency_) queue->GetTimestampFrequency(&frequency_);
    ID3D12CommandList* lists[] = {s.list.Get()};
    queue->ExecuteCommandLists(1, lists);
    s.value = ++lastValue_;
    queue->Signal(fence_.Get(), s.value);
    s.timed = true;
    s.withLook = s.looked;
    return true;
}

}  // namespace rv::comfort::view
