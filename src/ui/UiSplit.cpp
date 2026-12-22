// The VR UI's split (ui/UiSplit.h, docs/VR-UI.md 2). The copy into the ring follows render/FrameCopy.cpp
// (itself adapted from Genkō: Fallen Tsushima, endynamoo/tsushimavr, MIT, same author, src/render/
// FrameCapture.cpp at 088f0ed6b); the redirect is the one Genkō's docs/VR-UI-WINDOW.md 2.3 proposes ("the UI pass
// drawn into a transparent target of the mod's own"), simpler here because the game already has a UI target.
#include "ui/UiSplit.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "common/Log.h"
#include "render/FrameRing.h"

namespace rv::uisplit {
namespace {

using Microsoft::WRL::ComPtr;
namespace ring = rv::framering;

ui::Config g_config;
std::wstring g_configPath;
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_wanted{false};
std::atomic<uint64_t> g_wantedAtMs{0};  // the XR thread's last SetWanted(true)
constexpr uint64_t kWantedLapseMs = 500;
std::atomic<bool> g_splitting{false};  // on, and wanted: decided at each Present
std::atomic<uint32_t> g_outW{0}, g_outH{0};

// ---- Descriptors: which resource each RTV names --------------------------------------------------------

struct View {
    ID3D12Resource* resource = nullptr;  // not referenced (the game owns it)
    int viewFormat = 0;
    int resourceFormat = 0;
    uint32_t width = 0, height = 0;
};

SRWLOCK g_viewLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, View>& Views() {
    static auto* v = new std::unordered_map<uint64_t, View>;  // leaked on purpose (no work in DllMain)
    return *v;
}

bool FindView(uint64_t handle, View* out) {
    AcquireSRWLockShared(&g_viewLock);
    const auto& m = Views();
    const auto it = m.find(handle);
    const bool found = it != m.end();
    if (found) *out = it->second;
    ReleaseSRWLockShared(&g_viewLock);
    return found;
}

// ---- The learned UI targets and our textures -----------------------------------------------------------

struct Shadow {
    ID3D12Resource* game = nullptr;  // the game's UI target (not referenced)
    ComPtr<ID3D12Resource> ours;     // always in RENDER_TARGET between our copies
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    int viewFormat = 0;
    uint32_t width = 0, height = 0;
};

SRWLOCK g_targetLock = SRWLOCK_INIT;
ui::UiTargets g_targets;                 // the game's UI targets, by resource
Shadow g_shadows[ui::UiTargets::kMost];  // in the same order as g_targets.ids
std::vector<ComPtr<ID3D12Resource>>* g_graveyard = new std::vector<ComPtr<ID3D12Resource>>;  // never freed
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;  // ours: one RTV a shadow (8, reused round)
UINT g_rtvInc = 0;
UINT g_nextRtv = 0;
std::atomic<int> g_lastCleared{-1};      // the shadow cleared last (this frame's UI)

int ShadowIndex(const void* game) {
    for (int i = 0; i < g_targets.count; ++i)
        if (g_targets.ids[i] == reinterpret_cast<uint64_t>(game)) return i;
    return -1;
}

bool IsOurs(const void* resource) {
    for (const Shadow& s : g_shadows)
        if (s.ours && s.ours.Get() == resource) return true;
    return false;
}

std::atomic<uint64_t> g_uiClears{0}, g_redirects{0}, g_uiBinds{0}, g_uiBindsDs{0}, g_copies{0}, g_skipped{0},
    g_presents{0};

void LogFailure(const char* what, HRESULT hr) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8) Log("ui: %s failed (0x%08X)", what, static_cast<unsigned>(hr));
}

// Our texture for a newly learned UI target: the same size and format, a render target, in RENDER_TARGET.
// Under the exclusive lock.
bool MakeShadow(Shadow& s, const View& v) {
    ComPtr<ID3D12Device> device;
    if (FAILED(v.resource->GetDevice(IID_PPV_ARGS(&device)))) return false;
    HRESULT hr = S_OK;
    if (!g_rtvHeap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 8;
        if (FAILED(hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvHeap)))) {
            LogFailure("the UI split's RTV heap", hr);
            return false;
        }
        g_rtvInc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    }
    const D3D12_RESOURCE_DESC game = v.resource->GetDesc();
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = v.width;
    desc.Height = v.height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = game.Format;
    desc.SampleDesc = {1, 0};
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = static_cast<DXGI_FORMAT>(v.viewFormat);
    clear.Color[3] = 1.0f;
    if (FAILED(hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                                                    IID_PPV_ARGS(&s.ours)))) {
        LogFailure("the UI texture's creation", hr);
        return false;
    }
    s.rtv = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    s.rtv.ptr += static_cast<SIZE_T>(g_nextRtv % 8) * g_rtvInc;
    ++g_nextRtv;
    D3D12_RENDER_TARGET_VIEW_DESC rv{};
    rv.Format = static_cast<DXGI_FORMAT>(v.viewFormat);
    rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(s.ours.Get(), &rv, s.rtv);  // through the hook: ours is never learned
    s.game = v.resource;
    s.viewFormat = v.viewFormat;
    s.width = v.width;
    s.height = v.height;
    return true;
}

// ---- The ring of UI images for the XR thread (FrameCopy.cpp's, for our texture) ------------------------

struct SlotGpu {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    Image image;
};

struct Ring {
    std::mutex mutex;
    ring::Slot slots[ring::kSlots];
    SlotGpu gpu[ring::kSlots];
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    uint64_t lastValue = 0;
    ComPtr<ID3D12Fence> readFence;
};

Ring& R() {
    static Ring* r = new Ring;  // leaked on purpose
    return *r;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

bool UseQueue(Ring& r, ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (r.queue.Get() == queue) return true;
    if (r.fence && r.fence->GetCompletedValue() < r.lastValue) return false;
    if (!r.fence) {
        const HRESULT hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&r.fence));
        if (FAILED(hr)) return LogFailure("the UI copy fence's creation", hr), false;
    }
    r.queue = queue;
    return true;
}

bool PrepareSlot(SlotGpu& g, ID3D12Device* device, const D3D12_RESOURCE_DESC& source) {
    HRESULT hr = S_OK;
    if (!g.allocator && FAILED(hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                   IID_PPV_ARGS(&g.allocator)))) {
        return LogFailure("a UI command allocator", hr), false;
    }
    if (!g.list) {
        if (FAILED(hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr,
                                                  IID_PPV_ARGS(&g.list)))) {
            return LogFailure("a UI command list", hr), false;
        }
        g.list->Close();
    }
    if (g.texture) {
        const D3D12_RESOURCE_DESC have = g.texture->GetDesc();
        if (have.Width == source.Width && have.Height == source.Height && have.Format == source.Format) return true;
        g.texture.Reset();  // free: the ring's rules say neither queue still uses it
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = source.Width;
    desc.Height = source.Height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = source.Format;
    desc.SampleDesc = {1, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    if (FAILED(hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                    nullptr, IID_PPV_ARGS(&g.texture)))) {
        return LogFailure("a UI slot texture", hr), false;
    }
    return true;
}

// Our texture (RENDER_TARGET) into a free slot on the present queue; never waits.
void Submit(const Shadow& sh, ID3D12CommandQueue* queue) {
    ComPtr<ID3D12Device> device;
    if (!sh.ours || FAILED(sh.ours->GetDevice(IID_PPV_ARGS(&device)))) return;
    Ring& r = R();
    std::unique_lock lock(r.mutex);
    if (!UseQueue(r, device.Get(), queue)) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint64_t gameDone = r.fence->GetCompletedValue();
    const uint64_t xrDone = r.readFence ? r.readFence->GetCompletedValue() : UINT64_MAX;
    const int pick = ring::PickWrite(r.slots, ring::kSlots, gameDone, xrDone);
    if (pick < 0) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    ring::Slot& slot = r.slots[pick];
    slot.written = 0;
    slot.recording = true;
    lock.unlock();

    SlotGpu& g = r.gpu[pick];
    const D3D12_RESOURCE_DESC source = sh.ours->GetDesc();
    bool ok = PrepareSlot(g, device.Get(), source);
    HRESULT hr = S_OK;
    if (ok && FAILED(hr = g.allocator->Reset())) ok = (LogFailure("a UI allocator's reset", hr), false);
    if (ok && FAILED(hr = g.list->Reset(g.allocator.Get(), nullptr))) {
        LogFailure("a UI list's reset", hr);
        g.list.Reset();
        g.allocator.Reset();
        ok = false;
    }
    if (ok) {
        D3D12_RESOURCE_BARRIER begin[2] = {
            Transition(sh.ours.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE),
            Transition(g.texture.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
        g.list->ResourceBarrier(2, begin);
        g.list->CopyResource(g.texture.Get(), sh.ours.Get());
        D3D12_RESOURCE_BARRIER end[2] = {
            Transition(sh.ours.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
            Transition(g.texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
        g.list->ResourceBarrier(2, end);
        if (FAILED(hr = g.list->Close())) {
            LogFailure("a UI list's close", hr);
            g.list.Reset();
            g.allocator.Reset();
            ok = false;
        }
    }
    if (ok) {
        ID3D12CommandList* lists[] = {g.list.Get()};
        queue->ExecuteCommandLists(1, lists);
    }
    lock.lock();
    slot.recording = false;
    if (!ok) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    slot.written = ++r.lastValue;
    queue->Signal(r.fence.Get(), slot.written);
    g.image.slot = pick;
    g.image.texture = g.texture.Get();
    g.image.width = static_cast<uint32_t>(source.Width);
    g.image.height = source.Height;
    g.image.format = sh.viewFormat;
    g.image.sequence = slot.written;
    g_copies.fetch_add(1, std::memory_order_relaxed);
}

// ---- The log ----------------------------------------------------------------------------------------

uint64_t g_statsAtMs = 0;
Stats g_statsBefore;

void LogRates() {
    const uint64_t now = GetTickCount64();
    if (!g_statsAtMs) {
        g_statsAtMs = now;
        g_statsBefore = GetStats();
        return;
    }
    if (!ring::Due(now, g_statsAtMs, 5000)) return;
    const Stats s = GetStats();
    const uint64_t ms = now - g_statsAtMs;
    int learned = 0;
    AcquireSRWLockShared(&g_targetLock);
    learned = g_targets.count;
    ReleaseSRWLockShared(&g_targetLock);
    Log("ui: per second: %.1f presents, %.1f UI clears, %.1f binds of the UI target (%.1f with a depth-stencil), "
        "%.1f redirected to ours, %.1f UI images copied, %.1f skipped; %d UI target(s) learned; %s",
        ring::PerSecond(s.presents - g_statsBefore.presents, ms), ring::PerSecond(s.uiClears - g_statsBefore.uiClears, ms),
        ring::PerSecond(s.uiBinds - g_statsBefore.uiBinds, ms), ring::PerSecond(s.uiBindsDs - g_statsBefore.uiBindsDs, ms),
        ring::PerSecond(s.redirects - g_statsBefore.redirects, ms), ring::PerSecond(s.copies - g_statsBefore.copies, ms),
        ring::PerSecond(s.skipped - g_statsBefore.skipped, ms), learned,
        g_splitting.load() ? "splitting (the eyes get no UI)" : (g_config.mode == ui::Mode::On ? "waiting for the headset's session" : "watching only"));
    g_statsBefore = s;
    g_statsAtMs = now;
}

}  // namespace

void Configure(const std::wstring& exeDir) {
    const std::wstring path = exeDir + ui::kVrUiFile;
    g_configPath = path;
    const bool there = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    std::string text;
    if (there) {
        if (FILE* f = _wfopen(path.c_str(), L"rb")) {
            char buf[512];
            const size_t n = fread(buf, 1, sizeof(buf), f);
            text.assign(buf, n);
            fclose(f);
        }
    }
    g_config = ui::ParseConfig(text, there);
    g_enabled.store(g_config.mode != ui::Mode::Off, std::memory_order_release);
    if (!there) return;
    Log("ui: %ls is next to the game: the VR UI is %s (alpha read as %s%s%s)", ui::kVrUiFile,
        ui::ModeName(g_config.mode), g_config.alpha == ui::AlphaMode::Transmittance ? "transmittance" : "coverage",
        g_config.widthDeg > 0.0f ? ", a size asked" : "", g_config.distanceM > 0.0f ? ", a distance asked" : "");
}

const ui::Config& Settings() { return g_config; }
const std::wstring& ConfigPath() { return g_configPath; }
bool Enabled() { return g_enabled.load(std::memory_order_acquire); }
void SetWanted(bool on) {
    if (on) g_wantedAtMs.store(GetTickCount64(), std::memory_order_relaxed);
    g_wanted.store(on, std::memory_order_release);
}

void OnCreateRtv(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!Enabled() || !h.ptr) return;
    View v;
    if (resource) {
        const D3D12_RESOURCE_DESC rd = resource->GetDesc();
        UINT mip = 0;
        if (desc && desc->ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2D) mip = desc->Texture2D.MipSlice;
        if (desc && desc->ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2DARRAY) mip = desc->Texture2DArray.MipSlice;
        v.resource = resource;
        v.resourceFormat = static_cast<int>(rd.Format);
        v.viewFormat = desc && desc->Format != DXGI_FORMAT_UNKNOWN ? static_cast<int>(desc->Format) : v.resourceFormat;
        const uint64_t w = rd.Width >> mip;
        v.width = static_cast<uint32_t>(w ? w : 1);
        v.height = (rd.Height >> mip) ? (rd.Height >> mip) : 1;
        // Only plain 2D single-sample targets can be the UI's.
        if (rd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || rd.SampleDesc.Count != 1 || mip != 0) v.resource = nullptr;
    }
    AcquireSRWLockExclusive(&g_viewLock);
    if (v.resource) Views()[h.ptr] = v;
    else Views().erase(h.ptr);
    ReleaseSRWLockExclusive(&g_viewLock);
}

void OnClearRtv(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT rects) {
    if (!Enabled() || !color) return;
    View v;
    if (!FindView(h.ptr, &v)) return;
    nsprobe::Target t;
    t.known = true;
    t.format = v.viewFormat;
    t.width = v.width;
    t.height = v.height;
    t.id = reinterpret_cast<uint64_t>(v.resource);
    if (!ui::IsUiClear(t, color, rects, g_outW.load(std::memory_order_relaxed), g_outH.load(std::memory_order_relaxed)))
        return;
    const bool wantShadow = g_config.mode == ui::Mode::On;
    auto fits = [&v](const Shadow& s) { return s.ours && s.width == v.width && s.height == v.height; };
    int index = -1;
    D3D12_CPU_DESCRIPTOR_HANDLE ours{};
    bool settled = false;  // learned, and its texture as it should be
    AcquireSRWLockShared(&g_targetLock);
    const bool ourOwn = IsOurs(v.resource);
    if (!ourOwn) {
        index = ShadowIndex(v.resource);
        if (index >= 0) {
            const Shadow& sh = g_shadows[index];
            settled = wantShadow ? fits(sh) : !sh.ours;
            if (fits(sh)) ours = sh.rtv;
        }
    }
    ReleaseSRWLockShared(&g_targetLock);
    if (ourOwn) return;  // our own clear, passing through the hook
    g_uiClears.fetch_add(1, std::memory_order_relaxed);
    if (!settled) {
        AcquireSRWLockExclusive(&g_targetLock);
        index = ShadowIndex(v.resource);
        if (index < 0) {
            const int slot = g_targets.count < ui::UiTargets::kMost ? g_targets.count : g_targets.next;
            if (g_shadows[slot].ours) g_graveyard->push_back(g_shadows[slot].ours);  // a game list may still bind it
            g_shadows[slot] = Shadow{};
            g_targets.Learn(reinterpret_cast<uint64_t>(v.resource));
            index = ShadowIndex(v.resource);
            Log("ui: the UI target is resource %p: format %d (view %d) %ux%u, cleared to 0,0,0,1 (%d learned)",
                static_cast<void*>(v.resource), v.resourceFormat, v.viewFormat, v.width, v.height, g_targets.count);
        } else if (g_shadows[index].ours && !fits(g_shadows[index])) {
            g_graveyard->push_back(g_shadows[index].ours);  // the game's target changed size
            g_shadows[index] = Shadow{};
        }
        if (index >= 0 && wantShadow && !g_shadows[index].ours && MakeShadow(g_shadows[index], v)) {
            Log("ui: our UI texture %p (%ux%u) stands in for it while the split runs",
                static_cast<void*>(g_shadows[index].ours.Get()), v.width, v.height);
        }
        if (index >= 0 && fits(g_shadows[index])) ours = g_shadows[index].rtv;
        ReleaseSRWLockExclusive(&g_targetLock);
    }
    if (index < 0 || !ours.ptr) return;
    g_lastCleared.store(index, std::memory_order_release);
    if (g_splitting.load(std::memory_order_acquire) && list) {
        // Ours gets the same clear (through the list: a native-stereo mirror records it too).
        list->ClearRenderTargetView(ours, color, 0, nullptr);
    }
}

bool RedirectTargets(UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* handles, const D3D12_CPU_DESCRIPTOR_HANDLE* dsv,
                     D3D12_CPU_DESCRIPTOR_HANDLE* out) {
    if (!Enabled() || n != 1 || !handles || !handles[0].ptr) return false;
    View v;
    if (!FindView(handles[0].ptr, &v)) return false;
    bool redirect = false;
    AcquireSRWLockShared(&g_targetLock);
    if (ui::RedirectBind(n, reinterpret_cast<uint64_t>(v.resource), g_targets)) {
        g_uiBinds.fetch_add(1, std::memory_order_relaxed);
        if (dsv) g_uiBindsDs.fetch_add(1, std::memory_order_relaxed);
        const int i = ShadowIndex(v.resource);
        if (i >= 0 && g_shadows[i].ours && g_splitting.load(std::memory_order_acquire) && out) {
            *out = g_shadows[i].rtv;
            redirect = true;
        }
    }
    ReleaseSRWLockShared(&g_targetLock);
    if (redirect) g_redirects.fetch_add(1, std::memory_order_relaxed);
    return redirect;
}

bool IsUiResource(const void* resource) {
    AcquireSRWLockShared(&g_targetLock);
    const bool has = g_targets.Has(reinterpret_cast<uint64_t>(resource));
    ReleaseSRWLockShared(&g_targetLock);
    return has;
}

void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) {
    if (!Enabled()) return;
    g_presents.fetch_add(1, std::memory_order_relaxed);
    if (backbuffer) {
        const D3D12_RESOURCE_DESC d = backbuffer->GetDesc();
        const uint32_t w = g_outW.exchange(static_cast<uint32_t>(d.Width));
        const uint32_t h = g_outH.exchange(d.Height);
        if (w != d.Width || h != d.Height) {
            Log("ui: the game's output is %llux%u: the UI target is looked for at that size",
                static_cast<unsigned long long>(d.Width), d.Height);
        }
    }
    // The split starts and stops between frames.
    const bool split = g_config.mode == ui::Mode::On && g_wanted.load(std::memory_order_acquire) &&
                       GetTickCount64() - g_wantedAtMs.load(std::memory_order_relaxed) < kWantedLapseMs;
    if (g_splitting.exchange(split) != split) {
        Log("ui: the split is %s", split ? "ON: the UI is drawn into our texture, the eyes get the scene alone"
                                         : "off: the game's UI is in its own image again");
    }
    if (split && queue) {
        const int i = g_lastCleared.load(std::memory_order_acquire);
        Shadow copy;
        AcquireSRWLockShared(&g_targetLock);
        if (i >= 0 && i < g_targets.count) copy = g_shadows[i];
        ReleaseSRWLockShared(&g_targetLock);
        if (copy.ours) Submit(copy, queue);
    }
    LogRates();
}

bool Drain(unsigned ms) {
    Ring& r = R();
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    {
        std::lock_guard lock(r.mutex);
        fence = r.fence;
        value = r.lastValue;
    }
    // The UI target is learned again at the new size (the old textures go to the graveyard when replaced).
    g_outW.store(0);
    g_outH.store(0);
    if (!fence || fence->GetCompletedValue() >= value) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence->GetCompletedValue() >= value;
}

bool TakeNewest(uint64_t shown, Image* out) {
    Ring& r = R();
    std::lock_guard lock(r.mutex);
    if (!r.fence || !out) return false;
    const int pick = ring::PickShow(r.slots, ring::kSlots, r.fence->GetCompletedValue(), shown);
    if (pick < 0) return false;
    r.slots[pick].reading = true;
    *out = r.gpu[pick].image;
    return true;
}

void DoneReading(int slot, uint64_t xrFenceValue) {
    if (slot < 0 || slot >= ring::kSlots) return;
    Ring& r = R();
    std::lock_guard lock(r.mutex);
    r.slots[slot].reading = false;
    if (xrFenceValue > r.slots[slot].readFence) r.slots[slot].readFence = xrFenceValue;
}

void SetReadFence(ID3D12Fence* fence) {
    Ring& r = R();
    std::lock_guard lock(r.mutex);
    r.readFence = fence;
    for (ring::Slot& slot : r.slots) slot.readFence = 0;
}

Stats GetStats() {
    Stats s;
    s.uiClears = g_uiClears.load(std::memory_order_relaxed);
    s.redirects = g_redirects.load(std::memory_order_relaxed);
    s.uiBinds = g_uiBinds.load(std::memory_order_relaxed);
    s.uiBindsDs = g_uiBindsDs.load(std::memory_order_relaxed);
    s.copies = g_copies.load(std::memory_order_relaxed);
    s.skipped = g_skipped.load(std::memory_order_relaxed);
    s.presents = g_presents.load(std::memory_order_relaxed);
    return s;
}

}  // namespace rv::uisplit
