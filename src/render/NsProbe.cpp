// M2 step P1: the native-stereo probe (render/NsProbe.h). The hook pattern (inline in the system
// DLL at the method's address, a published trampoline a detour waits for, the guard against the
// game's exe) is PresentHook.cpp's; the deferred constant-buffer read at ExecuteCommandLists is
// Genkō's (endynamoo/tsushimavr, MIT, same author, src/platform/Probe.cpp: "some engines bind the
// slot first and fill the upload buffer later in the frame"). Written new for this probe.
//
// Cost: without rubiconvr_ns_probe.txt nothing here is installed. With it, outside a burst, each
// hooked command-list call is one relaxed atomic load; ExecuteCommandLists adds two counters;
// resource and view creation record a map entry. Inside a burst (3 frames) the calls fill
// per-list records (one writer per list: the thread recording it) and ExecuteCommandLists copies
// the main candidates' constant buffers (a few KB each). Everything is formatted and written on the
// probe's own thread.
#include "render/NsProbe.h"

#include <windows.h>
#include <d3d12.h>
#include <share.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <safetyhook.hpp>

#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/RealDevice.h"
#include "platform/WindowsModule.h"
#include "probe/BurstClock.h"
#include "probe/CameraScan.h"
#include "probe/D3D12Slots.h"
#include "probe/MatrixScan.h"
#include "probe/PassSummary.h"
#include "probe/ViewConstScan.h"
#include "render/CamWrite.h"
#include "render/HookTarget.h"
#include "render/ListMirror.h"
#include "render/NsReplay.h"
#include "render/Palette.h"
#include "wreck/EnemyMesh.h"
#include "render/PresentHook.h"
#include "render/ShaderWatch.h"
#include "ui/IconProbe.h"
#include "ui/IconSwap.h"
#include "ui/UiSplit.h"
#include "xr/XrScreen.h"

namespace rv::nsprobe {
namespace {

std::atomic<bool> g_enabled{false};
std::wstring g_dir;
double g_qpcPerMs = 1.0;
bool g_cameraReadable = false;

int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double Ms(int64_t ticks) { return static_cast<double>(ticks) / g_qpcPerMs; }

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

bool FileThere(const wchar_t* name) {
    return GetFileAttributesW((g_dir + name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// ---- Guarded reads: through the game bridge (bridge/Memory.h: VirtualQuery-checked, under __try) -------

bool GuardedCopy(void* dst, const void* src, size_t n) {
    return bridge::Mem().ReadBytes(reinterpret_cast<uintptr_t>(src), dst, n);
}

bool ReadU64(uint64_t address, uint64_t* out) { return bridge::Mem().Read(static_cast<uintptr_t>(address), out); }

// The camera addresses this run, from the bridge's registry (0 when missing; the feature is then off).
uint64_t CameraSlot() { return bridge::Address(bridge::Addr::CSCamera); }
uint64_t CSCameraVt() { return bridge::Address(bridge::Addr::CSCameraVtable); }
uint64_t PerspVt() { return bridge::Address(bridge::Addr::PerspCameraVtable); }

// ---- The guard: system runtime only, never the game's exe (HookTarget.h) ---------------------------

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

bool InsideGameExe(const void* address) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return hooktarget::InsideImage(reinterpret_cast<uintptr_t>(address), base, nt->OptionalHeader.SizeOfImage);
}

std::mutex g_hookMutex;
std::vector<void*> g_hookedTargets;

template <typename Fn> struct Hook {
    SafetyHookInline hook;
    std::atomic<Fn> fn{nullptr};
};

template <typename Fn> Fn Orig(const Hook<Fn>& h) {
    Fn f = h.fn.load(std::memory_order_acquire);
    while (!f) {
        YieldProcessor();
        f = h.fn.load(std::memory_order_acquire);
    }
    return f;
}

template <typename Fn> bool Install(Hook<Fn>& h, void* target, void* detour, const char* what) {
    if (!target) {
        Log("ns: %s: no method address: not hooked", what);
        return false;
    }
    char name[MAX_PATH]{};
    const bool inModule = ModuleName(target, name, sizeof(name));
    if (InsideGameExe(target) || !inModule || !hooktarget::AllowedModule(name, winmodule::FromWindows(target))) {
        Log("ns: %s at %p is in %s: NOT hooked (only the D3D12 runtime; never the game's exe)", what, target,
            inModule ? name : "no module");
        return false;
    }
    std::lock_guard lock(g_hookMutex);
    if (std::find(g_hookedTargets.begin(), g_hookedTargets.end(), target) != g_hookedTargets.end()) {
        Log("ns: %s at %p is a method already hooked: skipped", what, target);
        return false;
    }
    h.hook = safetyhook::create_inline(target, detour);
    if (!h.hook) {
        Log("ns: FAILED to hook %s at %p (%s)", what, target, name);
        return false;
    }
    h.fn.store(h.hook.original<Fn>(), std::memory_order_release);
    g_hookedTargets.push_back(target);
    Log("ns: %s hooked at %p (%s)", what, target, name);
    return true;
}

// ---- Targets (RTV/DSV descriptors) and upload buffers --------------------------------------------

SRWLOCK g_viewLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, Target> g_views;  // a descriptor's CPU handle -> its target
UINT g_rtvInc = 0, g_dsvInc = 0;

Target TargetOf(SIZE_T handle) {
    AcquireSRWLockShared(&g_viewLock);
    const auto it = g_views.find(handle);
    Target t = it != g_views.end() ? it->second : Target{};
    ReleaseSRWLockShared(&g_viewLock);
    return t;
}

void SetView(SIZE_T handle, ID3D12Resource* resource, int viewFormat, UINT mip) {
    Target t;
    if (resource) {
        const D3D12_RESOURCE_DESC d = resource->GetDesc();
        t.known = true;
        t.format = viewFormat ? viewFormat : static_cast<int>(d.Format);
        t.width = static_cast<uint32_t>(std::max<UINT64>(1, d.Width >> mip));
        t.height = std::max<uint32_t>(1, d.Height >> mip);
        t.id = reinterpret_cast<uint64_t>(resource);
    }
    AcquireSRWLockExclusive(&g_viewLock);
    if (t.known) {
        g_views[handle] = t;
    } else {
        g_views.erase(handle);
    }
    ReleaseSRWLockExclusive(&g_viewLock);
}

struct Upload {
    uint64_t size = 0;
    uint8_t* cpu = nullptr;
};
SRWLOCK g_uploadLock = SRWLOCK_INIT;
std::map<uint64_t, Upload> g_uploads;  // GPU VA -> our own persistent mapping
std::atomic<uint64_t> g_uploadsTracked{0};
std::atomic<uint64_t> g_uploadMapFailed{0};

bool CpuVisible(const D3D12_HEAP_PROPERTIES& hp) {
    if (hp.Type == D3D12_HEAP_TYPE_UPLOAD || hp.Type == D3D12_HEAP_TYPE_GPU_UPLOAD) return true;
    return hp.Type == D3D12_HEAP_TYPE_CUSTOM && (hp.CPUPageProperty == D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE ||
                                                 hp.CPUPageProperty == D3D12_CPU_PAGE_PROPERTY_WRITE_BACK);
}

// A CPU-visible buffer the game made: mapped once by us (Map is free-threaded and counted; the
// game's own mapping is untouched) so its GPU VA range reads back. A newer buffer at the same VA
// replaces the older entries it overlaps.
void TrackResource(void** out, uint32_t state) {
    if (!out || !*out) return;
    icons::OnResource(static_cast<IUnknown*>(*out), state);  // the button icons (off: one load)
    ID3D12Resource* r = nullptr;
    if (FAILED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&r))) || !r) return;
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    D3D12_HEAP_PROPERTIES hp{};
    D3D12_HEAP_FLAGS hf{};
    if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && SUCCEEDED(r->GetHeapProperties(&hp, &hf)) &&
        CpuVisible(hp)) {
        void* cpu = nullptr;
        const uint64_t va = r->GetGPUVirtualAddress();
        if (va && SUCCEEDED(r->Map(0, nullptr, &cpu)) && cpu) {
            AcquireSRWLockExclusive(&g_uploadLock);
            const uint64_t end = va + d.Width;
            auto it = g_uploads.lower_bound(va);
            if (it != g_uploads.begin()) {
                auto prev = std::prev(it);
                if (prev->first + prev->second.size > va) it = prev;
            }
            while (it != g_uploads.end() && it->first < end) it = g_uploads.erase(it);
            g_uploads[va] = Upload{d.Width, static_cast<uint8_t*>(cpu)};
            ReleaseSRWLockExclusive(&g_uploadLock);
            g_uploadsTracked.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_uploadMapFailed.fetch_add(1, std::memory_order_relaxed);
        }
    }
    r->Release();
}

bool ResolveUpload(uint64_t va, const uint8_t** cpu, size_t* avail) {
    bool ok = false;
    AcquireSRWLockShared(&g_uploadLock);
    auto it = g_uploads.upper_bound(va);
    if (it != g_uploads.begin()) {
        --it;
        if (va < it->first + it->second.size) {
            *cpu = it->second.cpu + (va - it->first);
            *avail = static_cast<size_t>(it->first + it->second.size - va);
            ok = true;
        }
    }
    ReleaseSRWLockShared(&g_uploadLock);
    return ok;
}

// ---- Queues -------------------------------------------------------------------------------------------

struct QueueInfo {
    void* queue = nullptr;
    int type = -1;
    int priority = 0;
};
std::mutex g_queueMutex;
std::vector<QueueInfo> g_queues;

QueueInfo QueueInfoOf(ID3D12CommandQueue* q) {
    {
        std::lock_guard lock(g_queueMutex);
        for (const auto& i : g_queues)
            if (i.queue == q) return i;
    }
    const D3D12_COMMAND_QUEUE_DESC d = q->GetDesc();
    QueueInfo info{q, static_cast<int>(d.Type), d.Priority};
    std::lock_guard lock(g_queueMutex);
    if (g_queues.size() < 64) g_queues.push_back(info);
    return info;
}

const char* QueueTypeName(int t) {
    switch (t) {
        case D3D12_COMMAND_LIST_TYPE_DIRECT: return "DIRECT";
        case D3D12_COMMAND_LIST_TYPE_BUNDLE: return "BUNDLE";
        case D3D12_COMMAND_LIST_TYPE_COMPUTE: return "COMPUTE";
        case D3D12_COMMAND_LIST_TYPE_COPY: return "COPY";
        default: return "OTHER";
    }
}

// ---- The burst's records -----------------------------------------------------------------------------

std::atomic<bool> g_recording{false};
std::atomic<int> g_inside{0};  // detours inside a recording section
std::atomic<uint32_t> g_burstId{0};
std::atomic<int> g_frame{0};
std::atomic<int64_t> g_lastPresentQpc{0};
std::atomic<int64_t> g_firstPresentQpc{0};
std::atomic<int64_t> g_burstStartQpc{0};
std::atomic<bool> g_burstAuto{false};
std::atomic<uint32_t> g_eclSeq{0};

// Entered by every hooked call while a burst records; the probe's thread waits for none inside
// before it reads the records (seq_cst both ways: a call either sees the stop or is counted).
struct RecScope {
    bool on = false;
    RecScope() {
        if (!g_recording.load(std::memory_order_relaxed)) return;
        g_inside.fetch_add(1);
        if (g_recording.load()) {
            on = true;
        } else {
            g_inside.fetch_sub(1);
        }
    }
    ~RecScope() {
        if (on) g_inside.fetch_sub(1);
    }
};

constexpr size_t kMaxPasses = 512;
constexpr size_t kMaxRecs = 4096;
constexpr int kRootSlots = 64;

struct ListRec {
    void* list = nullptr;
    int type = -1;
    DWORD recordThread = 0;
    bool partial = false;  // Reset before the burst: the start is missing
    bool overflow = false;
    std::vector<Pass> passes;
    uint64_t gfxRoot[kRootSlots]{};
    uint64_t cmpRoot[kRootSlots]{};
    bool hasVp = false;
    float vp[6]{};
    // At ExecuteCommandLists.
    bool submitted = false;
    int frame = -1;
    uint32_t eclSeq = 0;
    uint32_t eclIndex = 0;

    Pass& Cur() {
        if (passes.empty()) passes.emplace_back();
        return passes.back();
    }
    // A new pass with these targets, or the current one retargeted while it has no work yet.
    void BeginPass(const Pass& targets) {
        if (!passes.empty() && !passes.back().HasWork()) {
            Pass& p = passes.back();
            std::memcpy(p.rt, targets.rt, sizeof(p.rt));
            p.rtCount = targets.rtCount;
            p.ds = targets.ds;
            p.hasDs = targets.hasDs;
            return;
        }
        if (passes.size() >= kMaxPasses) {
            overflow = true;
            return;
        }
        Pass p;
        std::memcpy(p.rt, targets.rt, sizeof(p.rt));
        p.rtCount = targets.rtCount;
        p.ds = targets.ds;
        p.hasDs = targets.hasDs;
        passes.push_back(p);
    }
    // The first draw or dispatch of a pass: the root CBVs bound earlier in the list apply to it.
    void FirstWork(Pass& p, bool compute) {
        const uint64_t* roots = compute ? cmpRoot : gfxRoot;
        for (int i = 0; i < kRootSlots; ++i)
            if (roots[i]) p.AddCbv(static_cast<uint32_t>(i), roots[i], compute);
        if (!compute && !p.hasViewport && hasVp) {
            p.hasViewport = true;
            std::memcpy(p.vp, vp, sizeof(vp));
        }
    }
};

SRWLOCK g_recLock = SRWLOCK_INIT;
std::unordered_map<void*, ListRec*> g_recByList;
std::vector<std::unique_ptr<ListRec>> g_recAll;

struct RecCache {
    void* list = nullptr;
    ListRec* rec = nullptr;
    uint32_t burst = 0;
};
thread_local RecCache t_rec;

std::atomic<size_t> g_recCount{0};

ListRec* NewRec(void* list, bool partial) {
    if (g_recCount.load(std::memory_order_relaxed) >= kMaxRecs) return nullptr;
    auto rec = std::make_unique<ListRec>();
    rec->list = list;
    rec->partial = partial;
    rec->recordThread = GetCurrentThreadId();
    rec->type = static_cast<int>(static_cast<ID3D12GraphicsCommandList*>(list)->GetType());
    ListRec* raw = rec.get();
    AcquireSRWLockExclusive(&g_recLock);
    if (g_recAll.size() >= kMaxRecs) {
        raw = nullptr;
    } else {
        g_recByList[list] = raw;
        g_recAll.push_back(std::move(rec));
        g_recCount.store(g_recAll.size(), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_recLock);
    t_rec = {list, raw, g_burstId.load(std::memory_order_relaxed)};
    return raw;
}

ListRec* FindRec(void* list) {
    AcquireSRWLockShared(&g_recLock);
    const auto it = g_recByList.find(list);
    ListRec* rec = it != g_recByList.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_recLock);
    return rec;
}

// The record of the list being recorded on this thread (made, marked partial, when the list was
// Reset before the burst).
ListRec* RecFor(void* list) {
    const uint32_t burst = g_burstId.load(std::memory_order_relaxed);
    if (t_rec.list == list && t_rec.burst == burst && t_rec.rec) return t_rec.rec;
    ListRec* rec = FindRec(list);
    if (rec) {
        t_rec = {list, rec, burst};
        return rec;
    }
    return NewRec(list, true);
}

struct Event {
    enum Kind { kPresent, kEcl, kSignal, kWait } kind = kPresent;
    int frame = 0;
    int64_t qpc = 0;
    double msSincePresent = 0;
    DWORD thread = 0;
    QueueInfo queue;
    uint32_t seq = 0;
    uint64_t value = 0;
    void* fence = nullptr;
    std::vector<void*> lists;
};
std::mutex g_eventMutex;
std::vector<Event> g_events;

void AddEvent(Event e) {
    std::lock_guard lock(g_eventMutex);
    if (g_events.size() < 20000) g_events.push_back(std::move(e));
}

// The constant buffers' bytes, read at ExecuteCommandLists (when the CPU has written them).
constexpr size_t kBlobBytes = 4096;
constexpr size_t kMaxBlobs = 1024;
struct Blob {
    uint64_t va = 0;
    int frame = 0;
    bool resolved = false;
    std::vector<uint8_t> bytes;
};
std::mutex g_blobMutex;
std::unordered_map<uint64_t, Blob> g_blobs;
std::atomic<uint32_t> g_blobsUnresolved{0};

uint64_t BlobKey(uint64_t va, int frame) { return va ^ (static_cast<uint64_t>(frame + 1) << 58); }

void Snapshot(uint64_t va, int frame) {
    const uint64_t key = BlobKey(va, frame);
    {
        std::lock_guard lock(g_blobMutex);
        if (g_blobs.count(key) || g_blobs.size() >= kMaxBlobs) return;
    }
    Blob b;
    b.va = va;
    b.frame = frame;
    const uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (ResolveUpload(va, &cpu, &avail)) {
        b.bytes.resize(std::min(avail, kBlobBytes));
        b.resolved = GuardedCopy(b.bytes.data(), cpu, b.bytes.size());
        if (!b.resolved) b.bytes.clear();
    }
    if (!b.resolved) g_blobsUnresolved.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lock(g_blobMutex);
    g_blobs.emplace(key, std::move(b));
}

// ---- The cameras (data reads, guarded) ------------------------------------------------------------------

struct CamSnap {
    bool valid = false;  // the slot was readable
    uint64_t cs = 0;
    uint8_t csBytes[kCSCameraSize]{};
    bool csOk = false;
    struct Cam {
        uint64_t ptr = 0;
        bool ok = false;
        uint8_t bytes[kPerspSize]{};
    } cam[kCameraCount];
    int64_t qpc = 0;
};

void ReadCameras(CamSnap* s) {
    *s = CamSnap{};
    s->qpc = Qpc();
    if (!g_cameraReadable) return;
    s->valid = ReadU64(CameraSlot(), &s->cs);
    if (!s->valid || !s->cs) return;
    s->csOk = GuardedCopy(s->csBytes, reinterpret_cast<const void*>(s->cs), kCSCameraSize);
    if (!s->csOk) return;
    for (size_t i = 0; i < kCameraCount; ++i) {
        std::memcpy(&s->cam[i].ptr, s->csBytes + kCameraPtrOffset[i], 8);
        if (s->cam[i].ptr)
            s->cam[i].ok = GuardedCopy(s->cam[i].bytes, reinterpret_cast<const void*>(s->cam[i].ptr), kPerspSize);
    }
}

uint64_t VtableOf(const uint8_t* bytes) {
    uint64_t v = 0;
    std::memcpy(&v, bytes, 8);
    return v;
}

CamSnap g_camFrames[kBurstFrames];  // written by the Present thread during a burst only

// ---- Hooks: D3D12CreateDevice (d3d12.dll) -------------------------------------------------------------

using PFN_CreateDevice = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using PFN_CreateCommandQueue = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMMAND_QUEUE_DESC*, REFIID,
                                                           void**);
using PFN_CreateRtv = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_RENDER_TARGET_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
using PFN_CreateDsv = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_DEPTH_STENCIL_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
using PFN_CopyDescriptorsSimple = void(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE,
                                                           D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);
using PFN_CreateCommitted = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
                                                        const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                        const D3D12_CLEAR_VALUE*, REFIID, void**);
using PFN_CreatePlaced = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC*,
                                                     D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using PFN_CreateCommitted1 = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device4*, const D3D12_HEAP_PROPERTIES*,
                                                         D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*,
                                                         D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*,
                                                         ID3D12ProtectedResourceSession*, REFIID, void**);
using PFN_CreateCommitted2 = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device8*, const D3D12_HEAP_PROPERTIES*,
                                                         D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC1*,
                                                         D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*,
                                                         ID3D12ProtectedResourceSession*, REFIID, void**);
using PFN_CreatePlaced1 = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device8*, ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC1*,
                                                      D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using PFN_CreateCommitted3 = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device10*, const D3D12_HEAP_PROPERTIES*,
                                                         D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC1*,
                                                         D3D12_BARRIER_LAYOUT, const D3D12_CLEAR_VALUE*,
                                                         ID3D12ProtectedResourceSession*, UINT32, const DXGI_FORMAT*,
                                                         REFIID, void**);
using PFN_CreatePlaced2 = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device10*, ID3D12Heap*, UINT64,
                                                      const D3D12_RESOURCE_DESC1*, D3D12_BARRIER_LAYOUT,
                                                      const D3D12_CLEAR_VALUE*, UINT32, const DXGI_FORMAT*, REFIID,
                                                      void**);
using PFN_Ecl = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using PFN_Signal = HRESULT(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);
using PFN_Wait = HRESULT(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, ID3D12Fence*, UINT64);
using L = ID3D12GraphicsCommandList;
using PFN_Reset = HRESULT(STDMETHODCALLTYPE*)(L*, ID3D12CommandAllocator*, ID3D12PipelineState*);
using PFN_Draw = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, UINT, UINT);
using PFN_DrawIndexed = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, UINT, INT, UINT);
using PFN_Dispatch = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, UINT);
using PFN_Viewports = void(STDMETHODCALLTYPE*)(L*, UINT, const D3D12_VIEWPORT*);
using PFN_Barrier = void(STDMETHODCALLTYPE*)(L*, UINT, const D3D12_RESOURCE_BARRIER*);
using PFN_Table = void(STDMETHODCALLTYPE*)(L*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
using PFN_Root32 = void(STDMETHODCALLTYPE*)(L*, UINT, UINT, const void*, UINT);
using PFN_RootCbv = void(STDMETHODCALLTYPE*)(L*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
using PFN_SetRts = void(STDMETHODCALLTYPE*)(L*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL,
                                            const D3D12_CPU_DESCRIPTOR_HANDLE*);
using PFN_ClearDsv = void(STDMETHODCALLTYPE*)(L*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CLEAR_FLAGS, FLOAT, UINT8, UINT,
                                              const D3D12_RECT*);
using PFN_ClearRtv = void(STDMETHODCALLTYPE*)(L*, D3D12_CPU_DESCRIPTOR_HANDLE, const FLOAT[4], UINT,
                                              const D3D12_RECT*);
using PFN_BeginEvent = void(STDMETHODCALLTYPE*)(L*, UINT, const void*, UINT);
using PFN_ExecuteIndirect = void(STDMETHODCALLTYPE*)(L*, ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64,
                                                     ID3D12Resource*, UINT64);

Hook<PFN_CreateDevice> g_hCreateDevice;
Hook<PFN_CreateCommandQueue> g_hCreateQueue;
Hook<PFN_CreateRtv> g_hCreateRtv;
Hook<PFN_CreateDsv> g_hCreateDsv;
Hook<PFN_CopyDescriptorsSimple> g_hCopyDescriptors;
using PFN_CreateCbv = void(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
Hook<PFN_CreateCbv> g_hCreateCbv;
using PFN_CreateHeap = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_DESCRIPTOR_HEAP_DESC*, REFIID, void**);
using PFN_CopyRanges = void(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT,
                                                const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*,
                                                D3D12_DESCRIPTOR_HEAP_TYPE);
Hook<PFN_CreateHeap> g_hCreateHeap;
Hook<PFN_CopyRanges> g_hCopyRanges;
using PFN_CreateRootSignature = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, const void*, SIZE_T, REFIID, void**);
Hook<PFN_CreateRootSignature> g_hCreateRootSignature;

// Native stereo: which descriptors of each root table are constant buffers (render/NsReplay.h).
HRESULT STDMETHODCALLTYPE HkCreateRootSignature(ID3D12Device* self, UINT nodes, const void* blob, SIZE_T bytes, REFIID riid,
                                                void** out) {
    const HRESULT hr = Orig(g_hCreateRootSignature)(self, nodes, blob, bytes, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        ID3D12RootSignature* rs = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&rs))) && rs) {
            nsreplay::OnRootSignature(rs, blob, bytes);
            iconprobe::OnRootSignature(rs, blob, bytes);
            rs->Release();
        }
    }
    return hr;
}

// Native stereo: the heaps of buffers and textures, and descriptor copies range by range (render/NsReplay.h).
HRESULT STDMETHODCALLTYPE HkCreateHeap(ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID riid,
                                       void** out) {
    const HRESULT hr = Orig(g_hCreateHeap)(self, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out && desc && desc->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && (palette::Armed() || iconprobe::On())) {
        ID3D12DescriptorHeap* heap = nullptr;  // every heap of buffers and textures: the tables' descriptors are copied from
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&heap))) && heap) {  // the others
            palette::OnHeap(heap, *desc, self->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));
            iconprobe::OnHeap(heap, *desc, self->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));
            heap->Release();
        }
    }
    if (SUCCEEDED(hr) && out && *out && desc && desc->Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        ID3D12DescriptorHeap* heap = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&heap))) && heap) {
            nsreplay::OnHeap(heap);
            heap->Release();
        }
    }
    return hr;
}

// The AC's bone palettes (render/Palette.h; only with rubiconvr_palette.txt): the buffers shaders read and write.
using PFN_CreateSrv = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
                                               D3D12_CPU_DESCRIPTOR_HANDLE);
using PFN_CreateUav = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, ID3D12Resource*,
                                               const D3D12_UNORDERED_ACCESS_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
Hook<PFN_CreateSrv> g_hCreateSrv;
Hook<PFN_CreateUav> g_hCreateUav;
void STDMETHODCALLTYPE HkCreateSrv(ID3D12Device* self, ID3D12Resource* res, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateSrv)(self, res, desc, h);
    palette::OnSrv(res, desc, h);
    iconprobe::OnSrv(res, desc, h);
}
void STDMETHODCALLTYPE HkCreateUav(ID3D12Device* self, ID3D12Resource* res, ID3D12Resource* counter,
                                   const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateUav)(self, res, counter, desc, h);
    palette::OnUav(res, desc, h);
}

void STDMETHODCALLTYPE HkCopyRanges(ID3D12Device* self, UINT nDst, const D3D12_CPU_DESCRIPTOR_HANDLE* dstStarts,
                                    const UINT* dstSizes, UINT nSrc, const D3D12_CPU_DESCRIPTOR_HANDLE* srcStarts,
                                    const UINT* srcSizes, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    Orig(g_hCopyRanges)(self, nDst, dstStarts, dstSizes, nSrc, srcStarts, srcSizes, type);
    if (type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || !dstStarts || !srcStarts) return;
    // Walk both range lists together, one descriptor at a time, in runs as long as both ranges allow.
    UINT di = 0, si = 0, dOff = 0, sOff = 0;
    const UINT inc = self->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    while (di < nDst && si < nSrc) {
        const UINT dSize = dstSizes ? dstSizes[di] : 1, sSize = srcSizes ? srcSizes[si] : 1;
        const UINT run = (std::min)(dSize - dOff, sSize - sOff);
        if (run) {
            nsreplay::OnCopyDescriptor(run, {dstStarts[di].ptr + static_cast<SIZE_T>(dOff) * inc},
                                       {srcStarts[si].ptr + static_cast<SIZE_T>(sOff) * inc});
            palette::OnCopyDescriptor(run, {dstStarts[di].ptr + static_cast<SIZE_T>(dOff) * inc},
                                      {srcStarts[si].ptr + static_cast<SIZE_T>(sOff) * inc});
            iconprobe::OnCopyDescriptor(run, {dstStarts[di].ptr + static_cast<SIZE_T>(dOff) * inc},
                                        {srcStarts[si].ptr + static_cast<SIZE_T>(sOff) * inc});
        }
        dOff += run;
        sOff += run;
        if (dOff >= dSize) {
            ++di;
            dOff = 0;
        }
        if (sOff >= sSize) {
            ++si;
            sOff = 0;
        }
    }
}

thread_local int t_inSubmit = 0;  // this thread is inside the runtime's ExecuteCommandLists

using PFN_FenceValue = UINT64(STDMETHODCALLTYPE*)(ID3D12Fence*);
using PFN_FenceEvent = HRESULT(STDMETHODCALLTYPE*)(ID3D12Fence*, UINT64, HANDLE);
Hook<PFN_FenceValue> g_hFenceValue;
Hook<PFN_FenceEvent> g_hFenceEvent;

// Native stereo: which fences the CPU watches (render/NsReplay.h).
UINT64 STDMETHODCALLTYPE HkFenceValue(ID3D12Fence* self) {
    const auto call = Orig(g_hFenceValue);
    nsreplay::OnFencePoll(self, false);
    const UINT64 value = call(self);
    nsreplay::OnFenceRead(self, value, t_inSubmit > 0);
    return value;
}

HRESULT STDMETHODCALLTYPE HkFenceEvent(ID3D12Fence* self, UINT64 value, HANDLE event) {
    const auto call = Orig(g_hFenceEvent);
    nsreplay::OnFencePoll(self, true);
    return call(self, value, event);
}
Hook<PFN_CreateCommitted> g_hCommitted;
Hook<PFN_CreatePlaced> g_hPlaced;
Hook<PFN_CreateCommitted1> g_hCommitted1;
Hook<PFN_CreateCommitted2> g_hCommitted2;
Hook<PFN_CreatePlaced1> g_hPlaced1;
Hook<PFN_CreateCommitted3> g_hCommitted3;
Hook<PFN_CreatePlaced2> g_hPlaced2;
Hook<PFN_Ecl> g_hEcl;
Hook<PFN_Signal> g_hSignal;
Hook<PFN_Wait> g_hWait;
Hook<PFN_Reset> g_hReset;
Hook<PFN_Draw> g_hDraw;
Hook<PFN_DrawIndexed> g_hDrawIndexed;
Hook<PFN_Dispatch> g_hDispatch;
Hook<PFN_Viewports> g_hViewports;
Hook<PFN_Barrier> g_hBarrier;
Hook<PFN_Table> g_hTable;
Hook<PFN_Root32> g_hRoot32;
Hook<PFN_RootCbv> g_hComputeCbv;
Hook<PFN_RootCbv> g_hGraphicsCbv;
Hook<PFN_SetRts> g_hSetRts;
Hook<PFN_ClearDsv> g_hClearDsv;
Hook<PFN_ClearRtv> g_hClearRtv;
Hook<PFN_BeginEvent> g_hBeginEvent;
Hook<PFN_ExecuteIndirect> g_hExecuteIndirect;

std::atomic<bool> g_deviceHooked{false};
std::atomic<bool> g_queueHooked{false};
std::atomic<void*> g_presentQueue{nullptr};

// The 10 s summary's counters (always counted while the probe is on).
std::atomic<uint64_t> g_presents{0};
std::atomic<uint64_t> g_eclCalls{0};
std::atomic<uint64_t> g_listsSubmitted{0};
struct Submitter {
    std::atomic<DWORD> thread{0};
    std::atomic<uint64_t> lists{0};
};
constexpr int kSubmitters = 16;
Submitter g_submitters[kSubmitters];

void NoteSubmitter(DWORD tid, UINT lists) {
    for (auto& s : g_submitters) {
        DWORD cur = s.thread.load(std::memory_order_relaxed);
        if (cur == 0) {
            DWORD expected = 0;
            if (s.thread.compare_exchange_strong(expected, tid)) cur = tid;
            else cur = expected;
        }
        if (cur == tid) {
            s.lists.fetch_add(lists, std::memory_order_relaxed);
            return;
        }
    }
}

void InstallQueueHooks(ID3D12CommandQueue* queue, const char* when);

// ---- Device detours -------------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE HkCreateQueue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid,
                                        void** out) {
    const HRESULT hr = Orig(g_hCreateQueue)(self, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out && desc) {
        Log("ns: queue %p created: %s priority %d flags 0x%X (thread %lu)", *out, QueueTypeName(desc->Type),
            desc->Priority, static_cast<unsigned>(desc->Flags), GetCurrentThreadId());
        ID3D12CommandQueue* q = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&q))) && q) {
            InstallQueueHooks(q, "at the game's first queue");
            q->Release();
        }
    }
    return hr;
}

UINT MipOfRtv(const D3D12_RENDER_TARGET_VIEW_DESC* d) {
    if (!d) return 0;
    switch (d->ViewDimension) {
        case D3D12_RTV_DIMENSION_TEXTURE2D: return d->Texture2D.MipSlice;
        case D3D12_RTV_DIMENSION_TEXTURE2DARRAY: return d->Texture2DArray.MipSlice;
        case D3D12_RTV_DIMENSION_TEXTURE1D: return d->Texture1D.MipSlice;
        case D3D12_RTV_DIMENSION_TEXTURE3D: return d->Texture3D.MipSlice;
        default: return 0;
    }
}

UINT MipOfDsv(const D3D12_DEPTH_STENCIL_VIEW_DESC* d) {
    if (!d) return 0;
    switch (d->ViewDimension) {
        case D3D12_DSV_DIMENSION_TEXTURE2D: return d->Texture2D.MipSlice;
        case D3D12_DSV_DIMENSION_TEXTURE2DARRAY: return d->Texture2DArray.MipSlice;
        case D3D12_DSV_DIMENSION_TEXTURE1D: return d->Texture1D.MipSlice;
        default: return 0;
    }
}

// ---- Native stereo step 1: the view constants (probe/ViewConstScan.h, docs/NATIVE-STEREO-RESEARCH.md 8b) ----
// After each burst, a search: for kVcWindowFrames Presents the main camera is read at each Present (data
// reads) and every CBV the game creates is noted; then every CPU-visible buffer is scanned (on the probe's
// thread) for numbers only a view constant built from those cameras would hold.

namespace vc = rv::probe::viewconst;
constexpr int kVcRing = 64;            // camera frames kept (the Present thread writes, the probe reads)
constexpr int kVcHistory = 24;         // of those, the newest used for signatures
constexpr int kVcWindowFrames = 30;    // Presents of CBV notes before the scan starts
constexpr size_t kVcCbvCap = 300000;
float g_vcCams[kVcRing][16];
std::atomic<uint64_t> g_vcSeq{0};       // camera frames written
std::atomic<bool> g_vcCamsOn{false};    // the Present thread reads the camera
std::atomic<int> g_vcWindowLeft{0};     // Presents until the scan
std::atomic<bool> g_vcCbvsOn{false};
std::mutex g_cbvMutex;
std::vector<vc::Cbv> g_cbvs;
std::atomic<uint64_t> g_cbvsSeen{0};

void STDMETHODCALLTYPE HkCreateCbv(ID3D12Device* self, const D3D12_CONSTANT_BUFFER_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateCbv)(self, desc, h);
    nsreplay::OnCbv(desc, h);  // native stereo: the frame's constant buffers (off: returns at once)
    palette::OnCbv(desc, h);   // the AC's bone palettes (off: returns at once)
    iconprobe::OnCbv(desc, h);
    if (!desc || !g_vcCbvsOn.load(std::memory_order_relaxed)) return;
    g_cbvsSeen.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lock(g_cbvMutex);
    if (g_cbvs.size() < kVcCbvCap) g_cbvs.push_back({desc->BufferLocation, desc->SizeInBytes});
}

void STDMETHODCALLTYPE HkCreateRtv(ID3D12Device* self, ID3D12Resource* res, const D3D12_RENDER_TARGET_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateRtv)(self, res, desc, h);
    SetView(h.ptr, res, desc ? static_cast<int>(desc->Format) : 0, MipOfRtv(desc));
    // The VR UI's split (ui/UiSplit.h; off without rubiconvr_vr_ui.txt): with the probe on, this is its only
    // CreateRenderTargetView detour (ui/UiPass.h PlanHooks), so it learns which resource each descriptor names.
    uisplit::OnCreateRtv(res, desc, h);
}

void STDMETHODCALLTYPE HkCreateDsv(ID3D12Device* self, ID3D12Resource* res, const D3D12_DEPTH_STENCIL_VIEW_DESC* desc,
                                   D3D12_CPU_DESCRIPTOR_HANDLE h) {
    Orig(g_hCreateDsv)(self, res, desc, h);
    SetView(h.ptr, res, desc ? static_cast<int>(desc->Format) : 0, MipOfDsv(desc));
}

void STDMETHODCALLTYPE HkCopyDescriptors(ID3D12Device* self, UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst,
                                         D3D12_CPU_DESCRIPTOR_HANDLE src, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    Orig(g_hCopyDescriptors)(self, n, dst, src, type);
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        nsreplay::OnCopyDescriptor(n, dst, src);
        palette::OnCopyDescriptor(n, dst, src);
        iconprobe::OnCopyDescriptor(n, dst, src);
    }
    if (type != D3D12_DESCRIPTOR_HEAP_TYPE_RTV && type != D3D12_DESCRIPTOR_HEAP_TYPE_DSV) return;
    const UINT inc = type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV ? g_rtvInc : g_dsvInc;
    if (!inc) return;
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV) uisplit::OnCopyRtvs(n, dst, src, inc);  // the VR UI's map of the RTVs
    AcquireSRWLockExclusive(&g_viewLock);
    for (UINT i = 0; i < n; ++i) {
        const auto it = g_views.find(src.ptr + static_cast<SIZE_T>(i) * inc);
        if (it != g_views.end()) {
            const Target t = it->second;
            g_views[dst.ptr + static_cast<SIZE_T>(i) * inc] = t;
        } else {
            g_views.erase(dst.ptr + static_cast<SIZE_T>(i) * inc);
        }
    }
    ReleaseSRWLockExclusive(&g_viewLock);
}

HRESULT STDMETHODCALLTYPE HkCommitted(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* hp, D3D12_HEAP_FLAGS f,
                                      const D3D12_RESOURCE_DESC* d, D3D12_RESOURCE_STATES s,
                                      const D3D12_CLEAR_VALUE* c, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hCommitted)(self, hp, f, d, s, c, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, static_cast<uint32_t>(s));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkPlaced(ID3D12Device* self, ID3D12Heap* heap, UINT64 off, const D3D12_RESOURCE_DESC* d,
                                   D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hPlaced)(self, heap, off, d, s, c, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, static_cast<uint32_t>(s));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkCommitted1(ID3D12Device4* self, const D3D12_HEAP_PROPERTIES* hp, D3D12_HEAP_FLAGS f,
                                       const D3D12_RESOURCE_DESC* d, D3D12_RESOURCE_STATES s,
                                       const D3D12_CLEAR_VALUE* c, ID3D12ProtectedResourceSession* ps, REFIID riid,
                                       void** out) {
    const HRESULT hr = Orig(g_hCommitted1)(self, hp, f, d, s, c, ps, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, static_cast<uint32_t>(s));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkCommitted2(ID3D12Device8* self, const D3D12_HEAP_PROPERTIES* hp, D3D12_HEAP_FLAGS f,
                                       const D3D12_RESOURCE_DESC1* d, D3D12_RESOURCE_STATES s,
                                       const D3D12_CLEAR_VALUE* c, ID3D12ProtectedResourceSession* ps, REFIID riid,
                                       void** out) {
    const HRESULT hr = Orig(g_hCommitted2)(self, hp, f, d, s, c, ps, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, static_cast<uint32_t>(s));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkPlaced1(ID3D12Device8* self, ID3D12Heap* heap, UINT64 off, const D3D12_RESOURCE_DESC1* d,
                                    D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hPlaced1)(self, heap, off, d, s, c, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, static_cast<uint32_t>(s));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkCommitted3(ID3D12Device10* self, const D3D12_HEAP_PROPERTIES* hp, D3D12_HEAP_FLAGS f,
                                       const D3D12_RESOURCE_DESC1* d, D3D12_BARRIER_LAYOUT layout,
                                       const D3D12_CLEAR_VALUE* c, ID3D12ProtectedResourceSession* ps, UINT32 nf,
                                       const DXGI_FORMAT* fmts, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hCommitted3)(self, hp, f, d, layout, c, ps, nf, fmts, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, icons::StateOf(layout));
    return hr;
}

HRESULT STDMETHODCALLTYPE HkPlaced2(ID3D12Device10* self, ID3D12Heap* heap, UINT64 off, const D3D12_RESOURCE_DESC1* d,
                                    D3D12_BARRIER_LAYOUT layout, const D3D12_CLEAR_VALUE* c, UINT32 nf,
                                    const DXGI_FORMAT* fmts, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hPlaced2)(self, heap, off, d, layout, c, nf, fmts, riid, out);
    if (SUCCEEDED(hr)) TrackResource(out, icons::StateOf(layout));
    return hr;
}

// ---- Queue detours ------------------------------------------------------------------------------------------


void STDMETHODCALLTYPE HkEcl(ID3D12CommandQueue* self, UINT n, ID3D12CommandList* const* lists) {
    const auto call = Orig(g_hEcl);
    camwrite::OnExecuteCommandLists(self);  // M2 P2's frame timing (off: returns at once)
    nsreplay::OnEcl(self, n, lists);        // native stereo: the frame's lists (off: returns at once)
    palette::OnEcl(n, lists);               // the AC's bones, written before the GPU reads them (off: returns at once)
    if (wreck::Armed()) wreck::OnEcl(self, n, lists, call, g_hSignal.fn.load(std::memory_order_acquire));  // the enemies' draws (docs/WRECK.md)
    g_eclCalls.fetch_add(1, std::memory_order_relaxed);
    g_listsSubmitted.fetch_add(n, std::memory_order_relaxed);
    const DWORD tid = GetCurrentThreadId();
    NoteSubmitter(tid, n);
    {
        RecScope scope;
        if (scope.on && lists) {
            const int64_t now = Qpc();
            Event e;
            e.kind = Event::kEcl;
            e.frame = g_frame.load(std::memory_order_relaxed);
            e.qpc = now;
            e.msSincePresent = Ms(now - g_lastPresentQpc.load(std::memory_order_relaxed));
            e.thread = tid;
            e.queue = QueueInfoOf(self);
            e.seq = g_eclSeq.fetch_add(1);
            for (UINT i = 0; i < n; ++i) {
                void* list = lists[i];
                e.lists.push_back(list);
                ListRec* rec = FindRec(list);
                if (!rec || rec->submitted) continue;
                rec->submitted = true;
                rec->frame = e.frame;
                rec->eclSeq = e.seq;
                rec->eclIndex = i;
                for (const Pass& p : rec->passes) {
                    if (!SceneCandidate(p)) continue;
                    for (int c = 0; c < p.cbvCount; ++c)
                        if (!p.cbvs[c].compute) Snapshot(p.cbvs[c].va, e.frame);
                }
            }
            AddEvent(std::move(e));
        }
    }
    ++t_inSubmit;  // Direct3D may wait for the swap chain in here: HkWait, with the queue's lock held
    call(self, n, lists);
    --t_inSubmit;
}

void FenceEvent(Event::Kind kind, ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
    RecScope scope;
    if (!scope.on) return;
    const int64_t now = Qpc();
    Event e;
    e.kind = kind;
    e.frame = g_frame.load(std::memory_order_relaxed);
    e.qpc = now;
    e.msSincePresent = Ms(now - g_lastPresentQpc.load(std::memory_order_relaxed));
    e.thread = GetCurrentThreadId();
    e.queue = QueueInfoOf(self);
    e.fence = fence;
    e.value = value;
    AddEvent(std::move(e));
}

HRESULT STDMETHODCALLTYPE HkSignal(ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
    const auto call = Orig(g_hSignal);
    FenceEvent(Event::kSignal, self, fence, value);
    // Native stereo holds the game's CPU-only signals until the frame's replay is queued.
    if (nsreplay::HoldSignal(self, fence, value)) return S_OK;
    return call(self, fence, value);
}

HRESULT STDMETHODCALLTYPE HkWait(ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
    const auto call = Orig(g_hWait);
    FenceEvent(Event::kWait, self, fence, value);
    nsreplay::OnWait(self, fence, t_inSubmit > 0);
    return call(self, fence, value);
}

// ---- Command-list detours ------------------------------------------------------------------------------------

HRESULT STDMETHODCALLTYPE HkReset(L* self, ID3D12CommandAllocator* a, ID3D12PipelineState* pso) {
    const HRESULT hr = Orig(g_hReset)(self, a, pso);
    RecScope scope;
    if (scope.on && SUCCEEDED(hr)) NewRec(self, false);
    return hr;
}

void STDMETHODCALLTYPE HkDraw(L* self, UINT v, UINT inst, UINT sv, UINT si) {
    const auto call = Orig(g_hDraw);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Pass& p = r->Cur();
                if (!p.AllDraws()) r->FirstWork(p, false);
                ++p.draws;
                p.instances += inst;
            }
    }
    call(self, v, inst, sv, si);
}

void STDMETHODCALLTYPE HkDrawIndexed(L* self, UINT idx, UINT inst, UINT si, INT bv, UINT sinst) {
    const auto call = Orig(g_hDrawIndexed);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Pass& p = r->Cur();
                if (!p.AllDraws()) r->FirstWork(p, false);
                ++p.indexedDraws;
                p.instances += inst;
            }
    }
    call(self, idx, inst, si, bv, sinst);
}

void STDMETHODCALLTYPE HkDispatch(L* self, UINT x, UINT y, UINT z) {
    const auto call = Orig(g_hDispatch);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Pass& p = r->Cur();
                if (!p.dispatches) r->FirstWork(p, true);
                ++p.dispatches;
            }
    }
    call(self, x, y, z);
}

void STDMETHODCALLTYPE HkExecuteIndirect(L* self, ID3D12CommandSignature* sig, UINT maxCount, ID3D12Resource* args,
                                         UINT64 argOff, ID3D12Resource* count, UINT64 countOff) {
    const auto call = Orig(g_hExecuteIndirect);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Pass& p = r->Cur();
                if (!p.AllDraws()) r->FirstWork(p, false);
                ++p.indirect;
            }
    }
    call(self, sig, maxCount, args, argOff, count, countOff);
}

void STDMETHODCALLTYPE HkViewports(L* self, UINT n, const D3D12_VIEWPORT* vps) {
    const auto call = Orig(g_hViewports);
    {
        RecScope scope;
        if (scope.on && n && vps)
            if (ListRec* r = RecFor(self)) {
                const float v[6] = {vps[0].TopLeftX, vps[0].TopLeftY, vps[0].Width,
                                    vps[0].Height,   vps[0].MinDepth, vps[0].MaxDepth};
                std::memcpy(r->vp, v, sizeof(v));
                r->hasVp = true;
                Pass& p = r->Cur();
                ++p.viewportSets;
                if (!p.AllDraws()) {
                    p.hasViewport = true;
                    std::memcpy(p.vp, v, sizeof(v));
                }
            }
    }
    call(self, n, vps);
}

void STDMETHODCALLTYPE HkBarrier(L* self, UINT n, const D3D12_RESOURCE_BARRIER* b) {
    const auto call = Orig(g_hBarrier);
    icons::OnBarrier(n, b);  // the button icons (off: one load)
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) r->Cur().barriers += n;
    }
    call(self, n, b);
}

void STDMETHODCALLTYPE HkTable(L* self, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE h) {
    const auto call = Orig(g_hTable);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) ++r->Cur().tables;
    }
    call(self, root, h);
}

void STDMETHODCALLTYPE HkRoot32(L* self, UINT root, UINT n, const void* data, UINT off) {
    const auto call = Orig(g_hRoot32);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) ++r->Cur().rootConstants;
    }
    call(self, root, n, data, off);
}

void RootCbv(L* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS va, bool compute) {
    RecScope scope;
    if (!scope.on) return;
    ListRec* r = RecFor(self);
    if (!r) return;
    if (root < kRootSlots) (compute ? r->cmpRoot : r->gfxRoot)[root] = va;
    if (va) r->Cur().AddCbv(root, va, compute);
}

void STDMETHODCALLTYPE HkGraphicsCbv(L* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS va) {
    const auto call = Orig(g_hGraphicsCbv);
    RootCbv(self, root, va, false);
    call(self, root, va);
}

void STDMETHODCALLTYPE HkComputeCbv(L* self, UINT root, D3D12_GPU_VIRTUAL_ADDRESS va) {
    const auto call = Orig(g_hComputeCbv);
    RootCbv(self, root, va, true);
    call(self, root, va);
}

void STDMETHODCALLTYPE HkSetRts(L* self, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rtvs, BOOL single,
                                const D3D12_CPU_DESCRIPTOR_HANDLE* dsv) {
    const auto call = Orig(g_hSetRts);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Pass t;
                t.rtCount = rtvs ? static_cast<int>(std::min<UINT>(n, Pass::kMaxRt)) : 0;
                for (int i = 0; i < t.rtCount; ++i) {
                    const SIZE_T h = single ? rtvs[0].ptr + static_cast<SIZE_T>(i) * g_rtvInc : rtvs[i].ptr;
                    t.rt[i] = TargetOf(h);
                }
                if (dsv) {
                    t.hasDs = true;
                    t.ds = TargetOf(dsv->ptr);
                }
                r->BeginPass(t);
            }
    }
    call(self, n, rtvs, single, dsv);
}

void STDMETHODCALLTYPE HkClearDsv(L* self, D3D12_CPU_DESCRIPTOR_HANDLE h, D3D12_CLEAR_FLAGS flags, FLOAT depth,
                                  UINT8 stencil, UINT n, const D3D12_RECT* rects) {
    const auto call = Orig(g_hClearDsv);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Clear c;
                c.depth = true;
                c.target = TargetOf(h.ptr);
                c.depthValue = depth;
                c.stencil = stencil;
                c.flags = static_cast<uint32_t>(flags);
                r->Cur().AddClear(c);
            }
    }
    call(self, h, flags, depth, stencil, n, rects);
}

void STDMETHODCALLTYPE HkClearRtv(L* self, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT n,
                                  const D3D12_RECT* rects) {
    const auto call = Orig(g_hClearRtv);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                Clear c;
                c.target = TargetOf(h.ptr);
                if (color) std::memcpy(c.color, color, sizeof(c.color));
                r->Cur().AddClear(c);
            }
    }
    call(self, h, color, n, rects);
}

// A debug event's name (PIX's unicode or ANSI form; the encoded form is only marked).
void EventName(UINT meta, const void* data, UINT size, char* out, size_t outSize) {
    out[0] = '\0';
    if (!data || !size) return;
    size_t o = 0;
    if (meta == 0) {
        const auto* w = static_cast<const wchar_t*>(data);
        for (size_t i = 0; i < size / 2 && w[i] && o + 1 < outSize; ++i)
            out[o++] = (w[i] >= 32 && w[i] < 127) ? static_cast<char>(w[i]) : '?';
    } else if (meta == 1) {
        const auto* a = static_cast<const char*>(data);
        for (size_t i = 0; i < size && a[i] && o + 1 < outSize; ++i)
            out[o++] = (a[i] >= 32 && a[i] < 127) ? a[i] : '?';
    } else {
        std::snprintf(out, outSize, "<pix %u bytes>", size);
        return;
    }
    out[o] = '\0';
}

void STDMETHODCALLTYPE HkBeginEvent(L* self, UINT meta, const void* data, UINT size) {
    const auto call = Orig(g_hBeginEvent);
    {
        RecScope scope;
        if (scope.on)
            if (ListRec* r = RecFor(self)) {
                if (r->Cur().HasWork()) {
                    const Pass cur = r->Cur();
                    Pass t;
                    std::memcpy(t.rt, cur.rt, sizeof(t.rt));
                    t.rtCount = cur.rtCount;
                    t.ds = cur.ds;
                    t.hasDs = cur.hasDs;
                    r->BeginPass(t);
                }
                Pass& p = r->Cur();
                if (!p.marker[0]) EventName(meta, data, size, p.marker, sizeof(p.marker));
            }
    }
    call(self, meta, data, size);
}

// ---- Installing ---------------------------------------------------------------------------------------------

void InstallQueueHooks(ID3D12CommandQueue* queue, const char* when) {
    if (!queue || g_queueHooked.exchange(true)) return;
    void** vt = *reinterpret_cast<void***>(queue);
    const auto& s = rv_d3d12_slots;
    Log("ns: hooking the command queue's methods %s", when);
    Install(g_hEcl, vt[s.queueExecuteCommandLists], reinterpret_cast<void*>(&HkEcl),
            "ID3D12CommandQueue::ExecuteCommandLists");
    Install(g_hSignal, vt[s.queueSignal], reinterpret_cast<void*>(&HkSignal), "ID3D12CommandQueue::Signal");
    Install(g_hWait, vt[s.queueWait], reinterpret_cast<void*>(&HkWait), "ID3D12CommandQueue::Wait");
    nsreplay::SetSignalFn(reinterpret_cast<void*>(g_hSignal.fn.load(std::memory_order_acquire)));
}

void InstallListHooks(ID3D12Device* device) {
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) || !alloc ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&list))) ||
        !list) {
        Log("ns: could not make a command list to find its methods: the list hooks are off");
        if (alloc) alloc->Release();
        return;
    }
    // Every command list of the runtime shares these methods; the hooks are inline in its code.
    void** vt = *reinterpret_cast<void***>(list);
    const auto& s = rv_d3d12_slots;
    Install(g_hReset, vt[s.listReset], reinterpret_cast<void*>(&HkReset), "List::Reset");
    Install(g_hDraw, vt[s.listDrawInstanced], reinterpret_cast<void*>(&HkDraw), "List::DrawInstanced");
    Install(g_hDrawIndexed, vt[s.listDrawIndexedInstanced], reinterpret_cast<void*>(&HkDrawIndexed),
            "List::DrawIndexedInstanced");
    Install(g_hDispatch, vt[s.listDispatch], reinterpret_cast<void*>(&HkDispatch), "List::Dispatch");
    Install(g_hViewports, vt[s.listRSSetViewports], reinterpret_cast<void*>(&HkViewports), "List::RSSetViewports");
    Install(g_hBarrier, vt[s.listResourceBarrier], reinterpret_cast<void*>(&HkBarrier), "List::ResourceBarrier");
    Install(g_hTable, vt[s.listSetGraphicsRootDescriptorTable], reinterpret_cast<void*>(&HkTable),
            "List::SetGraphicsRootDescriptorTable");
    Install(g_hRoot32, vt[s.listSetGraphicsRoot32BitConstants], reinterpret_cast<void*>(&HkRoot32),
            "List::SetGraphicsRoot32BitConstants");
    Install(g_hComputeCbv, vt[s.listSetComputeRootConstantBufferView], reinterpret_cast<void*>(&HkComputeCbv),
            "List::SetComputeRootConstantBufferView");
    Install(g_hGraphicsCbv, vt[s.listSetGraphicsRootConstantBufferView], reinterpret_cast<void*>(&HkGraphicsCbv),
            "List::SetGraphicsRootConstantBufferView");
    Install(g_hSetRts, vt[s.listOMSetRenderTargets], reinterpret_cast<void*>(&HkSetRts), "List::OMSetRenderTargets");
    Install(g_hClearDsv, vt[s.listClearDepthStencilView], reinterpret_cast<void*>(&HkClearDsv),
            "List::ClearDepthStencilView");
    Install(g_hClearRtv, vt[s.listClearRenderTargetView], reinterpret_cast<void*>(&HkClearRtv),
            "List::ClearRenderTargetView");
    Install(g_hBeginEvent, vt[s.listBeginEvent], reinterpret_cast<void*>(&HkBeginEvent), "List::BeginEvent");
    Install(g_hExecuteIndirect, vt[s.listExecuteIndirect], reinterpret_cast<void*>(&HkExecuteIndirect),
            "List::ExecuteIndirect");
    list->Close();
    list->Release();
    alloc->Release();
}

void InstallDeviceHooks(ID3D12Device* device, const char* when) {
    if (!device || g_deviceHooked.exchange(true)) return;
    Log("ns: hooking the D3D12 device's methods %s (device %p)", when, static_cast<void*>(device));
    g_rtvInc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_dsvInc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    void** vt = *reinterpret_cast<void***>(device);
    const auto& s = rv_d3d12_slots;
    Install(g_hCreateQueue, vt[s.deviceCreateCommandQueue], reinterpret_cast<void*>(&HkCreateQueue),
            "Device::CreateCommandQueue");
    Install(g_hCreateRtv, vt[s.deviceCreateRenderTargetView], reinterpret_cast<void*>(&HkCreateRtv),
            "Device::CreateRenderTargetView");
    Install(g_hCreateDsv, vt[s.deviceCreateDepthStencilView], reinterpret_cast<void*>(&HkCreateDsv),
            "Device::CreateDepthStencilView");
    Install(g_hCopyDescriptors, vt[s.deviceCopyDescriptorsSimple], reinterpret_cast<void*>(&HkCopyDescriptors),
            "Device::CopyDescriptorsSimple");
    Install(g_hCreateCbv, vt[s.deviceCreateConstantBufferView], reinterpret_cast<void*>(&HkCreateCbv),
            "Device::CreateConstantBufferView");
    Install(g_hCommitted, vt[s.deviceCreateCommittedResource], reinterpret_cast<void*>(&HkCommitted),
            "Device::CreateCommittedResource");
    Install(g_hPlaced, vt[s.deviceCreatePlacedResource], reinterpret_cast<void*>(&HkPlaced),
            "Device::CreatePlacedResource");
    ID3D12Device4* d4 = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d4))) && d4) {
        void** v4 = *reinterpret_cast<void***>(d4);
        Install(g_hCommitted1, v4[s.device4CreateCommittedResource1], reinterpret_cast<void*>(&HkCommitted1),
                "Device4::CreateCommittedResource1");
        d4->Release();
    }
    ID3D12Device8* d8 = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d8))) && d8) {
        void** v8 = *reinterpret_cast<void***>(d8);
        Install(g_hCommitted2, v8[s.device8CreateCommittedResource2], reinterpret_cast<void*>(&HkCommitted2),
                "Device8::CreateCommittedResource2");
        Install(g_hPlaced1, v8[s.device8CreatePlacedResource1], reinterpret_cast<void*>(&HkPlaced1),
                "Device8::CreatePlacedResource1");
        d8->Release();
    }
    ID3D12Device10* d10 = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d10))) && d10) {
        void** v10 = *reinterpret_cast<void***>(d10);
        Install(g_hCommitted3, v10[s.device10CreateCommittedResource3], reinterpret_cast<void*>(&HkCommitted3),
                "Device10::CreateCommittedResource3");
        Install(g_hPlaced2, v10[s.device10CreatePlacedResource2], reinterpret_cast<void*>(&HkPlaced2),
                "Device10::CreatePlacedResource2");
        d10->Release();
    }
    InstallListHooks(device);
    shaderwatch::Install(device);  // pipelines counted, for `long` in rubiconvr_pace.txt (without it: nothing hooked)
    // Native stereo: mirror recording, over the probe's own list hooks (it sees the mirrors' calls too).
    if (nsreplay::Armed()) {
        listmirror::Install(device);
        nsreplay::OnMirrorInstalled();
        Install(g_hCreateHeap, vt[s.deviceCreateDescriptorHeap], reinterpret_cast<void*>(&HkCreateHeap),
                "Device::CreateDescriptorHeap");
        Install(g_hCopyRanges, vt[s.deviceCopyDescriptors], reinterpret_cast<void*>(&HkCopyRanges),
                "Device::CopyDescriptors");
        if (palette::Armed() || iconprobe::On()) {
            Install(g_hCreateSrv, vt[s.deviceCreateShaderResourceView], reinterpret_cast<void*>(&HkCreateSrv),
                    "Device::CreateShaderResourceView");
            Install(g_hCreateUav, vt[s.deviceCreateUnorderedAccessView], reinterpret_cast<void*>(&HkCreateUav),
                    "Device::CreateUnorderedAccessView");
        }
        Install(g_hCreateRootSignature, vt[s.deviceCreateRootSignature], reinterpret_cast<void*>(&HkCreateRootSignature),
                "Device::CreateRootSignature");
        ID3D12Fence* fence = nullptr;
        if (SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && fence) {
            void** fv = *reinterpret_cast<void***>(fence);
            Install(g_hFenceValue, fv[s.fenceGetCompletedValue], reinterpret_cast<void*>(&HkFenceValue),
                    "ID3D12Fence::GetCompletedValue");
            Install(g_hFenceEvent, fv[s.fenceSetEventOnCompletion], reinterpret_cast<void*>(&HkFenceEvent),
                    "ID3D12Fence::SetEventOnCompletion");
            fence->Release();
        }
    }
}

HRESULT WINAPI HkCreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** out) {
    const HRESULT hr = Orig(g_hCreateDevice)(adapter, level, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        ID3D12Device* device = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&device))) && device) {
            // Beside ReShade this is its wrapper; the hooks belong on the runtime's own device below it.
            ID3D12Device* real = nullptr;
            if (SUCCEEDED(realdevice::Below(device, &real)) && real) {
                InstallDeviceHooks(real, real == device ? "at the game's D3D12CreateDevice" : "at the game's D3D12CreateDevice, below another mod's wrapper");
                real->Release();
            }
            device->Release();
        }
    }
    return hr;
}

// ---- The probe log ----------------------------------------------------------------------------------------

FILE* g_probeFile = nullptr;

void P(_Printf_format_string_ const char* fmt, ...) {
    if (!g_probeFile) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_probeFile, fmt, args);
    va_end(args);
}

bool OpenProbeLog() {
    if (g_probeFile) return true;
    g_probeFile = _wfsopen((g_dir + kProbeLogFile).c_str(), L"w", _SH_DENYWR);
    if (!g_probeFile) {
        Log("ns: cannot write %ls", kProbeLogFile);
        return false;
    }
    P("Coral Eyes native-stereo probe (M2 P1). Read-only: D3D12 hooks in the system runtime, camera reads as "
      "data.\nMatrices: stored as in the buffer; 'T' = stored transposed (HLSL column-major). Jitter in NDC "
      "units and pixels.\n");
    return true;
}

std::string M4(const Mat4& m) {
    char t[256];
    std::snprintf(t, sizeof(t), "[%.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f]",
                  m.m[0][0], m.m[0][1], m.m[0][2], m.m[0][3], m.m[1][0], m.m[1][1], m.m[1][2], m.m[1][3], m.m[2][0],
                  m.m[2][1], m.m[2][2], m.m[2][3], m.m[3][0], m.m[3][1], m.m[3][2], m.m[3][3]);
    return t;
}

std::string ProjText(const Projection& p, uint32_t w, uint32_t h) {
    char t[320];
    char farText[32];
    if (p.infiniteFar) {
        std::snprintf(farText, sizeof(farText), "inf");
    } else {
        std::snprintf(farText, sizeof(farText), "%.1f", p.farZ);
    }
    std::snprintf(t, sizeof(t),
                  "%s%s%s fovY=%.4f rad (%.2f deg) aspect=%.4f near=%.4f far=%s jitter=(%.7f,%.7f) = (%.3f,%.3f) px",
                  p.reversedZ ? "reversed-Z" : "standard-Z", p.rightHanded ? " RH" : " LH", p.transposed ? " T" : "",
                  p.fovY, p.fovY * 57.29578f, p.aspect, p.nearZ, farText, p.jx, p.jy, p.jx * w * 0.5f, p.jy * h * 0.5f);
    return t;
}

// What one burst found, for the main log's line.
struct FrameFindings {
    bool mainPass = false;
    std::string mainText;
    bool projection = false;
    std::string projectionText;
    bool view = false;
    std::string viewText;
};

struct ProjSlot {
    Projection frames[kBurstFrames];
    bool seen[kBurstFrames]{};
};

// The camera whose world matrix best matches a rigid CB matrix, over every frame's read.
std::string BestCameraMatch(const Rigid& r, float* bestErr) {
    float best = 1e30f, bestRot = 1e30f;
    int bestCam = -1, bestFrame = -1;
    bool asView = false;
    for (int f = 0; f < kBurstFrames; ++f) {
        const CamSnap& s = g_camFrames[f];
        for (size_t c = 0; c < kCameraCount; ++c) {
            if (!s.cam[c].ok) continue;
            const CameraMatch m = MatchCamera(CameraMatrix(s.cam[c].bytes), r);
            if (m.rotError < bestRot || (m.rotError == bestRot && m.error < best)) {
                best = m.error;
                bestRot = m.rotError;
                bestCam = static_cast<int>(c);
                bestFrame = f;
                asView = m.asView;
            }
        }
    }
    *bestErr = bestRot;
    if (bestCam < 0) return "no camera read";
    char t[160];
    std::snprintf(t, sizeof(t), "best: cam%d %s (read at frame %d) err=%.2e rot-err=%.2e%s", bestCam,
                  asView ? "inverse (a view matrix)" : "itself (a world matrix)", bestFrame, best, bestRot,
                  bestRot < 1e-3f ? "  <== MATCH" : "");
    return t;
}

std::string BestForwardMatch(const Vec3& fwd) {
    float best = -2;
    int bestCam = -1, bestFrame = -1;
    for (int f = 0; f < kBurstFrames; ++f) {
        const CamSnap& s = g_camFrames[f];
        for (size_t c = 0; c < kCameraCount; ++c) {
            if (!s.cam[c].ok) continue;
            const Mat4 m = CameraMatrix(s.cam[c].bytes);
            const Vec3 axis = Row3(m, 2);
            const float len = Length(axis) * Length(fwd);
            if (len < 1e-6f) continue;
            const float d = std::fabs(Dot(axis, fwd)) / len;
            if (d > best) {
                best = d;
                bestCam = static_cast<int>(c);
                bestFrame = f;
            }
        }
    }
    if (bestCam < 0) return "no camera read";
    char t[128];
    std::snprintf(t, sizeof(t), "closest camera forward: cam%d (frame %d), |cos|=%.6f", bestCam, bestFrame, best);
    return t;
}

void WriteCameras(int f) {
    const CamSnap& s = g_camFrames[f];
    if (!g_cameraReadable) {
        P("frame %d cameras: not read (the bridge's camera read is off: rubiconvr_bridge_status.txt)\n", f);
        return;
    }
    if (!s.valid) {
        P("frame %d cameras: the slot 0x%llX was not readable\n", f, static_cast<unsigned long long>(CameraSlot()));
        return;
    }
    if (!s.cs) {
        P("frame %d cameras: CSCamera pointer is null\n", f);
        return;
    }
    const uint64_t vt = s.csOk ? VtableOf(s.csBytes) : 0;
    P("frame %d cameras (read at its opening Present): CSCamera=0x%llX vtable=0x%llX%s\n", f,
      static_cast<unsigned long long>(s.cs), static_cast<unsigned long long>(vt),
      vt == CSCameraVt() ? " (CSCamera: as the static reading)" : " (NOT the expected vtable)");
    for (size_t c = 0; c < kCameraCount; ++c) {
        const auto& cam = s.cam[c];
        if (!cam.ok) {
            P("  cam%zu 0x%llX: not readable\n", c, static_cast<unsigned long long>(cam.ptr));
            continue;
        }
        const uint64_t cvt = VtableOf(cam.bytes);
        const Mat4 m = CameraMatrix(cam.bytes);
        P("  cam%zu 0x%llX vtable=0x%llX%s %s%s\n", c, static_cast<unsigned long long>(cam.ptr),
          static_cast<unsigned long long>(cvt), cvt == PerspVt() ? " (perspective)" : "", CompactPose(m).c_str(),
          ClassifyRigid(m).ok ? " rigid" : (IsIdentity(m) ? " identity" : " NOT rigid"));
        P("    +0x10 %s\n", M4(m).c_str());
        std::string floats;
        for (const auto& fc : ScanCameraFloats(cam.bytes, kPerspSize)) {
            char t[64];
            std::snprintf(t, sizeof(t), " +0x%X=%.5g(%s)", fc.offset, fc.value, KindsText(fc.kinds).c_str());
            floats += t;
        }
        P("    lens-like floats:%s\n", floats.empty() ? " none" : floats.c_str());
    }
}

void WriteBurst(uint32_t id, bool isAuto, std::vector<std::unique_ptr<ListRec>>& recs, std::vector<Event>& events,
                std::unordered_map<uint64_t, Blob>& blobs) {
    if (!OpenProbeLog()) return;
    const int64_t start = g_burstStartQpc.load();
    const int64_t first = g_firstPresentQpc.load();
    P("\n=== burst %u (%s) at %.2f s after the game's first frame: %d frames ===\n", id,
      isAuto ? "auto, 20 s" : "rubiconvr_ns_burst.txt", Ms(start - first) / 1000.0, kBurstFrames);

    // Records by submission.
    std::map<std::pair<uint32_t, uint32_t>, ListRec*> bySubmission;
    size_t unsubmitted = 0, partial = 0, passesTotal = 0;
    for (auto& r : recs) {
        passesTotal += r->passes.size();
        if (r->partial) ++partial;
        if (r->submitted) {
            bySubmission[{r->eclSeq, r->eclIndex}] = r.get();
        } else {
            ++unsubmitted;
        }
    }
    void* presentQueue = g_presentQueue.load();

    // 1. The timeline.
    uint32_t eclCount = 0;
    for (const Event& e : events) {
        switch (e.kind) {
            case Event::kPresent:
                P("present: frame %d %s at +%.3f ms\n", e.frame, e.frame < kBurstFrames ? "opens" : "(the last closes)",
                  Ms(e.qpc - start));
                break;
            case Event::kSignal:
            case Event::kWait:
                P("  %s q=%p %s fence=%p value=%llu tid=%lu +%.3f ms since present\n",
                  e.kind == Event::kSignal ? "signal" : "wait", e.queue.queue, QueueTypeName(e.queue.type), e.fence,
                  static_cast<unsigned long long>(e.value), e.thread, e.msSincePresent);
                break;
            case Event::kEcl: {
                ++eclCount;
                P("  ecl #%u frame %d q=%p %s prio %d%s tid=%lu lists=%zu +%.3f ms since present\n", e.seq, e.frame,
                  e.queue.queue, QueueTypeName(e.queue.type), e.queue.priority,
                  e.queue.queue == presentQueue ? " (the present queue)" : "", e.thread, e.lists.size(),
                  e.msSincePresent);
                for (uint32_t i = 0; i < e.lists.size(); ++i) {
                    const auto it = bySubmission.find({e.seq, i});
                    if (it == bySubmission.end()) {
                        P("    list[%u] %p: recorded before the burst (nothing seen)\n", i, e.lists[i]);
                        continue;
                    }
                    const ListRec* r = it->second;
                    size_t work = 0;
                    for (const Pass& p : r->passes)
                        if (p.HasWork()) ++work;
                    P("    list[%u] %p %s rec-tid=%lu passes=%zu with work=%zu%s%s\n", i, r->list, QueueTypeName(r->type),
                      r->recordThread, r->passes.size(), work, r->partial ? " (PARTIAL: reset before the burst)" : "",
                      r->overflow ? " (over 512 passes: the rest merged)" : "");
                    size_t shown = 0;
                    for (size_t pi = 0; pi < r->passes.size(); ++pi) {
                        const Pass& p = r->passes[pi];
                        if (!p.HasWork()) continue;
                        if (++shown > 96) {
                            P("      ... %zu more passes with work\n", work - 96);
                            break;
                        }
                        P("      p%zu%s %s\n", pi, SceneCandidate(p) ? "*" : "", PassLine(p).c_str());
                    }
                }
                break;
            }
        }
    }
    P("records: %zu lists (%zu partial, %zu not submitted in the burst), %zu passes; '*' = drawn with render "
      "target + depth\n",
      recs.size(), partial, unsubmitted, passesTotal);

    // 2. Per frame: the main pass, its constant buffers and their matrices.
    std::map<std::pair<uint32_t, uint32_t>, ProjSlot> projSlots;  // (root, offset)
    uint32_t mainW = 0, mainH = 0;
    FrameFindings findings[kBurstFrames];
    for (int f = 0; f < kBurstFrames; ++f) {
        std::vector<const Pass*> passes;
        std::vector<const ListRec*> owners;
        std::vector<size_t> indices;
        for (const auto& [key, r] : bySubmission) {
            if (r->frame != f) continue;
            for (size_t pi = 0; pi < r->passes.size(); ++pi) {
                passes.push_back(&r->passes[pi]);
                owners.push_back(r);
                indices.push_back(pi);
            }
        }
        const int best = PickMainPass(passes);
        FrameFindings& out = findings[f];
        if (best < 0) {
            P("\nframe %d: NO main scene pass (no render target drawn with a depth target)\n", f);
            WriteCameras(f);
            continue;
        }
        const Pass& main = *passes[best];
        mainW = main.hasViewport ? static_cast<uint32_t>(main.vp[2]) : main.rt[0].width;
        mainH = main.hasViewport ? static_cast<uint32_t>(main.vp[3]) : main.rt[0].height;
        // The scene's passes (the G-buffer is often several) and their graphics CBVs.
        std::vector<CbvBind> cbvs;
        uint32_t scenePasses = 0, sceneDraws = 0;
        for (const Pass* p : passes) {
            if (!SameScene(main, *p)) continue;
            ++scenePasses;
            sceneDraws += p->AllDraws();
            for (int c = 0; c < p->cbvCount; ++c) {
                const CbvBind& b = p->cbvs[c];
                if (b.compute) continue;
                bool dup = false;
                for (const auto& x : cbvs) dup |= x.root == b.root && x.va == b.va;
                if (!dup) cbvs.push_back(b);
            }
        }
        char mainText[256];
        std::snprintf(mainText, sizeof(mainText), "rt0 %s, ds %s, %u passes, %u draws", TargetText(main.rt[0]).c_str(),
                      TargetText(main.ds).c_str(), scenePasses, sceneDraws);
        out.mainPass = true;
        out.mainText = mainText;
        P("\nframe %d main scene: list %p p%zu (ecl #%u): %s\n  first pass: %s\n  CBVs bound in the scene's passes: "
          "%zu\n",
          f, owners[best]->list, indices[best], owners[best]->eclSeq, mainText, PassLine(main).c_str(), cbvs.size());

        std::vector<std::pair<std::string, Rigid>> rigids;
        std::vector<std::pair<std::string, Projection>> projs;
        std::vector<std::pair<std::string, MatHit>> vps;
        for (const CbvBind& b : cbvs) {
            const auto it = blobs.find(BlobKey(b.va, f));
            if (it == blobs.end()) {
                P("  cb root %u va=0x%llX: not copied (over the cap)\n", b.root, static_cast<unsigned long long>(b.va));
                continue;
            }
            const Blob& blob = it->second;
            if (!blob.resolved) {
                P("  cb root %u va=0x%llX: not in a tracked CPU-visible buffer (a default heap, or made before the "
                  "probe)\n",
                  b.root, static_cast<unsigned long long>(b.va));
                continue;
            }
            const auto hits = ScanBlob(blob.bytes.data(), blob.bytes.size());
            P("  cb root %u va=0x%llX: %zu bytes read, %zu matrices\n", b.root, static_cast<unsigned long long>(b.va),
              blob.bytes.size(), hits.size());
            for (const MatHit& h : hits) {
                char where[64];
                std::snprintf(where, sizeof(where), "root %u +0x%03X", b.root, h.offset);
                switch (h.kind) {
                    case MatKind::Projection: {
                        P("    +0x%03X projection %s\n      %s\n", h.offset, ProjText(h.proj, mainW, mainH).c_str(),
                          M4(h.stored).c_str());
                        auto& slot = projSlots[{b.root, h.offset}];
                        slot.frames[f] = h.proj;
                        slot.seen[f] = true;
                        projs.push_back({where, h.proj});
                        // Which camera field holds this FOV.
                        const CamSnap& s = g_camFrames[f];
                        for (size_t c = 0; c < kCameraCount; ++c) {
                            if (!s.cam[c].ok) continue;
                            const auto floats = ScanCameraFloats(s.cam[c].bytes, kPerspSize);
                            uint32_t off = 0;
                            bool deg = false;
                            if (FindFov(floats, s.cam[c].bytes, kPerspSize, h.proj.fovY, &off, &deg))
                                P("      its fovY is cam%zu +0x%X (%s)\n", c, off, deg ? "degrees" : "radians");
                        }
                        if (!out.projection) {
                            out.projection = true;
                            char t[160];
                            std::snprintf(t, sizeof(t), "%s %s fovY %.2f deg near %.3f", where,
                                          h.proj.reversedZ ? "reversed-Z" : "standard-Z", h.proj.fovY * 57.29578f,
                                          h.proj.nearZ);
                            out.projectionText = t;
                        }
                        break;
                    }
                    case MatKind::Rigid: {
                        float err = 0;
                        const std::string match = BestCameraMatch(h.rigid, &err);
                        P("    +0x%03X rigid%s det=%+.0f t=(%.3f,%.3f,%.3f): %s\n", h.offset, h.rigid.transposed ? " T" : "",
                          h.rigid.det, h.rigid.rows.m[3][0], h.rigid.rows.m[3][1], h.rigid.rows.m[3][2], match.c_str());
                        rigids.push_back({where, h.rigid});
                        if (err < 1e-3f && !out.view) {
                            out.view = true;
                            out.viewText = std::string(where) + " " + match;
                        }
                        break;
                    }
                    case MatKind::ViewProj: {
                        P("    +0x%03X view-proj-like%s fwd=(%.4f,%.4f,%.4f): %s\n      %s\n", h.offset,
                          h.vp.transposed ? " T" : "", h.vp.forward.x, h.vp.forward.y, h.vp.forward.z,
                          BestForwardMatch(h.vp.forward).c_str(), M4(h.stored).c_str());
                        vps.push_back({where, h});
                        break;
                    }
                }
            }
        }
        // Products: does a view-proj-like matrix equal a rigid times a projection found here?
        for (const auto& [vpWhere, vpHit] : vps) {
            const Mat4 vpRows = vpHit.vp.transposed ? Transpose(vpHit.stored) : vpHit.stored;
            float scale = 0;
            for (const auto& row : vpRows.m)
                for (float v : row) scale = std::max(scale, std::fabs(v));
            float bestErr = 1e30f;
            std::string bestText;
            for (const auto& [rWhere, rigid] : rigids) {
                for (const auto& [pWhere, proj] : projs) {
                    Mat4 pRows;  // rebuilt from the fields (row-vector form)
                    const float s = proj.rightHanded ? -1.0f : 1.0f;
                    pRows.m[0][0] = proj.xs;
                    pRows.m[1][1] = proj.ys;
                    pRows.m[2][0] = proj.jx * s;
                    pRows.m[2][1] = proj.jy * s;
                    pRows.m[2][2] = proj.a * s;
                    pRows.m[2][3] = s;
                    pRows.m[3][2] = proj.b;
                    const float err = MaxAbsDiff(Mul(rigid.rows, pRows), vpRows) / std::max(scale, 1e-6f);
                    if (err < bestErr) {
                        bestErr = err;
                        bestText = rWhere + " x " + pWhere;
                    }
                }
            }
            if (!bestText.empty())
                P("  %s vs view x projection: best %s, relative err %.2e%s\n", vpWhere.c_str(), bestText.c_str(), bestErr,
                  bestErr < 1e-3f ? "  <== PRODUCT" : "");
        }
        WriteCameras(f);
    }

    // 3. Cameras across the burst, and TAA jitter.
    std::string moved;
    for (size_t c = 0; c < kCameraCount; ++c) {
        bool any = false, ok = true;
        for (int f = 1; f < kBurstFrames; ++f) {
            if (!g_camFrames[f].cam[c].ok || !g_camFrames[f - 1].cam[c].ok) {
                ok = false;
                continue;
            }
            any |= Moved(CameraMatrix(g_camFrames[f - 1].cam[c].bytes), CameraMatrix(g_camFrames[f].cam[c].bytes));
        }
        char t[48];
        std::snprintf(t, sizeof(t), " cam%zu %s", c, !ok ? "?" : (any ? "MOVED" : "still"));
        moved += t;
    }
    P("\ncameras over the burst:%s\n", moved.c_str());
    std::string jitterText = "no projection in all 3 frames";
    for (const auto& [key, slot] : projSlots) {
        if (!slot.seen[0] || !slot.seen[1] || !slot.seen[2]) continue;
        const JitterResult j = JitterTest(slot.frames, kBurstFrames, mainW, mainH);
        P("jitter root %u +0x%03X: (%.7f,%.7f) (%.7f,%.7f) (%.7f,%.7f): %s; max %.3f x %.3f px\n", key.first,
          key.second, slot.frames[0].jx, slot.frames[0].jy, slot.frames[1].jx, slot.frames[1].jy, slot.frames[2].jx,
          slot.frames[2].jy,
          j.jitters ? "TAA JITTER" : (j.offCentre ? "constant off-centre" : (j.sameLens ? "no jitter" : "lens changed")),
          j.maxPixelsX, j.maxPixelsY);
        if (jitterText.rfind("no ", 0) == 0 || j.jitters) jitterText = j.jitters ? "yes" : "no";
    }
    std::fflush(g_probeFile);

    const FrameFindings& f0 = findings[0];
    Log("ns: burst %u (%s): %u ECL, %zu lists, %zu passes; main pass %s; projection %s; view %s; jitter %s; "
        "cameras:%s -> %ls",
        id, isAuto ? "auto" : "file", eclCount, recs.size(), passesTotal, f0.mainPass ? f0.mainText.c_str() : "NONE",
        f0.projection ? f0.projectionText.c_str() : "NOT FOUND", f0.view ? f0.viewText.c_str() : "no camera match",
        jitterText.c_str(), moved.c_str(), kProbeLogFile);
}

// ---- The probe's thread ------------------------------------------------------------------------------------

std::atomic<bool> g_requested{false};
std::atomic<bool> g_busy{false};
HANDLE g_flushEvent = nullptr;
BurstClock g_clock;  // the Present thread only

void Flush() {
    while (g_inside.load() != 0) Sleep(0);
    std::vector<std::unique_ptr<ListRec>> recs;
    std::vector<Event> events;
    std::unordered_map<uint64_t, Blob> blobs;
    AcquireSRWLockExclusive(&g_recLock);
    recs.swap(g_recAll);
    g_recByList.clear();
    g_recCount.store(0, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_recLock);
    {
        std::lock_guard lock(g_eventMutex);
        events.swap(g_events);
    }
    {
        std::lock_guard lock(g_blobMutex);
        blobs.swap(g_blobs);
    }
    WriteBurst(g_burstId.load(), g_burstAuto.load(), recs, events, blobs);
    g_busy.store(false, std::memory_order_release);
}

std::string ThreadName(DWORD tid) {
    using PFN_GetThreadDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const auto get = reinterpret_cast<PFN_GetThreadDescription>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    std::string name;
    if (!get) return name;
    HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    if (!h) return name;
    PWSTR text = nullptr;
    if (SUCCEEDED(get(h, &text)) && text) {
        char narrow[128]{};
        WideCharToMultiByte(CP_UTF8, 0, text, -1, narrow, sizeof(narrow), nullptr, nullptr);
        name = narrow;
        LocalFree(text);
    }
    CloseHandle(h);
    return name;
}

void Summary(uint64_t ms) {
    static uint64_t lastPresents = 0, lastEcl = 0, lastLists = 0;
    static uint64_t lastBySubmitter[kSubmitters]{};
    const uint64_t presents = g_presents.load(), ecl = g_eclCalls.load(), lists = g_listsSubmitted.load();
    const Rates r = RatesOver(presents - lastPresents, ecl - lastEcl, lists - lastLists, ms);
    const uint64_t listsNow = lists - lastLists;
    std::string subs;
    for (int i = 0; i < kSubmitters; ++i) {
        const DWORD tid = g_submitters[i].thread.load();
        if (!tid) break;
        const uint64_t n = g_submitters[i].lists.load();
        const uint64_t d = n - lastBySubmitter[i];
        lastBySubmitter[i] = n;
        if (!d) continue;
        char t[192];
        std::snprintf(t, sizeof(t), " %lu \"%s\" %.0f%%;", tid, ThreadName(tid).c_str(),
                      listsNow ? 100.0 * d / listsNow : 0.0);
        subs += t;
    }
    size_t views = 0;
    // The scene's size (docs/RENDER-SIZE.md): the largest D32_FLOAT_S8X24 (20) depth view, the
    // format of the main view's reversed-Z depth (NATIVE-STEREO-RESEARCH 1).
    uint32_t sceneW = 0, sceneH = 0;
    AcquireSRWLockShared(&g_viewLock);
    views = g_views.size();
    for (const auto& [handle, t] : g_views) {
        if (t.format == 20 && static_cast<uint64_t>(t.width) * t.height > static_cast<uint64_t>(sceneW) * sceneH) {
            sceneW = t.width;
            sceneH = t.height;
        }
    }
    ReleaseSRWLockShared(&g_viewLock);
    Log("ns: 10 s: %.1f presents/s, %.2f ECL and %.2f lists per present; submitters (lists):%s tracked: %llu "
        "CPU-visible buffers (%llu not mappable), %zu RTV/DSV views; scene depth (format 20) %ux%u",
        r.presentsPerSecond, r.eclPerPresent, r.listsPerPresent, subs.empty() ? " none;" : subs.c_str(),
        static_cast<unsigned long long>(g_uploadsTracked.load()),
        static_cast<unsigned long long>(g_uploadMapFailed.load()), views, sceneW, sceneH);
    lastPresents = presents;
    lastEcl = ecl;
    lastLists = lists;
}

void CameraSecond() {
    static CamSnap last;
    static uint64_t lastCs = ~0ull;
    CamSnap s;
    ReadCameras(&s);
    if (!s.valid) {
        if (lastCs != ~1ull) Log("ns: camera: the slot 0x%llX is not readable", static_cast<unsigned long long>(CameraSlot()));
        lastCs = ~1ull;
        return;
    }
    if (s.cs != lastCs) {
        if (!s.cs) {
            Log("ns: camera: the CSCamera pointer at 0x%llX is null", static_cast<unsigned long long>(CameraSlot()));
        } else {
            uint64_t vts[kCameraCount]{};
            for (size_t c = 0; c < kCameraCount; ++c) vts[c] = s.cam[c].ok ? VtableOf(s.cam[c].bytes) : 0;
            const uint64_t vt = s.csOk ? VtableOf(s.csBytes) : 0;
            Log("ns: camera: CSCamera 0x%llX (vtable 0x%llX%s); cameras 0x%llX 0x%llX 0x%llX 0x%llX (vtables 0x%llX "
                "0x%llX 0x%llX 0x%llX; perspective 0x%llX)",
                static_cast<unsigned long long>(s.cs), static_cast<unsigned long long>(vt),
                vt == CSCameraVt() ? ", as expected" : ", NOT the expected",
                static_cast<unsigned long long>(s.cam[0].ptr), static_cast<unsigned long long>(s.cam[1].ptr),
                static_cast<unsigned long long>(s.cam[2].ptr), static_cast<unsigned long long>(s.cam[3].ptr),
                static_cast<unsigned long long>(vts[0]), static_cast<unsigned long long>(vts[1]),
                static_cast<unsigned long long>(vts[2]), static_cast<unsigned long long>(vts[3]),
                static_cast<unsigned long long>(PerspVt()));
        }
        lastCs = s.cs;
        last = CamSnap{};
    }
    if (!s.cs) return;
    std::string line;
    for (size_t c = 0; c < kCameraCount; ++c) {
        line += " | " + std::to_string(c);
        if (!s.cam[c].ok) {
            line += " ?";
            continue;
        }
        const Mat4 m = CameraMatrix(s.cam[c].bytes);
        const bool moved = last.cam[c].ok && Moved(CameraMatrix(last.cam[c].bytes), m);
        line += moved ? "* " : "  ";
        line += CompactPose(m);
    }
    Log("ns: cam (* moved in the last second)%s", line.c_str());
    last = s;
}

// The main camera's world matrix from a camera read: the first perspective camera that is live (rigid,
// not the constructor's identity).
bool LiveCameraWorld(const CamSnap& s, float out[16]) {
    for (size_t i = 0; i < kCameraCount; ++i) {
        if (!s.cam[i].ok || VtableOf(s.cam[i].bytes) != kPerspVtable) continue;
        const Mat4 m = CameraMatrix(s.cam[i].bytes);
        if (IsIdentity(m) || !IsRigidRows(m)) continue;
        std::memcpy(out, s.cam[i].bytes + kCameraMatrixOffset, 16 * sizeof(float));
        return true;
    }
    return false;
}

// The Present thread, while the search runs: one camera frame into the ring.
void VcNoteCamera() {
    CamSnap s;
    ReadCameras(&s);
    float w[16];
    if (!LiveCameraWorld(s, w)) return;
    const uint64_t seq = g_vcSeq.load(std::memory_order_relaxed);
    std::memcpy(g_vcCams[seq % kVcRing], w, sizeof(w));
    g_vcSeq.store(seq + 1, std::memory_order_release);
}

// Signatures from the newest settled camera frames (the newest one may be being written), identical
// neighbours once.
vc::Matcher VcMatcher(int* frames) {
    std::vector<vc::Signature> sigs;
    const uint64_t seq = g_vcSeq.load(std::memory_order_acquire);
    *frames = 0;
    const float* last = nullptr;
    for (uint64_t age = 0; age < static_cast<uint64_t>(kVcHistory) && age + 2 <= seq; ++age) {
        const float* w = g_vcCams[(seq - 2 - age) % kVcRing];
        if (last && std::memcmp(last, w, 16 * sizeof(float)) == 0) continue;
        last = w;
        vc::AddSignatures(w, static_cast<uint16_t>(age), &sigs);
        ++*frames;
    }
    return vc::Matcher(std::move(sigs));
}

struct VcBuffer {
    uint64_t va = 0;
    Upload up;
};

// Whether the triple at `cpu` still matches the newest camera (the place re-read later).
bool VcStillMatches(const uint8_t* cpu, uint8_t stride) {
    float f[9];
    const size_t n = stride == 4 ? 9 : 3;
    if (!GuardedCopy(f, cpu, n * sizeof(float))) return false;
    int frames = 0;
    const vc::Matcher m = VcMatcher(&frames);
    std::vector<vc::Hit> hits;
    m.Scan(f, n, 0, &hits, 4);
    for (const vc::Hit& h : hits)
        if (h.offset == 0 && h.stride == stride && h.age <= 2) return true;
    return false;
}

void ViewConstSearch(uint32_t id) {
    constexpr size_t kChunk = 1u << 20, kOverlap = 64, kMaxPerBuffer = 64ull << 20;
    constexpr double kBudgetMs = 30000;
    const int64_t t0 = Qpc();
    int frames = 0;
    vc::Matcher m = VcMatcher(&frames);
    if (frames == 0) {
        Log("ns: view constants %u: no live camera was read in the window (a menu? loading?): not searched", id);
        return;
    }
    std::vector<VcBuffer> buffers;
    AcquireSRWLockShared(&g_uploadLock);
    buffers.reserve(g_uploads.size());
    for (const auto& [va, up] : g_uploads) buffers.push_back({va, up});
    ReleaseSRWLockShared(&g_uploadLock);
    // Small buffers first: constant rings are small, texture uploads large, and the upload heaps' CPU
    // mapping is write-combined (slow to read), so the budget goes where the constants likely are.
    std::stable_sort(buffers.begin(), buffers.end(),
                     [](const VcBuffer& a, const VcBuffer& b) { return a.up.size < b.up.size; });
    std::vector<vc::Cbv> cbvs;
    {
        std::lock_guard lock(g_cbvMutex);
        cbvs = g_cbvs;
    }

    std::map<uint64_t, vc::BufferHits> per;  // by the buffer's VA
    std::vector<std::pair<uint64_t, vc::Hit>> firstHits;  // the first hit of each kind and stride, per buffer
    std::vector<float> chunk((kChunk + kOverlap) / sizeof(float));
    uint64_t bytes = 0;
    size_t scanned = 0, cut = 0, unreadable = 0, rebuilt = 0;
    bool timedOut = false;
    int64_t built = Qpc();
    for (const VcBuffer& b : buffers) {
        if (Ms(Qpc() - t0) > kBudgetMs || exiting::Quiet()) {
            timedOut = true;
            break;
        }
        if (Ms(Qpc() - built) > 100) {  // the camera moves on while we scan: newer signatures
            m = VcMatcher(&frames);
            built = Qpc();
            ++rebuilt;
        }
        const uint64_t n = std::min<uint64_t>(b.up.size, kMaxPerBuffer);
        if (b.up.size > kMaxPerBuffer) ++cut;
        bool ok = true;
        for (uint64_t off = 0; off < n && ok; off += kChunk) {
            const size_t len = static_cast<size_t>(std::min<uint64_t>(kChunk + kOverlap, n - off)) & ~size_t{3};
            if (!GuardedCopy(chunk.data(), b.up.cpu + off, len)) {
                ok = false;
                ++unreadable;
                break;
            }
            std::vector<vc::Hit> hits;
            m.Scan(chunk.data(), len / sizeof(float), static_cast<size_t>(off), &hits, 512);
            for (const vc::Hit& h : hits) {
                if (h.offset >= off + kChunk) continue;  // the overlap: the next chunk's
                vc::BufferHits& bh = per[b.va];
                bh.va = b.va;
                bh.size = b.up.size;
                bool firstOfKind = true;
                for (const auto& [va, fh] : firstHits)
                    if (va == b.va && fh.kind == h.kind && fh.stride == h.stride) firstOfKind = false;
                if (firstOfKind && firstHits.size() < 4096) firstHits.push_back({b.va, h});
                bh.Add(h);
            }
            bytes += std::min<uint64_t>(kChunk, n - off);
        }
        ++scanned;
    }
    const double scanMs = Ms(Qpc() - t0);

    std::vector<vc::BufferHits> ranked;
    for (const auto& [va, bh] : per) ranked.push_back(bh);
    vc::RankBuffers(&ranked);

    float newest[16];
    const uint64_t seqNow = g_vcSeq.load(std::memory_order_acquire);
    std::memcpy(newest, g_vcCams[(seqNow >= 2 ? seqNow - 2 : 0) % kVcRing], sizeof(newest));
    if (OpenProbeLog()) {
        P("\n=== view constants search %u (native stereo step 1; NATIVE-STEREO-RESEARCH 8b) ===\n", id);
        P("camera (newest of %d distinct frames): pos (%.4f %.4f %.4f) fwd (%.4f %.4f %.4f)\n", frames, newest[12],
          newest[13], newest[14], newest[8], newest[9], newest[10]);
        P("scanned %.1f MB in %zu of %zu CPU-visible buffers in %.0f ms (%zu cut at 64 MB, %zu unreadable%s); "
          "signatures rebuilt %zu times; %zu CBVs created in the window (%llu seen)\n",
          static_cast<double>(bytes) / 1048576.0, scanned, buffers.size(), scanMs, cut, unreadable,
          timedOut ? ", the 30 s budget ran out" : "", rebuilt, cbvs.size(),
          static_cast<unsigned long long>(g_cbvsSeen.load()));
        size_t shown = 0;
        for (const vc::BufferHits& bh : ranked) {
            if (shown++ >= 12) break;
            P("buffer va=0x%llX size %llu: %u hits (position %u, view translation %u, right %u, forward/w %u), newest "
              "camera age %u\n",
              static_cast<unsigned long long>(bh.va), static_cast<unsigned long long>(bh.size), bh.total,
              bh.count[vc::kPosition], bh.count[vc::kTranslation], bh.count[vc::kRight], bh.count[vc::kForward],
              static_cast<unsigned>(bh.newestAge));
            const auto it = std::find_if(buffers.begin(), buffers.end(), [&](const VcBuffer& b) { return b.va == bh.va; });
            for (const auto& [va, h] : firstHits) {
                if (va != bh.va) continue;
                const vc::CbvCover cov = vc::CoverOf(cbvs, va + h.offset);
                P("  %s as a %s at +0x%zX (camera age %u); CBVs over it in the window: %u",
                  vc::KindName(h.kind), h.stride == 1 ? "row" : "column (stride 4)", h.offset,
                  static_cast<unsigned>(h.age), cov.count);
                if (cov.count)
                    P(" (the last: va=0x%llX size %u, the hit at +0x%llX in it)", static_cast<unsigned long long>(cov.loc),
                      cov.size, static_cast<unsigned long long>(va + h.offset - cov.loc));
                P("\n");
                if (it == buffers.end()) continue;
                // The 256 bytes around it, and the 4x4 matrices there.
                const size_t at = h.offset >= 96 ? (h.offset - 96) & ~size_t{15} : 0;
                const size_t len = static_cast<size_t>(std::min<uint64_t>(256, bh.size - at)) & ~size_t{15};
                uint8_t window[256];
                if (len < 64 || !GuardedCopy(window, it->up.cpu + at, len)) continue;
                for (size_t o = 0; o + 16 <= len; o += 16) {
                    float f[4];
                    std::memcpy(f, window + o, 16);
                    P("    +0x%06zX: %12.5f %12.5f %12.5f %12.5f\n", at + o, f[0], f[1], f[2], f[3]);
                }
                for (const MatHit& mh : ScanBlob(window, len, 8))
                    P("    matrix at +0x%zX: %s %s\n", at + mh.offset, KindName(mh.kind), M4(mh.stored).c_str());
            }
        }
        if (ranked.empty()) P("no hit: the view constants are not in CPU-visible memory as the camera's numbers\n");
        std::fflush(g_probeFile);
    }

    // The best candidate re-read: the same place with the newest camera = a fixed place; else a ring.
    std::string stable = "-";
    if (!ranked.empty()) {
        Sleep(250);
        const vc::BufferHits& best = ranked.front();
        const auto it = std::find_if(buffers.begin(), buffers.end(), [&](const VcBuffer& b) { return b.va == best.va; });
        for (const auto& [va, h] : firstHits) {
            if (va != best.va || it == buffers.end()) continue;
            stable = VcStillMatches(it->up.cpu + h.offset, h.stride) ? "the same place holds the newest camera 250 ms "
                                                                         "later (a fixed place)"
                                                                       : "the place no longer holds the newest camera "
                                                                         "250 ms later (a ring, or the camera stopped)";
            break;
        }
    }
    if (ranked.empty()) {
        Log("ns: view constants %u: NOT FOUND in %.0f MB of %zu CPU-visible buffers (%.0f ms, %d camera frames): next, "
            "the default-heap copies and root constants (8b) -> %ls",
            id, static_cast<double>(bytes) / 1048576.0, scanned, scanMs, frames, kProbeLogFile);
    } else {
        const vc::BufferHits& best = ranked.front();
        const vc::CbvCover cov = vc::CoverOf(cbvs, best.va + best.firstOffset);
        Log("ns: view constants %u: FOUND in %zu buffer(s); best va=0x%llX (size %llu): %d kinds, %u hits from +0x%zX, "
            "camera age %u, %u CBVs over it in the window (%s); %s; %.0f MB scanned in %.0f ms -> %ls",
            id, ranked.size(), static_cast<unsigned long long>(best.va), static_cast<unsigned long long>(best.size),
            best.Kinds(), best.total, best.firstOffset, static_cast<unsigned>(best.newestAge), cov.count,
            cov.count ? "a descriptor-table CBV" : "no CBV made over it: a root CBV, a copy source or not a constant",
            stable.c_str(), static_cast<double>(bytes) / 1048576.0, scanMs, kProbeLogFile);
    }
}

// The search's steps, on the probe's thread: open the window (cameras, CBVs), then scan.
void VcStart() {
    {
        std::lock_guard lock(g_cbvMutex);
        g_cbvs.clear();
    }
    g_cbvsSeen.store(0);
    g_vcCbvsOn.store(true);
    g_vcCamsOn.store(true);
    g_vcWindowLeft.store(kVcWindowFrames, std::memory_order_release);
}

DWORD WINAPI ProbeThread(void*) {
    const exiting::ThreadScope scope("D3D12 probe");
    uint64_t lastFile = 0, lastCam = 0, lastSummary = GetTickCount64();
    bool deleteFailedLogged = false;
    bool vcPending = false;
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_flushEvent, 50);
        if (g_busy.load(std::memory_order_acquire)) {
            Flush();
            VcStart();  // step 1: the view-constant search follows every burst
            vcPending = true;
        }
        if (vcPending && g_vcWindowLeft.load(std::memory_order_acquire) <= 0) {
            vcPending = false;
            g_vcCbvsOn.store(false);
            ViewConstSearch(g_burstId.load());  // the cameras keep coming while it scans
            g_vcCamsOn.store(false);
        }
        const uint64_t now = GetTickCount64();
        if (now - lastFile >= 250) {
            lastFile = now;
            if (FileThere(kBurstFile)) {
                if (DeleteFileW((g_dir + kBurstFile).c_str())) {
                    g_requested.store(true);
                    Log("ns: %ls: a burst at the next frame", kBurstFile);
                    deleteFailedLogged = false;
                } else if (!deleteFailedLogged) {
                    deleteFailedLogged = true;
                    Log("ns: %ls is there but could not be deleted (error %lu): no burst", kBurstFile, GetLastError());
                }
            }
        }
        if (g_firstPresentQpc.load() && now - lastCam >= 1000) {
            lastCam = now;
            CameraSecond();
        }
        if (now - lastSummary >= 10000) {
            Summary(now - lastSummary);
            lastSummary = now;
        }
    }
    return 0;
}

}  // namespace

bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }

bool TargetSize(uint64_t handle, uint32_t* width, uint32_t* height) {
    const Target t = TargetOf(static_cast<SIZE_T>(handle));
    if (!t.known) return false;
    *width = t.width;
    *height = t.height;
    return true;
}

bool TargetKind(uint64_t handle, uint32_t* width, uint32_t* height, int* format) {
    const Target t = TargetOf(static_cast<SIZE_T>(handle));
    if (!t.known) return false;
    *width = t.width;
    *height = t.height;
    *format = t.format;
    return true;
}

bool LookAtTarget(uint64_t handle, TargetLook* out) {
    const Target t = TargetOf(static_cast<SIZE_T>(handle));
    if (!t.known) return false;
    *out = {t.width, t.height, t.id, t.format};
    return true;
}

uint64_t TargetId(uint64_t handle) {
    const Target t = TargetOf(static_cast<SIZE_T>(handle));
    return t.known ? t.id : 0;
}

size_t UploadList(uint64_t* vas, uint64_t* sizes, size_t max) {
    size_t n = 0;
    AcquireSRWLockShared(&g_uploadLock);
    for (const auto& [va, up] : g_uploads) {
        if (n >= max) break;
        vas[n] = va;
        sizes[n] = up.size;
        ++n;
    }
    ReleaseSRWLockShared(&g_uploadLock);
    return n;
}

bool UploadCpu(uint64_t va, uint8_t** cpu, size_t* avail) {
    const uint8_t* p = nullptr;
    if (!ResolveUpload(va, &p, avail)) return false;
    *cpu = const_cast<uint8_t*>(p);  // the probe's own mapping (Map gives a writable pointer)
    return true;
}

void Start() {
    g_dir = ExeDir();
    // Native stereo (render/NsReplay.h) rides on these hooks: its switch arms them too.
    if (!FileThere(kSwitchFile) && !nsreplay::Armed()) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;
    Log("ns: %ls is next to the game: the native-stereo probe is ON (read-only: D3D12 hooks in the system runtime, "
        "camera reads as data, nothing in the exe). Bursts of %d frames at %llu s and on %ls -> %ls",
        kSwitchFile, kBurstFrames, static_cast<unsigned long long>(kAutoBurstMs / 1000), kBurstFile, kProbeLogFile);

    // The camera reads: on when the bridge found the CSCamera chain's addresses (bridge/Status.h).
    g_cameraReadable = bridge::Has(bridge::Feature::CameraRead);
    Log("ns: camera reads %s (through the game bridge, slot 0x%llX)", g_cameraReadable ? "on" : "OFF",
        static_cast<unsigned long long>(CameraSlot()));

    HMODULE d3d12 = winmodule::Load(L"d3d12.dll");
    void* create = d3d12 ? reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
    Install(g_hCreateDevice, create, reinterpret_cast<void*>(&HkCreateDevice), "D3D12CreateDevice");

    g_flushEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_enabled.store(true, std::memory_order_release);
    if (HANDLE t = CreateThread(nullptr, 0, ProbeThread, nullptr, 0, nullptr)) CloseHandle(t);

    if (GetFileAttributesW((g_dir + xrscreen::kFlatFile).c_str()) != INVALID_FILE_ATTRIBUTES) {
        Log("ns: flat mode (%ls): the probe hooks Present itself", xrscreen::kFlatFile);
        presenthook::Install();
    }
}

void OnSwapchain(ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (!Enabled()) return;
    g_presentQueue.store(queue);
    if (!g_deviceHooked.load()) InstallDeviceHooks(device, "LATE, at the swap chain (resources made earlier are not tracked)");
    if (!g_queueHooked.load()) InstallQueueHooks(queue, "at the present queue");
}

void OnPresent() {
    if (!g_enabled.load(std::memory_order_relaxed)) return;
    const int64_t now = Qpc();
    g_presents.fetch_add(1, std::memory_order_relaxed);
    if (g_vcCamsOn.load(std::memory_order_relaxed)) {  // step 1's search: the camera at each Present
        VcNoteCamera();
        g_vcWindowLeft.fetch_sub(1, std::memory_order_acq_rel);
    }
    int64_t first = g_firstPresentQpc.load(std::memory_order_relaxed);
    if (!first) {
        g_firstPresentQpc.store(now);
        first = now;
    }
    if (g_requested.exchange(false)) g_clock.Request();
    const BurstAction action =
        g_clock.OnPresent(static_cast<uint64_t>(Ms(now - first)), g_busy.load(std::memory_order_acquire));
    switch (action) {
        case BurstAction::None: break;
        case BurstAction::Start: {
            g_burstId.fetch_add(1);
            g_burstAuto.store(g_clock.LastWasAuto());
            g_burstStartQpc.store(now);
            g_frame.store(0);
            g_eclSeq.store(0);
            ReadCameras(&g_camFrames[0]);
            Event e;
            e.kind = Event::kPresent;
            e.frame = 0;
            e.qpc = now;
            e.thread = GetCurrentThreadId();
            AddEvent(std::move(e));
            g_lastPresentQpc.store(now);
            g_recording.store(true);
            return;
        }
        case BurstAction::NextFrame: {
            const int f = g_clock.Frame();
            ReadCameras(&g_camFrames[f]);
            Event e;
            e.kind = Event::kPresent;
            e.frame = f;
            e.qpc = now;
            e.thread = GetCurrentThreadId();
            AddEvent(std::move(e));
            g_frame.store(f);
            break;
        }
        case BurstAction::Stop: {
            Event e;
            e.kind = Event::kPresent;
            e.frame = kBurstFrames;
            e.qpc = now;
            e.thread = GetCurrentThreadId();
            AddEvent(std::move(e));
            g_recording.store(false);
            g_busy.store(true, std::memory_order_release);
            SetEvent(g_flushEvent);
            break;
        }
    }
    g_lastPresentQpc.store(now, std::memory_order_relaxed);
}

}  // namespace rv::nsprobe
