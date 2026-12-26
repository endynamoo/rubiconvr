// The explosion drawn into a finished eye image (boom/BoomPass.h). The way of it is sparks/SparkPass.cpp's.
#include "boom/BoomPass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

#include "blade/BladeShaders.h"
#include "boom/BoomNoise.h"
#include "boom/BoomShaders.h"
#include "common/Log.h"
#include "sparks/SparkGpu.h"
#include "sparks/SparkShaders.h"

namespace rv::boom {
namespace {

using blade::BeamConstants;
using blade::EyePicture;
using Microsoft::WRL::ComPtr;
using reload::Eye;
using sparks::Barrier;
using sparks::Set;
using sparks::SparkConstants;

struct BallConstants {
    float from[4], mid[4], box[4], grain[4], shape[4], fire[4], veil[4];
    float lobe[kLobes][4];
    float heat[kLobes / 4][4];
};
struct RingConstants {
    float from[4], box[4], grain[4], how[4];
};
struct BoomConstants {  // cbuffer Boom
    float count[4];
    float lightMore[kLightsShown][4];
    float join[4];
    BallConstants ball[kFires];
    RingConstants ring[kFires];
};
static_assert(kLobes == 12 && kFires == 6 && kLightsShown == sparks::kLights && sizeof(BallConstants) == 22 * 16 && sizeof(BoomConstants) == (5 + 6 * 22 + 6 * 4) * 16);

// A slot's part of the upload buffer: the picture's numbers, the sparks' (the eye and the lights), ours, the splinters.
constexpr UINT kPictureBytes = 512, kEyeBytes = 512, kOurBytes = (sizeof(BoomConstants) + 255u) & ~255u, kSplinterBytes = kMostSplinters * static_cast<UINT>(sizeof(Spark));
constexpr UINT kSlotBytes = (kPictureBytes + kEyeBytes + kOurBytes + kSplinterBytes + 255u) & ~255u;
static_assert(sizeof(BeamConstants) <= kPictureBytes && sizeof(SparkConstants) <= kEyeBytes);
constexpr UINT kTrailVertices = 20 * 6;  // BoomShaders.h kParts
constexpr UINT kViews = 3;               // a slot's descriptors: the scene's depth, the noise, the coarse picture
constexpr DXGI_FORMAT kHalfFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

std::mutex g_compileMutex;
bool g_compileTried = false;
struct Shaders {  // kept for the process's life
    ID3DBlob *lightVs = nullptr, *lightOwnPs = nullptr, *glowPs = nullptr, *ringVs = nullptr, *ringPs = nullptr, *ballVs = nullptr, *ballPs = nullptr, *ballHalfPs = nullptr, *joinVs = nullptr, *joinPs = nullptr, *trailVs = nullptr, *trailPs = nullptr,
             *splinterVs = nullptr, *sparkPs = nullptr;
    const NoiseCube* noise = nullptr;
    bool All() const { return lightVs && lightOwnPs && glowPs && ringVs && ringPs && ballVs && ballPs && ballHalfPs && joinVs && joinPs && trailVs && trailPs && splinterVs && sparkPs && noise; }
} g_shaders;

// The box around a flat round thing on the ground, `radius` wide and `height` high. False: not in the picture.
bool BoxOfDisc(V3 at, float radius, float height, const Eye& eye, float out[4]) {
    out[0] = out[1] = 1;
    out[2] = out[3] = -1;
    int before = 0;
    constexpr int kAround = 12;
    for (int i = 0; i < kAround * 2; ++i) {
        const float a = 6.2831853f * static_cast<float>(i % kAround) / kAround, r = radius * 1.036f;  // the corners lie outside the round one
        const V3 v = reload::ToView(eye, at + V3{r * std::cos(a), i < kAround ? 0.0f : height, r * std::sin(a)});
        if (v.z < 0.5f) continue;
        ++before;
        const float x = v.x * eye.p00 / v.z, y = v.y * eye.p11 / v.z;
        out[0] = std::min(out[0], x);
        out[1] = std::min(out[1], y);
        out[2] = std::max(out[2], x);
        out[3] = std::max(out[3], y);
    }
    if (!before) return false;
    if (before < kAround * 2) {  // the eye is over it
        out[0] = out[1] = -1;
        out[2] = out[3] = 1;
    }
    for (int k = 0; k < 4; ++k) out[k] = std::clamp(out[k], -1.0f, 1.0f);
    return out[0] < out[2] && out[1] < out[3];
}

}  // namespace

bool BoomPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_shaders.All()) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("boom: the shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    const std::string text = std::string(blade::kBladeHlsl) + sparks::kSparkHlsl + kBoomHlsl;
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(text.data(), text.size(), "rubiconvr_boom.hlsl", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string said = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message");
        Log("boom: %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), said.c_str());
        return false;
    };
    if (!one("LightVS", "vs_5_0", &g_shaders.lightVs) || !one("LightOwnPS", "ps_5_0", &g_shaders.lightOwnPs) || !one("GlowPS", "ps_5_0", &g_shaders.glowPs) ||
        !one("RingVS", "vs_5_0", &g_shaders.ringVs) || !one("RingPS", "ps_5_0", &g_shaders.ringPs) || !one("BallVS", "vs_5_0", &g_shaders.ballVs) ||
        !one("BallPS", "ps_5_0", &g_shaders.ballPs) || !one("BallHalfPS", "ps_5_0", &g_shaders.ballHalfPs) || !one("JoinVS", "vs_5_0", &g_shaders.joinVs) ||
        !one("JoinPS", "ps_5_0", &g_shaders.joinPs) || !one("TrailVS", "vs_5_0", &g_shaders.trailVs) || !one("TrailPS", "ps_5_0", &g_shaders.trailPs) ||
        !one("SplinterVS", "vs_5_0", &g_shaders.splinterVs) || !one("SparkPS", "ps_5_0", &g_shaders.sparkPs))
        return false;
    g_shaders.noise = new NoiseCube(MakeNoise());
    return true;
}

void BoomPass::Release() {
    made_ = linear_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    srvs_.Reset();
    rtvs_.Reset();
    noise_.Reset();
    half_.Reset();
    readback_.Reset();
    upload_.Reset();
    splinter_.Reset();
    trail_.Reset();
    join_.Reset();
    ballHalf_.Reset();
    ball_.Reset();
    ring_.Reset();
    glow_.Reset();
    lightOwn_.Reset();
    root_.Reset();
    device_.Reset();
    mapped_ = nullptr;
    readMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool BoomPass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
    Release();
    if (!device || !width || !height || !Compile()) return false;
    format_ = format;
    view_ = sparks::SrgbView(format);
    linear_ = view_ != DXGI_FORMAT_UNKNOWN;
    if (!linear_) view_ = format;
    width_ = width;
    height_ = height;
    const char* what = "";
    if (!MakeAll(device, &what)) {
        Log("boom: it cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

// The cube onto the card, by a queue of our own that is waited for: this is our slow thread. It ends in COMMON, from which a shader may
// read it as it is.
bool BoomPass::MakeNoiseTexture(const char** what) {
    *what = "the noise's texture";
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    td.Width = td.Height = kNoiseSide;
    td.DepthOrArraySize = kNoiseSide;
    td.MipLevels = kNoiseMips;
    td.Format = DXGI_FORMAT_R8G8_UNORM;
    td.SampleDesc.Count = 1;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(noise_.GetAddressOf())))) return false;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print[kNoiseMips]{};
    UINT64 total = 0;
    device_->GetCopyableFootprints(&td, 0, kNoiseMips, 0, print, nullptr, nullptr, &total);
    ComPtr<ID3D12Resource> up;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    void* m = nullptr;
    const D3D12_RANGE none{0, 0};
    if (FAILED(sparks::Buffer(device_.Get(), D3D12_HEAP_TYPE_UPLOAD, total, &up)) || FAILED(up->Map(0, &none, &m)) || FAILED(device_->CreateCommandQueue(&qd, IID_PPV_ARGS(queue.GetAddressOf()))) ||
        FAILED(device_->CreateCommandAllocator(qd.Type, IID_PPV_ARGS(allocator.GetAddressOf()))) ||
        FAILED(device_->CreateCommandList(0, qd.Type, allocator.Get(), nullptr, IID_PPV_ARGS(list.GetAddressOf()))) || FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()))))
        return false;
    for (UINT i = 0; i < kNoiseMips; ++i) {
        const D3D12_SUBRESOURCE_FOOTPRINT& f = print[i].Footprint;
        const uint8_t* from = g_shaders.noise->mip[i].data();
        uint8_t* to = static_cast<uint8_t*>(m) + print[i].Offset;
        for (UINT z = 0; z < f.Depth; ++z)
            for (UINT y = 0; y < f.Height; ++y) std::memcpy(to + (static_cast<size_t>(z) * f.Height + y) * f.RowPitch, from + (static_cast<size_t>(z) * f.Height + y) * f.Width * 2, static_cast<size_t>(f.Width) * 2);
        D3D12_TEXTURE_COPY_LOCATION a{}, b{};
        a.pResource = noise_.Get();
        a.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        a.SubresourceIndex = i;
        b.pResource = up.Get();
        b.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        b.PlacedFootprint = print[i];
        list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    }
    if (FAILED(list->Close())) return false;
    ID3D12CommandList* lists[] = {list.Get()};
    queue->ExecuteCommandLists(1, lists);
    queue->Signal(fence.Get(), 1);
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!done) return false;
    fence->SetEventOnCompletion(1, done);
    const DWORD waited = WaitForSingleObject(done, 5000);
    CloseHandle(done);
    if (waited == WAIT_OBJECT_0) return SUCCEEDED(device_->GetDeviceRemovedReason());
    // The card did not answer: what it may still read is never freed.
    up.Detach();
    queue.Detach();
    allocator.Detach();
    list.Detach();
    fence.Detach();
    noise_.Detach();
    return false;
}

bool BoomPass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    D3D12_DESCRIPTOR_RANGE range[kViews]{};  // t0 the scene's depth, t2 the noise, t3 the coarse picture
    for (UINT i = 0; i < kViews; ++i) {
        range[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range[i].NumDescriptors = 1;
        range[i].BaseShaderRegister = i ? i + 1 : 0;
        range[i].OffsetInDescriptorsFromTableStart = i;
    }
    D3D12_ROOT_PARAMETER params[5]{};
    for (UINT i = 0; i < 3; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[i].Descriptor.ShaderRegister = i;
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable.NumDescriptorRanges = kViews;
    params[3].DescriptorTable.pDescriptorRanges = range;
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[4].Descriptor.ShaderRegister = 1;
    params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_STATIC_SAMPLER_DESC samplers[2]{};
    samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[0].AddressU = samplers[0].AddressV = samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samplers[1].AddressU = samplers[1].AddressV = samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    samplers[1].ShaderRegister = 1;
    for (D3D12_STATIC_SAMPLER_DESC& s : samplers) {
        s.MaxLOD = D3D12_FLOAT32_MAX;
        s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 5;
    rd.pParameters = params;
    rd.NumStaticSamplers = 2;
    rd.pStaticSamplers = samplers;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    enum class Mix { Light, Own, Over, Gather };
    auto pipeline = [&](const char* name, ID3DBlob* vs, ID3DBlob* ps, Mix mix, ComPtr<ID3D12PipelineState>* out) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get();
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        // Light: 1 - (1 - picture) * (1 - ours). Own: picture * (1 + ours). Over: ours + picture * what our second value leaves of it. The picture's
        // own alpha stays. Gather, into the coarse picture: ours + its * (1 - what ours hides), alpha too.
        D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
        blend.BlendEnable = TRUE;
        blend.SrcBlend = mix == Mix::Own ? D3D12_BLEND_DEST_COLOR : D3D12_BLEND_ONE;
        blend.DestBlend = mix == Mix::Light ? D3D12_BLEND_INV_SRC_COLOR : mix == Mix::Own ? D3D12_BLEND_ONE : mix == Mix::Over ? D3D12_BLEND_SRC1_COLOR : D3D12_BLEND_INV_SRC_ALPHA;
        blend.BlendOp = D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
        blend.DestBlendAlpha = D3D12_BLEND_ONE;
        blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        if (mix == Mix::Gather) {
            blend.SrcBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        pd.SampleMask = 0xFFFFFFFFu;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = mix == Mix::Gather ? kHalfFormat : view_;
        pd.SampleDesc.Count = 1;
        return ok(name, device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
    };
    if (!pipeline("the light's pipeline", g_shaders.lightVs, g_shaders.lightOwnPs, Mix::Own, &lightOwn_) || !pipeline("the glow's pipeline", g_shaders.lightVs, g_shaders.glowPs, Mix::Light, &glow_) ||
        !pipeline("the ring's pipeline", g_shaders.ringVs, g_shaders.ringPs, Mix::Over, &ring_) || !pipeline("the fire's pipeline", g_shaders.ballVs, g_shaders.ballPs, Mix::Over, &ball_) ||
        !pipeline("the coarse fire's pipeline", g_shaders.ballVs, g_shaders.ballHalfPs, Mix::Gather, &ballHalf_) || !pipeline("the coarse fire's pipeline", g_shaders.joinVs, g_shaders.joinPs, Mix::Over, &join_) ||
        !pipeline("the trails' pipeline", g_shaders.trailVs, g_shaders.trailPs, Mix::Over, &trail_) || !pipeline("the splinters' pipeline", g_shaders.splinterVs, g_shaders.sparkPs, Mix::Light, &splinter_))
        return false;

    if (!ok("a descriptor heap", sparks::Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots + 1, false, &rtvs_)) ||
        !ok("a descriptor heap", sparks::Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots * kViews, true, &srvs_)) || !MakeNoiseTexture(what))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    // The coarse picture: one for all, the lists run one after the other.
    D3D12_RESOURCE_DESC hd{};
    hd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    hd.Width = (width_ + 1) / 2;
    hd.Height = (height_ + 1) / 2;
    hd.DepthOrArraySize = 1;
    hd.MipLevels = 1;
    hd.Format = kHalfFormat;
    hd.SampleDesc.Count = 1;
    hd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_CLEAR_VALUE nothing{};
    nothing.Format = kHalfFormat;
    if (!ok("the coarse picture", device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &hd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &nothing, IID_PPV_ARGS(half_.GetAddressOf())))) return false;
    D3D12_CPU_DESCRIPTOR_HANDLE halfRtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
    halfRtv.ptr += static_cast<SIZE_T>(kSlots) * rtvStep_;
    device->CreateRenderTargetView(half_.Get(), nullptr, halfRtv);
    D3D12_SHADER_RESOURCE_VIEW_DESC nd{};
    nd.Format = DXGI_FORMAT_R8G8_UNORM;
    nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    nd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    nd.Texture3D.MipLevels = kNoiseMips;
    for (int i = 0; i < kSlots; ++i) {
        D3D12_CPU_DESCRIPTOR_HANDLE at = srvs_->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(kViews * static_cast<UINT>(i) + 1) * srvStep_;
        device->CreateShaderResourceView(noise_.Get(), &nd, at);
        at.ptr += srvStep_;
        device->CreateShaderResourceView(half_.Get(), nullptr, at);
    }

    const D3D12_RANGE none{0, 0};
    void *m = nullptr, *back = nullptr;
    if (!ok("the upload buffer", sparks::Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kSlotBytes} * kSlots, &upload_)) || !ok("the upload buffer", upload_->Map(0, &none, &m))) return false;
    mapped_ = static_cast<uint8_t*>(m);
    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) ||
        !ok("the readback buffer", sparks::Buffer(device, D3D12_HEAP_TYPE_READBACK, 2 * kSlots * sizeof(uint64_t), &readback_)) || !ok("the readback buffer", readback_->Map(0, nullptr, &back)) ||
        !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    readMapped_ = static_cast<const uint8_t*>(back);
    for (Slot& s : slots_) {
        if (!ok("a command allocator", device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(s.list.GetAddressOf()))) ||
            !ok("a command list", s.list->Close()))
            return false;
    }
    return true;
}

// The one unused for longest.
int BoomPass::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool BoomPass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool BoomPass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

double BoomPass::GpuMs() {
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
        gpuMs_ = gpuMs_ > 0 ? gpuMs_ * 0.8 + ms * 0.2 : ms;
    }
    return gpuMs_;
}

void BoomPass::Record(Slot& s, int index, const EyePicture& to, const Shown& shown) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);

    // The numbers.
    const blade::Size picture{static_cast<float>(width_), static_cast<float>(height_)};
    blade::Size depth = picture;
    D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    vd.Texture2D.MipLevels = 1;
    vd.Format = DXGI_FORMAT_R32_FLOAT;
    if (to.depth) {
        const D3D12_RESOURCE_DESC dd = to.depth->GetDesc();
        vd.Format = sparks::DepthView(dd.Format);
        depth = {static_cast<float>(dd.Width), static_cast<float>(dd.Height)};
    }
    const UINT64 base = static_cast<UINT64>(index) * kSlotBytes, gpu = upload_->GetGPUVirtualAddress();
    BeamConstants k{};
    blade::PutPicture(&k, to.eye, to.lens, to.depth != nullptr, picture, depth, linear_);
    std::memcpy(mapped_ + base, &k, sizeof(k));
    SparkConstants w{};
    BoomConstants x{};
    Set(w.eyeAt, to.eye.pos, shown.clock);
    Set(w.eyeRight, to.eye.right, 1.0f);
    Set(w.eyeUp, to.eye.up, 1.3f);
    Set(w.eyeAhead, to.eye.forward, 1.0f);
    UINT lights = 0;
    for (int i = 0; i < std::min(shown.lights, kLightsShown) && to.depth; ++i) {
        const Glow& l = shown.light[i];
        const V3 at = reload::ToView(to.eye, l.at);
        if (!Finite(at) || !sparks::BoxOf(at, l.reach, to.eye, w.lightBox[lights])) continue;
        Set(w.lightAt[lights], at, l.reach);
        w.lightHow[lights][0] = l.ground;
        x.lightMore[lights][0] = l.air;
        ++lights;
    }
    // The fires that are in the picture.
    UINT balls = 0;
    x.join[0] = x.join[1] = 1;
    x.join[2] = x.join[3] = -1;
    for (int i = 0; i < std::min(shown.balls, kFires); ++i) {
        const Ball& b = shown.ball[i];
        BallConstants& o = x.ball[balls];
        const V3 middle = reload::ToView(to.eye, b.origin + b.middle);
        if (!Finite(middle) || !(b.bound > 0) || !(b.dense > 0) || !sparks::BoxOf(middle, b.bound, to.eye, o.box)) continue;
        Set(o.from, to.eye.pos - b.origin, b.bound);
        Set(o.mid, b.middle, b.dense);
        Set(o.grain, b.grain, b.tiles);
        const float shape[4] = {b.swell, b.soft, b.worn, b.join}, fire[4] = {b.bright, b.mottle, b.bounce, static_cast<float>(b.lobes)}, veil[4] = {b.veil, b.open, b.whole, static_cast<float>(shown.steps)};
        std::memcpy(o.shape, shape, sizeof(shape));
        std::memcpy(o.fire, fire, sizeof(fire));
        std::memcpy(o.veil, veil, sizeof(veil));
        for (int n = 0; n < kLobes; ++n) {
            Set(o.lobe[n], b.lobe[n], b.radius[n]);
            o.heat[n / 4][n % 4] = b.heat[n];
        }
        for (float& e : o.box) e = std::clamp(e, -1.0f, 1.0f);
        for (int side = 0; side < 2; ++side) {
            x.join[side] = std::min(x.join[side], o.box[side]);
            x.join[side + 2] = std::max(x.join[side + 2], o.box[side + 2]);
        }
        ++balls;
    }
    UINT rings = 0;
    for (int i = 0; i < std::min(shown.rings, kFires); ++i) {
        const Ring& r = shown.ring[i];
        RingConstants& o = x.ring[rings];
        if (!Finite(r.at) || !BoxOfDisc(r.at, r.radius + r.width, r.height, to.eye, o.box)) continue;
        Set(o.from, to.eye.pos - r.at, r.radius);
        Set(o.grain, r.grain, 0.16f / std::max(r.width, 0.2f));
        const float how[4] = {r.width, r.height, r.much, r.warm};
        std::memcpy(o.how, how, sizeof(how));
        ++rings;
    }
    x.count[0] = static_cast<float>(balls);
    x.count[1] = static_cast<float>(rings);
    x.count[2] = 2.0f / (picture.w * std::max(to.eye.p00, 0.01f));
    x.count[3] = 1.0f;
    std::memcpy(mapped_ + base + kPictureBytes, &w, sizeof(w));
    std::memcpy(mapped_ + base + kPictureBytes + kEyeBytes, &x, sizeof(x));
    const UINT splinters = static_cast<UINT>(std::clamp(shown.splinters, 0, kMostSplinters)), trails = std::min(static_cast<UINT>(std::max(shown.trails, 0)), splinters);
    std::memcpy(mapped_ + base + kPictureBytes + kEyeBytes + kOurBytes, shown.splinter, splinters * sizeof(Spark));

    // The picture becomes the target; the scene's depth becomes readable, unless it is already.
    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    D3D12_RESOURCE_BARRIER bars[2];
    UINT n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (turnDepth) bars[n++] = Barrier(to.depth, to.depthState, kReadable, 0);  // its depth, not its stencil
    list->ResourceBarrier(n, bars);

    // Made anew each time: the game may have made another picture at the same address since.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart(), srv = srvs_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
    srv.ptr += static_cast<SIZE_T>(kViews * static_cast<UINT>(index)) * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(kViews * static_cast<UINT>(index)) * srvStep_;
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read
    D3D12_RENDER_TARGET_VIEW_DESC wd{};
    wd.Format = view_;
    wd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(to.image, &wd, rtv);
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootConstantBufferView(0, gpu + base);
    list->SetGraphicsRootConstantBufferView(1, gpu + base + kPictureBytes);
    list->SetGraphicsRootConstantBufferView(2, gpu + base + kPictureBytes + kEyeBytes);
    list->SetGraphicsRootDescriptorTable(3, srvGpu);
    list->SetGraphicsRootShaderResourceView(4, gpu + base + kPictureBytes + kEyeBytes + kOurBytes);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto draw = [&](ID3D12PipelineState* p, UINT vertices, UINT count) {
        if (!count) return;
        list->SetPipelineState(p);
        list->DrawInstanced(vertices, count, 0, 0);
    };
    if (shown.halved && balls) {
        const D3D12_RESOURCE_BARRIER on = Barrier(half_.Get(), kReadable, D3D12_RESOURCE_STATE_RENDER_TARGET), off = Barrier(half_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kReadable);
        D3D12_CPU_DESCRIPTOR_HANDLE halfRtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
        halfRtv.ptr += static_cast<SIZE_T>(kSlots) * rtvStep_;
        const float nothing[4] = {};
        // Half a picture's size, also when that is an odd number: its pixel n lies at 2n + 1 of the whole one's.
        const D3D12_VIEWPORT viewport{0, 0, picture.w * 0.5f, picture.h * 0.5f, 0, 1};
        const D3D12_RECT all{0, 0, static_cast<LONG>((width_ + 1) / 2), static_cast<LONG>((height_ + 1) / 2)};
        list->ResourceBarrier(1, &on);
        list->OMSetRenderTargets(1, &halfRtv, FALSE, nullptr);
        list->ClearRenderTargetView(halfRtv, nothing, 0, nullptr);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &all);
        draw(ballHalf_.Get(), 6, balls);
        list->ResourceBarrier(1, &off);
    }
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, picture.w, picture.h, 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    draw(lightOwn_.Get(), 6, lights);
    draw(ring_.Get(), 6, rings);
    if (shown.halved) draw(join_.Get(), 6, balls ? 1 : 0);
    else draw(ball_.Get(), 6, balls);
    draw(trail_.Get(), kTrailVertices, trails);
    draw(splinter_.Get(), 6, splinters);
    draw(glow_.Get(), 6, lights);  // the haze is before all of it

    n = 0;
    bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (turnDepth) bars[n++] = Barrier(to.depth, kReadable, to.depthState, 0);
    list->ResourceBarrier(n, bars);
    if (to.timed) {
        list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, readback_.Get(), query * sizeof(uint64_t));
    }
}

bool BoomPass::Draw(ID3D12CommandQueue* queue, const EyePicture& to, const Shown& shown) {
    why_ = "";
    if (!made_ || !queue || !to.image) {
        why_ = "there is nothing to draw it with";
        return false;
    }
    if (shown.balls <= 0 && shown.splinters <= 0 && shown.rings <= 0 && !(shown.lights > 0 && to.depth)) return true;  // nothing to do is no failure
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
    Record(s, index, to, shown);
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

}  // namespace rv::boom
