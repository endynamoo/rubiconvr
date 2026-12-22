// The flicker meter's GPU side (flicker/FlickerGpu.h). Written new for Rubicon Eyes; the shaders' compiler is loaded as
// upscale/SpatialPass.cpp does.
#include "flicker/FlickerGpu.h"

#include <windows.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rv::flicker {
namespace {

constexpr DXGI_FORMAT kStored = DXGI_FORMAT_R8G8B8A8_UNORM;  // the shrunk images: as shown (sRGB encoded), 8 bits
constexpr UINT kRowBytes = (kW * 4 + 255) & ~255u;           // a read-back row (D3D12_TEXTURE_DATA_PITCH_ALIGNMENT)
constexpr UINT kImageBytes = (kRowBytes * kH + 511) & ~511u;  // an image's place (D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT)
constexpr UINT kSlotBytes = kImageBytes * 2 + 512;           // two images and the timestamps
constexpr int kSrvStatic = FlickerGpu::kListSlots * 2;       // the SRVs written once come after the lists' own

// One output pixel is the mean of its part of the source, taken with taps two source pixels apart, each the mean of
// four: every pixel counts once.
constexpr const char kHlsl[] = R"HLSL(
cbuffer Shrink : register(b0) {
    float2 corner;    // the part's corner in the source (0..1)
    float2 perPixel;  // an output pixel's size there
    float2 perTap;
    uint2 taps;
    uint encode;      // 1: the source reads as linear light, stored as sRGB
};
Texture2D<float4> src : register(t0);
SamplerState bilinear : register(s0);

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    float2 at = corner + (pos.xy - 0.5) * perPixel;
    float3 sum = 0.0;
    [loop] for (uint y = 0; y < taps.y; ++y)
        [loop] for (uint x = 0; x < taps.x; ++x)
            sum += saturate(src.SampleLevel(bilinear, at + (float2(x, y) + 0.5) * perTap, 0).rgb);
    float3 c = sum / float(taps.x * taps.y);
    if (encode) c = c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 0.0031308), 1.0 / 2.4) - 0.055;
    return float4(c, 1.0);
}
)HLSL";

struct Constants {
    float corner[2], perPixel[2], perTap[2];
    uint32_t taps[2], encode;
};
static_assert(sizeof(Constants) == 9 * 4);

ID3DBlob *g_vs = nullptr, *g_ps = nullptr;  // the meter's thread; kept
bool g_tried = false;
std::string g_compileError;

std::string Failed(const char* what, HRESULT hr) {
    char t[160];
    std::snprintf(t, sizeof(t), "%s was not made (0x%08X)", what, static_cast<unsigned>(hr));
    return t;
}

bool LinearFormat(int64_t f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_R16G16B16A16_FLOAT ||
           f == DXGI_FORMAT_R11G11B10_FLOAT;
}

D3D12_RESOURCE_BARRIER Change(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

HRESULT MakeImage(ID3D12Device* device, uint32_t w, uint32_t h, D3D12_RESOURCE_STATES state, ID3D12Resource** out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w;
    d.Height = h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = kStored;
    d.SampleDesc = {1, 0};
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(out));
}

HRESULT MakeReadBack(ID3D12Device* device, uint64_t bytes, ID3D12Resource** out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc = {1, 0};
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(out));
}

}  // namespace

bool FlickerGpu::Compile(std::string* why) {
    if (g_vs && g_ps) return true;
    if (g_tried) {
        *why = g_compileError;
        return false;
    }
    g_tried = true;
    auto fail = [&](const std::string& text) {
        *why = g_compileError = text;
        return false;
    };
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) return fail("d3dcompiler_47.dll did not load from System32");
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(kHlsl, sizeof(kHlsl) - 1, "rubiconvr_flicker.hlsl", nullptr, nullptr, entry, target,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
        const bool ok = SUCCEEDED(hr) && *out;
        if (!ok)
            fail(std::string("the shader ") + entry + " did not compile: " +
                 (errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : "no message"));
        if (errors) errors->Release();
        return ok;
    };
    return one("VSMain", "vs_5_0", &g_vs) && one("PSMain", "ps_5_0", &g_ps);
}

FlickerGpu* FlickerGpu::Make(ID3D12Device* device, uint32_t w, uint32_t h, bool pictures, double ticksPerMs, std::string* why) {
    if (!device || !w || !h || !Compile(why)) return nullptr;
    auto* g = new FlickerGpu;
    g->pictures_ = pictures;
    g->ticksPerMs_ = ticksPerMs;
    if (g->Init(device, w, h, why) && (!pictures || g->InitCopies(why))) return g;
    delete g;
    return nullptr;
}

FlickerGpu::~FlickerGpu() {
    if (read_ && mapped_) read_->Unmap(0, nullptr);
    if (copyEvent_) CloseHandle(copyEvent_);
}

bool FlickerGpu::Init(ID3D12Device* device, uint32_t w, uint32_t h, std::string* why) {
    device_ = device;
    w_ = w;
    h_ = h;
    qw_ = std::max<uint32_t>((w + 2) / 4, kW);
    qh_ = std::max<uint32_t>((h + 2) / 4, kH);
    keptCount_ = pictures_ ? kKept : 1;
    HRESULT hr = S_OK;
    auto made = [&](const char* what, HRESULT r) {
        if (FAILED(r)) *why = Failed(what, r);
        return SUCCEEDED(r);
    };

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = sizeof(Constants) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs{};
    rs.NumParameters = 2;
    rs.pParameters = params;
    rs.NumStaticSamplers = 1;
    rs.pStaticSamplers = &sampler;
    ComPtr<ID3DBlob> blob, errors;
    hr = D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
    if (SUCCEEDED(hr)) hr = device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_));
    if (!made("the root signature", hr)) return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root_.Get();
    d.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
    d.PS = {g_ps->GetBufferPointer(), g_ps->GetBufferSize()};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = kStored;
    d.SampleDesc = {1, 0};
    if (!made("the pipeline", device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso_)))) return false;

    D3D12_DESCRIPTOR_HEAP_DESC sd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, static_cast<UINT>(kSrvStatic + keptCount_ * 2),
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC rd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, static_cast<UINT>(2 + keptCount_ * 2), D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (!made("a descriptor heap", device->CreateDescriptorHeap(&sd, IID_PPV_ARGS(&srv_))) ||
        !made("a descriptor heap", device->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtvHeap_))))
        return false;
    srv0_ = srv_->GetGPUDescriptorHandleForHeapStart();
    srvCpu0_ = srv_->GetCPUDescriptorHandleForHeapStart();
    rtv0_ = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    for (int e = 0; e < 2; ++e) {
        if (!made("a small image", MakeImage(device, kW, kH, D3D12_RESOURCE_STATE_COPY_SOURCE, &small_[e]))) return false;
        device->CreateRenderTargetView(small_[e].Get(), nullptr, Rtv(e));
        for (int k = 0; k < keptCount_; ++k) {
            ComPtr<ID3D12Resource>& image = kept_[k].image[e];
            if (!made("a quarter-size image", MakeImage(device, qw_, qh_, D3D12_RESOURCE_STATE_COMMON, &image))) return false;
            device->CreateRenderTargetView(image.Get(), nullptr, Rtv(2 + k * 2 + e));
            device->CreateShaderResourceView(image.Get(), nullptr, SrvCpu(kSrvStatic + k * 2 + e));
        }
    }

    D3D12_QUERY_HEAP_DESC q{};
    q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    q.Count = kListSlots * 2;
    void* mapped = nullptr;
    if (!made("the timestamps' heap", device->CreateQueryHeap(&q, IID_PPV_ARGS(&queries_))) ||
        !made("the read-back buffer", MakeReadBack(device, static_cast<uint64_t>(kSlotBytes) * kReads, &read_)) ||
        !made("the read-back buffer's mapping", read_->Map(0, nullptr, &mapped)))
        return false;
    mapped_ = static_cast<const uint8_t*>(mapped);
    return true;
}

bool FlickerGpu::InitCopies(std::string* why) {
    auto made = [&](const char* what, HRESULT r) {
        if (FAILED(r)) *why = Failed(what, r);
        return SUCCEEDED(r);
    };
    const D3D12_RESOURCE_DESC d = kept_[0].image[0]->GetDesc();
    device_->GetCopyableFootprints(&d, 0, 1, 0, &quarterFp_, nullptr, nullptr, &quarterBytes_);
    quarterBytes_ = (quarterBytes_ + 511) & ~511ull;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    if (!made("the copy queue", device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&copyQueue_))) ||
        !made("the copy allocator", device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&copyAlloc_))) ||
        !made("the copy list", device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, copyAlloc_.Get(), nullptr, IID_PPV_ARGS(&copyList_))) ||
        !made("the copy fence", device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&copyFence_))) ||
        !made("the pictures' read-back buffer", MakeReadBack(device_.Get(), quarterBytes_ * 6, &copyRead_)))
        return false;
    copyList_->Close();
    copyEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return copyEvent_ != nullptr;
}

bool FlickerGpu::Fits(uint32_t w, uint32_t h) const {
    auto close = [](uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) * 20 <= b; };
    return close(w, w_) && close(h, h_);
}

void FlickerGpu::Shrink(ID3D12GraphicsCommandList* list, D3D12_GPU_DESCRIPTOR_HANDLE from, D3D12_CPU_DESCRIPTOR_HANDLE to, uint32_t toW,
                        uint32_t toH, uint32_t texW, uint32_t texH, float x, float y, float w, float h, bool encode) const {
    const float stepX = w / static_cast<float>(toW), stepY = h / static_cast<float>(toH);  // source pixels an output pixel covers
    Constants c;
    c.corner[0] = x / static_cast<float>(texW);
    c.corner[1] = y / static_cast<float>(texH);
    c.perPixel[0] = stepX / static_cast<float>(texW);
    c.perPixel[1] = stepY / static_cast<float>(texH);
    c.taps[0] = static_cast<uint32_t>(std::clamp(std::ceil(stepX * 0.5f - 0.01f), 1.0f, 32.0f));
    c.taps[1] = static_cast<uint32_t>(std::clamp(std::ceil(stepY * 0.5f - 0.01f), 1.0f, 32.0f));
    c.perTap[0] = c.perPixel[0] / static_cast<float>(c.taps[0]);
    c.perTap[1] = c.perPixel[1] / static_cast<float>(c.taps[1]);
    c.encode = encode ? 1u : 0u;
    list->SetGraphicsRoot32BitConstants(0, sizeof(c) / 4, &c, 0);
    list->SetGraphicsRootDescriptorTable(1, from);
    list->OMSetRenderTargets(1, &to, FALSE, nullptr);
    const D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(toW), static_cast<float>(toH), 0.0f, 1.0f};
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(toW), static_cast<LONG>(toH)};
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &scissor);
    list->DrawInstanced(3, 1, 0, 0);
}

bool FlickerGpu::Record(ID3D12GraphicsCommandList* list, int li, const EyeSource src[2], const PairInfo& info) {
    Read& r = reads_[nextRead_];
    if (li < 0 || li >= kListSlots || openKept_ >= 0 || r.state.load(std::memory_order_acquire) != 0) return false;
    int kept = -1;
    for (int k = 0; k < keptCount_ && kept < 0; ++k) {  // the oldest that is not being fetched for a picture
        const int at = (nextKept_ + k) % keptCount_;
        int free = 0;
        if (kept_[at].state.compare_exchange_strong(free, 1, std::memory_order_acq_rel)) kept = at;
    }
    if (kept < 0) return false;
    nextKept_ = (kept + 1) % keptCount_;
    openKept_ = kept;
    Kept& q = kept_[kept];
    q.seq = info.seq;
    r.info = info;

    list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * 2));
    ID3D12DescriptorHeap* heaps[] = {srv_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(pso_.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kDraw = D3D12_RESOURCE_STATE_RENDER_TARGET,
                                    kFrom = D3D12_RESOURCE_STATE_COPY_SOURCE, kRest = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_BARRIER b[4];
    for (int e = 0; e < 2; ++e) {
        D3D12_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = static_cast<DXGI_FORMAT>(src[e].format);
        v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        v.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(src[e].texture, &v, SrvCpu(li * 2 + e));
        b[e] = Change(src[e].texture, src[e].state, kRead);
        b[2 + e] = Change(q.image[e].Get(), kRest, kDraw);
    }
    list->ResourceBarrier(4, b);
    for (int e = 0; e < 2; ++e)
        Shrink(list, Srv(li * 2 + e), Rtv(2 + kept * 2 + e), qw_, qh_, src[e].width, src[e].height, static_cast<float>(src[e].x),
               static_cast<float>(src[e].y), static_cast<float>(src[e].w), static_cast<float>(src[e].h), LinearFormat(src[e].format));
    for (int e = 0; e < 2; ++e) {
        b[e] = Change(q.image[e].Get(), kDraw, kRead);
        b[2 + e] = Change(small_[e].Get(), kFrom, kDraw);
    }
    list->ResourceBarrier(4, b);
    for (int e = 0; e < 2; ++e)
        Shrink(list, Srv(kSrvStatic + kept * 2 + e), Rtv(e), kW, kH, qw_, qh_, 0, 0, static_cast<float>(qw_), static_cast<float>(qh_), false);
    D3D12_RESOURCE_BARRIER end[6];
    for (int e = 0; e < 2; ++e) {
        end[e] = Change(small_[e].Get(), kDraw, kFrom);
        end[2 + e] = Change(q.image[e].Get(), kRead, kRest);
        end[4 + e] = Change(src[e].texture, kRead, src[e].state);
    }
    list->ResourceBarrier(6, end);
    const uint64_t slot = static_cast<uint64_t>(kSlotBytes) * nextRead_;
    for (int e = 0; e < 2; ++e) {
        D3D12_TEXTURE_COPY_LOCATION to{}, from{};
        to.pResource = read_.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = slot + static_cast<uint64_t>(kImageBytes) * e;
        to.PlacedFootprint.Footprint = {kStored, kW, kH, 1, kRowBytes};
        from.pResource = small_[e].Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    }
    list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * 2 + 1));
    list->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(li * 2), 2, read_.Get(),
                           slot + static_cast<uint64_t>(kImageBytes) * 2);
    return true;
}

void FlickerGpu::Queued(uint64_t value, bool ok, float cpuUs) {
    if (openKept_ < 0) return;
    Kept& q = kept_[openKept_];
    openKept_ = -1;
    if (!ok) q.seq = 0;
    q.value = value;
    q.state.store(0, std::memory_order_release);
    Read& r = reads_[nextRead_];
    r.value = value;
    r.cpuUs = cpuUs;
    r.ok = ok;
    r.state.store(1, std::memory_order_release);
    nextRead_ = (nextRead_ + 1) % kReads;
}

bool FlickerGpu::Oldest(uint64_t done, Done* out) {
    for (int k = 0; k < kReads; ++k) {
        Read& r = reads_[oldestRead_];
        if (r.state.load(std::memory_order_acquire) != 1 || r.value > done) return false;
        if (!r.ok) {
            Free();
            continue;
        }
        const uint8_t* slot = mapped_ + static_cast<size_t>(kSlotBytes) * oldestRead_;
        out->info = r.info;
        out->eye[0] = slot;
        out->eye[1] = slot + kImageBytes;
        out->pitch = kRowBytes;
        uint64_t t[2];
        std::memcpy(t, slot + kImageBytes * 2, sizeof(t));
        const double ms = ticksPerMs_ > 0 && t[1] >= t[0] ? static_cast<double>(t[1] - t[0]) / ticksPerMs_ : -1.0;
        out->gpuMs = ms < 1000.0 ? ms : -1.0;  // else not a real pair of stamps
        out->cpuUs = r.cpuUs;
        return true;
    }
    return false;
}

void FlickerGpu::Free() {
    reads_[oldestRead_].state.store(0, std::memory_order_release);
    oldestRead_ = (oldestRead_ + 1) % kReads;
}

bool FlickerGpu::Pull(const uint64_t seq[3], uint64_t done, std::vector<uint8_t> out[6], std::string* why) {
    if (!pictures_) return false;
    int at[3] = {-1, -1, -1};
    auto release = [&] {
        for (const int k : at)
            if (k >= 0) kept_[k].state.store(0, std::memory_order_release);
    };
    for (int i = 0; i < 3; ++i) {
        for (int k = 0; k < keptCount_ && at[i] < 0; ++k) {
            int free = 0;
            if (!kept_[k].state.compare_exchange_strong(free, 2, std::memory_order_acq_rel)) continue;
            if (kept_[k].seq == seq[i] && kept_[k].value <= done) at[i] = k;  // ours until released
            else kept_[k].state.store(0, std::memory_order_release);
        }
        if (at[i] >= 0) continue;
        release();
        *why = "the images were gone before they could be fetched";
        return false;
    }
    HRESULT hr = copyAlloc_->Reset();
    if (SUCCEEDED(hr)) hr = copyList_->Reset(copyAlloc_.Get(), nullptr);
    if (SUCCEEDED(hr)) {
        for (int i = 0; i < 6; ++i) {
            // In COMMON, where the headset's queue leaves them: a copy queue may read them as they are.
            D3D12_TEXTURE_COPY_LOCATION to{}, from{};
            to.pResource = copyRead_.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = quarterFp_;
            to.PlacedFootprint.Offset = quarterBytes_ * i;
            from.pResource = kept_[at[i / 2]].image[i % 2].Get();
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            copyList_->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        }
        hr = copyList_->Close();
    }
    if (FAILED(hr)) {
        release();
        *why = Failed("the pictures' copy", hr);
        return false;
    }
    ID3D12CommandList* lists[] = {copyList_.Get()};
    copyQueue_->ExecuteCommandLists(1, lists);
    copyQueue_->Signal(copyFence_.Get(), ++copyValue_);
    if (copyFence_->GetCompletedValue() < copyValue_) {
        copyFence_->SetEventOnCompletion(copyValue_, copyEvent_);
        while (WaitForSingleObject(copyEvent_, 5000) == WAIT_TIMEOUT)  // our own low-priority thread; the images must stay
            if (FAILED(device_->GetDeviceRemovedReason())) break;
    }
    release();
    uint8_t* p = nullptr;
    if (FAILED(device_->GetDeviceRemovedReason()) || FAILED(copyRead_->Map(0, nullptr, reinterpret_cast<void**>(&p)))) {
        *why = "the copy could not be read";
        return false;
    }
    const size_t row = static_cast<size_t>(qw_) * 4;
    for (int i = 0; i < 6; ++i) {
        out[i].resize(row * qh_);
        for (uint32_t y = 0; y < qh_; ++y)
            std::memcpy(out[i].data() + row * y, p + quarterBytes_ * i + static_cast<size_t>(quarterFp_.Footprint.RowPitch) * y, row);
    }
    const D3D12_RANGE none{0, 0};
    copyRead_->Unmap(0, &none);
    return true;
}

}  // namespace rv::flicker
