// What the game does not draw of an enemy in pieces: see wreck/WreckPass.h. Written for this mod; the frame around it (shaders compiled by the
// system's compiler, slots, timers) follows sparks/SparkPass.cpp, the measured light reload/MagDraw.cpp.
#include "wreck/WreckPass.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "common/Log.h"
#include "reload/MagMotion.h"
#include "wreck/WreckShaders.h"

namespace rv::wreck {
namespace {

using Microsoft::WRL::ComPtr;
using EyeV3 = camwrite::V3;

constexpr UINT kEyeBytes = 256, kShotBytes = 256;
constexpr UINT kRowsBytes = WreckPass::kMostShots * WreckPass::kMostPieces * 48;
constexpr UINT kSlotBytes = ((kEyeBytes + kShotBytes * WreckPass::kMostShots + kRowsBytes) + 255) & ~255u;
constexpr UINT kPatch = 8, kLooks = 8, kPatchBytes = 2048;  // eight rows of 256 bytes
constexpr DXGI_FORMAT kOwnDepth = DXGI_FORMAT_D32_FLOAT;

std::mutex g_compileMutex;
bool g_compileTried = false;
ID3DBlob *g_vs = nullptr, *g_body = nullptr, *g_face = nullptr;  // kept for the process's life

D3D12_RESOURCE_BARRIER Barrier(ID3D12Resource* r, uint32_t before, uint32_t after, UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, subresource, static_cast<D3D12_RESOURCE_STATES>(before), static_cast<D3D12_RESOURCE_STATES>(after)};
    return b;
}
DXGI_FORMAT DepthView(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}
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
// One pixel's colour, a display's values. False: a format not known here.
bool PixelOf(DXGI_FORMAT f, const uint8_t* p, float out[3]) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: out[0] = p[0] / 255.0f, out[1] = p[1] / 255.0f, out[2] = p[2] / 255.0f; return true;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: out[0] = p[2] / 255.0f, out[1] = p[1] / 255.0f, out[2] = p[0] / 255.0f; return true;
        case DXGI_FORMAT_R10G10B10A2_UNORM: {
            uint32_t v;
            std::memcpy(&v, p, 4);
            for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(v >> i * 10 & 1023) / 1023.0f;
            return true;
        }
        default: return false;
    }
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
    return device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, heap == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                           IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}
HRESULT Heap(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible, ComPtr<ID3D12DescriptorHeap>* out) {
    const D3D12_DESCRIPTOR_HEAP_DESC d{type, n, visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    return device->CreateDescriptorHeap(&d, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
}

struct EyeConstants {
    float lens[4], size[4], how[4], up[4];
};
struct ShotConstants {
    float colour[4];
    uint32_t where[4];
};

}  // namespace

bool WreckPass::Compile() {
    std::lock_guard lock(g_compileMutex);
    if (g_vs && g_body && g_face) return true;
    if (g_compileTried) return false;  // one try: a failure is said once
    g_compileTried = true;
    // The system's compiler only (System32), never one from the game's folder or the search path.
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) {
        Log("wreck: the painter's shaders were not compiled: no D3DCompile in System32's d3dcompiler_47.dll (error %lu)", GetLastError());
        return false;
    }
    auto one = [&](const char* entry, const char* target, ID3DBlob** out) {
        ComPtr<ID3DBlob> errors;
        const HRESULT hr = compile(kWreckHlsl, sizeof(kWreckHlsl) - 1, "rubiconvr_wreck.hlsl", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, errors.GetAddressOf());
        if (SUCCEEDED(hr) && *out) return true;
        const std::string said = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string("no message");
        Log("wreck: the painter's %s did not compile (0x%08X): %s", entry, static_cast<unsigned>(hr), said.c_str());
        return false;
    };
    return one("VSMain", "vs_5_0", &g_vs) && one("BodyPS", "ps_5_0", &g_body) && one("FacePS", "ps_5_0", &g_face);
}

void WreckPass::Release() {
    made_ = linear_ = false;
    for (Slot& s : slots_) s = Slot{};
    fence_.Reset(), times_.Reset(), srvs_.Reset(), dsv_.Reset(), rtvs_.Reset();
    depth_.Reset(), patches_.Reset(), readback_.Reset(), upload_.Reset();
    face_.Reset(), body_.Reset(), root_.Reset(), device_.Reset();
    mapped_ = nullptr;
    readMapped_ = patchMapped_ = nullptr;
    lastValue_ = frequency_ = 0;
    gpuMs_ = 0;
}

bool WreckPass::Make(ID3D12Device* device, DXGI_FORMAT format, uint32_t width, uint32_t height) {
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
        Log("wreck: the pieces cannot be painted at %ux%u in format %d: %s failed", width, height, static_cast<int>(format), what);
        Release();
        return false;
    }
    made_ = true;
    return true;
}

bool WreckPass::MakeAll(ID3D12Device* device, const char** what) {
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
    }
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable = {1, &range};
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[3].Descriptor.ShaderRegister = 1;
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    const D3D12_ROOT_SIGNATURE_DESC rd{4, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob, errors;
    if (!ok("the root signature", D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
        !ok("the root signature", device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_))))
        return false;
    const D3D12_INPUT_ELEMENT_DESC layout[] = {{"AT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(PaintVertex, at), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"N", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, offsetof(PaintVertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"EDGE", 0, DXGI_FORMAT_R32_FLOAT, 0, offsetof(PaintVertex, edge), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                               {"PIECE", 0, DXGI_FORMAT_R32_UINT, 0, offsetof(PaintVertex, piece), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    auto pipeline = [&](const char* name, ID3DBlob* ps, ComPtr<ID3D12PipelineState>* out) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get();
        pd.VS = {g_vs->GetBufferPointer(), g_vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
        pd.SampleMask = 0xFFFFFFFFu;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;  // most shells are open at the back
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = view_;
        pd.DSVFormat = kOwnDepth;
        pd.SampleDesc.Count = 1;
        return ok(name, device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
    };
    if (!pipeline("the pieces' pipeline", g_body, &body_) || !pipeline("the faces' pipeline", g_face, &face_)) return false;
    if (!ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kSlots, false, &rtvs_)) || !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false, &dsv_)) ||
        !ok("a descriptor heap", Heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSlots, true, &srvs_)))
        return false;
    rtvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStep_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_RESOURCE_DESC td{};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = width_;
    td.Height = height_;
    td.DepthOrArraySize = td.MipLevels = 1;
    td.Format = kOwnDepth;
    td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_CLEAR_VALUE far_{};
    far_.Format = kOwnDepth;
    if (!ok("our depth", device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, &far_, IID_PPV_ARGS(&depth_)))) return false;
    device->CreateDepthStencilView(depth_.Get(), nullptr, dsv_->GetCPUDescriptorHandleForHeapStart());
    const D3D12_RANGE none{0, 0};
    void *m = nullptr, *back = nullptr, *patch = nullptr;
    const D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * kSlots, 0};
    if (!ok("the upload buffer", Buffer(device, D3D12_HEAP_TYPE_UPLOAD, UINT64{kSlotBytes} * kSlots, &upload_)) || !ok("the upload buffer", upload_->Map(0, &none, &m)) ||
        !ok("the timer", device->CreateQueryHeap(&qd, IID_PPV_ARGS(&times_))) || !ok("the readback buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, 2 * kSlots * sizeof(uint64_t), &readback_)) ||
        !ok("the readback buffer", readback_->Map(0, nullptr, &back)) || !ok("the colours' buffer", Buffer(device, D3D12_HEAP_TYPE_READBACK, UINT64{kPatchBytes} * kLooks * kSlots, &patches_)) ||
        !ok("the colours' buffer", patches_->Map(0, nullptr, &patch)) || !ok("the fence", device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
        return false;
    mapped_ = static_cast<uint8_t*>(m);
    readMapped_ = static_cast<const uint8_t*>(back);
    patchMapped_ = static_cast<const uint8_t*>(patch);
    for (Slot& s : slots_)
        if (!ok("a command allocator", device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.allocator))) ||
            !ok("a command list", device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.allocator.Get(), nullptr, IID_PPV_ARGS(&s.list))) || !ok("a command list", s.list->Close()))
            return false;
    return true;
}

int WreckPass::FreeSlot() const {  // the one unused for longest; what it measured has been taken by then, or is lost
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return -1;
    int best = -1;
    for (int i = 0; i < kSlots; ++i)
        if (slots_[i].value <= done && (best < 0 || slots_[i].value < slots_[best].value)) best = i;
    return best;
}
bool WreckPass::Room(int n) const {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    int free = 0;
    for (const Slot& s : slots_) free += s.value <= done;
    return free >= n;
}
bool WreckPass::WaitIdle(unsigned ms) const {
    if (!fence_ || fence_->GetCompletedValue() >= lastValue_) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence_->SetEventOnCompletion(lastValue_, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence_->GetCompletedValue() >= lastValue_;
}
double WreckPass::GpuMs() {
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

bool WreckPass::Take(Measured* out) {
    if (!made_) return false;
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) return false;
    for (int i = 0; i < kSlots; ++i) {
        Slot& s = slots_[i];
        if (!s.looks || !s.value || s.value > done) continue;
        // The one in the middle by its brightness: neither a flame nor the sky beside it.
        struct P {
            float c[3], light;
        } p[kLooks];
        int n = 0;
        for (int k = 0; k < s.looks; ++k) {
            float sum[3] = {};
            bool known = true;
            const uint8_t* at = patchMapped_ + (static_cast<size_t>(i) * kLooks + static_cast<size_t>(k)) * kPatchBytes;
            for (UINT y = 0; y < kPatch && known; ++y)
                for (UINT x = 0; x < kPatch && known; ++x) {
                    float c[3];
                    known = PixelOf(format_, at + y * 256 + x * 4, c);
                    for (int j = 0; known && j < 3; ++j) sum[j] += c[j] / (kPatch * kPatch);
                }
            if (known) p[n++] = {{sum[0], sum[1], sum[2]}, sum[0] * 0.3f + sum[1] * 0.6f + sum[2] * 0.1f};
        }
        s.looks = 0;
        if (!n) continue;
        std::sort(p, p + n, [](const P& a, const P& b) { return a.light < b.light; });
        out->handle = s.whose;
        std::memcpy(out->colour, p[n / 2].c, sizeof(out->colour));
        return true;
    }
    return false;
}

void WreckPass::Record(Slot& s, int index, const blade::EyePicture& to, const WreckShot* shots, int count, bool look) {
    ID3D12GraphicsCommandList* list = s.list.Get();
    const UINT query = static_cast<UINT>(index) * 2;
    if (to.timed) list->EndQuery(times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, query);

    // The numbers.
    D3D12_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    vd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    vd.Texture2D.MipLevels = 1;
    vd.Format = DXGI_FORMAT_R32_FLOAT;
    EyeConstants e{{to.eye.p00, to.eye.p11, to.lens.a, to.lens.b}, {static_cast<float>(width_), static_cast<float>(height_), 1, 1}, {0, linear_ ? 1.0f : 0.0f, 0, 0}, {}};
    if (to.depth) {
        const D3D12_RESOURCE_DESC dd = to.depth->GetDesc();
        vd.Format = DepthView(dd.Format);
        e.size[2] = static_cast<float>(dd.Width), e.size[3] = static_cast<float>(dd.Height);
        e.how[0] = 1;
    }
    e.up[0] = to.eye.right.y, e.up[1] = to.eye.up.y, e.up[2] = to.eye.forward.y;
    const UINT64 base = static_cast<UINT64>(index) * kSlotBytes, gpu = upload_->GetGPUVirtualAddress() + base;
    uint8_t* at = mapped_ + base;
    std::memcpy(at, &e, sizeof(e));
    auto* rows = reinterpret_cast<float*>(at + kEyeBytes + kShotBytes * kMostShots);
    const EyeV3 axis[3] = {to.eye.right, to.eye.up, to.eye.forward};
    for (int i = 0; i < count; ++i) {
        const WreckShot& w = shots[i];
        ShotConstants c{{w.colour[0], w.colour[1], w.colour[2], w.age}, {static_cast<uint32_t>(i * kMostPieces), 0, 0, 0}};
        std::memcpy(at + kEyeBytes + static_cast<size_t>(i) * kShotBytes, &c, sizeof(c));
        // From the eye: small numbers, however far from the world's middle all this is.
        const float from[3] = {w.origin.x - to.eye.pos.x, w.origin.y - to.eye.pos.y, w.origin.z - to.eye.pos.z};
        for (int p = 0; p < std::min(w.pieces, kMostPieces); ++p) {
            const M34& m = w.piece[p];
            float r[12];
            for (int a = 0; a < 3; ++a)
                for (int k = 0; k < 4; ++k)
                    r[a * 4 + k] = axis[a].x * (m.m[0][k] + (k == 3 ? from[0] : 0)) + axis[a].y * (m.m[1][k] + (k == 3 ? from[1] : 0)) + axis[a].z * (m.m[2][k] + (k == 3 ? from[2] : 0));
            std::memcpy(rows + static_cast<size_t>(i * kMostPieces + p) * 12, r, sizeof(r));
        }
    }

    // The colour the game gives one of them, before anything of ours is in the picture; each has its turn.
    s.looks = 0;
    if (look) {
        const D3D12_RESOURCE_BARRIER in = Barrier(to.image, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
        for (int j = 0; j < count && !s.looks; ++j)
            for (int i = static_cast<int>((lastValue_ / 2 + static_cast<uint64_t>(j)) % static_cast<uint64_t>(count)), k = 0; k < shots[i].spots && s.looks < static_cast<int>(kLooks); ++k) {
                const EyeV3 d{shots[i].spot[k].x - to.eye.pos.x, shots[i].spot[k].y - to.eye.pos.y, shots[i].spot[k].z - to.eye.pos.z};
                const float z = camwrite::Dot(d, to.eye.forward);
                if (!(z > 1)) continue;
                const float x = (camwrite::Dot(d, to.eye.right) * to.eye.p00 / z * 0.5f + 0.5f) * static_cast<float>(width_), y = (0.5f - camwrite::Dot(d, to.eye.up) * to.eye.p11 / z * 0.5f) * static_cast<float>(height_);
                if (!(x > kPatch && y > kPatch && x < static_cast<float>(width_ - kPatch) && y < static_cast<float>(height_ - kPatch))) continue;
                if (!s.looks) list->ResourceBarrier(1, &in);
                D3D12_TEXTURE_COPY_LOCATION from{}, into{};
                from.pResource = to.image;
                into.pResource = patches_.Get();
                into.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                into.PlacedFootprint.Offset = (static_cast<UINT64>(index) * kLooks + static_cast<UINT64>(s.looks)) * kPatchBytes;
                into.PlacedFootprint.Footprint = {format_, kPatch, kPatch, 1, 256};
                const UINT px = static_cast<UINT>(x) - kPatch / 2, py = static_cast<UINT>(y) - kPatch / 2;
                const D3D12_BOX box{px, py, 0, px + kPatch, py + kPatch, 1};
                list->CopyTextureRegion(&into, 0, 0, 0, &from, &box);
                s.whose = shots[i].handle;
                ++s.looks;
            }
    }

    constexpr uint32_t kReadable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const bool turnDepth = to.depth && !(to.depthState & kReadable);
    D3D12_RESOURCE_BARRIER bars[2];
    UINT n = 0;
    bars[n++] = Barrier(to.image, s.looks ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (turnDepth) bars[n++] = Barrier(to.depth, to.depthState, kReadable, 0);  // its depth, not its stencil
    list->ResourceBarrier(n, bars);

    // Made anew each time: the game may have made another picture at the same address since.
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs_->GetCPUDescriptorHandleForHeapStart(), srv = srvs_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtvStep_;
    srv.ptr += static_cast<SIZE_T>(index) * srvStep_;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu = srvs_->GetGPUDescriptorHandleForHeapStart();
    srvGpu.ptr += static_cast<UINT64>(index) * srvStep_;
    D3D12_RENDER_TARGET_VIEW_DESC wd{};
    wd.Format = view_;
    wd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(to.image, &wd, rtv);
    device_->CreateShaderResourceView(to.depth, &vd, srv);  // no depth: an empty view, never read
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsv_->GetCPUDescriptorHandleForHeapStart();
    list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    const D3D12_RECT whole{0, 0, static_cast<LONG>(width_), static_cast<LONG>(height_)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &whole);
    ID3D12DescriptorHeap* heaps[] = {srvs_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootConstantBufferView(0, gpu);
    list->SetGraphicsRootDescriptorTable(2, srvGpu);
    list->SetGraphicsRootShaderResourceView(3, gpu + kEyeBytes + kShotBytes * kMostShots);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (int i = 0; i < count; ++i) {
        const WreckShot& w = shots[i];
        list->SetGraphicsRootConstantBufferView(1, gpu + kEyeBytes + static_cast<UINT64>(i) * kShotBytes);
        list->IASetVertexBuffers(0, 1, &w.vb);
        list->IASetIndexBuffer(&w.ib);
        if (w.body && w.bodyCount) {
            list->SetPipelineState(body_.Get());
            list->DrawIndexedInstanced(w.bodyCount, 1, 0, 0, 0);
        }
        if (w.capCount) {
            list->SetPipelineState(face_.Get());
            list->DrawIndexedInstanced(w.capCount, 1, w.bodyCount, 0, 0);
        }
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

bool WreckPass::Draw(ID3D12CommandQueue* queue, const blade::EyePicture& to, const WreckShot* shots, int count, bool look) {
    why_ = "";
    count = std::min(count, kMostShots);
    if (!made_ || !queue || !to.image) {
        why_ = "there is nothing to draw it with";
        return false;
    }
    if (count <= 0) return true;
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
    Record(s, index, to, shots, count, look);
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

}  // namespace rv::wreck
