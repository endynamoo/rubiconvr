// The VR UI's split (ui/UiSplit.h, docs/VR-UI.md 2). The copy into the ring follows render/FrameCopy.cpp
// (itself adapted from Genkō: Fallen Tsushima, endynamoo/tsushimavr, MIT, same author, src/render/
// FrameCapture.cpp at 088f0ed6b); the redirect is the one Genkō's docs/VR-UI-WINDOW.md 2.3 proposes ("the UI pass
// drawn into a transparent target of the mod's own"), simpler here because the game already has a UI target.
#include "ui/UiSplit.h"
#include "common/Switches.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "bridge/AimObjects.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/RealDevice.h"
#include "render/FrameRing.h"
#include "ui/SceneWatch.h"
#include "ui/UiJudge.h"
#include "ui/UiLook.h"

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
std::atomic<bool> g_splitting{false};  // on, wanted, and the UI target known: decided at each Present
std::atomic<bool> g_tripped{false};    // the safety net switched the split off (until the game is started again)
std::atomic<bool> g_dumpWanted{false};
SRWLOCK g_dumpLock = SRWLOCK_INIT;
ui::ReticleConfig g_dumpReticle;  // the file's words when `dump` was asked for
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

std::atomic<UINT> g_rtvStep{0};  // the device's RTV descriptor size (0: no RTV seen yet)
constexpr UINT kMaxTargets = 8;  // D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT

// The resources `n` RTVs name, as ids (0: not known).
void ResourcesOf(UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* handles, bool range, uint64_t* ids) {
    const UINT step = g_rtvStep.load(std::memory_order_relaxed);
    AcquireSRWLockShared(&g_viewLock);
    const auto& m = Views();
    for (UINT i = 0; i < n; ++i) {
        const uint64_t h = range ? handles[0].ptr + static_cast<uint64_t>(i) * step : handles[i].ptr;
        const auto it = m.find(h);
        ids[i] = it != m.end() ? reinterpret_cast<uint64_t>(it->second.resource) : 0;
    }
    ReleaseSRWLockShared(&g_viewLock);
}

// ---- The UI target and our texture ----------------------------------------------------------------------

ui::UiJudge g_judge;  // which target is the game's UI target (evidence; docs/VR-UI.md 2b)

// Our texture. One: the UI target is one, and when the game makes it again at the same size ours serves on.
struct Shadow {
    ComPtr<ID3D12Resource> ours;  // always in RENDER_TARGET between our copies
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    int viewFormat = 0;
    uint32_t width = 0, height = 0;
};

SRWLOCK g_targetLock = SRWLOCK_INIT;
Shadow g_shadow;
std::vector<ComPtr<ID3D12Resource>>* g_graveyard = new std::vector<ComPtr<ID3D12Resource>>;  // never freed
ComPtr<ID3D12DescriptorHeap> g_rtvHeap;  // ours: one RTV a shadow (8, reused round)
UINT g_rtvInc = 0;
UINT g_nextRtv = 0;
// For the binds, without the lock: our RTV, and the UI target our texture fits (0: none yet).
std::atomic<uint64_t> g_oursRtv{0};
std::atomic<uint64_t> g_oursFor{0};
std::atomic<uint64_t> g_oursClearedAt{0};  // the Present count at our texture's last clear (this frame's UI)
constexpr uint64_t kUiAgeFrames = 10;      // no clear for this many Presents: nothing new in it to copy

std::atomic<uint64_t> g_sceneBinds{0};  // binds of three targets or more with a depth: the game draws its scene

// What the draws of the list this thread records go to: a candidate of g_judge (-1: none).
struct Drawing {
    const void* list = nullptr;
    int slot = -1;
    bool ui = false;  // the learned UI target
};
thread_local Drawing t_drawing;

std::atomic<uint64_t> g_uiClears{0}, g_redirects{0}, g_uiBinds{0}, g_copies{0}, g_skipped{0}, g_presents{0};

void LogFailure(const char* what, HRESULT hr) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8) Log("ui: %s failed (0x%08X)", what, static_cast<unsigned>(hr));
}

// Our texture for the UI target: the same size and format, a render target, in RENDER_TARGET. Under the exclusive
// lock.
bool MakeShadow(Shadow& s, const View& v) {
    ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(v.resource, &device))) return false;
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
    s.viewFormat = v.viewFormat;
    s.width = v.width;
    s.height = v.height;
    return true;
}

// Our texture, fit for the learned UI target `v` (being cleared now, so it is alive). Its RTV; ptr 0: none.
D3D12_CPU_DESCRIPTOR_HANDLE EnsureShadow(const View& v) {
    const uint64_t id = reinterpret_cast<uint64_t>(v.resource);
    if (g_oursFor.load(std::memory_order_acquire) == id)
        return {static_cast<SIZE_T>(g_oursRtv.load(std::memory_order_acquire))};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    AcquireSRWLockExclusive(&g_targetLock);
    const bool fits = g_shadow.ours && g_shadow.width == v.width && g_shadow.height == v.height &&
                      g_shadow.viewFormat == v.viewFormat;
    if (!fits) {
        g_oursFor.store(0, std::memory_order_release);
        if (g_shadow.ours) g_graveyard->push_back(g_shadow.ours);  // a game list may still bind it
        g_shadow = Shadow{};
        if (MakeShadow(g_shadow, v)) {
            Log("ui: our UI texture %p (%ux%u) stands in for it while the split runs",
                static_cast<void*>(g_shadow.ours.Get()), v.width, v.height);
        }
    }
    if (g_shadow.ours) {
        rtv = g_shadow.rtv;
        g_oursRtv.store(rtv.ptr, std::memory_order_release);
        g_oursFor.store(id, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_targetLock);
    return rtv;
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
void Submit(const Shadow& sh, ID3D12CommandQueue* queue, const Image& facts) {
    ComPtr<ID3D12Device> device;
    if (!sh.ours || FAILED(realdevice::Of(sh.ours, &device))) return;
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
    g.image = facts;
    g.image.slot = pick;
    g.image.texture = g.texture.Get();
    g.image.width = static_cast<uint32_t>(source.Width);
    g.image.height = source.Height;
    g.image.format = sh.viewFormat;
    g.image.sequence = slot.written;
    g_copies.fetch_add(1, std::memory_order_relaxed);
}

// ---- What the reticle's own layer needs to know of an image (ui/ReticleSplit.h) ---------------------------

// Where the locked enemy is in this image: the game's reticle sits on it. PlayerIns +0x5F0 is the target's point while there
// is one (body/LockOn.h). A lock lost a moment ago still counts: the game's reticle is on its way back.
ui::LockMark MarkNow(const Camera* camera) {
    static ui::LockMark last;
    static uint64_t lastMs = 0;
    const uint64_t now = GetTickCount64();
    if (camera && camera->world && bridge::Started()) {
        const bridge::Player player = bridge::Player::Find(bridge::Mem(), bridge::Table());
        uint64_t target = 0;
        bool side = false;
        float at[3];
        ui::LockMark mark;
        if (player.Address() && (bridge::LockTarget(bridge::Mem(), player.Address(), 0, &target, &side) ||
                                 bridge::LockTarget(bridge::Mem(), player.Address(), 1, &target, &side)) &&
            player.Position(at) && ui::ProjectMark(camera->world, camera->view, at, &mark)) {
            last = mark;
            lastMs = now;
        }
    }
    return last.on && now - lastMs < 150 ? last : ui::LockMark{};
}

uint64_t g_imageSceneBinds = 0;  // the Present thread's
Image g_frameImage;              // ... and this Present's own image (FrameImage); texture null: none

Image FactsNow(const Camera* camera) {
    Image i;
    const uint64_t scene = g_sceneBinds.load(std::memory_order_relaxed);
    i.scene = scene != g_imageSceneBinds;
    g_imageSceneBinds = scene;
    if (camera) i.view = camera->view;
    i.lock = MarkNow(camera);
    return i;
}

// ---- The safety net and the dump ------------------------------------------------------------------------

constexpr uint64_t kLookEvery = 8;  // Presents between two looks at the back buffer (15 a second at 120)
ui::SceneWatch g_watch;             // the Present thread's
uint64_t g_lookSceneBinds = 0;

void Watch(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, bool split, const float* camera) {
    ui::Look seen;
    while (uilook::TakeSample(&seen)) {
        if (!g_watch.Feed(seen) || g_tripped.exchange(true)) continue;
        Log("ui: *** THE SPLIT IS OFF FOR THIS SESSION: the game's scene stopped reaching the back buffer. ***");
        Log("ui: the same picture for %.1f s (%d looks) while the game drew its scene and the camera turned %.1f deg and "
            "moved %.2f: a scene target must have been taken for the UI's (%016llx). The game's image is left alone from "
            "now on; the HUD stays in it. Send this log.",
            static_cast<double>(g_watch.SameMs()) / 1000.0, g_watch.Looks(), static_cast<double>(g_watch.TurnDeg()),
            static_cast<double>(g_watch.Moved()), static_cast<unsigned long long>(g_judge.Ui()));
    }
    if (!split || !backbuffer || !queue || g_presents.load(std::memory_order_relaxed) % kLookEvery) return;
    ui::Look now;
    now.ms = GetTickCount64();
    now.split = true;
    const uint64_t scene = g_sceneBinds.load(std::memory_order_relaxed);
    now.scene = scene != g_lookSceneBinds;
    g_lookSceneBinds = scene;
    now.camera = camera != nullptr;
    for (int i = 0; camera && i < 3; ++i) {
        now.forward[i] = camera[8 + i];
        now.pos[i] = camera[12 + i];
    }
    uilook::Sample(backbuffer, queue, now);
}

void DumpNow(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, bool split, const ui::LockMark& lock) {
    ComPtr<ID3D12Resource> ours;
    AcquireSRWLockShared(&g_dumpLock);
    const ui::ReticleConfig reticle = g_dumpReticle;
    ReleaseSRWLockShared(&g_dumpLock);
    if (split) {
        AcquireSRWLockShared(&g_targetLock);
        ours = g_shadow.ours;
        ReleaseSRWLockShared(&g_targetLock);
    }
    if (!ours) Log("ui: dump: the split is not running, so there is no HUD texture: the back buffer only");
    ui::Mask mask;
    if (ours) mask = ui::MakeMask(reticle, static_cast<uint32_t>(ours->GetDesc().Width), ours->GetDesc().Height, lock);
    uilook::Dump(backbuffer, ours.Get(), reticle.head ? &mask : nullptr, queue, g_configPath.substr(0, g_configPath.find_last_of(L"\\/") + 1));
}

std::string ReadConfigFile() {
    std::string text;
    switches::Read(g_configPath, &text);
    return text;
}

// `dump`, live: each save of the file that has the word asks for one (the layout's words are the XR thread's, xr/
// XrUi.cpp; the split's own need a restart).
DWORD WINAPI FileThread(void*) {
    const exiting::ThreadScope scope("ui file");
    WIN32_FILE_ATTRIBUTE_DATA d{};
    FILETIME last{};
    if (switches::Attributes(g_configPath, &d)) last = d.ftLastWriteTime;
    while (!exiting::Leaving()) {
        Sleep(500);
        if (!switches::Attributes(g_configPath, &d)) continue;
        if (CompareFileTime(&d.ftLastWriteTime, &last) == 0) continue;
        last = d.ftLastWriteTime;
        const ui::Config c = ui::ParseConfig(ReadConfigFile(), true);
        if (!c.dump) continue;
        AcquireSRWLockExclusive(&g_dumpLock);
        g_dumpReticle = c.reticle;
        ReleaseSRWLockExclusive(&g_dumpLock);
        Log("ui: `dump` in %ls: the next frame's HUD texture and back buffer go to PNG files next to the game", ui::kVrUiFile);
        g_dumpWanted.store(true, std::memory_order_release);
    }
    return 0;
}

// ---- The log ----------------------------------------------------------------------------------------

uint64_t g_statsAtMs = 0;
Stats g_statsBefore;

void LogEvents() {
    ui::UiJudge::Event e;
    while (g_judge.Take(&e)) {
        const auto id = static_cast<unsigned long long>(e.id);
        switch (e.kind) {
            case ui::UiJudge::Event::kLearned:
                Log("ui: the UI target is resource %016llx: %ux%u, cleared once a frame, drawn into with a depth-stencil, "
                    "and nothing the scene's targets do, for %d frames",
                    id, g_outW.load(), g_outH.load(), ui::UiJudge::kLearnFrames);
                break;
            case ui::UiJudge::Event::kLost:
                Log("ui: resource %016llx is NOT taken for the UI target any more: %s; the HUD stays in the game's image "
                    "until one is found", id, ui::FaultText(e.why).c_str());
                break;
            case ui::UiJudge::Event::kRefused:
                Log("ui: resource %016llx (cleared as the UI target is) is the scene's: %s", id, ui::FaultText(e.why).c_str());
                break;
            case ui::UiJudge::Event::kTwo:
                Log("ui: two targets look like the UI's: neither is taken");
                break;
        }
    }
}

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
    const char* state = g_config.mode != ui::Mode::On ? "watching only"
                        : g_tripped.load()            ? "OFF for the session (the scene had stopped)"
                        : g_splitting.load()          ? "splitting (the eyes get no UI)"
                        : g_judge.Ui()                ? "waiting for the headset's session"
                                                      : "no UI target known";
    Log("ui: per second: %.1f presents, %.1f clears of the UI target, %.1f binds of it, %.1f redirected to ours, %.1f UI "
        "images copied, %.1f skipped; %s",
        ring::PerSecond(s.presents - g_statsBefore.presents, ms), ring::PerSecond(s.uiClears - g_statsBefore.uiClears, ms),
        ring::PerSecond(s.uiBinds - g_statsBefore.uiBinds, ms), ring::PerSecond(s.redirects - g_statsBefore.redirects, ms),
        ring::PerSecond(s.copies - g_statsBefore.copies, ms), ring::PerSecond(s.skipped - g_statsBefore.skipped, ms), state);
    g_statsBefore = s;
    g_statsAtMs = now;
    // Every target that gets the UI's clear, and what it did in a frame: the evidence itself.
    ui::UiJudge::Count counts[ui::UiJudge::kMost];
    uint64_t frames = 0;
    const int n = g_judge.Counts(counts, ui::UiJudge::kMost, &frames);
    if (!frames) return;
    const double f = static_cast<double>(frames);
    for (int i = 0; i < n; ++i) {
        const ui::UiJudge::Count& c = counts[i];
        if (!c.clears && !c.binds && !c.many) continue;  // not used now
        const std::string why = c.ui ? std::string() : c.against ? ui::FaultText(c.against) : std::string("not yet sure");
        Log("ui: target %016llx %s%s%s: a frame: %.2f clears, %.1f binds (%.2f with no depth, %.2f with other targets), "
            "%.1f draws; %u recording thread(s); clean for %d of %d frames",
            static_cast<unsigned long long>(c.id), c.ui ? "IS THE UI" : "is not taken (", why.c_str(), c.ui ? "" : ")",
            static_cast<double>(c.clears) / f, static_cast<double>(c.binds + c.many) / f, static_cast<double>(c.noDepth) / f,
            static_cast<double>(c.many) / f, static_cast<double>(c.draws) / f, c.threads, c.clean, c.need);
    }
}

}  // namespace

void Configure(const std::wstring& exeDir) {
    const std::wstring path = exeDir + ui::kVrUiFile;
    g_configPath = path;
    const bool there = switches::There(path);
    g_config = ui::ParseConfig(there ? ReadConfigFile() : std::string(), there);
    g_enabled.store(g_config.mode != ui::Mode::Off, std::memory_order_release);
    if (!there) return;
    Log("ui: %ls is next to the game: the VR UI is %s (alpha read as %s%s%s)", ui::kVrUiFile,
        ui::ModeName(g_config.mode), g_config.alpha == ui::AlphaMode::Transmittance ? "transmittance" : "coverage",
        g_config.widthDeg > 0.0f ? ", a size asked" : "", g_config.distanceM > 0.0f ? ", a distance asked" : "");
    if (!Enabled()) return;
    if (HANDLE t = CreateThread(nullptr, 0, FileThread, nullptr, 0, nullptr)) CloseHandle(t);
}

const ui::Config& Settings() { return g_config; }
const std::wstring& ConfigPath() { return g_configPath; }
bool Enabled() { return g_enabled.load(std::memory_order_acquire); }
void SetWanted(bool on) {
    if (on) g_wantedAtMs.store(GetTickCount64(), std::memory_order_relaxed);
    g_wanted.store(on, std::memory_order_release);
}
bool Splitting() {
    const uint64_t id = g_judge.Ui();
    return id && g_splitting.load(std::memory_order_acquire) && g_oursFor.load(std::memory_order_acquire) == id;
}

void OnCreateRtv(ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!Enabled() || !h.ptr) return;
    View v;
    if (resource) {
        if (!g_rtvStep.load(std::memory_order_relaxed)) {
            ComPtr<ID3D12Device> device;
            if (SUCCEEDED(realdevice::Of(resource, &device)))
                g_rtvStep.store(device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV));
        }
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

void OnCopyRtvs(UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src, UINT increment) {
    if (!Enabled() || !increment) return;
    AcquireSRWLockExclusive(&g_viewLock);
    auto& m = Views();
    for (UINT i = 0; i < n; ++i) {
        const uint64_t at = static_cast<uint64_t>(i) * increment;
        const auto it = m.find(src.ptr + at);
        if (it != m.end()) {
            const View v = it->second;
            m[dst.ptr + at] = v;
        } else {
            m.erase(dst.ptr + at);
        }
    }
    ReleaseSRWLockExclusive(&g_viewLock);
}

void OnClearRtv(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT color[4], UINT rects) {
    if (!Enabled() || !color || rects || !h.ptr) return;
    if (h.ptr == g_oursRtv.load(std::memory_order_acquire)) return;  // our own clear, passing through the hook
    View v;
    if (!FindView(h.ptr, &v)) return;
    nsprobe::Target t;
    t.known = true;
    t.format = v.viewFormat;
    t.width = v.width;
    t.height = v.height;
    t.id = reinterpret_cast<uint64_t>(v.resource);
    const bool uiClear =
        ui::IsUiClear(t, color, rects, g_outW.load(std::memory_order_relaxed), g_outH.load(std::memory_order_relaxed));
    if (!g_judge.Clear(t.id, uiClear)) return;  // not the learned UI target
    g_uiClears.fetch_add(1, std::memory_order_relaxed);
    if (g_config.mode != ui::Mode::On || g_tripped.load(std::memory_order_relaxed)) return;
    const D3D12_CPU_DESCRIPTOR_HANDLE ours = EnsureShadow(v);
    if (!ours.ptr || !list || !g_splitting.load(std::memory_order_acquire)) return;
    // Ours gets the same clear (through the list: a native-stereo mirror records it too).
    g_oursClearedAt.store(g_presents.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    list->ClearRenderTargetView(ours, color, 0, nullptr);
}

bool RedirectTargets(const void* list, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* handles, bool range,
                     const D3D12_CPU_DESCRIPTOR_HANDLE* dsv, D3D12_CPU_DESCRIPTOR_HANDLE* out) {
    if (!Enabled()) return false;
    t_drawing = Drawing{list, -1, false};
    if (!n || n > kMaxTargets || !handles || !handles[0].ptr) return false;
    const bool depth = dsv && dsv->ptr;
    if (n >= 3 && depth) g_sceneBinds.fetch_add(1, std::memory_order_relaxed);
    uint64_t ids[kMaxTargets] = {};
    ResourcesOf(n, handles, range, ids);
    // The evidence and the answer: never true for several targets or without a depth-stencil (ui/UiJudge.h).
    if (!g_judge.Bind(ids, n, depth, GetCurrentThreadId(), &t_drawing.slot)) return false;
    t_drawing.ui = true;
    g_uiBinds.fetch_add(1, std::memory_order_relaxed);
    if (!out || !g_splitting.load(std::memory_order_acquire) || g_oursFor.load(std::memory_order_acquire) != ids[0]) return false;
    out->ptr = static_cast<SIZE_T>(g_oursRtv.load(std::memory_order_acquire));
    g_redirects.fetch_add(1, std::memory_order_relaxed);
    return out->ptr != 0;
}

void OnDraw(const void* list) {
    if (t_drawing.slot >= 0 && t_drawing.list == list) g_judge.Draw(t_drawing.slot);
}

bool DrawsUi(const void* list) { return t_drawing.ui && t_drawing.list == list; }

ID3D12Resource* OurTexture() {
    if (!Splitting()) return nullptr;
    AcquireSRWLockShared(&g_targetLock);
    ComPtr<ID3D12Resource> ours = g_shadow.ours;
    ReleaseSRWLockShared(&g_targetLock);
    return ours.Detach();
}

void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const Camera* camera) {
    if (!Enabled()) return;
    const uint64_t present = g_presents.fetch_add(1, std::memory_order_relaxed) + 1;
    if (backbuffer) {
        const D3D12_RESOURCE_DESC d = backbuffer->GetDesc();
        const uint32_t w = g_outW.exchange(static_cast<uint32_t>(d.Width));
        const uint32_t h = g_outH.exchange(d.Height);
        if (w != d.Width || h != d.Height) {
            g_judge.Reset();
            Log("ui: the game's output is %llux%u: the UI target is looked for at that size",
                static_cast<unsigned long long>(d.Width), d.Height);
        }
    }
    g_judge.EndFrame();
    LogEvents();
    // The split starts and stops between frames.
    const bool split = g_config.mode == ui::Mode::On && !g_tripped.load(std::memory_order_acquire) && g_judge.Ui() &&
                       g_wanted.load(std::memory_order_acquire) &&
                       GetTickCount64() - g_wantedAtMs.load(std::memory_order_relaxed) < kWantedLapseMs;
    if (g_splitting.exchange(split) != split) {
        Log("ui: the split is %s", split ? "ON: the UI is drawn into our texture, the eyes get the scene alone"
                                         : "off: the game's UI is in its own image again");
    }
    const Image facts = split ? FactsNow(camera) : Image{};
    g_frameImage = {};
    if (split && queue && present - g_oursClearedAt.load(std::memory_order_acquire) + 1 <= kUiAgeFrames) {
        Shadow copy;
        AcquireSRWLockShared(&g_targetLock);
        copy = g_shadow;
        ReleaseSRWLockShared(&g_targetLock);
        if (copy.ours) {
            Submit(copy, queue, facts);
            g_frameImage = facts;
            g_frameImage.texture = copy.ours.Get();  // never freed (the graveyard)
            g_frameImage.width = copy.width;
            g_frameImage.height = copy.height;
            g_frameImage.format = copy.viewFormat;
        }
    }
    if (backbuffer && queue && g_dumpWanted.exchange(false, std::memory_order_acq_rel))
        DumpNow(backbuffer, queue, split, facts.lock);
    Watch(backbuffer, queue, split, camera ? camera->world : nullptr);
    LogRates();
}

bool FrameImage(Image* out) {
    *out = g_frameImage;
    return out->texture != nullptr;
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
    // The UI target is learned again at the new size (the old texture goes to the graveyard when replaced).
    g_outW.store(0);
    g_outH.store(0);
    const bool looks = uilook::Drain(ms);
    if (!fence || fence->GetCompletedValue() >= value) return looks;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return looks && fence->GetCompletedValue() >= value;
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
    s.copies = g_copies.load(std::memory_order_relaxed);
    s.skipped = g_skipped.load(std::memory_order_relaxed);
    s.presents = g_presents.load(std::memory_order_relaxed);
    return s;
}

}  // namespace rv::uisplit
