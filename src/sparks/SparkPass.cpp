// The sparks drawn into a finished eye image (sparks/SparkPass.h). The way of it is slash/SlashPass.cpp's.
#include "sparks/SparkPass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

#include "blade/BladeShaders.h"
#include "common/Log.h"
#include "sparks/SparkShaders.h"

namespace rv::sparks {
namespace {

using blade::BeamConstants;
using blade::EyePicture;
using Microsoft::WRL::ComPtr;

struct SparkConstants {  // cbuffer Sparks
    float eyeAt[4], eyeRight[4], eyeUp[4], eyeAhead[4];
    float lightAt[kLights][4], lightBox[kLights][4], lightHow[kLights][4];
    float lineA[kLines][4], lineB[kLines][4];
};
static_assert(sizeof(SparkConstants) == 21 * 16 && kLights == 3 && kLines == 4 && kSamples == 96);

// A slot's part of the upload buffer: the picture's numbers, ours, the sparks.
constexpr UINT kPictureBytes = 512, kOurBytes = 512, kSparkBytes = (kMost + kFlares) * static_cast<UINT>(sizeof(Spark));
constexpr UINT kSlotBytes = (kPictureBytes + kOurBytes + kSparkBytes + 255u) & ~255u;
static_assert(sizeof(BeamConstants) <= kPictureBytes && sizeof(SparkConstants) <= kOurBytes);
// One answer: 4 rows of 96 places, 16 bytes each.
constexpr DXGI_FORMAT kAnswerFormat = DXGI_FORMAT_R32G32B32A32_FLOAT;
constexpr UINT kAnswerRow = kSamples * 16, kAnswerBytes = kAnswerRow * kLines;
static_assert(kAnswerRow % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0 && kAnswerBytes % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0);

std::mutex g_compileMutex;
bool g_compileTried = false;
struct Shaders {  // kept for the process's life
    ID3DBlob *sparkVs = nullptr, *sparkPs = nullptr, *lightVs = nullptr, *lightOwnPs = nullptr, *lightPs = nullptr, *askVs = nullptr, *askPs = nullptr;
    bool All() const { return sparkVs && sparkPs && lightVs && lightOwnPs && lightPs && askVs && askPs; }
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

// The view that blends in linear light (slash/SlashPass.cpp).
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
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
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

void Set(float out[4], V3 v, float w) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}

// Where in the picture a light can reach anything: the box around its ball as the eye sees it. False: nowhere.
bool BoxOf(V3 at, float reach, const Eye& eye, float out[4]) {
    out[0] = out[1] = -1;
    out[2] = out[3] = 1;
    if (at.z + reach < 0.3f) return false;
    // In one plane through the eye: the two lines that touch the ball. One that goes beside or behind the eye bounds nothing.
    auto side = [&](float across, float lens, float* lo, float* hi) {
        const float d2 = across * across + at.z * at.z;
        if (!(d2 > reach * reach * 1.0001f)) return;  // the eye is in it
        const float middle = std::atan2(across, at.z), half = std::asin(reach / std::sqrt(d2));
        if (middle - half > -1.5f) *lo = std::max(*lo, middle - half < 1.5f ? std::tan(middle - half) * lens : 1.0f);
        if (middle + half < 1.5f) *hi = std::min(*hi, middle + half > -1.5f ? std::tan(middle + half) * lens : -1.0f);
    };
    side(at.x, eye.p00, &out[0], &out[2]);
    side(at.y, eye.p11, &out[1], &out[3]);
    return out[0] < out[2] && out[1] < out[3];
}

}  // namespace

bool SparkPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_shaders.All()) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("sparks: their shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    const std::string text = std::string(blade::kBladeHlsl) + kSparkHlsl;
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(text.data(), text.size(), "rubiconvr_sparks.hlsl", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out,
                                   errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string said = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message");
        Log("sparks: their %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), said.c_str());
        return false;
    };
    return one("SparkVS", "vs_5_0", &g_shaders.sparkVs) && one("SparkPS", "ps_5_0", &g_shaders.sparkPs) && one("LightVS", "vs_5_0", &g_shaders.lightVs) &&
           one("LightOwnPS", "ps_5_0", &g_shaders.lightOwnPs) && one("LightPS", "ps_5_0", &g_shaders.lightPs) && one("AskVS", "vs_5_0", &g_shaders.askVs) &&
           one("AskPS", "ps_5_0", &g_shaders.askPs);
}

void SparkPass::Release() {
    made_ = linear_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset();
    times_.Reset();
    srvs_.Reset();
    rtvs_.Reset();
    asked_.Reset();
    answers_.Reset();
    readback_.Reset();
    upload_.Reset();
    ask_.Reset();
    light_.Reset();
    lightOwn_.Reset();
    sparks_.Reset();
    root_.Reset();
    device_.Reset();
    mapped_ = nullptr;
    readMapped_ = answersMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool SparkPass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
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
        Log("sparks: they cannot be drawn at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool SparkPass::MakeAll(ID3D12Device* device, const char** what) {
    device_ = device;
    auto ok = [&](const char* name, HRESULT hr) {
        *what = name;
        return SUCCEEDED(hr);
    };
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER params[4]{};
    for (UINT i = 0; i < 2; ++i) {
        params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[i].Descriptor.ShaderRegister = i;
        params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable.NumDescriptorRanges = 1;
    params[2].DescriptorTable.pDescriptorRanges = &range;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[3].Descriptor.ShaderRegister = 1;
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    D3D12_ROOT_SIGNATURE_DESC rd{};
    rd.NumParameters = 4;
    rd.pParameters = params;
    D3D12_STATIC_SAMPLER_DESC nearest{};
    nearest.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    nearest.AddressU = nearest.AddressV = nearest.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    nearest.MaxLOD = D3D12_FLOAT32_MAX;
    nearest.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rd.NumStaticSamplers = 1;
    rd.pStaticSamplers = &nearest;
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())) ||
        !ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf()))))
        return false;

    enum class Mix { Light, Own, None };
    auto pipeline = [&](const char* name, ID3DBlob* vs, ID3DBlob* ps, Mix mix, DXGI_FORMAT target, ComPtr<ID3D12PipelineState>* out) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get();
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& blend = pd.BlendState.RenderTarget[0];
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (mix != Mix::None) {
            // Light: 1 - (1 - picture) * (1 - ours): never darker, never cut off. Own: picture * (1 + ours). The picture's own alpha stays.
            blend.BlendEnable = TRUE;
            blend.SrcBlend = mix == Mix::Light ? D3D12_BLEND_ONE : D3D12_BLEND_DEST_COLOR;
            blend.DestBlend = mix == Mix::Light ? D3D12_BLEND_INV_SRC_COLOR : D3D12_BLEND_ONE;
            blend.BlendOp = D3D12_BLEND_OP_ADD;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        }
        pd.SampleMask = 0xFFFFFFFFu;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = target;
        pd.SampleDesc.Count = 1;
        return ok(name, device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
    };
    if (!pipeline("the sparks' pipeline", g_shaders.sparkVs, g_shaders.sparkPs, Mix::Light, view_, &sparks_) ||
        !pipeline("the light's pipeline", g_shaders.lightVs, g_shaders.lightOwnPs, Mix::Own, view_, &lightOwn_) ||
        !pipeline("the light's pipeline", g_shaders.lightVs, g_shaders.lightPs, Mix::Light, view_, &light_) ||
        !pipeline("the question's pipeline", g_shaders.askVs, g_shaders.askPs, Mix::None, kAnswerFormat, &ask_))
        return false;

    if (!ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots + 1, false, &rtvs_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots, true, &srvs_)))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    // What the question is drawn into: one for all, the lists run one after the other.
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = kSamples;
    td.Height = kLines;
    td.DepthOrArraySize = 1;
    td.MipLevels = 1;
    td.Format = kAnswerFormat;
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    if (!ok("the question's target", device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_SOURCE, nullptr, IID_PPV_ARGS(asked_.GetAddressOf()))))
        return false;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(kSlots) * rtvStep_;
    device->CreateRenderTargetView(asked_.Get(), nullptr, rtv);

    const D3D12_RANGE none{0, 0};
    void *m = nullptr, *back = nullptr, *answers = nullptr;
    if (!ok("the upload buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kSlotBytes} * kSlots, &upload_)) || !ok("the upload buffer", upload_->Map(0, &none, &m)))
        return false;
    mapped_ = static_cast<uint8_t*>(m);
    D3D12_QUERY_HEAP_DESC qd{};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 2 * kSlots;
    if (!ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(times_.GetAddressOf()))) ||
        !ok("the readback buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, 2 * kSlots * sizeof(uint64_t), &readback_)) ||
        !ok("the readback buffer", readback_->Map(0, nullptr, &back)) ||
        !ok("the answers' buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, UINT64{kAnswerBytes} * kSlots, &answers_)) ||
        !ok("the answers' buffer", answers_->Map(0, nullptr, &answers)) ||
        !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence_.GetAddressOf()))))
        return false;
    readMapped_ = static_cast<const uint8_t*>(back);
    answersMapped_ = static_cast<const uint8_t*>(answers);
    for (Slot& s : slots_) {
        if (!ok("a command allocator", device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(s.allocator.GetAddressOf()))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(s.list.GetAddressOf()))) ||
            !ok("a command list", s.list->Close()))
            return false;
    }
    return true;
}

// The one unused for longest.
int SparkPass::FreeSlot() const {
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;  // the device was removed
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}

bool SparkPass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_)
        if (s.value <= done) ++free;
    return free >= n;
}

bool SparkPass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}

double SparkPass::GpuMs() {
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

bool SparkPass::Take(Answer* out) {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int first = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].asked && slots_[i].value && slots_[i].value <= done && (first < 0 || slots_[i].value < slots_[first].value)) first = i;
    if (first < 0) return false;
    Slot& s = slots_[first];
    s.asked = false;
    out->ask = s.ask;
    out->eye = s.eye;
    out->depth = s.depth;
    std::memcpy(out->z, answersMapped_ + static_cast<size_t>(first) * kAnswerBytes, sizeof(out->z));
    static_assert(sizeof(Answer::z) == kAnswerBytes);
    return true;
}

void SparkPass::Record(Slot& s, int index, const EyePicture& to, const Shown& shown, const Config& c, bool ask) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);
    const bool draws = shown.count > 0 || (shown.lights > 0 && to.depth);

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
        vd.Format = DepthView(dd.Format);
        depth = {static_cast<float>(dd.Width), static_cast<float>(dd.Height)};
    }
    const UINT64 base = static_cast<UINT64>(index) * kSlotBytes, gpu = upload_->GetGPUVirtualAddress();
    BeamConstants k{};
    blade::PutPicture(&k, to.eye, to.lens, to.depth != nullptr, picture, depth, linear_);
    std::memcpy(mapped_ + base, &k, sizeof(k));
    SparkConstants w{};
    Set(w.eyeAt, to.eye.pos, shown.clock);
    Set(w.eyeRight, to.eye.right, c.glow);
    Set(w.eyeUp, to.eye.up, c.bright);
    Set(w.eyeAhead, to.eye.forward, c.size);
    UINT lights = 0;
    for (int i = 0; i < std::min(shown.lights, kLights) && to.depth; ++i) {
        const V3 at = reload::ToView(to.eye, shown.light[i].at);
        if (!Finite(at) || !BoxOf(at, shown.light[i].reach, to.eye, w.lightBox[lights])) continue;
        Set(w.lightAt[lights], at, shown.light[i].reach);
        w.lightHow[lights][0] = shown.light[i].power;
        ++lights;
    }
    if (ask) {
        for (int i = 0; i < std::min(shown.ask.lines, kLines); ++i) {
            Set(w.lineA[i], reload::ToView(to.eye, shown.ask.a[i]), 0);
            Set(w.lineB[i], reload::ToView(to.eye, shown.ask.b[i]), 0);
        }
        s.ask = shown.ask;
        s.eye = to.eye;
        s.depth = depth;
    }
    std::memcpy(mapped_ + base + kPictureBytes, &w, sizeof(w));
    const UINT count = static_cast<UINT>(std::clamp(shown.count, 0, kMost + kFlares));
    std::memcpy(mapped_ + base + kPictureBytes + kOurBytes, shown.spark, count * sizeof(Spark));

    // The picture becomes the target; the scene's depth becomes readable, unless it is already.
    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    D3D12_RESOURCE_BARRIER bars[3];
    UINT n = 0;
    if (draws) bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (turnDepth) bars[n++] = Barrier(to.depth, to.depthState, kReadable, 0);  // its depth, not its stencil
    if (ask) bars[n++] = Barrier(asked_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (n) list->ResourceBarrier(n, bars);

    // Made anew each time: the game may have made another picture at the same address since.
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = rtvs_->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE srv = srvs_->GetCPUDescriptorHandleForHeapStart();
    srv.ptr += static_cast<SIZE_T>(index) * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(index) * srvStep_;
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootConstantBufferView(0, gpu + base);
    list->SetGraphicsRootConstantBufferView(1, gpu + base + kPictureBytes);
    list->SetGraphicsRootDescriptorTable(2, srvGpu);
    list->SetGraphicsRootShaderResourceView(3, gpu + base + kPictureBytes + kOurBytes);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (ask) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv0;
        rtv.ptr += static_cast<SIZE_T>(kSlots) * rtvStep_;
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(kSamples), static_cast<float>(kLines), 0, 1};
        const D3D12_RECT whole{0, 0, kSamples, kLines};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &whole);
        list->SetPipelineState(ask_.Get());
        list->DrawInstanced(3, 1, 0, 0);
        const D3D12_RESOURCE_BARRIER back = Barrier(asked_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &back);
        D3D12_TEXTURE_COPY_LOCATION from{}, into{};
        from.pResource = asked_.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        into.pResource = answers_.Get();
        into.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        into.PlacedFootprint.Offset = static_cast<UINT64>(index) * kAnswerBytes;
        into.PlacedFootprint.Footprint = {kAnswerFormat, kSamples, kLines, 1, kAnswerRow};
        list->CopyTextureRegion(&into, 0, 0, 0, &from, nullptr);
    }
    if (draws) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv0;
        rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
        D3D12_RENDER_TARGET_VIEW_DESC wd{};
        wd.Format = view_;
        wd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device_->CreateRenderTargetView(to.image, &wd, rtv);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const D3D12_VIEWPORT viewport{0, 0, picture.w, picture.h, 0, 1};
        const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &whole);
        if (lights) {
            list->SetPipelineState(lightOwn_.Get());
            list->DrawInstanced(6, lights, 0, 0);
            list->SetPipelineState(light_.Get());
            list->DrawInstanced(6, lights, 0, 0);
        }
        if (count) {
            list->SetPipelineState(sparks_.Get());
            list->DrawInstanced(6, count, 0, 0);
        }
    }

    n = 0;
    if (draws) bars[n++] = Barrier(to.image, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (turnDepth) bars[n++] = Barrier(to.depth, kReadable, to.depthState, 0);
    if (n) list->ResourceBarrier(n, bars);
    if (to.timed) {
        list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query + 1);
        list->ResolveQueryData(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query, 2, readback_.Get(), query * sizeof(uint64_t));
    }
}

bool SparkPass::Draw(ID3D12CommandQueue* queue, const EyePicture& to, const Shown& shown, const Config& c, bool ask) {
    why_ = "";
    if (!made_ || !queue || !to.image) {
        why_ = "there is nothing to draw it with";
        return false;
    }
    ask = ask && to.depth && shown.ask.lines > 0;
    if (!ask && shown.count <= 0 && !(shown.lights > 0 && to.depth)) return true;  // nothing to do is no failure
    const int index = FreeSlot();
    if (index < 0) {
        why_ = "the GPU is still busy with the earlier ones";
        return false;
    }
    Slot& s = slots_[index];
    s.timed = s.asked = false;
    if (FAILED(s.allocator->Reset()) || FAILED(s.list->Reset(s.allocator.Get(), nullptr))) {
        why_ = "the command list was not reset";
        return false;
    }
    Record(s, index, to, shown, c, ask);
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
    s.asked = ask;
    return true;
}

}  // namespace rv::sparks
