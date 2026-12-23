// FSR per eye, offline (src/upscale/FfxLoader.h, EyeUpscaler.h): a D3D12 device (the GPU; WARP with --warp),
// AMD's FidelityFX API DLL, two contexts at a Quest 3 eye (2688 x 2880, Quality 1792 x 1920), each eye
// dispatched over a few frames on synthetic inputs in AC6's formats (HDR colour, D32_FLOAT_S8X24 reversed-Z
// depth, R16G16 vectors), then made again at Performance and dispatched once more. Checks every call's
// code, AMD's runtime errors (debug checking on), the device still alive, and the output's colour.
// SKIP (exit 0), not FAIL, when there is no DLL or no D3D12 device (GitHub's machines).
// Run: build\bin\fsr_dispatch_selftest.exe [--warp] [--no-debug-layer]
// The DLL is looked for in %RUBICONVR_FFX_DIR%, beside this exe, then C:\Apps\_tools\fidelityfx-sdk-1.1.4.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <ffx_api/ffx_api.h>
#include <ffx_api/ffx_upscale.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/StereoUpscaleMath.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

template <class T>
void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

float HalfToFloat(uint16_t h) {
    const uint32_t sign = (h >> 15) & 1, exp = (h >> 10) & 0x1F, man = h & 0x3FF;
    float v;
    if (exp == 0) v = std::ldexp(static_cast<float>(man), -24);
    else if (exp == 31) v = man ? NAN : INFINITY;
    else v = std::ldexp(static_cast<float>(man | 0x400), static_cast<int>(exp) - 25);
    return sign ? -v : v;
}

// The D3D12 debug layer when the PC has it (Windows' Graphics Tools): its errors fail the test.
bool EnableDebugLayer() {
    ID3D12Debug* debug = nullptr;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) return false;
    debug->EnableDebugLayer();
    debug->Release();
    return true;
}

// The debug layer's errors so far (0 without it), the first few printed.
uint64_t DebugErrors(ID3D12Device* device) {
    ID3D12InfoQueue* q = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    uint64_t errors = 0, shown = 0;
    const uint64_t n = q->GetNumStoredMessages();
    for (uint64_t i = 0; i < n; ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity == D3D12_MESSAGE_SEVERITY_ERROR || m->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) {
            ++errors;
            if (shown++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
        }
    }
    q->Release();
    return errors;
}

ID3D12Device* MakeDevice(bool warp, std::string& name) {
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    ID3D12Device* device = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    if (!warp) {
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d{};
            adapter->GetDesc1(&d);
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) {
                char n[128]{};
                WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, n, sizeof(n) - 1, nullptr, nullptr);
                name = n;
                Release(adapter);
                break;
            }
            Release(adapter);
        }
    }
    // WARP only when asked: on 2026-12-21 (Windows 11 26300) WARP crashed inside d3d10warp.dll running
    // FSR 3.1.4's shaders (any depth format), so a PC without a GPU skips instead.
    if (!device && warp && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) {
        if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) name = "WARP";
        Release(adapter);
    }
    Release(factory);
    return device;
}

ID3D12Resource* Texture(ID3D12Device* dev, uint32_t w, uint32_t h, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                        D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear) {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc = {1, 0};
    desc.Flags = flags;
    ID3D12Resource* r = nullptr;
    if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, clear, IID_PPV_ARGS(&r)))) return nullptr;
    return r;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    return b;
}

// A crash inside a driver or AMD's DLL: name the module and offset before the process ends.
// This process's device answers "out of memory" after `left` more allocations, by a copy of its table of functions.
namespace NoMemory {
using Committed = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                              const D3D12_CLEAR_VALUE*, REFIID, void**);
using Heap = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_DESC*, REFIID, void**);
void* g_copy[128];
void** g_old = nullptr;
int g_left = 0;
Committed g_committed = nullptr;
Heap g_heap = nullptr;
HRESULT STDMETHODCALLTYPE MyCommitted(ID3D12Device* d, const D3D12_HEAP_PROPERTIES* a, D3D12_HEAP_FLAGS b, const D3D12_RESOURCE_DESC* c, D3D12_RESOURCE_STATES s,
                                      const D3D12_CLEAR_VALUE* v, REFIID i, void** o) {
    if (g_left-- > 0) return g_committed(d, a, b, c, s, v, i, o);
    if (o) *o = nullptr;
    return E_OUTOFMEMORY;
}
HRESULT STDMETHODCALLTYPE MyHeap(ID3D12Device* d, const D3D12_HEAP_DESC* a, REFIID i, void** o) {
    if (g_left-- > 0) return g_heap(d, a, i, o);
    if (o) *o = nullptr;
    return E_OUTOFMEMORY;
}
void Begin(ID3D12Device* d, int left) {
    void*** table = reinterpret_cast<void***>(d);
    g_old = *table;
    std::memcpy(g_copy, g_old, 100 * sizeof(void*));
    g_committed = reinterpret_cast<Committed>(g_copy[27]);
    g_heap = reinterpret_cast<Heap>(g_copy[28]);
    g_copy[27] = reinterpret_cast<void*>(&MyCommitted);
    g_copy[28] = reinterpret_cast<void*>(&MyHeap);
    g_left = left;
    *table = g_copy;
}
void End(ID3D12Device* d) { *reinterpret_cast<void***>(d) = g_old; }
}  // namespace NoMemory

LONG CALLBACK OnCrash(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    void* at = e->ExceptionRecord->ExceptionAddress;
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(at), &m)) {
        GetModuleFileNameA(m, name, MAX_PATH);
    }
    std::printf("CRASH: 0x%08lX in %s +0x%llX (thread %lu)\n", code, name,
                static_cast<unsigned long long>(static_cast<char*>(at) - reinterpret_cast<char*>(m)), GetCurrentThreadId());
    return EXCEPTION_CONTINUE_SEARCH;
}

std::wstring FindDll() {
    const std::wstring name = kFfxDllName;
    std::vector<std::wstring> dirs;
    wchar_t env[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"RUBICONVR_FFX_DIR", env, MAX_PATH)) dirs.push_back(env);
    dirs.push_back(OwnModuleDir());
    dirs.push_back(L"C:\\Apps\\_tools\\fidelityfx-sdk-1.1.4");
    for (const auto& d : dirs) {
        if (GetFileAttributesW((d + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES) return d;
    }
    return {};
}

struct Gpu {
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    uint64_t value = 0;
    HANDLE event = nullptr;

    bool Run() {
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++value);
        fence->SetEventOnCompletion(value, event);
        if (WaitForSingleObject(event, 60000) != WAIT_OBJECT_0) return false;
        alloc->Reset();
        list->Reset(alloc, nullptr);
        return device->GetDeviceRemovedReason() == S_OK;
    }
};
}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // every line out before a crash in a driver
    AddVectoredExceptionHandler(1, OnCrash);
    bool warp = false, noDebugLayer = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--warp") == 0) warp = true;
        if (std::strcmp(argv[i], "--no-debug-layer") == 0) noDebugLayer = true;
    }

    // The loader without a DLL: off, a clear reason.
    {
        FfxLoader none;
        Check(!none.Load(L"C:\\no\\such\\folder") && std::strstr(none.Failure(), "is not beside the mod") && !none.Loaded(),
              "no DLL: FSR off ('no DLL')");
    }

    const std::wstring dir = FindDll();
    if (dir.empty()) {
        std::printf("SKIP: amd_fidelityfx_dx12.dll not found (RUBICONVR_FFX_DIR, beside the test, C:\\Apps\\_tools\\fidelityfx-sdk-1.1.4)\n");
        return g_failures ? 1 : 0;
    }
    FfxLoader ffx;
    Check(ffx.Load(dir), "the DLL loads with its five entry points");
    if (!ffx.Loaded()) return 1;
    const DllInfo& info = ffx.Info();
    std::printf("      version %s, %s, %s, %s '%s' (0x%08lX)\n", info.Version().c_str(), info.company.c_str(), info.description.c_str(),
                info.signedByAnyone ? "signed by" : "no valid signature", info.signer.c_str(), static_cast<unsigned long>(info.trust));
    Check(info.version[0] >= 1, "its version block is read");

    Gpu g;
    std::string adapter;
    const bool debugLayer = !noDebugLayer && EnableDebugLayer();
    g.device = MakeDevice(warp, adapter);
    if (!g.device) {
        std::printf("SKIP: no D3D12 GPU (WARP crashes running FSR's shaders; --warp tries it anyway)\n");
        return g_failures ? 1 : 0;
    }
    std::printf("      device: %s, D3D12 debug layer %s\n", adapter.c_str(), debugLayer ? "on" : "not installed");
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    bool ok = SUCCEEDED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) &&
              SUCCEEDED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.alloc))) &&
              SUCCEEDED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc, nullptr, IID_PPV_ARGS(&g.list))) &&
              SUCCEEDED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)));
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Check(ok && g.event, "queue, list and fence");
    if (!ok) return 1;

    // The upscaler providers the DLL (and AMD's driver) offer on this device.
    {
        uint64_t count = 0;
        ffxQueryDescGetVersions q{};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = g.device;
        q.outputCount = &count;
        uint64_t ids[16]{};
        const char* names[16]{};
        bool listed = ffx.Query(nullptr, &q.header) == FFX_API_RETURN_OK && count > 0;
        if (listed) {
            if (count > 16) count = 16;
            q.versionIds = ids;
            q.versionNames = names;
            listed = ffx.Query(nullptr, &q.header) == FFX_API_RETURN_OK;
        }
        Check(listed, "the DLL lists its upscaler providers");
        for (uint64_t i = 0; listed && i < count; ++i) {
            std::printf("      provider offered: %s (0x%llX)%s\n", names[i] ? names[i] : "?",
                        static_cast<unsigned long long>(ids[i]), static_cast<int>(i) == PickFsr4(names, count) ? ": FSR 4, asked for" : "");
        }
    }

    // Direct3D has no memory left while AMD's real file makes a context: it throws an int, which must end in a code (common/Guarded.h) and not in
    // the end of the game, and the file must work afterwards.
    {
        int threw = 0, made = 0;
        for (const int left : {0, 2, 6}) {
            EyeUpscaler poor(ffx);
            EyeUpscalerConfig c;
            c.eye = {1280, 720};
            c.maxRender = {640, 360};
            c.preferFsr4 = left != 2;  // the DLL's own version once
            NoMemory::Begin(g.device, left);
            const bool ok = poor.Create(g.device, c);
            NoMemory::End(g.device);
            ok ? ++made : ++threw;
            std::printf("      memory gone after %d allocations: %s\n", left, ok ? "made all the same" : "no context, and we are still here");
        }
        Check(threw > 0 && made + threw == 3, "no memory left while the contexts are made: no context, no crash");
    }

    // Two contexts at a Quest 3 eye, Quality, AC6's shape, AMD's checks on.
    EyeUpscaler up(ffx);
    EyeUpscalerConfig cfg;
    cfg.eye = {2688, 2880};
    cfg.preset = Preset::Quality;
    cfg.shape.debugChecking = true;
    Check(up.Create(g.device, cfg), "two contexts made at 2688 x 2880 (Quality)");
    if (!up.Ready()) return 1;
    std::printf("      providers: left %s (0x%llX), right %s (0x%llX)\n", up.Provider(0),
                static_cast<unsigned long long>(up.ProviderId(0)), up.Provider(1),
                static_cast<unsigned long long>(up.ProviderId(1)));
    Check(up.Render() == Size{1792, 1920} && up.PhaseCount() == 18, "render 1792 x 1920, 18 jitter phases");
    Check(up.Provider(0)[0] != 0 && up.Provider(1)[0] != 0, "each context names its provider");

    // Inputs at the render size, one set per eye (as native stereo will have), cleared to known values.
    const Size rs = up.Render();
    const float colour[2][4] = {{0.25f, 0.5f, 0.75f, 1.0f}, {0.8f, 0.4f, 0.1f, 1.0f}};
    ID3D12Resource *col[2]{}, *dep[2]{}, *mv[2]{}, *out[2]{};
    ID3D12DescriptorHeap *rtvHeap = nullptr, *dsvHeap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    g.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap));
    hd = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    g.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvHeap));
    const UINT rtvStep = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const UINT dsvStep = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    bool made = rtvHeap && dsvHeap;
    std::vector<D3D12_RESOURCE_BARRIER> toRead;
    for (int e = 0; e < 2 && made; ++e) {
        D3D12_CLEAR_VALUE cc{DXGI_FORMAT_R16G16B16A16_FLOAT, {colour[e][0], colour[e][1], colour[e][2], colour[e][3]}};
        col[e] = Texture(g.device, rs.w, rs.h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                         D3D12_RESOURCE_STATE_RENDER_TARGET, &cc);
        D3D12_CLEAR_VALUE mc{DXGI_FORMAT_R16G16_FLOAT, {0, 0, 0, 0}};
        mv[e] = Texture(g.device, rs.w, rs.h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, &mc);
        D3D12_CLEAR_VALUE dc{};
        dc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        dc.DepthStencil = {0.01f, 0};  // reversed-Z: about 10 m at near 0.1
        dep[e] = Texture(g.device, rs.w, rs.h, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                         D3D12_RESOURCE_STATE_DEPTH_WRITE, &dc);
        out[e] = Texture(g.device, cfg.eye.w, cfg.eye.h, DXGI_FORMAT_R16G16B16A16_FLOAT,
                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr);
        made = col[e] && mv[e] && dep[e] && out[e];
        if (!made) break;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(e * 2) * rtvStep;
        g.device->CreateRenderTargetView(col[e], nullptr, rtv);
        g.list->ClearRenderTargetView(rtv, colour[e], 0, nullptr);
        rtv.ptr += rtvStep;
        g.device->CreateRenderTargetView(mv[e], nullptr, rtv);
        const float zero[4] = {0, 0, 0, 0};
        g.list->ClearRenderTargetView(rtv, zero, 0, nullptr);
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvHeap->GetCPUDescriptorHandleForHeapStart();
        dsv.ptr += static_cast<SIZE_T>(e) * dsvStep;
        g.device->CreateDepthStencilView(dep[e], nullptr, dsv);
        g.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0.01f, 0, 0, nullptr);
        toRead.push_back(Transition(col[e], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
        toRead.push_back(Transition(mv[e], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
        toRead.push_back(Transition(dep[e], D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
    }
    Check(made, "synthetic inputs per eye: colour RGBA16F, depth D32S8, vectors RG16F, output 2688 x 2880");
    if (!made) return 1;
    g.list->ResourceBarrier(static_cast<UINT>(toRead.size()), toRead.data());

    // Four frames, both eyes each frame, each eye walking the jitter sequence.
    auto dispatchBoth = [&](int frames, Size render, uint64_t& nowMs) {
        bool all = true;
        for (int f = 0; f < frames; ++f) {
            nowMs += 11;
            for (int e = 0; e < 2; ++e) {
                EyeInputs in;
                in.list = g.list;
                in.color = col[e];
                in.depth = dep[e];
                in.motionVectors = mv[e];
                in.output = out[e];
                in.render = render;
                in.jitter = up.JitterFor(f);
                in.mvScale = MotionVectorScale(render, MvSpace::Uv, false);
                in.fovYRad = 0.768f + 0.960f;
                in.frame.nowMs = nowMs;
                const uint32_t r = up.Dispatch(e, in);
                if (r != 0) std::printf("      dispatch frame %d eye %d: code %u\n", f, e, r);
                all = all && r == 0;
            }
        }
        return all;
    };
    uint64_t nowMs = 100000;
    Check(dispatchBoth(4, rs, nowMs), "4 frames x 2 eyes dispatched, every code 0");
    Check(g.Run(), "the GPU ran them; the device is alive");
    const EyeStats s0 = up.Stats(0), s1 = up.Stats(1);
    Check(s0.dispatches == 4 && s1.dispatches == 4 && s0.failed == 0 && s1.failed == 0, "4 dispatches per eye, none failed");
    Check(s0.resets == 1 && s1.resets == 1 && s0.lastWhy == kResetFirst, "one reset per eye: its first frame");
    Check(EyeUpscaler::MessageErrors() == 0, "AMD's runtime reported no error (debug checking on)");
    std::printf("      AMD's runtime: %llu error(s), %llu warning(s)\n",
                static_cast<unsigned long long>(EyeUpscaler::MessageErrors()),
                static_cast<unsigned long long>(EyeUpscaler::MessageWarnings()));

    // Read a 16 x 16 block from the middle of each eye's output: the eye's own flat colour.
    ID3D12Resource* readback = nullptr;
    {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC buf{};
        buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buf.Width = 2 * 256 * 16;
        buf.Height = 1;
        buf.DepthOrArraySize = 1;
        buf.MipLevels = 1;
        buf.SampleDesc = {1, 0};
        buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                          IID_PPV_ARGS(&readback));
    }
    bool colourOk = readback != nullptr;
    if (readback) {
        for (int e = 0; e < 2; ++e) {
            D3D12_RESOURCE_BARRIER b = Transition(out[e], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            g.list->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource = out[e];
            src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION dst{};
            dst.pResource = readback;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Offset = static_cast<UINT64>(e) * 256 * 16;
            dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R16G16B16A16_FLOAT, 16, 16, 1, 256};
            const D3D12_BOX box{cfg.eye.w / 2, cfg.eye.h / 2, 0, cfg.eye.w / 2 + 16, cfg.eye.h / 2 + 16, 1};
            g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            b = Transition(out[e], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            g.list->ResourceBarrier(1, &b);
        }
        colourOk = g.Run();
        void* p = nullptr;
        const D3D12_RANGE whole{0, 2 * 256 * 16};
        if (colourOk && SUCCEEDED(readback->Map(0, &whole, &p))) {
            for (int e = 0; e < 2; ++e) {
                const auto* px = reinterpret_cast<const uint16_t*>(static_cast<const char*>(p) + e * 256 * 16 + 8 * 256 + 8 * 8);
                const float r = HalfToFloat(px[0]), gg = HalfToFloat(px[1]), b = HalfToFloat(px[2]);
                std::printf("      %s eye's output at the centre: %.3f %.3f %.3f (in: %.2f %.2f %.2f)\n", e ? "right" : "left",
                            r, gg, b, colour[e][0], colour[e][1], colour[e][2]);
                colourOk = colourOk && std::fabs(r - colour[e][0]) < 0.05f && std::fabs(gg - colour[e][1]) < 0.05f &&
                           std::fabs(b - colour[e][2]) < 0.05f;
            }
            const D3D12_RANGE none{0, 0};
            readback->Unmap(0, &none);
        } else {
            colourOk = false;
        }
    }
    Check(colourOk, "each eye's output is its own input colour (no eye's image in the other's context)");

    // Made again at Performance (the GPU is idle: Run waited), then one more frame of each eye.
    EyeUpscalerConfig perf = cfg;
    perf.preset = Preset::Performance;
    Check(up.Resize(perf) && up.Render() == Size{1344, 1440} && up.PhaseCount() == 32,
          "made again at Performance: 1344 x 1440, 32 phases");
    Check(dispatchBoth(1, up.Render(), nowMs), "a frame per eye at Performance, every code 0");
    Check(g.Run(), "the GPU ran it; the device is alive");
    Check(up.Stats(0).lastWhy == kResetFirst, "a context made again starts with a reset");
    Check(EyeUpscaler::MessageErrors() == 0, "still no runtime error");
    Check(DebugErrors(g.device) == 0, "no D3D12 debug-layer error (when it is installed)");

    // A render size over the context's is refused before it reaches AMD's DLL.
    EyeInputs big;
    big.list = g.list;
    big.color = col[0];
    big.depth = dep[0];
    big.motionVectors = mv[0];
    big.output = out[0];
    big.render = {1792, 1920};
    Check(up.Dispatch(0, big) == FFX_API_RETURN_ERROR_PARAMETER, "a render larger than the context's: refused");
    g.list->Close();  // nothing recorded is run

    up.Destroy();
    Check(!up.Ready(), "destroyed");

    // The stereo path's `fsr` (upscale/StereoUpscale.cpp): the game's finished 8-bit frames, each eye's own part
    // (1345 x 1300, Quest 3 fit cover with a 5 deg margin) to 3237 x 3102, non-linear colour, a zeroed R32 depth
    // and zeroed vectors, every frame a fresh history, no jitter, into a 10-bit output.
    {
        g.alloc->Reset();
        g.list->Reset(g.alloc, nullptr);
        EyeUpscaler st(ffx);
        EyeUpscalerConfig sc;
        sc.eye = {3237, 3102};
        sc.maxRender = {1345, 1300};
        sc.shape = FinishedFrameShape(false);
        sc.shape.debugChecking = true;
        Check(st.Create(g.device, sc) && st.Render() == Size{1345, 1300},
              "stereo path: two contexts at 3237 x 3102 from up to 1345 x 1300 (a given size, x2.4), non-linear");
        const uint8_t in8[2][4] = {{64, 128, 192, 255}, {200, 100, 50, 255}};
        ID3D12Resource *sCol[2]{}, *sDep[2]{}, *sMv[2]{}, *sOut[2]{};
        bool sMade = st.Ready();
        std::vector<D3D12_RESOURCE_BARRIER> sRead;
        for (int e = 0; e < 2 && sMade; ++e) {
            const float c[4] = {in8[e][0] / 255.0f, in8[e][1] / 255.0f, in8[e][2] / 255.0f, 1.0f};
            D3D12_CLEAR_VALUE cc{DXGI_FORMAT_R8G8B8A8_UNORM, {c[0], c[1], c[2], c[3]}};
            sCol[e] = Texture(g.device, 1345, 1300, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                              D3D12_RESOURCE_STATE_RENDER_TARGET, &cc);
            sDep[e] = Texture(g.device, 1345, 1300, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr);
            sMv[e] = Texture(g.device, 1345, 1300, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_NONE,
                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr);
            sOut[e] = Texture(g.device, 3237, 3102, DXGI_FORMAT_R10G10B10A2_UNORM,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr);
            sMade = sCol[e] && sDep[e] && sMv[e] && sOut[e];
            if (!sMade) break;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
            rtv.ptr += static_cast<SIZE_T>(e) * rtvStep;
            g.device->CreateRenderTargetView(sCol[e], nullptr, rtv);
            g.list->ClearRenderTargetView(rtv, c, 0, nullptr);
            sRead.push_back(Transition(sCol[e], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
        }
        Check(sMade, "stereo path: RGBA8 colour, a zeroed R32 depth and RG16F vectors, a 10-bit output");
        if (sMade) {
            g.list->ResourceBarrier(static_cast<UINT>(sRead.size()), sRead.data());
            bool all = true;
            uint64_t t = 200000;
            for (int f = 0; f < 2; ++f) {
                t += 11;
                for (int e = 0; e < 2; ++e) {
                    EyeInputs x;
                    x.list = g.list;
                    x.color = sCol[e];
                    x.depth = sDep[e];
                    x.motionVectors = sMv[e];
                    x.output = sOut[e];
                    x.render = {e ? 1340u : 1345u, 1300u};  // the right eye's part a little narrower
                    x.fovYRad = 1.8f;
                    x.sharpen = true;
                    x.sharpness = 0.5f;
                    x.dispatchFlags = kDispatchNonLinearSrgb;
                    x.frame.gameReset = true;
                    x.frame.nowMs = t;
                    const uint32_t r = st.Dispatch(e, x);
                    if (r != 0) std::printf("      stereo path dispatch frame %d eye %d: code %u\n", f, e, r);
                    all = all && r == 0;
                }
            }
            Check(all, "stereo path: 2 frames x 2 eyes dispatched, every code 0");
            // The centre of each eye's output, read back as 10-bit values.
            ID3D12Resource* rb = nullptr;
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
            D3D12_RESOURCE_DESC buf{};
            buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buf.Width = 2 * 256 * 16;
            buf.Height = 1;
            buf.DepthOrArraySize = 1;
            buf.MipLevels = 1;
            buf.SampleDesc = {1, 0};
            buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&rb));
            for (int e = 0; rb && e < 2; ++e) {
                D3D12_RESOURCE_BARRIER b = Transition(sOut[e], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
                g.list->ResourceBarrier(1, &b);
                D3D12_TEXTURE_COPY_LOCATION src{};
                src.pResource = sOut[e];
                src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION dst{};
                dst.pResource = rb;
                dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                dst.PlacedFootprint.Offset = static_cast<UINT64>(e) * 256 * 16;
                dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R10G10B10A2_UNORM, 16, 16, 1, 256};
                const D3D12_BOX box{3237 / 2, 3102 / 2, 0, 3237 / 2 + 16, 3102 / 2 + 16, 1};
                g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
            }
            const bool ran = g.Run();
            Check(ran, "stereo path: the GPU ran them; the device is alive");
            const EyeStats a = st.Stats(0), b = st.Stats(1);
            Check(a.dispatches == 2 && b.dispatches == 2 && a.resets == 2 && b.resets == 2 && (a.lastWhy & kResetGame) &&
                      a.failed == 0 && b.failed == 0,
                  "stereo path: every dispatch a fresh history (reset), none failed");
            bool sOk = rb != nullptr && ran;
            void* p = nullptr;
            const D3D12_RANGE whole{0, 2 * 256 * 16};
            if (sOk && SUCCEEDED(rb->Map(0, &whole, &p))) {
                for (int e = 0; e < 2; ++e) {
                    uint32_t v;
                    std::memcpy(&v, static_cast<const char*>(p) + e * 256 * 16 + 8 * 256 + 8 * 4, 4);
                    const float r = (v & 1023) / 1023.0f, gg = ((v >> 10) & 1023) / 1023.0f, bb = ((v >> 20) & 1023) / 1023.0f;
                    std::printf("      stereo path, %s eye's output at the centre: %.3f %.3f %.3f (in: %.3f %.3f %.3f)\n",
                                e ? "right" : "left", r, gg, bb, in8[e][0] / 255.0f, in8[e][1] / 255.0f, in8[e][2] / 255.0f);
                    sOk = sOk && std::fabs(r - in8[e][0] / 255.0f) < 0.02f && std::fabs(gg - in8[e][1] / 255.0f) < 0.02f &&
                          std::fabs(bb - in8[e][2] / 255.0f) < 0.02f;
                }
                const D3D12_RANGE none{0, 0};
                rb->Unmap(0, &none);
            } else {
                sOk = false;
            }
            Check(sOk, "stereo path: each eye's output is its own flat colour, within 2% (perceptual colour kept)");
            Check(EyeUpscaler::MessageErrors() == 0, "stereo path: AMD's runtime reported no error");
            Release(rb);
        }
        st.Destroy();
        for (int e = 0; e < 2; ++e) {
            Release(sCol[e]);
            Release(sDep[e]);
            Release(sMv[e]);
            Release(sOut[e]);
        }
    }
    Check(DebugErrors(g.device) == 0, "no D3D12 debug-layer error after the stereo path's shape either");

    for (int e = 0; e < 2; ++e) {
        Release(col[e]);
        Release(dep[e]);
        Release(mv[e]);
        Release(out[e]);
    }
    Release(readback);
    Release(rtvHeap);
    Release(dsvHeap);
    Release(g.list);
    Release(g.alloc);
    Release(g.fence);
    Release(g.queue);
    Release(g.device);
    CloseHandle(g.event);
    ffx.Unload();

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
