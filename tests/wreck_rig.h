#pragma once
// A made-up game for the enemies' draws (enemy_mesh_selftest): real lists, buffers and pipelines of Windows' software device, recorded on two
// threads through the list mirror's own hooks, and its characters' bones built anew each frame in an upload ring and bound as the game does
// (docs/BONE-PALETTE.md): a table whose first descriptor is the thing's own matrix, the second its bones, the third the bones of the frame
// before. The bridge, the probe's maps and the log are stand-ins.
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bridge/Bridge.h"
#include "effect/PipelineBook.h"
#include "nstereo/BoundPlaces.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "wreck/EnemyDraws.h"
#include "wreck/EnemyMesh.h"

using Microsoft::WRL::ComPtr;
namespace lm = rv::listmirror;
namespace draws = rv::wreck::draws;
using rv::wreck::M34;
using rv::wreck::V3;

inline int g_failures = 0;
inline void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// A crash says where: the module and the way there, as offsets for the linker's map or a debugger.
inline LONG WINAPI Crashed(EXCEPTION_POINTERS* e) {
    std::printf("CRASHED: %08lX at ", e->ExceptionRecord->ExceptionCode);
    void* at[24] = {};
    auto say = [](void* p) {
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(p), &m) && m) GetModuleFileNameA(m, name, MAX_PATH);
        const char* s = std::strrchr(name, '\\');
        std::printf("%s+0x%llX ", s ? s + 1 : name, static_cast<unsigned long long>(reinterpret_cast<uint64_t>(p) - reinterpret_cast<uint64_t>(m)));
    };
    say(e->ExceptionRecord->ExceptionAddress);
    if (e->ExceptionRecord->NumberParameters > 1) std::printf("(%s 0x%llX)", e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading", static_cast<unsigned long long>(e->ExceptionRecord->ExceptionInformation[1]));
    std::printf("\n  by way of ");
    const USHORT n = CaptureStackBackTrace(0, 24, at, nullptr);
    for (USHORT i = 0; i < n; ++i) say(at[i]);
    std::printf("\n");
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_EXECUTE_HANDLER;
}
inline void SayCrashes() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetUnhandledExceptionFilter(&Crashed);
}

// ---- The stand-ins ---------------------------------------------------------------------------------------------------------

inline bool g_verbose = false;
inline std::mutex g_logMutex;
inline std::vector<std::string> g_log;

namespace rig {
constexpr UINT kDescriptors = 65536;
constexpr uint64_t kRingBytes = 24ull << 20;
struct Cbv {
    uint64_t va = 0;
    uint32_t size = 0;
};
inline uint64_t ringVa = 0, tableVa = 0;
inline uint8_t* ringCpu = nullptr;
inline UINT step = 0;
inline std::vector<Cbv> slots(kDescriptors);
inline rv::nstereo::RootLayout layout;
inline uint64_t rootSig = 0;
struct Target {
    uint64_t handle = 0;
    uint32_t w = 0, h = 0;
    int format = 0;
};
inline Target targets[8];
}  // namespace rig

namespace rv {
void LogInit() {}
void LogClose() {}
void LogFlush() {}
unsigned long long LogLastTick() { return 0; }
void LogRaw(const char*, size_t) {}
void Log(const char* fmt, ...) {
    char t[4096];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(t, sizeof(t), fmt, a);
    va_end(a);
    std::lock_guard lock(g_logMutex);
    g_log.push_back(t);
    if (g_verbose) std::printf("      | %s\n", t);
}
namespace nsprobe {
bool UploadCpu(uint64_t va, uint8_t** cpu, size_t* avail) {
    if (va < rig::ringVa || va >= rig::ringVa + rig::kRingBytes) return false;
    *cpu = rig::ringCpu + (va - rig::ringVa);
    *avail = static_cast<size_t>(rig::ringVa + rig::kRingBytes - va);
    return true;
}
bool LookAtTarget(uint64_t handle, TargetLook* out) {
    for (const rig::Target& t : rig::targets)
        if (t.handle && t.handle == handle) {
            *out = {t.w, t.h, handle, t.format};
            return true;
        }
    return false;
}
}  // namespace nsprobe
namespace nsreplay {
void ScreenSize(uint32_t* w, uint32_t* h) { *w = 320, *h = 180; }
const nstereo::RootLayout* RootLayoutOf(uint64_t s) { return s == rig::rootSig ? &rig::layout : nullptr; }
bool TableCbv(uint64_t table, unsigned index, uint64_t* va, uint32_t* size) {
    if (table < rig::tableVa) return false;
    const uint64_t at = (table - rig::tableVa) / rig::step + index;
    if (at >= rig::slots.size() || !rig::slots[at].va) return false;
    *va = rig::slots[at].va;
    *size = rig::slots[at].size;
    return true;
}
}  // namespace nsreplay
namespace bridge {
const AddressTable& Table() {
    static const AddressTable t;
    return t;
}
}  // namespace bridge
}  // namespace rv

inline int Logged(const std::string& what) {
    std::lock_guard lock(g_logMutex);
    int n = 0;
    for (const std::string& s : g_log) n += s.find(what) != std::string::npos;
    return n;
}
inline std::string LineWith(const std::string& what, const std::string& also = "") {
    std::lock_guard lock(g_logMutex);
    for (auto i = g_log.rbegin(); i != g_log.rend(); ++i)
        if (i->find(what) != std::string::npos && i->find(also) != std::string::npos) return *i;
    return {};
}

namespace rig {

// ---- Models -------------------------------------------------------------------------------------------------------------------

struct Vertex {  // 32 bytes: as the input layout below says
    float place[3];
    int8_t normal[4];
    uint8_t joint[4];
    uint8_t weight[4];
    float uv[2];
};
static_assert(sizeof(Vertex) == 32);

struct Mesh {
    std::vector<Vertex> v;
    std::vector<uint16_t> i;
    uint32_t first = 0;   // where its indices begin in the index buffer (what is before them is another mesh's)
    int32_t base = 0;
    ComPtr<ID3D12Resource> vb, ib;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    D3D12_INDEX_BUFFER_VIEW ibv{};
    int bones = 1;
    std::vector<V3> joint;  // where each bone turns, in the bind
};

// A figure of `bones` boxes one on the other, the vertices where two meet weighted to both.
inline Mesh Tower(int bones, float width, float height, uint32_t junk) {
    Mesh m;
    m.bones = bones;
    const int rings = bones * 3;
    for (uint32_t k = 0; k < junk; ++k) {  // another mesh's, before it in the same buffers
        m.v.push_back({{100, 100, 100}, {0, 127, 0, 0}, {0, 0, 0, 0}, {255, 0, 0, 0}, {0, 0}});
        m.i.push_back(0), m.i.push_back(0), m.i.push_back(0);
    }
    m.first = junk * 3;
    m.base = static_cast<int32_t>(junk);
    for (int b = 0; b < bones; ++b) m.joint.push_back({0, height * static_cast<float>(b) / static_cast<float>(bones), 0});
    for (int r = 0; r <= rings; ++r) {
        const float y = height * static_cast<float>(r) / static_cast<float>(rings);
        const int bone = std::min(r / 3, bones - 1);
        const bool seam = r % 3 == 0 && r > 0 && r < rings;
        for (int k = 0; k < 8; ++k) {
            const float a = 6.2831853f * static_cast<float>(k) / 8;
            Vertex v{};
            v.place[0] = width * 0.5f * std::cos(a), v.place[1] = y, v.place[2] = width * 0.5f * std::sin(a);
            v.normal[0] = static_cast<int8_t>(127 * std::cos(a)), v.normal[2] = static_cast<int8_t>(127 * std::sin(a));
            v.joint[0] = static_cast<uint8_t>(bone);
            v.weight[0] = 255;
            if (seam) v.joint[1] = static_cast<uint8_t>(bone - 1), v.weight[0] = 155, v.weight[1] = 100;
            m.v.push_back(v);
        }
    }
    for (int r = 0; r < rings; ++r)
        for (int k = 0; k < 8; ++k) {
            const auto at = [&](int ring, int side) { return static_cast<uint16_t>(ring * 8 + side % 8); };
            for (uint16_t x : {at(r, k), at(r + 1, k), at(r, k + 1), at(r, k + 1), at(r + 1, k), at(r + 1, k + 1)}) m.i.push_back(x);
        }
    return m;
}

// ---- Matrices ------------------------------------------------------------------------------------------------------------------

inline M34 Turned(V3 axis, float degrees, V3 about, V3 move) {
    const float a = degrees / 57.29578f, c = std::cos(a), s = std::sin(a), l = draws::VLen(axis), x = axis.x / l, y = axis.y / l, z = axis.z / l, t = 1 - c;
    M34 m;
    const float r[3][3] = {{t * x * x + c, t * x * y - s * z, t * x * z + s * y}, {t * x * y + s * z, t * y * y + c, t * y * z - s * x}, {t * x * z - s * y, t * y * z + s * x, t * z * z + c}};
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) m.m[i][k] = r[i][k];
    const V3 p = draws::VApply(m, about);  // (its place is still 0)
    m.m[0][3] = about.x - p.x + move.x, m.m[1][3] = about.y - p.y + move.y, m.m[2][3] = about.z - p.z + move.z;
    return m;
}
inline M34 Mul(const M34& a, const M34& b) {  // a after b
    M34 m;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 4; ++k) m.m[i][k] = a.m[i][0] * b.m[0][k] + a.m[i][1] * b.m[1][k] + a.m[i][2] * b.m[2][k] + (k == 3 ? a.m[i][3] : 0);
    return m;
}

// ---- The game -----------------------------------------------------------------------------------------------------------------

struct Body {
    uint64_t handle = 0;
    uint32_t classRva = 0;
    int ap = 0;
    float radius = 2, height = 6;
    std::vector<const Mesh*> mesh;
    V3 at, speed;
    float yaw = 0, fall = 0;
    bool mine = false, drawn = true, still = false;
    std::vector<V3> aside;  // by mesh: where it hangs on the body
    uint64_t deadMs = 0, goneMs = 0;
    // Its bones as bound this frame and the last: bind -> world.
    std::vector<std::vector<M34>> now, before;
    std::vector<uint64_t> nowVa;
    std::vector<std::vector<std::vector<M34>>> history;  // by frame, the newest last
};
struct Picture {
    std::vector<uint8_t> rgba;    // the first target: 320 x 180
    std::vector<float> motion;    // the second: how far each point went since the last frame, metres, and 1 where something is
};

struct Game {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc[2][3];
    ComPtr<ID3D12GraphicsCommandList> list[2];
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> view, shadow;
    ComPtr<ID3D12DescriptorHeap> heap, rtvs, dsvs;
    ComPtr<ID3D12Resource> ring, colour[3], depth, shadowMap, readback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print[2]{};
    ComPtr<ID3D12CommandAllocator> ownAlloc;
    ComPtr<ID3D12GraphicsCommandList> ownList;
    bool sameBefore = false;  // the last frame's bones are bound where that frame had them, not copied anew
    bool pipelined = false;   // the shadows' list is submitted before the picture's is recorded
    bool shared = false;      // all meshes of a body with as many bones read one palette
    uint64_t sceneVa = 0;
    V3 head{0, 8, 0};         // the eye, from the player's feet
    V3 eyeAt;
    uint64_t mirrored = 0;
    bool culled = false;      // the pipelines leave out what is seen from behind (before Open)
    ComPtr<ID3D12Resource> finished;  // the picture as it goes to the headset, in the PRESENT state
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    uint64_t frame = 0;
    uint64_t ringAt = 0;
    UINT slotAt = 0;
    std::vector<Body> body;
    std::vector<Body> scenery;
    double t = 0;
    bool late = false;    // the bones are written after the lists are recorded, just before they are submitted
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> owed;
    std::vector<std::pair<UINT, Cbv>> owedSlots;
    std::function<void()> beforeSubmit;

    ComPtr<ID3D12Resource> Buffer(D3D12_HEAP_TYPE type, uint64_t bytes) {
        D3D12_HEAP_PROPERTIES h{};
        h.Type = type;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes, d.Height = 1, d.DepthOrArraySize = d.MipLevels = 1, d.SampleDesc.Count = 1, d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> r;
        device->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d,
                                        type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON, nullptr,
                                        IID_PPV_ARGS(&r));
        return r;
    }
    ComPtr<ID3D12Resource> Texture(DXGI_FORMAT f, UINT w, UINT h, bool depthy) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = w, d.Height = h, d.DepthOrArraySize = d.MipLevels = 1, d.SampleDesc.Count = 1, d.Format = f;
        d.Flags = depthy ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> r;
        device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, depthy ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&r));
        return r;
    }

    bool hardware = false;    // this PC's own card instead of the software device
    bool debug = false;       // Direct3D's debug layer
    // What the debug layer had to say: errors, the first few written out.
    int Errors() {
        ComPtr<ID3D12InfoQueue> q;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return -1;
        int errors = 0;
        for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            q->GetMessage(i, nullptr, &size);
            std::vector<char> buf(size);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
            if (FAILED(q->GetMessage(i, m, &size)) || (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION)) continue;
            if (errors++ < 12) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
        }
        return errors;
    }

    bool Open() {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        ComPtr<ID3D12Debug> layer;
        if (debug && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&layer)))) layer->EnableDebugLayer();
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || (!hardware && FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) || FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
            return false;
        const D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) || FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        for (int l = 0; l < 2; ++l) {
            for (int k = 0; k < 3; ++k) device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc[l][k]));
            device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[l][0].Get(), nullptr, IID_PPV_ARGS(&list[l]));
            list[l]->Close();
        }
        // Root 0: the scene's constants; 1: a table of four constant buffers.
        const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 4, 1, 0, 0};
        D3D12_ROOT_PARAMETER p[2]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[1].DescriptorTable = {1, &range};
        const D3D12_ROOT_SIGNATURE_DESC rd{2, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
        ComPtr<ID3DBlob> blob, err, vs, ps;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err)) || FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)))) return false;
        rootSig = reinterpret_cast<uint64_t>(root.Get());
        layout.params.resize(2);
        layout.params[1] = {{{0, 4}}, 4};
        const char hlsl[] = R"(
cbuffer Scene : register(b0) { row_major float4x4 toClip; float4 eye; };
cbuffer Own : register(b1) { row_major float3x4 own; };
cbuffer Bones : register(b2) { row_major float3x4 bone[128]; };
struct In { float3 p : POSITION; float4 n : NORMAL; uint4 j : BLENDINDICES; float4 w : BLENDWEIGHT; float2 uv : TEXCOORD0; };
cbuffer Before : register(b3) { row_major float3x4 was[128]; };
struct Out { float4 p : SV_POSITION; float3 n : NORMAL; float3 went : WENT; };
Out VSMain(In i) {
    float4 p = float4(i.p, 1);
    float3 q = mul(bone[i.j.x], p) * i.w.x + mul(bone[i.j.y], p) * i.w.y + mul(bone[i.j.z], p) * i.w.z + mul(bone[i.j.w], p) * i.w.w;
    Out o;
    o.p = mul(float4(q - eye.xyz, 1), toClip);
    o.n = i.n.xyz;
    float3 q0 = mul(was[i.j.x], p) * i.w.x + mul(was[i.j.y], p) * i.w.y + mul(was[i.j.z], p) * i.w.z + mul(was[i.j.w], p) * i.w.w;
    o.went = q - q0;
    return o;
}
struct Targets { float4 a : SV_TARGET0; float4 b : SV_TARGET1; float4 c : SV_TARGET2; };
Targets PSMain(Out i) { Targets t; t.a = float4(abs(i.n), 1); t.b = float4(i.went, 1); t.c = 0; return t; }
)";
        if (FAILED(D3DCompile(hlsl, sizeof(hlsl) - 1, nullptr, nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vs, &err)) || FAILED(D3DCompile(hlsl, sizeof(hlsl) - 1, nullptr, nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &ps, &err))) {
            std::printf("      %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
            return false;
        }
        const D3D12_INPUT_ELEMENT_DESC e[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                              {"NORMAL", 0, DXGI_FORMAT_R8G8B8A8_SNORM, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                              {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                              {"BLENDWEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                              {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.Get();
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        d.InputLayout = {e, static_cast<UINT>(std::size(e))};
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleMask = ~0u;
        d.SampleDesc.Count = 1;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = culled ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        for (auto& b : d.BlendState.RenderTarget) b.RenderTargetWriteMask = 15;
        d.DepthStencilState.DepthEnable = TRUE;
        d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
        d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        d.NumRenderTargets = 3;
        d.RTVFormats[0] = d.RTVFormats[2] = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.RTVFormats[1] = DXGI_FORMAT_R32G32B32A32_FLOAT;
        if (FAILED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&view)))) return false;
        rv::effect::book::Made(&d, view.Get());
        d.PS = {};
        d.NumRenderTargets = 0;
        d.RTVFormats[0] = d.RTVFormats[1] = d.RTVFormats[2] = DXGI_FORMAT_UNKNOWN;
        if (FAILED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&shadow)))) return false;
        rv::effect::book::Made(&d, shadow.Get());

        const D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescriptors, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0}, rh{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0},
            dh{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap))) || FAILED(device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&rtvs))) || FAILED(device->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&dsvs)))) return false;
        step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        tableVa = heap->GetGPUDescriptorHandleForHeapStart().ptr;
        ring = Buffer(D3D12_HEAP_TYPE_UPLOAD, kRingBytes);
        const D3D12_RANGE none{0, 0};
        if (!ring || FAILED(ring->Map(0, &none, reinterpret_cast<void**>(&ringCpu)))) return false;
        ringVa = ring->GetGPUVirtualAddress();
        const UINT rs = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV), ds = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        for (UINT k = 0; k < 3; ++k) {
            colour[k] = Texture(k == 1 ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM, 320, 180, false);
            const D3D12_CPU_DESCRIPTOR_HANDLE at{rtvs->GetCPUDescriptorHandleForHeapStart().ptr + k * rs};
            device->CreateRenderTargetView(colour[k].Get(), nullptr, at);
            targets[k] = {at.ptr, 320, 180, DXGI_FORMAT_R8G8B8A8_UNORM};
        }
        depth = Texture(DXGI_FORMAT_R32_TYPELESS, 320, 180, true);
        shadowMap = Texture(DXGI_FORMAT_R32_TYPELESS, 256, 256, true);
        const SIZE_T d0 = dsvs->GetCPUDescriptorHandleForHeapStart().ptr;
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.Get(), &dv, {d0});
        device->CreateDepthStencilView(shadowMap.Get(), &dv, {d0 + ds});
        finished = Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 320, 180, false);
        targets[3] = {d0, 320, 180, DXGI_FORMAT_D32_FLOAT};
        targets[4] = {d0 + ds, 256, 256, DXGI_FORMAT_D32_FLOAT};
        UINT64 total = 0;
        for (int k = 0; k < 2; ++k) {
            const D3D12_RESOURCE_DESC rdsc = colour[k]->GetDesc();
            UINT64 size = 0;
            device->GetCopyableFootprints(&rdsc, 0, 1, total, &print[k], nullptr, nullptr, &size);
            total = (total + size + 511) & ~511ull;
        }
        readback = Buffer(D3D12_HEAP_TYPE_READBACK, total);
        device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&ownAlloc));
        device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ownAlloc.Get(), nullptr, IID_PPV_ARGS(&ownList));
        ownList->Close();
        return colour[2] && depth && shadowMap && readback && ownList;
    }

    // The first target as a finished picture; `paint` draws onto it; and what is on it then.
    template <class Fn>
    Picture Finish(Fn&& paint) {
        auto one = [&](ID3D12Resource* from, ID3D12Resource* to, D3D12_RESOURCE_STATES fromIs, D3D12_RESOURCE_STATES toIs, D3D12_RESOURCE_STATES after) {
            const lm::OwnLists own;
            ownAlloc->Reset();
            ownList->Reset(ownAlloc.Get(), nullptr);
            D3D12_RESOURCE_BARRIER b[2]{};
            b[0].Transition = {from, 0, fromIs, D3D12_RESOURCE_STATE_COPY_SOURCE}, b[1].Transition = {to, 0, toIs, D3D12_RESOURCE_STATE_COPY_DEST};
            ownList->ResourceBarrier(2, b);
            ownList->CopyResource(to, from);
            b[0].Transition = {from, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, fromIs}, b[1].Transition = {to, 0, D3D12_RESOURCE_STATE_COPY_DEST, after};
            ownList->ResourceBarrier(2, b);
            ownList->Close();
            ID3D12CommandList* lists[] = {ownList.Get()};
            queue->ExecuteCommandLists(1, lists);
            Wait();
        };
        one(colour[0].Get(), finished.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, began ? D3D12_RESOURCE_STATE_PRESENT : D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        began = true;
        {
            const lm::OwnLists own;
            paint(finished.Get());
            Wait();
        }
        const Picture was = Read();  // (the motion is the game's)
        one(finished.Get(), colour[0].Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Picture p = Read();
        p.motion = was.motion;
        return p;
    }
    bool began = false;

    // What stands in the targets.
    Picture Read() {
        const lm::OwnLists own;
        ownAlloc->Reset();
        ownList->Reset(ownAlloc.Get(), nullptr);
        for (int k = 0; k < 2; ++k) {
            D3D12_RESOURCE_BARRIER b{};
            b.Transition = {colour[k].Get(), 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
            ownList->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION to{}, from{};
            to.pResource = readback.Get(), to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, to.PlacedFootprint = print[k];
            from.pResource = colour[k].Get();
            ownList->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            ownList->ResourceBarrier(1, &b);
        }
        ownList->Close();
        ID3D12CommandList* lists[] = {ownList.Get()};
        queue->ExecuteCommandLists(1, lists);
        Wait();
        Picture p;
        p.rgba.resize(320 * 180 * 4), p.motion.resize(320 * 180 * 4);
        uint8_t* at = nullptr;
        readback->Map(0, nullptr, reinterpret_cast<void**>(&at));
        for (UINT y = 0; y < 180; ++y) {
            std::memcpy(p.rgba.data() + y * 320 * 4, at + print[0].Offset + static_cast<size_t>(y) * print[0].Footprint.RowPitch, 320 * 4);
            std::memcpy(p.motion.data() + y * 320 * 4, at + print[1].Offset + static_cast<size_t>(y) * print[1].Footprint.RowPitch, 320 * 16);
        }
        readback->Unmap(0, nullptr);
        return p;
    }
    // The scene's constants for an eye `aside` metres to the right.
    void Eye(float aside) {
        float at[4] = {eyeAt.x + aside, eyeAt.y, eyeAt.z, 1};
        std::memcpy(ringCpu + (sceneVa - ringVa) + 64, at, sizeof(at));
    }
    // The same lists again for the other eye, as native stereo does (render/NsReplay.cpp).
    Picture OtherEye(float aside) {
        Eye(aside);
        for (int k = 0; k < 2; ++k) {
            void* m = lm::Take(list[k].Get());
            if (!m) continue;
            ++mirrored;
            ID3D12CommandList* lists[] = {static_cast<ID3D12CommandList*>(m)};
            {
                const lm::OwnLists own;
                queue->ExecuteCommandLists(1, lists);
                Wait();
            }
            lm::Release(&m, 1, fence.Get(), value);
        }
        Picture p = Read();
        Eye(0);
        return p;
    }
    // A picture of these alone, drawn with nobody looking on: what it ought to be. `slot`: each one's table.
    Picture Ought(const std::vector<std::pair<const Mesh*, UINT>>& all, float aside) {
        Eye(aside);
        {
            const lm::OwnLists own;
            ownAlloc->Reset();
            ownList->Reset(ownAlloc.Get(), view.Get());
            Begin(ownList.Get(), 1);
            for (const auto& x : all) Draw(ownList.Get(), *x.first, x.second);
            ownList->Close();
            ID3D12CommandList* lists[] = {ownList.Get()};
            queue->ExecuteCommandLists(1, lists);
            Wait();
        }
        Picture p = Read();
        Eye(0);
        return p;
    }
    void Begin(ID3D12GraphicsCommandList* l, int which) {
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvs->GetCPUDescriptorHandleForHeapStart();
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv[2] = {{targets[4].handle}, {targets[3].handle}};
        ID3D12DescriptorHeap* heaps[] = {heap.Get()};
        l->SetDescriptorHeaps(1, heaps);
        const UINT w = which ? 320u : 256u, h = which ? 180u : 256u;
        const D3D12_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        const D3D12_RECT rc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
        l->RSSetViewports(1, &vp);
        l->RSSetScissorRects(1, &rc);
        l->OMSetRenderTargets(which ? 3 : 0, which ? &rtv : nullptr, which != 0, &dsv[which]);
        l->ClearDepthStencilView(dsv[which], D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        const float black[4] = {};
        if (which)
            for (UINT k = 0; k < 3; ++k) l->ClearRenderTargetView({targets[k].handle}, black, 0, nullptr);
        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        l->SetGraphicsRootSignature(root.Get());
        l->SetGraphicsRootConstantBufferView(0, sceneVa);
    }

    void Wait() {
        queue->Signal(fence.Get(), ++value);
        if (fence->GetCompletedValue() >= value) return;
        HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(value, e);
        WaitForSingleObject(e, 60000);
        CloseHandle(e);
    }

    // Into the card's own memory, as a loader does.
    void Load(Mesh& m) {
        const uint64_t vBytes = m.v.size() * sizeof(Vertex), iBytes = m.i.size() * 2;
        m.vb = Buffer(D3D12_HEAP_TYPE_DEFAULT, vBytes);
        m.ib = Buffer(D3D12_HEAP_TYPE_DEFAULT, iBytes + 6);
        ComPtr<ID3D12Resource> up = Buffer(D3D12_HEAP_TYPE_UPLOAD, vBytes + iBytes);
        uint8_t* p = nullptr;
        up->Map(0, nullptr, reinterpret_cast<void**>(&p));
        std::memcpy(p, m.v.data(), vBytes);
        std::memcpy(p + vBytes, m.i.data(), iBytes);
        up->Unmap(0, nullptr);
        ComPtr<ID3D12CommandAllocator> a;
        ComPtr<ID3D12GraphicsCommandList> l;
        device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
        device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&l));
        l->CopyBufferRegion(m.vb.Get(), 0, up.Get(), 0, vBytes);
        l->CopyBufferRegion(m.ib.Get(), 2, up.Get(), vBytes, iBytes);  // (its indices begin on 2 bytes, not on 4)
        l->Close();
        ID3D12CommandList* lists[] = {l.Get()};
        queue->ExecuteCommandLists(1, lists);
        Wait();
        m.vbv = {m.vb->GetGPUVirtualAddress(), static_cast<UINT>(vBytes), sizeof(Vertex)};
        m.ibv = {m.ib->GetGPUVirtualAddress() + 2, static_cast<UINT>(iBytes), DXGI_FORMAT_R16_UINT};
    }

    // Several meshes in one pair of buffers, as the parts of a mech are.
    void LoadTogether(std::vector<Mesh>& all) {
        Mesh one;
        std::vector<size_t> vEnd, iEnd;
        for (Mesh& m : all) {
            m.first += static_cast<uint32_t>(one.i.size()), m.base += static_cast<int32_t>(one.v.size());
            one.v.insert(one.v.end(), m.v.begin(), m.v.end()), one.i.insert(one.i.end(), m.i.begin(), m.i.end());
            vEnd.push_back(one.v.size()), iEnd.push_back(one.i.size());
        }
        Load(one);
        for (size_t k = 0; k < all.size(); ++k) {
            Mesh& m = all[k];
            m.v.assign(one.v.begin(), one.v.begin() + static_cast<ptrdiff_t>(vEnd[k])), m.i.assign(one.i.begin(), one.i.begin() + static_cast<ptrdiff_t>(iEnd[k]));
            m.vb = one.vb, m.ib = one.ib, m.vbv = one.vbv, m.ibv = one.ibv;
        }
    }

    uint64_t Put(const void* data, size_t bytes) {
        const size_t room = (bytes + 255) & ~size_t{255};
        if (ringAt + room > kRingBytes) ringAt = 0;
        const uint64_t va = ringVa + ringAt;
        ringAt += room;
        if (late) owed.push_back({va, std::vector<uint8_t>(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes)});
        else std::memcpy(ringCpu + (va - ringVa), data, bytes);
        return va;
    }

    static std::vector<M34> Pose(const Body& b, const Mesh& m, double t) {
        const M34 world = Mul(Turned({1, 0, 0}, b.fall, {0, 0, 0}, b.at), Turned({0, 1, 0}, b.yaw, {0, 0, 0}, {0, 0, 0}));
        std::vector<M34> p;
        M34 parent = world;
        for (int k = 0; k < m.bones; ++k) {
            const float swing = b.still ? 0.0f : (m.bones > 1 ? 12.0f : 1.0f) * static_cast<float>(std::sin(t * 5 + k + static_cast<double>(b.handle & 7)));  // (nobody is ever quite still)
            parent = Mul(parent, Turned({0, 0, 1}, k || m.bones == 1 ? swing : 0, m.joint[static_cast<size_t>(k)], {0, 0, 0}));
            p.push_back(parent);
        }
        return p;
    }

    void Draw(ID3D12GraphicsCommandList* l, const Mesh& m, UINT slot) {
        l->IASetVertexBuffers(0, 1, &m.vbv);
        l->IASetIndexBuffer(&m.ibv);
        l->SetGraphicsRootDescriptorTable(1, {tableVa + static_cast<uint64_t>(slot) * step});
        l->DrawIndexedInstanced(static_cast<UINT>(m.i.size()) - m.first, 1, m.first, m.base, 0);
    }

    // The slot of this body's table for this mesh, made once a frame.
    UINT Table(Body& b, size_t k) {
        const Mesh& m = *b.mesh[k];
        if (b.now.size() < b.mesh.size()) b.now.resize(b.mesh.size()), b.before.resize(b.mesh.size()), b.nowVa.resize(b.mesh.size());
        b.before[k] = b.now[k];
        const uint64_t lastVa = b.nowVa[k];
        b.now[k] = Pose(b, m, t);
        if (k < b.aside.size())
            for (M34& x : b.now[k]) x = Mul(Turned({0, 1, 0}, 0, {0, 0, 0}, b.aside[k]), x);
        if (b.before[k].empty()) b.before[k] = b.now[k];
        return Bind(b.now[k], b.before[k], b.at, sameBefore ? lastVa : 0, shared && k && b.now[k].size() == b.now[k - 1].size() && std::memcmp(b.now[k].data(), b.now[k - 1].data(), b.now[k].size() * sizeof(M34)) == 0 ? b.nowVa[k - 1] : 0, &b.nowVa[k]);
    }
    // A table with these bones, and those of the frame before.
    UINT Bind(const std::vector<M34>& now, const std::vector<M34>& before, V3 at, uint64_t beforeVa = 0, uint64_t nowVa = 0, uint64_t* va = nullptr) {
        const float own[12] = {1, 0, 0, at.x, 0, 1, 0, at.y, 0, 0, 1, at.z};
        const float other[8] = {0.3f, 0.4f, 0.5f, 0.6f, 0, 1, 2, 3};
        // The game's palettes have room for more rows than they use: 512 bytes, 3072, 6144.
        const size_t bytes = now.size() * sizeof(M34);
        const uint32_t room = bytes <= 512 ? 512u : bytes <= 3072 ? 3072u : 6144u;
        auto palette = [&](const std::vector<M34>& p) {
            std::vector<uint8_t> x(room, 0xCD);  // what lies behind them is anything
            std::memcpy(x.data(), p.data(), p.size() * sizeof(M34));
            return Put(x.data(), room);
        };
        if (!nowVa) nowVa = palette(now);
        if (va) *va = nowVa;
        const Cbv c[4] = {{Put(own, sizeof(own)), 256}, {nowVa, room}, {beforeVa ? beforeVa : palette(before), room}, {Put(other, sizeof(other)), 256}};
        if (slotAt + 4 > kDescriptors) slotAt = 0;
        for (UINT i = 0; i < 4; ++i) {
            const D3D12_CONSTANT_BUFFER_VIEW_DESC d{c[i].va, c[i].size};
            device->CreateConstantBufferView(&d, {heap->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(slotAt + i) * step});
            if (late) owedSlots.push_back({slotAt + i, c[i]});  // (the module's view of the heap; the card's is there)
            else slots[slotAt + i] = c[i];
        }
        slotAt += 4;
        return slotAt - 4;
    }

    void Frame(double dt = 0.014) {
        ++frame;
        t += dt;
        V3 eye{};
        for (Body& b : body) {
            b.at = draws::VAdd(b.at, draws::VMul(b.speed, static_cast<float>(dt)));
            if (b.mine) eye = draws::VAdd(b.at, head);
        }
        struct Work {
            const Mesh* mesh;
            UINT slot;
        };
        std::vector<Work> work;
        for (auto* all : {&scenery, &body})
            for (Body& b : *all)
                for (size_t k = 0; b.drawn && k < b.mesh.size(); ++k) work.push_back({b.mesh[k], Table(b, k)});
        // The scene's constants: a projection, then the camera's own matrix, as the game's has it: a rigid one at the player's head.
        float scene[64] = {};
        scene[0] = 0.8f, scene[5] = 1.4f, scene[11] = 1, scene[14] = 0.1f;  // reversed depth, no far end
        scene[16] = eye.x, scene[17] = eye.y, scene[18] = eye.z, scene[19] = 1;
        const float camera[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, eye.x, eye.y, eye.z, 1};
        std::memcpy(scene + 32, camera, sizeof(camera));
        sceneVa = Put(scene, sizeof(scene));
        eyeAt = eye;
        for (Body& b : body) {
            if (!b.handle) continue;
            b.history.push_back(b.now);
            if (b.history.size() > 96) b.history.erase(b.history.begin());
        }
        auto record = [&](int which) {
            ID3D12GraphicsCommandList* l = list[which].Get();
            ID3D12CommandAllocator* a = alloc[which][frame % 3].Get();
            a->Reset();
            l->Reset(a, which ? view.Get() : shadow.Get());
            Begin(l, which);
            for (const Work& x : work) Draw(l, *x.mesh, x.slot);
            l->Close();
        };
        auto submit = [&](int k) {
            ID3D12CommandList* lists[] = {list[k].Get()};
            rv::wreck::OnEcl(queue.Get(), 1, lists, &RawSubmit, &RawSignal);
            order.push_back(k);
            queue->ExecuteCommandLists(1, lists);
        };
        if (pipelined) {
            record(0);
            submit(0);
            record(1);
        } else {
            std::thread other(record, 0);
            record(1);
            other.join();
        }
        for (const auto& o : owed) std::memcpy(ringCpu + (o.first - ringVa), o.second.data(), o.second.size());
        owed.clear();
        for (const auto& o : owedSlots) slots[o.first] = o.second;
        owedSlots.clear();
        if (beforeSubmit) beforeSubmit();
        if (!pipelined) submit(0);
        submit(1);
        Wait();
        rv::wreck::OnPresent();
    }
    static void STDMETHODCALLTYPE RawSubmit(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) {
        order.push_back(9);
        q->ExecuteCommandLists(n, l);
    }
    static HRESULT STDMETHODCALLTYPE RawSignal(ID3D12CommandQueue* q, ID3D12Fence* f, UINT64 v) { return q->Signal(f, v); }
    static inline std::vector<int> order;  // which lists went to the queue: 0 the shadows, 1 the view, 9 ours
};

}  // namespace rig
