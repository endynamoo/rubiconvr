// The spectator view's Direct3D 12 side (spectator/SpectatorPass.h), built as blade/BladePass.cpp is.
#include "spectator/SpectatorPass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

#include "common/Log.h"
#include "spectator/SpectatorShaders.h"
#include "ui/UiConvert.h"
#include "upscale/StereoUpscaleMath.h"

namespace rv::spectator {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kOwnSrvs = 3;  // the image, the display, the marks
constexpr UINT kSlotSrvs = kOwnSrvs + upscale::EdgesPass::kSrvs;
constexpr UINT kNumberBytes = 1024;
static_assert(sizeof(Constants) <= kNumberBytes);
constexpr UINT kAtlasPitch = (aim::kAtlasW * 4 + 255) & ~255;
constexpr DXGI_FORMAT kAtlasFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

std::mutex g_compileMutex;
bool g_compileTried = false;
ID3DBlob *g_vs = nullptr, *g_ps = nullptr;  // kept for the process's life

D3D12_RESOURCE_BARRIER Change(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

HRESULT Buffer(ID3D12Device* device, D3D12_HEAP_TYPE heap, UINT64 bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heap;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                                           heap == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ,
                                           nullptr, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

HRESULT Texture(ID3D12Device* device, DXGI_FORMAT format, uint32_t w, uint32_t h, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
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

bool Pass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_ps) return true;
    if (g_compileTried) return false;
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("spectator: the shader was not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kSpectatorHlsl, sizeof(kSpectatorHlsl) - 1, "rubiconvr_spectator.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string text = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message");
        Log("spectator: its %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), text.c_str());
        return false;
    };
    return one("WindowVS", "vs_5_0", &g_vs) && one("WindowPS", "ps_5_0", &g_ps);
}

void Pass::Release() {
    made_ = edgesMade_ = atlasThere_ = false;
    for (Slot& s : slots_) s = Slot{};
    edges_.Release();
    for (ComPtr<ID3D12Resource>& p : picture_) p.Reset();
    hud_[0].Reset(), hud_[1].Reset();
    atlas_.Reset(), atlasUp_.Reset(), numbers_.Reset(), readback_.Reset();
    fence_.Reset();
    stamps_.Reset();
    srvs_.Reset();
    rtvs_.Reset();
    pso_.Reset();
    root_.Reset();
    queue_.Reset();
    device_.Reset();
    mapped_ = nullptr;
    stampsBack_ = nullptr;
    hudFormat_ = DXGI_FORMAT_UNKNOWN;
    hudW_ = hudH_ = 0;
    lastValue_ = frequency_ = 0;
    std::fill(std::begin(ms_), std::end(ms_), 0.0);
}

bool Pass::Make(ID3D12Device* device, ID3D12CommandQueue* queue, DXGI_FORMAT format, uint32_t w, uint32_t h, const uint32_t colour[2]) {
    Release();
    if (!device || !queue || !w || !h || !Compile()) return false;
    if (!upscale::UpscalableImage(format)) {
        Log("spectator: the window's picture is in format %d, which it does not know: the window stays as it is", static_cast<int>(format));
        return false;
    }
    queue_ = queue;
    format_ = format;
    w_ = w;
    h_ = h;
    colour_[0] = colour[0], colour_[1] = colour[1];
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("spectator: %s failed (%ux%u, format %d): the window stays as it is", what, w, h, static_cast<int>(format));
        Release();
        return false;
    }
    // Without it the picture is as good as the window's own: no reason to go without the rest.
    edgesMade_ = upscale::EdgesPass::Compile() && edges_.Init(device) &&
                 edges_.Make(w, h, static_cast<DXGI_FORMAT>(upscale::IntermediateFormat(static_cast<int64_t>(format))));
    made_ = true;
    return true;
}

bool Pass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = kOwnSrvs;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 2;
    rd.pParameters = params;
    rd.NumStaticSamplers = 1;
    rd.pStaticSamplers = &sampler;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
    pd.PS = {g_ps->GetBufferPointer(), g_ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = 0xFFFFFFFFu;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = format_;
    pd.SampleDesc.Count = 1;
    if (!ok("the pipeline", device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(pso_.GetAddressOf())))) return false;
    if (!ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, false, &rtvs_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots * kSlotSrvs, true, &srvs_)))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (ComPtr<ID3D12Resource>& p : picture_)
        if (!ok("a texture for the picture", Texture(device, format_, w_, h_, kRead, &p))) return false;

    // The marks' little texture, the bytes the headset's is made of (xr/XrAimDots.cpp).
    const D3D12_RANGE none{0, 0};
    void* m = nullptr;
    if (!ok("the marks' texture", Texture(device, kAtlasFormat, aim::kAtlasW, aim::kAtlasH, D3D12_RESOURCE_STATE_COPY_DEST, &atlas_)) ||
        !ok("the marks' texture", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kAtlasPitch} * aim::kAtlasH, &atlasUp_)) ||
        !ok("the marks' texture", atlasUp_->Map(0, &none, &m)))
        return false;
    for (int y = 0; y < aim::kAtlasH; ++y)
        for (int x = 0; x < aim::kAtlasW; ++x) {
            const aim::Texel t = aim::AtlasTexel(x, y, colour_);
            const float c[4] = {aim::ToSrgb(t.r), aim::ToSrgb(t.g), aim::ToSrgb(t.b), t.a};
            for (int i = 0; i < 4; ++i)
                static_cast<uint8_t*>(m)[static_cast<size_t>(y) * kAtlasPitch + static_cast<size_t>(x) * 4 + static_cast<size_t>(i)] =
                    static_cast<uint8_t>(std::clamp(c[i], 0.0f, 1.0f) * 255 + 0.5f);
        }
    atlasUp_->Unmap(0, nullptr);

    if (!ok("the numbers' buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kNumberBytes} * kSlots, &numbers_)) ||
        !ok("the numbers' buffer", numbers_->Map(0, &none, &m)))
        return false;
    mapped_ = static_cast<uint8_t*>(m);
    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(stamps_.GetAddressOf()))) ||
        !ok("the timer", Buffer(device, D3D12_HEAP_TYPE_READBACK, 2 * kSlots * sizeof(uint64_t), &readback_)) ||
        !ok("the timer", readback_->Map(0, nullptr, &m)) ||
        !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    stampsBack_ = static_cast<const uint64_t*>(m);
    for (Slot& s : slots_)
        if (!ok("a command list", device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(s.list.GetAddressOf()))) ||
            !ok("a command list", s.list->Close()))
            return false;
    if (FAILED(queue_->GetTimestampFrequency(&frequency_))) frequency_ = 0;
    return true;
}

bool Pass::MakeHud(DXGI_FORMAT format, uint32_t w, uint32_t h) {
    if (!made_ || !w || !h) return false;
    hud_[0].Reset(), hud_[1].Reset();
    hudFormat_ = DXGI_FORMAT_UNKNOWN;
    for (ComPtr<ID3D12Resource>& p : hud_) {
        const HRESULT hr = Texture(device_.Get(), format, w, h, kRead, &p);
        if (SUCCEEDED(hr)) continue;
        Log("spectator: a texture for the display (%ux%u, format %d) failed (0x%08X): the window goes without it", w, h, static_cast<int>(format),
            static_cast<unsigned>(hr));
        hud_[0].Reset(), hud_[1].Reset();
        return false;
    }
    hudFormat_ = format;
    hudW_ = w;
    hudH_ = h;
    return true;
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

Pass::Times Pass::GpuMs() {
    if (made_ && frequency_) {
        const uint64_t done = fence_->GetCompletedValue();
        for (int i = 0; i < kSlots && done != UINT64_MAX; ++i) {
            Slot& s = slots_[i];
            if (s.timed < 0 || !s.value || s.value > done) continue;
            const uint64_t a = stampsBack_[2 * i], b = stampsBack_[2 * i + 1];
            double& ms = ms_[s.timed];
            s.timed = -1;
            if (b < a) continue;
            const double one = static_cast<double>(b - a) * 1000.0 / static_cast<double>(frequency_);
            ms = ms > 0 ? ms * 0.95 + one * 0.05 : one;
        }
    }
    return {ms_[0], ms_[1], ms_[2]};
}

int Pass::Open() {
    why_ = "";
    if (!made_) return why_ = "it is not made", -1;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return why_ = "the graphics device is gone", -1;
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    if (best < 0) return why_ = "the GPU is still busy with the earlier ones", -1;
    Slot& s = slots_[best];
    s.timed = -1;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) return why_ = "a command list was not reset", -1;
    s.list->EndQuery(stamps_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * static_cast<UINT>(best));
    return best;
}

bool Pass::Finish(int slot, int kind) {
    Slot& s = slots_[slot];
    const UINT at = 2 * static_cast<UINT>(slot);
    s.list->EndQuery(stamps_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at + 1);
    s.list->ResolveQueryData(stamps_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at, 2, readback_.Get(), at * sizeof(uint64_t));
    if (FAILED(s.list->Close())) return why_ = "a command list did not close", false;
    ID3D12CommandList* lists[] = {s.list.Get()};
    queue_->ExecuteCommandLists(1, lists);
    s.value = ++lastValue_;
    queue_->Signal(fence_.Get(), s.value);
    s.timed = kind;
    return true;
}

bool Pass::Take(In what, int place, ID3D12Resource* from, D3D12_RESOURCE_STATES state) {
    ID3D12Resource* const to = what == In::Hud ? hud_[place & 1].Get() : picture_[place & (kPictures - 1)].Get();
    if (!from || !to) return why_ = "there is nothing to take it into", false;
    const int slot = Open();
    if (slot < 0) return false;
    ID3D12GraphicsCommandList* const list = slots_[slot].list.Get();
    D3D12_RESOURCE_BARRIER b[2] = {Change(from, state, D3D12_RESOURCE_STATE_COPY_SOURCE), Change(to, kRead, D3D12_RESOURCE_STATE_COPY_DEST)};
    list->ResourceBarrier(2, b);
    list->CopyResource(to, from);
    for (D3D12_RESOURCE_BARRIER& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
    list->ResourceBarrier(2, b);
    return Finish(slot, static_cast<int>(what));
}

void Pass::RecordDraw(int slot, const Shot& shot) {
    const Scene& scene = *shot.scene;
    ID3D12GraphicsCommandList* const list = slots_[slot].list.Get();
    if (!atlasThere_) {
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = atlas_.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.pResource = atlasUp_.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint = {kAtlasFormat, aim::kAtlasW, aim::kAtlasH, 1, kAtlasPitch};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        const D3D12_RESOURCE_BARRIER b = Change(atlas_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
        list->ResourceBarrier(1, &b);
        atlasThere_ = true;
    }
    D3D12_RESOURCE_STATES window = D3D12_RESOURCE_STATE_PRESENT;
    if (shot.takeInto >= 0) {
        ID3D12Resource* const to = picture_[shot.takeInto & (kPictures - 1)].Get();
        D3D12_RESOURCE_BARRIER b[2] = {Change(shot.window, window, D3D12_RESOURCE_STATE_COPY_SOURCE), Change(to, kRead, D3D12_RESOURCE_STATE_COPY_DEST)};
        list->ResourceBarrier(2, b);
        list->CopyResource(to, shot.window);
        const D3D12_RESOURCE_BARRIER back = Change(to, D3D12_RESOURCE_STATE_COPY_DEST, kRead);
        list->ResourceBarrier(1, &back);
        window = D3D12_RESOURCE_STATE_COPY_SOURCE;
    }

    const auto cpu = [&](UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srvs_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (static_cast<SIZE_T>(slot) * kSlotSrvs + i) * srvStep_;
        return h;
    };
    const auto gpu = [&](UINT i) {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srvs_->GetGPUDescriptorHandleForHeapStart();
        h.ptr += (static_cast<UINT64>(slot) * kSlotSrvs + i) * srvStep_;
        return h;
    };
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);

    ID3D12Resource* image = shot.picture >= 0 ? picture_[shot.picture & (kPictures - 1)].Get() : nullptr;
    Area held{0, 0, scene.imgW, scene.imgH};
    if (image && shot.edges && edgesMade_ && scene.base == Base::Picture) {
        const Area need = Needed(scene);
        upscale::EyePlan plan;
        plan.imgW = scene.imgW, plan.imgH = scene.imgH;
        plan.srcX = need.x, plan.srcY = need.y, plan.srcW = need.w, plan.srcH = need.h;
        if (need.w && need.h &&
            edges_.Record(list, image, plan, upscale::kDefaultEdgeStep, Linear(), cpu(kOwnSrvs), gpu(kOwnSrvs), srvStep_)) {
            const upscale::EdgeArea a = upscale::EdgeAreaOf(plan);
            held = {a.x, a.y, a.w, a.h};
            image = edges_.Result();
        }
    }
    Constants numbers = MakeConstants(scene, held);
    if (!image) numbers.out[3] = 0;
    ID3D12Resource* const hud = shot.hud >= 0 ? hud_[shot.hud & 1].Get() : nullptr;
    if (!hud) numbers.flags[0] = 0;
    std::memcpy(mapped_ + static_cast<size_t>(slot) * kNumberBytes, &numbers, sizeof(numbers));

    ID3D12Resource* const reads[kOwnSrvs] = {image, hud, atlas_.Get()};
    for (UINT i = 0; i < kOwnSrvs; ++i) {
        D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        vd.Texture2D.MipLevels = 1;
        vd.Format = reads[i] ? ui::SampledFormat(reads[i]->GetDesc().Format, 0) : DXGI_FORMAT_R8G8B8A8_UNORM;
        device_->CreateShaderResourceView(reads[i], &vd, cpu(i));  // none: an empty view, never read
    }
    // Made anew each time: the game may have made another picture at the same address since.
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
    device_->CreateRenderTargetView(shot.window, nullptr, rtv);
    D3D12_RESOURCE_BARRIER b = Change(shot.window, window, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->ResourceBarrier(1, &b);
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(w_), static_cast<float>(h_), 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(w_), static_cast<LONG>(h_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(pso_.Get());
    list->SetGraphicsRootConstantBufferView(0, numbers_->GetGPUVirtualAddress() + static_cast<UINT64>(slot) * kNumberBytes);
    list->SetGraphicsRootDescriptorTable(1, gpu(0));
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    b = Change(shot.window, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    list->ResourceBarrier(1, &b);
}

bool Pass::Draw(const Shot& shot) {
    if (!shot.window || !shot.scene) return why_ = "there is nothing to draw", false;
    const int slot = Open();
    if (slot < 0) return false;
    RecordDraw(slot, shot);
    return Finish(slot, 2);
}

}  // namespace rv::spectator
