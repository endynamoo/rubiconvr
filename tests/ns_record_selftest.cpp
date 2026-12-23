// Native stereo: recording every call of the game's lists a second time (src/render/ListMirror.cpp) and gathering at the Present
// what the mirrors bind (src/nstereo/ListNotes.h, FrameGather.h), on real command lists that are recorded and never executed:
// Windows' software device, or the graphics card with `hw`. A made-up frame of the mission's size (run77): 80 lists, about
// 27,000 calls, 14,000 of them descriptor tables, on six recording threads.
//
// - CALL FOR CALL: what D3D12 is told for the mirror is what it was told for the game's list: the same methods with the same
//   arguments in the same order, whichever threads record;
// - THE SAME NOTES: the ranges, tables and transitions gathered are those of the old way (tests/ns_record_old.h);
// - WHAT IT COSTS: microseconds a mirrored call, and milliseconds of the Present's gathering, a frame, beside the old way's.
//   Printed, not judged: a shared PC's times are no pass or fail.
// Run: build\bin\ns_record_selftest.exe [hw] [frames N] [threads N]
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <safetyhook.hpp>

#include "ns_record_old.h"
#include "nstereo/BoundPlaces.h"
#include "nstereo/FrameGather.h"
#include "nstereo/ListNotes.h"
#include "nstereo/ReplayPlan.h"
#include "nstereo/RootBook.h"
#include "render/ListMirror.h"
#include "render/RootSignatures.h"

using Microsoft::WRL::ComPtr;
namespace ns = rv::nstereo;
namespace lm = rv::listmirror;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- Under the mirror's hooks, as the probe's are (render/NsProbe.cpp): what D3D12 is told, for each list ---------------

std::atomic<bool> g_spying{false};
struct Told {
    std::vector<uint64_t> words;
};
std::mutex g_toldLock;
std::map<void*, std::unique_ptr<Told>> g_told;
Told* ToldOf(void* list) {
    static thread_local void* last = nullptr;
    static thread_local Told* told = nullptr;
    if (list == last) return told;
    std::lock_guard lock(g_toldLock);
    std::unique_ptr<Told>& t = g_told[list];
    if (!t) t = std::make_unique<Told>();
    last = list;
    return told = t.get();
}
template <typename T>
uint64_t Word(const T& v) {
    uint64_t w = 0;
    static_assert(sizeof(T) <= 8 && std::is_trivially_copyable_v<T>);
    std::memcpy(&w, &v, sizeof(T));
    return w;
}
using L = ID3D12GraphicsCommandList;

template <int Slot, typename... A>
struct Spy {
    using F = void(STDMETHODCALLTYPE*)(L*, A...);
    static inline SafetyHookInline hook;
    static inline F orig = nullptr;
    static void STDMETHODCALLTYPE Hk(L* self, A... a) {
        if (g_spying.load(std::memory_order_relaxed)) {
            Told* t = ToldOf(self);
            t->words.push_back(0xCA11000000000000ull | Slot);
            (t->words.push_back(Word(a)), ...);
        }
        orig(self, a...);
    }
    static bool Install(void** vt) {
        hook = safetyhook::create_inline(vt[Slot], reinterpret_cast<void*>(&Hk));
        if (!hook) return false;
        orig = hook.template original<F>();
        return true;
    }
};
using PFN_Reset = HRESULT(STDMETHODCALLTYPE*)(L*, ID3D12CommandAllocator*, ID3D12PipelineState*);
SafetyHookInline g_resetSpy;
PFN_Reset g_resetOrig = nullptr;
HRESULT STDMETHODCALLTYPE HkReset(L* self, ID3D12CommandAllocator* a, ID3D12PipelineState* pso) {
    const HRESULT hr = g_resetOrig(self, a, pso);
    if (g_spying.load(std::memory_order_relaxed)) ToldOf(self)->words.assign(1, Word(pso));
    return hr;
}

bool InstallSpies(void* list) {
    void** vt = *reinterpret_cast<void***>(list);
    g_resetSpy = safetyhook::create_inline(vt[10], reinterpret_cast<void*>(&HkReset));
    if (!g_resetSpy) return false;
    g_resetOrig = g_resetSpy.original<PFN_Reset>();
    using Handle = D3D12_GPU_DESCRIPTOR_HANDLE;
    using Cpu = D3D12_CPU_DESCRIPTOR_HANDLE;
    using Va = D3D12_GPU_VIRTUAL_ADDRESS;
    bool ok = true;
    ok &= Spy<13, UINT, UINT, UINT, INT, UINT>::Install(vt);                                  // DrawIndexedInstanced
    ok &= Spy<14, UINT, UINT, UINT>::Install(vt);                                             // Dispatch
    ok &= Spy<15, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT64>::Install(vt);     // CopyBufferRegion
    ok &= Spy<20, D3D12_PRIMITIVE_TOPOLOGY>::Install(vt);                                     // IASetPrimitiveTopology
    ok &= Spy<21, UINT, const D3D12_VIEWPORT*>::Install(vt);                                  // RSSetViewports
    ok &= Spy<22, UINT, const D3D12_RECT*>::Install(vt);                                      // RSSetScissorRects
    ok &= Spy<24, UINT>::Install(vt);                                                         // OMSetStencilRef
    ok &= Spy<25, ID3D12PipelineState*>::Install(vt);                                         // SetPipelineState
    ok &= Spy<26, UINT, const D3D12_RESOURCE_BARRIER*>::Install(vt);                          // ResourceBarrier
    ok &= Spy<28, UINT, ID3D12DescriptorHeap* const*>::Install(vt);                           // SetDescriptorHeaps
    ok &= Spy<29, ID3D12RootSignature*>::Install(vt);                                         // SetComputeRootSignature
    ok &= Spy<30, ID3D12RootSignature*>::Install(vt);                                         // SetGraphicsRootSignature
    ok &= Spy<31, UINT, Handle>::Install(vt);                                                 // SetComputeRootDescriptorTable
    ok &= Spy<32, UINT, Handle>::Install(vt);                                                 // SetGraphicsRootDescriptorTable
    ok &= Spy<36, UINT, UINT, const void*, UINT>::Install(vt);                                // SetGraphicsRoot32BitConstants
    ok &= Spy<37, UINT, Va>::Install(vt);                                                     // SetComputeRootConstantBufferView
    ok &= Spy<38, UINT, Va>::Install(vt);                                                     // SetGraphicsRootConstantBufferView
    ok &= Spy<43, const D3D12_INDEX_BUFFER_VIEW*>::Install(vt);                               // IASetIndexBuffer
    ok &= Spy<44, UINT, UINT, const D3D12_VERTEX_BUFFER_VIEW*>::Install(vt);                  // IASetVertexBuffers
    ok &= Spy<46, UINT, const Cpu*, BOOL, const Cpu*>::Install(vt);                           // OMSetRenderTargets
    return ok;
}

// ---- The made-up game ---------------------------------------------------------------------------------------------------

constexpr UINT kDescriptors = 262144;
constexpr UINT kSamplers = 1024;
constexpr uint64_t kUploadBytes = 16u << 20;
constexpr int kGraphicsSigs = 5;

struct SlotCbv {
    uint64_t va = 0;
    uint32_t size = 0, tick = 0;
};

struct World {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12DescriptorHeap> heap, samplers, rtvs, dsvs;
    ComPtr<ID3D12Resource> upload, buffer, colour, depth, half, shadow;
    ComPtr<ID3D12RootSignature> sig[kGraphicsSigs + 1];  // the last: compute
    ComPtr<ID3D12PipelineState> pso[kGraphicsSigs][4], compute;
    ns::RootLayout layout[kGraphicsSigs + 1];
    ComPtr<ID3D12Fence> fence;
    UINT inc = 0, samplerInc = 0, rtvInc = 0, dsvInc = 0;
    uint64_t gpu0 = 0, cpu0 = 0, sampler0 = 0, upload0 = 0;
    std::vector<SlotCbv> slots;  // the heap's constant buffers
    std::vector<ns::Heap> heaps;
};

bool Buffer(ID3D12Device* d, D3D12_HEAP_TYPE type, uint64_t bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{type};
    D3D12_RESOURCE_DESC b{};
    b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    b.Width = bytes;
    b.Height = b.DepthOrArraySize = b.MipLevels = 1;
    b.SampleDesc.Count = 1;
    b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &b, type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON,
                                                nullptr, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}
bool Texture(ID3D12Device* d, UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC t{};
    t.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    t.Width = w;
    t.Height = h;
    t.DepthOrArraySize = t.MipLevels = 1;
    t.Format = f;
    t.SampleDesc.Count = 1;
    t.Flags = flags;
    return SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &t, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}
ComPtr<ID3D12DescriptorHeap> Heap(ID3D12Device* d, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT n, bool visible) {
    D3D12_DESCRIPTOR_HEAP_DESC h{type, n, visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> out;
    d->CreateDescriptorHeap(&h, IID_PPV_ARGS(&out));
    return out;
}

bool MakeSignature(World& w, int i, bool compute) {
    // 0: the view's constants, 1: the object's, 2: textures, 3: samplers, 4: a buffer by address, 5: four constants.
    D3D12_DESCRIPTOR_RANGE r[4]{};
    r[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, 2, 0, 0, 0};
    r[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_CBV, static_cast<UINT>(1 + i % 4), 2, 0, 0};
    r[2] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, 0, 0, 0};
    r[3] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 4, 0, 0, 0};
    D3D12_ROOT_PARAMETER p[6]{};
    for (int k = 0; k < 4; ++k) {
        p[k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[k].DescriptorTable = {1, &r[k]};
    }
    p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[4].Descriptor.ShaderRegister = 10;
    p[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[5].Constants = {11, 0, 4};
    D3D12_ROOT_SIGNATURE_DESC d{6, p, 0, nullptr, compute ? D3D12_ROOT_SIGNATURE_FLAG_NONE : D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob;
    if (FAILED(D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr))) return false;
    if (!rv::rootsig::Read(blob->GetBufferPointer(), blob->GetBufferSize(), &w.layout[i])) return false;
    return SUCCEEDED(w.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&w.sig[i])));
}

bool MakeWorld(World& w, bool hw) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    if (!hw && FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) return false;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&w.device)))) return false;
    ID3D12Device* d = w.device.Get();
    w.heap = Heap(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescriptors, true);
    w.samplers = Heap(d, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplers, true);
    w.rtvs = Heap(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 8, false);
    w.dsvs = Heap(d, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 8, false);
    if (!w.heap || !w.samplers || !w.rtvs || !w.dsvs) return false;
    w.inc = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    w.samplerInc = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    w.rtvInc = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    w.dsvInc = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    w.gpu0 = w.heap->GetGPUDescriptorHandleForHeapStart().ptr;
    w.cpu0 = w.heap->GetCPUDescriptorHandleForHeapStart().ptr;
    w.sampler0 = w.samplers->GetGPUDescriptorHandleForHeapStart().ptr;
    w.heaps = {{w.cpu0, w.gpu0, kDescriptors, w.inc}};
    w.slots.resize(kDescriptors);
    if (!Buffer(d, D3D12_HEAP_TYPE_UPLOAD, kUploadBytes, &w.upload) || !Buffer(d, D3D12_HEAP_TYPE_DEFAULT, 4u << 20, &w.buffer)) return false;
    w.upload0 = w.upload->GetGPUVirtualAddress();
    const DXGI_FORMAT kColour = DXGI_FORMAT_R8G8B8A8_UNORM, kDepth = DXGI_FORMAT_D32_FLOAT;
    if (!Texture(d, 2560, 1440, kColour, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &w.colour) ||
        !Texture(d, 1280, 720, kColour, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, &w.half) ||
        !Texture(d, 2560, 1440, kDepth, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, &w.depth) ||
        !Texture(d, 2048, 2048, kDepth, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, &w.shadow))
        return false;
    const auto rtv = [&](UINT i) { return D3D12_CPU_DESCRIPTOR_HANDLE{w.rtvs->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * w.rtvInc}; };
    const auto dsv = [&](UINT i) { return D3D12_CPU_DESCRIPTOR_HANDLE{w.dsvs->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * w.dsvInc}; };
    d->CreateRenderTargetView(w.colour.Get(), nullptr, rtv(0));
    d->CreateRenderTargetView(w.half.Get(), nullptr, rtv(1));
    d->CreateDepthStencilView(w.depth.Get(), nullptr, dsv(0));
    d->CreateDepthStencilView(w.shadow.Get(), nullptr, dsv(1));
    oldnotes::g_views[rtv(0).ptr] = {true, kColour, 2560, 1440, 1};
    oldnotes::g_views[rtv(1).ptr] = {true, kColour, 1280, 720, 2};
    oldnotes::g_views[dsv(0).ptr] = {true, kDepth, 2560, 1440, 3};
    oldnotes::g_views[dsv(1).ptr] = {true, kDepth, 2048, 2048, 4};
    D3D12_SHADER_RESOURCE_VIEW_DESC none{};
    none.Format = kColour;
    none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    none.Texture2D.MipLevels = 1;
    for (UINT i = 0; i < 4096; ++i) d->CreateShaderResourceView(nullptr, &none, {static_cast<SIZE_T>(w.cpu0 + static_cast<uint64_t>(i) * w.inc)});
    D3D12_SAMPLER_DESC sampler{};
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    for (UINT i = 0; i < kSamplers; ++i)
        d->CreateSampler(&sampler, {w.samplers->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * w.samplerInc});
    HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
    if (!compile) return false;
    const char text[] = "float4 V(uint i : SV_VertexID) : SV_Position { return float4(i & 1, i >> 1, 0.5, 1); }\n"
                        "float4 P() : SV_Target { return 1; }\n[numthreads(1,1,1)] void C() {}\n";
    ComPtr<ID3DBlob> vs, ps, cs;
    if (FAILED(compile(text, sizeof(text) - 1, nullptr, nullptr, nullptr, "V", "vs_5_0", 0, 0, &vs, nullptr)) ||
        FAILED(compile(text, sizeof(text) - 1, nullptr, nullptr, nullptr, "P", "ps_5_0", 0, 0, &ps, nullptr)) ||
        FAILED(compile(text, sizeof(text) - 1, nullptr, nullptr, nullptr, "C", "cs_5_0", 0, 0, &cs, nullptr)))
        return false;
    for (int i = 0; i <= kGraphicsSigs; ++i)
        if (!MakeSignature(w, i, i == kGraphicsSigs)) return false;
    for (int i = 0; i < kGraphicsSigs; ++i) {
        for (int k = 0; k < 4; ++k) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
            p.pRootSignature = w.sig[i].Get();
            p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            p.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            p.SampleMask = ~0u;
            p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            p.RasterizerState.CullMode = k & 1 ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
            p.RasterizerState.DepthClipEnable = k & 2 ? TRUE : FALSE;
            p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            p.NumRenderTargets = 1;
            p.RTVFormats[0] = kColour;
            p.DSVFormat = kDepth;
            p.SampleDesc.Count = 1;
            if (FAILED(d->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&w.pso[i][k])))) return false;
        }
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC c{};
    c.pRootSignature = w.sig[kGraphicsSigs].Get();
    c.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
    if (FAILED(d->CreateComputePipelineState(&c, IID_PPV_ARGS(&w.compute)))) return false;
    return SUCCEEDED(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&w.fence)));
}

enum What : uint8_t { kTableG, kTableC, kSigG, kSigC, kPso, kPsoC, kCbvG, kCbvC, kIb, kVb, kTopology, kView, kScissor, kStencil, kBarrier, kDraw, kRun, kTargets, kCopy, kFour };
struct Op {
    What what;
    uint32_t a = 0;
    uint64_t b = 0, c = 0;
};
struct Plan {
    std::vector<std::vector<Op>> lists;
    size_t calls = 0, tables = 0;
};

// A frame: `lists` lists with about `calls` calls. The constant buffers go into the heap's ring from `ring` on, as an engine
// that makes its descriptors for each draw does.
Plan MakePlan(World& w, uint32_t seed, size_t lists, size_t calls, uint32_t tick, uint32_t ring) {
    std::mt19937 rng(seed);
    const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
    Plan plan;
    plan.lists.resize(lists);
    uint32_t next = ring;
    uint64_t place = static_cast<uint64_t>(seed % 7) << 20;
    const auto constants = [&](uint32_t n, bool shared) {  // n constant buffers in the ring: the first one's slot
        if (next + n >= kDescriptors) next = 8192;
        const uint32_t first = next;
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t size = 256u << pick(4);
            const uint64_t va = w.upload0 + (shared ? static_cast<uint64_t>(k) * 4096 : place);
            if (!shared) {
                if (pick(3)) place += size;  // some name the same bytes as the one before
                if (place + 8192 >= kUploadBytes) place = 65536;
            }
            // Now and then a slot written frames ago, or one that never held a constant buffer.
            const uint32_t kind = pick(64);
            w.slots[next + k] = kind == 0 ? SlotCbv{} : SlotCbv{va, size, tick - (kind < 4 ? kind : 0u)};
        }
        next += n;
        return first;
    };
    const auto handle = [&](uint32_t slot) { return w.gpu0 + static_cast<uint64_t>(slot) * w.inc; };
    std::vector<uint32_t> views;
    for (int i = 0; i < 24; ++i) views.push_back(constants(2, true));
    for (size_t li = 0; li < lists; ++li) {
        std::vector<Op>& ops = plan.lists[li];
        const auto add = [&](What what, uint32_t a = 0, uint64_t b = 0, uint64_t c = 0) {
            ops.push_back({what, a, b, c});
            if (what == kTableG || what == kTableC) ++plan.tables;
        };
        const size_t want = calls / lists * (50 + pick(100)) / 100;
        const uint32_t kind = pick(10);  // 0, 1: shadow maps; 2: compute; else the picture
        if (kind == 2) {
            add(kPsoC);
            add(kSigC, kGraphicsSigs);
        }
        uint32_t sig = 0, view = views[li % views.size()];
        const auto newSig = [&](uint32_t to) {
            sig = to;
            add(kSigG, sig);
            add(kTableG, 0, handle(view));
            add(kTableG, 3, w.sampler0 + static_cast<uint64_t>(pick(200) * 4) * w.samplerInc);
        };
        if (kind != 2) {
            add(kTargets, kind < 2 ? 2 : (pick(4) ? 0 : 1));
            add(kView);
            add(kScissor);
            add(kTopology);
            newSig(pick(kGraphicsSigs));
        }
        while (ops.size() < want) {
            if (pick(40) == 0) add(kBarrier, pick(4), pick(2));
            if (pick(300) == 0) add(kCopy, pick(1024), 64 + pick(4) * 40000);
            if (kind == 2) {
                add(kTableC, 0, handle(view));
                add(kTableC, 1, handle(constants(static_cast<uint32_t>(w.layout[kGraphicsSigs].params[1].size), false)));
                if (pick(2)) add(kTableC, 2, handle(pick(4000)));
                if (pick(3) == 0) add(kCbvC, 4, w.upload0 + pick(200) * 256ull);
                add(kRun);
                continue;
            }
            if (pick(200) == 0) add(kTargets, kind < 2 ? 2 : pick(2));
            if (pick(8) == 0) newSig(pick(kGraphicsSigs));
            if (pick(3) == 0) add(kPso, sig * 4 + pick(4));
            if (pick(10) == 0) add(kCbvG, 4, w.upload0 + pick(200) * 256ull);
            if (pick(200) == 0) add(kFour);
            if (pick(8) == 0) add(kStencil, pick(4));
            if (pick(5) == 0) add(kTopology);
            // The tables of a draw: the object's constants mostly new, the material's textures often the last draw's.
            add(kTableG, 0, handle(view));
            if (pick(10) < 7) add(kTableG, 1, handle(constants(static_cast<uint32_t>(w.layout[sig].params[1].size), false)));
            add(kTableG, 2, handle(pick(4000)));
            if (pick(3) == 0) add(kTableG, 3, w.sampler0 + static_cast<uint64_t>(pick(200) * 4) * w.samplerInc);
            if (pick(3)) add(kIb, pick(4096));
            if (pick(3)) add(kVb, pick(4096));
            add(kDraw, 36 + pick(4000));
        }
        plan.calls += ops.size();
    }
    return plan;
}

struct GameList {
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12CommandAllocator> alloc[3];
};

void Record(const World& w, L* list, const Op* ops, size_t n) {
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv0 = w.rtvs->GetCPUDescriptorHandleForHeapStart(), dsv0 = w.dsvs->GetCPUDescriptorHandleForHeapStart();
    static const float four[4] = {1, 2, 3, 4};
    for (size_t i = 0; i < n; ++i) {
        const Op& o = ops[i];
        switch (o.what) {
            case kTableG: list->SetGraphicsRootDescriptorTable(o.a, {o.b}); break;
            case kTableC: list->SetComputeRootDescriptorTable(o.a, {o.b}); break;
            case kSigG: list->SetGraphicsRootSignature(w.sig[o.a].Get()); break;
            case kSigC: list->SetComputeRootSignature(w.sig[o.a].Get()); break;
            case kPso: list->SetPipelineState(w.pso[o.a / 4][o.a % 4].Get()); break;
            case kPsoC: list->SetPipelineState(w.compute.Get()); break;
            case kCbvG: list->SetGraphicsRootConstantBufferView(o.a, o.b); break;
            case kCbvC: list->SetComputeRootConstantBufferView(o.a, o.b); break;
            case kIb: {
                const D3D12_INDEX_BUFFER_VIEW v{w.upload0 + o.a * 64ull, 24000, DXGI_FORMAT_R16_UINT};
                list->IASetIndexBuffer(&v);
                break;
            }
            case kVb: {
                const D3D12_VERTEX_BUFFER_VIEW v{w.upload0 + o.a * 64ull, 32000, 32};
                list->IASetVertexBuffers(0, 1, &v);
                break;
            }
            case kTopology: list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); break;
            case kView: {
                const D3D12_VIEWPORT v{0, 0, 2560, 1440, 0, 1};
                list->RSSetViewports(1, &v);
                break;
            }
            case kScissor: {
                const D3D12_RECT r{0, 0, 2560, 1440};
                list->RSSetScissorRects(1, &r);
                break;
            }
            case kStencil: list->OMSetStencilRef(o.a); break;
            case kBarrier: {
                D3D12_RESOURCE_BARRIER b[2]{};
                ID3D12Resource* const r[4] = {w.colour.Get(), w.depth.Get(), w.half.Get(), w.shadow.Get()};
                const D3D12_RESOURCE_STATES target = o.a & 1 ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
                b[0].Transition = {r[o.a], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, target, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
                if (o.b) std::swap(b[0].Transition.StateBefore, b[0].Transition.StateAfter);
                b[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                b[1].UAV.pResource = nullptr;
                list->ResourceBarrier(2, b);
                break;
            }
            case kDraw: list->DrawIndexedInstanced(o.a, 1, 0, 0, 0); break;
            case kRun: list->Dispatch(8, 8, 1); break;
            case kTargets: {
                const D3D12_CPU_DESCRIPTOR_HANDLE rtv{rtv0.ptr + (o.a == 1 ? w.rtvInc : 0)}, dsv{dsv0.ptr + (o.a == 2 ? w.dsvInc : 0)};
                if (o.a == 2) list->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
                else if (o.a == 1) list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
                else list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
                break;
            }
            case kCopy: list->CopyBufferRegion(w.buffer.Get(), 0, w.upload.Get(), o.a * 16ull, o.b); break;
            case kFour: list->SetGraphicsRoot32BitConstants(5, 4, four, 0); break;
        }
    }
}

// The recording threads: they stay, as the game's do.
class Crew {
public:
    explicit Crew(int n) : n_(n), go_(n + 1), done_(n + 1) {
        for (int i = 0; i < n; ++i)
            threads_.emplace_back([this, i] {
                for (;;) {
                    go_.arrive_and_wait();
                    if (stop_) return;
                    work_(i);
                    done_.arrive_and_wait();
                }
            });
    }
    ~Crew() {
        stop_ = true;
        go_.arrive_and_wait();
        for (std::thread& t : threads_) t.join();
    }
    void Run(std::function<void(int)> f) {
        work_ = std::move(f);
        go_.arrive_and_wait();
        done_.arrive_and_wait();
    }
    int Size() const { return n_; }

private:
    int n_;
    bool stop_ = false;
    std::function<void(int)> work_;
    std::barrier<> go_, done_;
    std::vector<std::thread> threads_;
};

struct Game {
    std::vector<GameList> lists;
    uint64_t frame = 0;
    bool Make(World& w, size_t n) {
        lists.resize(n);
        for (GameList& g : lists) {
            for (auto& a : g.alloc)
                if (FAILED(w.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)))) return false;
            if (FAILED(w.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc[0].Get(), nullptr, IID_PPV_ARGS(&g.list)))) return false;
            g.list->Close();
        }
        return true;
    }
    // The frame recorded by the crew: the milliseconds of all threads together. `split`: every list is recorded in pieces,
    // each by another thread, one after the other (what D3D12 allows).
    double RecordAll(const World& w, const Plan& plan, Crew& crew, bool split = false) {
        std::atomic<int64_t> spent{0};
        const auto open = [&](size_t li) {
            GameList& g = lists[li];
            ID3D12CommandAllocator* a = g.alloc[frame % 3].Get();
            a->Reset();
            g.list->Reset(a, nullptr);
            ID3D12DescriptorHeap* const heaps[] = {w.heap.Get(), w.samplers.Get()};
            g.list->SetDescriptorHeaps(2, heaps);
        };
        if (!split) {
            crew.Run([&](int t) {
                int64_t mine = 0;
                for (size_t li = static_cast<size_t>(t); li < plan.lists.size(); li += static_cast<size_t>(crew.Size())) {
                    const int64_t t0 = oldnotes::Now();
                    open(li);
                    Record(w, lists[li].list.Get(), plan.lists[li].data(), plan.lists[li].size());
                    lists[li].list->Close();
                    mine += oldnotes::Now() - t0;
                }
                spent.fetch_add(mine);
            });
        } else {
            constexpr size_t kPieces = 4;
            for (size_t piece = 0; piece < kPieces; ++piece)
                crew.Run([&](int t) {
                    for (size_t li = 0; li < plan.lists.size(); ++li) {
                        if ((li + piece) % static_cast<size_t>(crew.Size()) != static_cast<size_t>(t)) continue;
                        const std::vector<Op>& ops = plan.lists[li];
                        const size_t from = ops.size() * piece / kPieces, to = ops.size() * (piece + 1) / kPieces;
                        if (piece == 0) open(li);
                        Record(w, lists[li].list.Get(), ops.data() + from, to - from);
                        if (piece + 1 == kPieces) lists[li].list->Close();
                    }
                });
        }
        ++frame;
        return oldnotes::Ms(0, spent.load());
    }
};

// ---- The notes: the replay's hooks as in render/NsReplay.cpp, and the old way told the same calls -------------------------

ns::RootBook g_book;
std::atomic<uint64_t> g_closed{0}, g_closedTables{0};
const lm::NoteHooks kHooks{
    [](uint64_t signature) { return g_book.Get(signature); },
    [](void*) {},
    [](void*, ns::ListNotes* notes, unsigned count, uint64_t, uint64_t depth, bool) {
        uint32_t w = 0, h = 0;
        const bool known = depth && oldnotes::TargetSize(depth, &w, &h);
        ++(known && count == 0 && ns::ShadowTarget(w, h, 2560, 1440) ? notes->shadowPasses : notes->otherPasses);
        if (known && w == 2560 && h == 1440) ++notes->scenePasses;
    },
    [](const ns::ListNotes& notes) {
        g_closed.fetch_add(1);
        g_closedTables.fetch_add(notes.counts.bound[ns::kCountTable]);
    },
};

// The plan's lists as the old way noted them (the keys: the plan's lists).
std::vector<void*> TellOld(const World& w, const Plan& plan) {
    std::vector<void*> keys;
    for (const std::vector<Op>& ops : plan.lists) {
        void* key = const_cast<std::vector<Op>*>(&ops);
        keys.push_back(key);
        oldnotes::InfoOf(key, true);
        oldnotes::OnReset(key);
        for (const Op& o : ops) {
            switch (o.what) {
                case kTableG: oldnotes::OnBind(key, oldnotes::kTable, o.b, o.a); break;
                case kTableC: oldnotes::OnBind(key, oldnotes::kTable, o.b, o.a | oldnotes::kComputeBind); break;
                case kSigG:
                case kSigC: oldnotes::OnBind(key, oldnotes::kRootSignature, reinterpret_cast<uint64_t>(w.sig[o.a].Get()), o.what == kSigC ? oldnotes::kComputeBind : 0); break;
                case kCbvG:
                case kCbvC:
                    oldnotes::OnBind(key, oldnotes::kRootCbv, o.b, 0);
                    oldnotes::OnRootCbv(key, o.b);
                    break;
                case kCopy: oldnotes::OnBind(key, oldnotes::kCopySource, w.upload0 + o.a * 16ull, o.b); break;
                case kTargets: {
                    const uint64_t dsv = w.dsvs->GetCPUDescriptorHandleForHeapStart().ptr + (o.a == 2 ? w.dsvInc : 0);
                    oldnotes::OnBind(key, oldnotes::kRenderTargets, o.a == 2 ? 0 : 1, o.a == 1 ? 0 : dsv);
                    break;
                }
                case kBarrier: {
                    ID3D12Resource* const r[4] = {w.colour.Get(), w.depth.Get(), w.half.Get(), w.shadow.Get()};
                    D3D12_RESOURCE_BARRIER b{};
                    b.Transition = {r[o.a], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, o.a & 1 ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET,
                                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE};
                    if (o.b) std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
                    oldnotes::OnBarrier(key, 1, &b);
                    break;
                }
                default: break;
            }
        }
    }
    return keys;
}

struct Gathered {
    std::vector<void*> replayed;
    std::vector<ns::Transition> back;
    std::vector<ns::Range> regions;
    std::vector<oldnotes::TableCbvRange> tableCbvs;
    size_t tables = 0, ranges = 0;
    double gatherMs = 0, lookMs = 0, mergeMs = 0;
};
// As OnPresent does it (render/NsReplay.cpp).
template <typename Look>
void Gather(ns::FrameGather& gather, const std::vector<void*>& mirrors, const World& w, uint32_t tick, Look&& look, Gathered* out) {
    const int64_t t0 = oldnotes::Now();
    static std::vector<const ns::ListNotes*> notes;
    static std::vector<ns::Range> held;
    notes.assign(mirrors.size(), nullptr);
    lm::NotesOf(mirrors.data(), mirrors.size(), notes.data());
    gather.Begin();
    out->replayed.clear();
    for (size_t i = 0; i < mirrors.size(); ++i) {
        if (notes[i]->ShadowOnly()) continue;
        out->replayed.push_back(mirrors[i]);
        gather.Add(*notes[i], true);
    }
    out->back = gather.Restore();
    const int64_t t1 = oldnotes::Now();
    held.clear();
    out->tableCbvs.clear();
    for (const ns::TableUse& t : gather.Tables()) {
        const uint64_t cpu = ns::CpuOfGpu(w.heaps, t.gpu);
        if (!cpu) continue;
        ns::ForEachTableCbv(t.layout, [&](uint32_t k) {
            uint64_t va = 0;
            uint32_t size = 0, slotTick = 0;
            if (!look(cpu + static_cast<uint64_t>(k) * w.inc, &va, &size, &slotTick)) return;
            const uint32_t age = tick - slotTick;
            held.push_back({va, size, ns::kFromTable | t.scene | (age == 0 ? static_cast<uint32_t>(ns::kFromCbv) : 0u)});
            out->tableCbvs.push_back({va, size, age});
        });
    }
    const int64_t t2 = oldnotes::Now();
    for (const ns::Range& r : held) gather.AddRange(r.va, r.size, r.kinds);
    out->tables = gather.Tables().size();
    out->ranges = gather.Ranges();
    gather.Merge(&out->regions);
    const int64_t t3 = oldnotes::Now();
    out->gatherMs = oldnotes::Ms(t0, t1);
    out->lookMs = oldnotes::Ms(t1, t2);
    out->mergeMs = oldnotes::Ms(t2, t3);
}

bool Same(const std::vector<ns::Range>& a, const std::vector<ns::Range>& b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](const ns::Range& x, const ns::Range& y) { return x.va == y.va && x.size == y.size && x.kinds == y.kinds; });
}
bool Same(const std::vector<ns::Transition>& a, const std::vector<ns::Transition>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const ns::Transition& x, const ns::Transition& y) {
               return x.resource == y.resource && x.subresource == y.subresource && x.before == y.before && x.after == y.after;
           });
}
// In any order (the old way went by address, the new by when a table was first bound).
bool SameSet(std::vector<oldnotes::TableCbvRange> a, std::vector<oldnotes::TableCbvRange> b) {
    const auto key = [](const oldnotes::TableCbvRange& c) { return std::make_tuple(c.va, c.size, c.age); };
    const auto less = [&](const oldnotes::TableCbvRange& x, const oldnotes::TableCbvRange& y) { return key(x) < key(y); };
    std::sort(a.begin(), a.end(), less);
    std::sort(b.begin(), b.end(), less);
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](const auto& x, const auto& y) { return key(x) == key(y); });
}

double Median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
    bool hw = false;
    int frames = 40, threads = 6;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "hw")) hw = true;
        if (!std::strcmp(argv[i], "frames") && i + 1 < argc) frames = std::atoi(argv[++i]);
        if (!std::strcmp(argv[i], "threads") && i + 1 < argc) threads = std::atoi(argv[++i]);
    }
    World w;
    if (!MakeWorld(w, hw)) {
        std::printf("FAIL: no Direct3D 12 device (%s) to record on\n", hw ? "the graphics card" : "WARP");
        return 1;
    }
    Game game;
    if (!game.Make(w, 80)) return 1;
    Check(InstallSpies(game.lists[0].list.Get()), "the methods below the mirror's hooks are watched, as the probe watches them");
    Check(lm::Install(w.device.Get()), "the mirror recording is installed on this device's lists");
    for (int i = 0; i <= kGraphicsSigs; ++i) oldnotes::g_roots[reinterpret_cast<uint64_t>(w.sig[i].Get())] = &w.layout[i];
    for (int i = 0; i <= kGraphicsSigs; ++i) g_book.Put(reinterpret_cast<uint64_t>(w.sig[i].Get()), &w.layout[i]);
    lm::SetNoteHooks(&kHooks);
    const auto look = [&](uint64_t cpu, uint64_t* va, uint32_t* size, uint32_t* tick) {
        const uint64_t i = (cpu - w.cpu0) / w.inc;
        if (i >= w.slots.size() || !w.slots[i].va) return false;
        *va = w.slots[i].va;
        *size = w.slots[i].size;
        *tick = w.slots[i].tick;
        return true;
    };

    const auto takeAll = [&](Game& from) {
        std::vector<void*> mirrors;
        for (GameList& g : from.lists)
            if (void* m = lm::Take(g.list.Get())) mirrors.push_back(m);
        return mirrors;
    };
    const auto sameCalls = [&](Game& from, const std::vector<void*>& mirrors) {
        if (mirrors.size() != from.lists.size()) return false;
        for (size_t i = 0; i < mirrors.size(); ++i) {
            const std::vector<uint64_t>&a = g_told[from.lists[i].list.Get()]->words, &b = g_told[mirrors[i]]->words;
            if (a.size() < 10 || a != b) return false;
        }
        return true;
    };
    static ns::FrameGather gather;

    // Call for call, and the same notes: frames of many shapes, lists recorded by one thread each and handed from thread to thread.
    {
        Crew crew(threads);
        lm::SetOn(true);
        g_spying.store(true);
        bool calls = true, shadows = true, back = true, regions = true, tables = true;
        size_t frame = 0, shadowOnly = 0, transitions = 0, told = 0, unread = 0;
        for (uint32_t seed = 1; seed <= 24; ++seed, ++frame) {
            const Plan plan = MakePlan(w, seed, 80, seed % 3 ? 6000 : 27000, 500 + seed, 8192 + seed * 9000);
            // Now and then a signature whose bytes could not be read: the first descriptors of its tables are looked at.
            const uint64_t odd = reinterpret_cast<uint64_t>(w.sig[seed % kGraphicsSigs].Get());
            if (seed % 4 == 0) {
                g_book.Put(odd, nullptr);
                oldnotes::g_roots[odd] = nullptr;
                ++unread;
            }
            game.RecordAll(w, plan, crew, seed % 2 == 0);
            const std::vector<void*> mirrors = takeAll(game);
            calls &= sameCalls(game, mirrors);
            told += plan.calls;
            const std::vector<void*> keys = TellOld(w, plan);
            const oldnotes::Frame was = oldnotes::Prepare(keys, w.heaps, w.inc, 500 + seed, look);
            Gathered now;
            Gather(gather, mirrors, w, 500 + seed, look, &now);
            shadows &= now.replayed.size() == was.replayed.size();
            for (size_t i = 0, k = 0; shadows && i < keys.size(); ++i)
                if (k < was.replayed.size() && was.replayed[k] == keys[i]) shadows &= now.replayed[k++] == mirrors[i];
            shadowOnly += keys.size() - was.replayed.size();
            transitions += was.back.size();
            back &= Same(now.back, was.back) && Same(gather.Transitions(), was.all);
            regions &= Same(now.regions, was.regions) && !was.regions.empty();
            tables &= SameSet(now.tableCbvs, was.tableCbvs) && now.tables == was.uniqueTables;
            lm::Release(mirrors.data(), mirrors.size(), w.fence.Get(), 0);
            if (seed % 4 == 0) {
                const int i = static_cast<int>(seed % kGraphicsSigs);
                g_book.Put(odd, &w.layout[i]);
                oldnotes::g_roots[odd] = &w.layout[i];
            }
        }
        std::printf("      %zu frames, %zu calls; %zu shadow-only lists, %zu transitions to undo, %zu frames with a signature not read\n", frame, told, shadowOnly, transitions, unread);
        Check(calls, "every list and its mirror were told the same calls with the same arguments, in the same order");
        Check(shadows && shadowOnly > 0, "the lists left out as shadow maps are the old way's");
        Check(back && transitions > 0, "the transitions, and those that put every resource back, are the old way's");
        Check(tables, "the tables' constant buffers are the old way's, each table once");
        Check(regions, "the ranges the scan reads are the old way's, byte for byte");
    }
    // A thread that knows a list has no mirror, then records in it after another thread's Reset gave it one.
    {
        lm::SetOn(false);
        Game one;
        const Plan plan = MakePlan(w, 5, 1, 400, 900, 8192);
        const std::vector<Op>& ops = plan.lists[0];
        Check(one.Make(w, 1), "a list the mirror never saw");
        L* list = one.lists[0].list.Get();
        Crew two(2);
        std::atomic<int> turn{0};
        const auto when = [&](int t, auto&& f) {
            while (turn.load() != t) std::this_thread::yield();
            f();
            turn.store(t + 1);
        };
        const auto open = [&] {
            one.lists[0].alloc[0]->Reset();
            list->Reset(one.lists[0].alloc[0].Get(), nullptr);
            ID3D12DescriptorHeap* const heaps[] = {w.heap.Get(), w.samplers.Get()};
            list->SetDescriptorHeaps(2, heaps);
        };
        two.Run([&](int t) {
            if (t == 0) {
                when(0, [&] {
                    open();
                    Record(w, list, ops.data(), ops.size());
                    list->Close();
                });
                when(2, [&] { Record(w, list, ops.data(), ops.size()); });
                when(4, [&] { Record(w, list, ops.data(), ops.size()); });
            } else {
                when(1, [&] {
                    lm::SetOn(true);
                    open();
                });
                when(3, [&] { lm::SetOn(false); });  // switched off in the middle: the mirror begun is finished
                when(5, [&] { list->Close(); });
            }
        });
        const std::vector<void*> mirrors = takeAll(one);
        Check(sameCalls(one, mirrors) && g_told[list]->words.size() > ops.size() * 4,
              "a list handed from thread to thread, and mirroring switched off in its middle: the mirror still has every call");
        lm::Drop(mirrors.data(), mirrors.size());
    }
    // A list freed by the game, and a new one at its address, recorded as it was made (open, no Reset): the old mirror is not its.
    {
        lm::SetOn(true);
        bool met = false, given = false;
        for (int i = 0; i < 200 && !met; ++i) {
            ComPtr<ID3D12CommandAllocator> a, b;
            ComPtr<ID3D12GraphicsCommandList> list;
            w.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
            w.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&b));
            w.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&list));
            list->Close();
            list->Reset(b.Get(), nullptr);
            list->Close();
            void* const was = list.Get();
            void* m = lm::Take(was);
            if (!m) break;
            lm::Drop(&m, 1);
            list.Reset();
            a->Reset();
            w.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a.Get(), nullptr, IID_PPV_ARGS(&list));
            met = list.Get() == was;
            list->Close();
            if (met) given = lm::Take(was) != nullptr;
        }
        if (met) Check(!given, "a new list at a freed one's address does not get the freed one's mirror");
        else std::printf("      (no new list came to a freed one's address here: not tried)\n");
    }
    g_spying.store(false);

    // The parts alone, at sizes the frames above do not reach.
    {
        std::mt19937_64 rng(9);
        bool merged = true, once = true, back = true;
        for (int round = 0; round < 60; ++round) {
            const size_t n = round < 20 ? rng() % 200 : rng() % 30000;
            const uint64_t base = rng() % 2 ? 0x1'0000'0000ull : 0x7F00'0000'0000ull, spread = 1ull << (12 + rng() % 24);
            std::vector<ns::Range> in;
            ns::FrameGather& g = gather;
            g.Begin();
            for (size_t i = 0; i < n; ++i) {
                ns::Range r{base + rng() % spread / (rng() % 4 ? 256 : 1) * (rng() % 4 ? 256 : 1), 256ull << rng() % 10, 1u << rng() % 8};
                if (rng() % 50 == 0) r.va = 0;
                if (rng() % 50 == 0) r.size = 0;
                if (i && rng() % 3 == 0) r = in[in.size() - 1 - rng() % std::min<size_t>(in.size(), 8)];
                if (rng() % 5 == 0) r.kinds |= 1u << rng() % 8;
                in.push_back(r);
                g.AddRange(r.va, r.size, r.kinds);
            }
            std::vector<ns::Range> out;
            g.Merge(&out);
            merged &= Same(out, ns::MergeRanges(in, ns::FrameGather::kMostRange));
            // Transitions and tables through made-up notes.
            static ns::ListNotes notes[3];
            std::vector<ns::Transition> all;
            std::map<std::pair<uint64_t, const void*>, uint32_t> uses;
            g.Begin();
            for (ns::ListNotes& l : notes) {
                l.Begin();
                const bool scene = rng() % 2;
                l.scenePasses = scene;
                l.RootSignature(false, 1, [&](uint64_t) { return &w.layout[1]; });
                for (size_t i = 0, k = rng() % 9000; i < k; ++i) {
                    const ns::Transition t{0x1000 + rng() % 700 * 64, rng() % 3 ? 0xFFFFFFFFu : static_cast<uint32_t>(rng() % 4), static_cast<uint32_t>(rng() % 4), static_cast<uint32_t>(rng() % 4)};
                    l.transitions.push_back(t);
                    all.push_back(t);
                    const uint64_t gpu = 0x1'0006'0000ull + rng() % 20000 * 32;
                    const uint32_t param = static_cast<uint32_t>(rng() % 3);
                    l.Table(false, param, gpu);
                    if (param < 2) uses[{gpu, &w.layout[1].params[param]}] |= scene ? ns::kFromScene : 0u;
                }
                g.Add(l, true);
            }
            back &= Same(g.Restore(), ns::RestoreTransitions(all));
            once &= g.Tables().size() == uses.size();
            for (const ns::TableUse& t : g.Tables()) once &= uses.count({t.gpu, t.layout}) && uses[{t.gpu, t.layout}] == t.scene;
        }
        Check(merged, "random ranges, up to 30,000: merged as before");
        Check(once, "random tables, up to 27,000 binds: each handle and layout once, with the scene's mark if any list has it");
        Check(back, "random transitions: undone as before");
        static ns::RootBook book;
        static ns::RootLayout layouts[2];
        bool found = true, full = false;
        size_t put = 0;
        for (; put < 5000 && !full; ++put) full = !book.Put(0x7000 + put * 64, &layouts[put % 2]);
        for (size_t i = 0; i + 1 < put; ++i) found &= book.Get(0x7000 + i * 64) == &layouts[i % 2];
        found &= book.Put(0x7000, &layouts[1]) && book.Get(0x7000) == &layouts[1] && !book.Get(0x7001) && !book.Get(0);
        Check(found && full && put - 1 == ns::RootBook::kMost, "the root signatures' book: each found, an address used again is the newest one's, full is said");
    }

    // What it costs.
    {
        Crew crew(threads);
        lm::SetOn(false);
        const Plan plan = MakePlan(w, 77, 80, 27000, 1000, 8192);
        std::printf("a frame: %zu lists, %zu calls, %zu of them descriptor tables; %d recording threads; %s\n", plan.lists.size(), plan.calls, plan.tables,
                    threads, hw ? "the graphics card's driver" : "WARP");
        std::vector<double> off, on, part[3], old[4];
        Gathered now;
        oldnotes::Frame was;
        lm::Stats before{};
        for (int f = 0; f < frames * 2; ++f) {
            const bool mirror = f >= frames;
            if (f == frames) {
                lm::SetOn(true);
                before = lm::GetStats();
            }
            const double ms = game.RecordAll(w, plan, crew);
            const bool warm = (f % frames) * 4 >= frames;
            if (warm) (mirror ? on : off).push_back(ms);
            if (!mirror) continue;
            const std::vector<void*> mirrors = takeAll(game);
            Gather(gather, mirrors, w, 1000, look, &now);
            lm::Release(mirrors.data(), mirrors.size(), w.fence.Get(), 0);
            was = oldnotes::Prepare(TellOld(w, plan), w.heaps, w.inc, 1000, look);
            if (!warm) continue;
            const double mine[3] = {now.gatherMs, now.lookMs, now.mergeMs}, theirs[4] = {was.gatherMs, was.sortMs, was.lookMs, was.mergeMs};
            for (int i = 0; i < 3; ++i) part[i].push_back(mine[i]);
            for (int i = 0; i < 4; ++i) old[i].push_back(theirs[i]);
        }
        const lm::Stats after = lm::GetStats();
        const double calls = static_cast<double>(plan.calls);
        std::printf("recording, all threads together: %.2f ms a frame without the mirrors, %.2f with them: the mirrors add %.2f ms, %.3f us a call\n",
                    Median(off), Median(on), Median(on) - Median(off), (Median(on) - Median(off)) * 1000 / calls);
        std::printf("the log's own estimate: %.3f us a call\n",
                    after.calls > before.calls ? oldnotes::Ms(0, static_cast<int64_t>(after.extraTicks - before.extraTicks)) * 1000 / static_cast<double>(after.calls - before.calls) : 0.0);
        std::printf("the Present's gathering: lists and tables %.3f ms (%zu tables), slots looked up %.3f, ranges merged %.3f (%zu into %zu)\n", Median(part[0]),
                    now.tables, Median(part[1]), Median(part[2]), now.ranges, now.regions.size());
        std::printf("   the old way:          lists %.3f ms, tables sorted %.3f (%zu, %zu different), slots looked up %.3f, ranges merged %.3f (%zu into %zu, %.1f MB)\n",
                    Median(old[0]), Median(old[1]), was.tables, was.uniqueTables, Median(old[2]), Median(old[3]), was.ranges, was.regions.size(),
                    static_cast<double>(ns::TotalBytes(was.regions)) / 1048576.0);
        const uint64_t mirrored = after.recordings - before.recordings;
        Check(mirrored == static_cast<uint64_t>(frames) * plan.lists.size() && after.calls - before.calls >= static_cast<uint64_t>(frames) * plan.calls,
              "every list of the frames was mirrored, and every call counted");
        lm::SetOn(false);
    }
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1u : 0u);  // the hooks stay in until the process is gone
    return 0;
}
