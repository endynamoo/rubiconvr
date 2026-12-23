// M2 step P3: the game's images as the eye source (xr/GameEyeSource.h). The copy at Present (Submit,
// UseQueue, PrepareSlot) follows render/FrameCopy.cpp (M1, itself adapted from Genkō: Fallen Tsushima,
// endynamoo/tsushimavr, MIT, same author, src/render/FrameCapture.cpp), here with one ring per eye and
// each image's tag (xr/AerTag.h).
#include "xr/GameEyeSource.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include "common/Log.h"
#include "director/DirectorLive.h"
#include "nstereo/CamGuard.h"
#include "pace/PaceMath.h"
#include "render/FramePace.h"
#include "render/FrameRing.h"
#include "xr/EyeFrustum.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"

namespace rv::stereo::gameeyes {
namespace {

using Microsoft::WRL::ComPtr;
namespace ring = rv::framering;

// `buffer` (pace/PaceMath.h) keeps one finished pair waiting: with the one being read, the newest finished and two in
// flight, a sixth slot is always free, so a waiting pair is never written over. Without it ring::kSlots are used.
constexpr int kEyeSlots = 6;

struct SlotGpu {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D12Resource> depth;  // R32_TYPELESS, the texture's size; only while it is wanted
    bool haveDepth = false;        // ... and holds this image's
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    uint32_t width = 0, height = 0;
    int64_t format = 0;
    aer::Tag tag;          // the eye and the view it was drawn with
    int64_t captureQpc = 0;
};

struct State {
    std::mutex mutex;  // held only to pick and publish slots, never while recording
    ring::Slot slots[2][kEyeSlots];
    SlotGpu gpu[2][kEyeSlots];
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    uint64_t lastValue = 0;
    ComPtr<ID3D12Fence> readFence;  // the XR queue's
    aer::Labels labels;                    // pairs drawn from another camera of ours than counted (the camera guard)
    nstereo::guard::WithheldSet withheld;  // game frames drawn with the game's camera (the camera guard)
};

// Deliberately leaked: D3D objects must not be released from DllMain.
State& S() {
    static State* s = new State;
    return *s;
}

std::atomic<bool> g_wanted{false};
std::atomic<bool> g_sameFrame{false};  // native stereo: pairs of one game frame only

// The Present side's counts (read and differenced once a second by the XR thread).
std::atomic<uint64_t> g_presents{0}, g_images[2]{}, g_dropped[aer::kTagStatusCount]{}, g_noSlot{0}, g_repeats{0};
int g_lastEye = aer::kNoEye;  // the Present thread's own

double g_qpcPerMs = 0;
int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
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

void LogFailure(const char* what, HRESULT hr) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 5) Log("xr eyes: %s failed (0x%08X); that image is skipped", what, static_cast<unsigned>(hr));
}

bool UseQueue(State& s, ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (s.queue.Get() == queue) return true;
    if (s.fence && s.fence->GetCompletedValue() < s.lastValue) return false;
    if (!s.fence) {
        const HRESULT hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence));
        if (FAILED(hr)) {
            LogFailure("the eye copy fence's creation", hr);
            return false;
        }
    }
    s.queue = queue;
    Log("xr eyes: the game's images are copied for each eye on its present queue %p", static_cast<void*>(queue));
    return true;
}

bool PrepareSlot(SlotGpu& g, ID3D12Device* device, const D3D12_RESOURCE_DESC& source, int eye, int index) {
    HRESULT hr = S_OK;
    if (!g.allocator) {
        hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator));
        if (FAILED(hr)) return LogFailure("a command allocator's creation", hr), false;
    }
    if (!g.list) {
        hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr,
                                       IID_PPV_ARGS(&g.list));
        if (FAILED(hr)) return LogFailure("a command list's creation", hr), false;
        g.list->Close();
    }
    if (g.texture) {
        const D3D12_RESOURCE_DESC have = g.texture->GetDesc();
        if (have.Width == source.Width && have.Height == source.Height && have.Format == source.Format) return true;
        g.texture.Reset();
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
    hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                         IID_PPV_ARGS(&g.texture));
    if (FAILED(hr)) return LogFailure("an eye slot texture's creation", hr), false;
    Log("xr eyes: %s eye slot %d texture %llux%u format=%d", eye == aer::kLeft ? "left" : "right", index,
        static_cast<unsigned long long>(source.Width), source.Height, static_cast<int>(source.Format));
    return true;
}

// The scene's depth can be copied beside the image: the image's size, one sample, one slice, a format whose first plane is a
// 32-bit float (D32; D32 with stencil: only its depth plane is copied).
bool CopyableDepth(const D3D12_RESOURCE_DESC& d, const D3D12_RESOURCE_DESC& image) {
    const bool format = d.Format == DXGI_FORMAT_R32_TYPELESS || d.Format == DXGI_FORMAT_D32_FLOAT || d.Format == DXGI_FORMAT_R32G8X24_TYPELESS ||
                        d.Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    return format && d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.Width == image.Width && d.Height == image.Height &&
           d.DepthOrArraySize == 1 && d.SampleDesc.Count == 1 && !(d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
}

// The slot's own depth texture, made on first use. False: this image goes without.
bool PrepareDepth(SlotGpu& g, ID3D12Device* device, const D3D12_RESOURCE_DESC& depth, const D3D12_RESOURCE_DESC& image) {
    static std::atomic<int> refused{0};
    if (!CopyableDepth(depth, image)) {
        if (refused.fetch_add(1) == 0)
            Log("xr eyes: the scene's depth is not copied: %llux%u format=%d flags=0x%X beside an image of %llux%u", static_cast<unsigned long long>(depth.Width),
                depth.Height, static_cast<int>(depth.Format), static_cast<unsigned>(depth.Flags), static_cast<unsigned long long>(image.Width), image.Height);
        return false;
    }
    if (g.depth) {
        const D3D12_RESOURCE_DESC have = g.depth->GetDesc();
        if (have.Width == image.Width && have.Height == image.Height) return true;
        g.depth.Reset();
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = image.Width;
    desc.Height = image.Height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.SampleDesc = {1, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&g.depth));
    if (FAILED(hr)) return LogFailure("an eye slot's depth texture's creation", hr), false;
    return true;
}

// ---- The XR side ---------------------------------------------------------------------------------

class GameSource final : public EyeSource {
public:
    const char* Name() const override { return "the game (alternate-eye rendering)"; }
    uint32_t StaleAfterMs() const override { return 300; }

    void Request(const EyeFrameRequest&, const GpuContext&) override {
        // The game draws on its own clock; this is the XR thread's once-a-second line.
        const uint64_t now = GetTickCount64();
        if (!statsAt_) {
            statsAt_ = now;
            Snapshot(&before_);
            return;
        }
        if (now - statsAt_ < 1000) return;
        Counts c;
        Snapshot(&c);
        const double s = static_cast<double>(now - statsAt_) / 1000.0;
        auto d = [&](uint64_t a, uint64_t b) { return static_cast<double>(a - b) / s; };
        const uint64_t mixed = c.dropped[static_cast<int>(aer::TagStatus::Mixed)] -
                               before_.dropped[static_cast<int>(aer::TagStatus::Mixed)];
        const uint64_t kept = c.dropped[static_cast<int>(aer::TagStatus::GameKept)] -
                              before_.dropped[static_cast<int>(aer::TagStatus::GameKept)];
        Log("xr eyes: per second: %.1f presents; images left %.1f right %.1f; to no eye: %.1f no write, %.1f too early; "
            "MISMATCHES %llu (%llu two eyes in a frame, %llu the game's camera); %.1f same eye twice; %.1f no free slot; "
            "%.1f new pairs (skew max %llu); image age Present->headset %.1f ms avg, %.1f max",
            d(c.presents, before_.presents), d(c.images[0], before_.images[0]), d(c.images[1], before_.images[1]),
            d(c.dropped[static_cast<int>(aer::TagStatus::NoWrite)], before_.dropped[static_cast<int>(aer::TagStatus::NoWrite)]),
            d(c.dropped[static_cast<int>(aer::TagStatus::TooEarly)], before_.dropped[static_cast<int>(aer::TagStatus::TooEarly)]),
            static_cast<unsigned long long>(mixed + kept), static_cast<unsigned long long>(mixed),
            static_cast<unsigned long long>(kept), d(c.repeats, before_.repeats), d(c.noSlot, before_.noSlot),
            static_cast<double>(pace_.pairs) / s, static_cast<unsigned long long>(pace_.maxSkew), pace_.AgeAvgMs(),
            pace_.ageMaxMs);
        before_ = c;
        statsAt_ = now;
        pace_ = aer::PaceStats{};
    }

    bool NewestPair(uint64_t shownId, EyeImage out[2]) override {
        State& s = S();
        std::lock_guard lock(s.mutex);
        if (!s.fence) return false;
        const uint64_t done = s.fence->GetCompletedValue();
        int pick[2];
        for (int e = 0; e < 2; ++e) pick[e] = ring::PickShow(s.slots[e], kEyeSlots, done, 0);
        if (g_sameFrame.load(std::memory_order_acquire)) {
            // Native stereo: the newest game frame with both eyes finished; with `buffer` the next one in order, one
            // newer pair at most left waiting (pace/PaceMath.h PickPair).
            uint64_t ids[kEyeSlots] = {};  // of the pair whose left eye is in slot i (0: none)
            int rightOf[kEyeSlots] = {};
            for (int i = 0; i < kEyeSlots; ++i) {
                const ring::Slot& l = s.slots[0][i];
                if (l.recording || !l.written || l.written > done) continue;
                if (s.withheld.Has(s.gpu[0][i].tag.frame)) continue;  // the camera guard: never shown
                for (int j = 0; j < kEyeSlots; ++j) {
                    const ring::Slot& r = s.slots[1][j];
                    if (r.recording || !r.written || r.written > done) continue;
                    if (s.gpu[0][i].tag.frame != s.gpu[1][j].tag.frame) continue;
                    const uint64_t id = std::max(l.written, r.written);
                    if (id > ids[i]) {
                        ids[i] = id;
                        rightOf[i] = j;
                    }
                }
            }
            const bool buffer = pace::Buffering();
            const pace::PairChoice c = pace::PickPair(ids, kEyeSlots, shownId, buffer ? pace::kKeepWaiting : 0);
            if (c.at < 0) return false;  // nothing new: the last pair stays
            if (buffer) pace::NotePairs(c.waiting, c.passed);
            pick[0] = c.at;
            pick[1] = rightOf[c.at];
        }
        if (pick[0] < 0 || pick[1] < 0) return false;
        const aer::PairPick p = aer::NewestPair(s.slots[0][pick[0]].written, s.slots[1][pick[1]].written, shownId);
        if (!p.show) return false;
        if (p.skew > pace_.maxSkew) pace_.maxSkew = p.skew;
        ++pace_.pairs;
        const int64_t now = Qpc();
        for (int e = 0; e < 2; ++e) {
            ring::Slot& slot = s.slots[e][pick[e]];
            SlotGpu& g = s.gpu[e][pick[e]];
            if (const aer::Tag* drawnFrom = s.labels.Find(g.tag.frame)) aer::Relabel(&g.tag, *drawnFrom);
            slot.reading = true;
            out[e].frameId = p.id;
            out[e].gameFrame = g.tag.frame;
            out[e].view = g.tag.view;
            out[e].texture = g.texture.Get();
            out[e].width = g.width;
            out[e].height = g.height;
            out[e].format = g.format;
            out[e].slot = pick[e];
            out[e].headFrame = g.tag.headFrame;
            out[e].haveCamera = g.tag.native;
            out[e].depth = g.haveDepth ? g.depth.Get() : nullptr;
            out[e].haveBody = g.tag.native && g.tag.haveBody;
            for (int i = 0; i < 16; ++i) out[e].body[i] = out[e].haveBody ? g.tag.body[i] : 0.0f;
            for (int i = 0; i < 16; ++i) out[e].camera[i] = g.tag.native ? g.tag.world[i] : 0.0f;
            if (g.tag.native && e == aer::kRight)  // `world` is the left eye's; the right sits `shift` along its right axis
                for (int i = 0; i < 3; ++i) out[e].camera[12 + i] += g.tag.shift * g.tag.world[i];
            if (slot.written > lastShown_[e]) {  // this image's first time in the headset
                lastShown_[e] = slot.written;
                if (g_qpcPerMs > 0) pace_.AddAge(static_cast<double>(now - g.captureQpc) / g_qpcPerMs);
            }
        }
        if (!coverageLogged_) LogCoverage(out[0]);
        return true;
    }

    void DoneReading(const EyeImage pair[2], uint64_t xrFenceValue) override {
        State& s = S();
        std::lock_guard lock(s.mutex);
        for (int e = 0; e < 2; ++e) {
            const int i = pair[e].slot;
            if (i < 0 || i >= kEyeSlots) continue;
            ring::Slot& slot = s.slots[e][i];
            slot.reading = false;
            if (xrFenceValue > slot.readFence) slot.readFence = xrFenceValue;
        }
    }

    void Release() override { lastShown_[0] = lastShown_[1] = 0; }

private:
    struct Counts {
        uint64_t presents = 0, images[2] = {}, dropped[aer::kTagStatusCount] = {}, noSlot = 0, repeats = 0;
    };

    static void Snapshot(Counts* c) {
        c->presents = g_presents.load(std::memory_order_relaxed);
        for (int e = 0; e < 2; ++e) c->images[e] = g_images[e].load(std::memory_order_relaxed);
        for (int i = 0; i < aer::kTagStatusCount; ++i) c->dropped[i] = g_dropped[i].load(std::memory_order_relaxed);
        c->noSlot = g_noSlot.load(std::memory_order_relaxed);
        c->repeats = g_repeats.load(std::memory_order_relaxed);
    }

    // Once: what each eye effectively gets from the game's image (EyeFrustum.h).
    void LogCoverage(const EyeImage& left) {
        HeadSnapshot snap;
        if (!xrstereo::ReadPose(&snap) || !snap.valid) return;
        coverageLogged_ = true;
        const Fov& img = left.view.fov;
        const Coverage c = EffectiveResolution(left.width, left.height, img, snap.eye[0].fov, snap.eyeWidth,
                                               snap.eyeHeight);
        Log("xr eyes: the first pair: each eye's image %ux%u covers %.1f/%.1f/%.1f/%.1f deg (left/right/up/down); the "
            "left eye's own view holds %.0f x %.0f of its pixels (%.0f%% of the image) at %.1f / %.1f px/deg across / "
            "up-down, where the headset shows %.1f / %.1f; each eye gets a new image every second game frame",
            left.width, left.height, img.angleLeft / kRad, img.angleRight / kRad, img.angleUp / kRad,
            img.angleDown / kRad, c.pxW, c.pxH, c.usedFraction * 100.0f, c.ppdH, c.ppdV, c.headsetPpdH,
            c.headsetPpdV);
    }

    uint64_t statsAt_ = 0;
    Counts before_;
    aer::PaceStats pace_;
    uint64_t lastShown_[2] = {};
    bool coverageLogged_ = false;
};

}  // namespace

void SetWanted(bool on) {
    if (on && g_qpcPerMs == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;
    }
    g_wanted.store(on, std::memory_order_release);
}

bool Wanted() { return g_wanted.load(std::memory_order_acquire); }

void SetSameFramePairs(bool on) { g_sameFrame.store(on, std::memory_order_release); }

namespace {
std::atomic<uint64_t> g_stillMs{0};
std::atomic<uint64_t> g_cameraLost{0};  // when; 0: not lost
std::atomic<bool> g_cameraEver{false};
std::atomic<uint32_t> g_playHoldMs{PairHold::kPlayMs};
}
void NoteCamera(bool ours) {
    if (ours) {
        g_cameraLost.store(0, std::memory_order_relaxed);
        g_cameraEver.store(true, std::memory_order_release);
    } else if (!g_cameraLost.load(std::memory_order_relaxed)) {
        g_cameraLost.store(GetTickCount64(), std::memory_order_relaxed);
    }
}
bool CameraLostMs(uint64_t* ms) {
    const uint64_t at = g_cameraLost.load(std::memory_order_relaxed);
    *ms = at ? GetTickCount64() - at : 0;
    return g_cameraEver.load(std::memory_order_acquire);
}
void SetPlayHoldMs(uint32_t ms) { g_playHoldMs.store(ms, std::memory_order_relaxed); }
uint32_t PlayHoldMs() { return g_playHoldMs.load(std::memory_order_relaxed); }
void NoteSceneStill() { g_stillMs.store(GetTickCount64(), std::memory_order_relaxed); }
bool SceneStill() { return SceneStillNoted() || director::Paused(); }
bool SceneStillNoted() {
    const uint64_t at = g_stillMs.load(std::memory_order_relaxed);
    return at && GetTickCount64() - at < 250;
}

void Withhold(uint64_t frame) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.withheld.Add(frame);
    pace::NoteWithheld();
}

void Relabel(uint64_t frame, const aer::Tag& drawnFrom) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.labels.Add(frame, drawnFrom);
}

bool MayShow(aer::Tag* tag) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (s.withheld.Has(tag->frame)) return false;
    if (const aer::Tag* drawnFrom = s.labels.Find(tag->frame)) aer::Relabel(tag, *drawnFrom);
    return true;
}

void SetReadFence(ID3D12Fence* fence) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.readFence = fence;
    for (auto& eye : s.slots) {
        for (ring::Slot& slot : eye) slot.readFence = 0;
    }
}

void Submit(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, const aer::Tag& tag, const DepthSource& depth) {
    if (!backbuffer || !queue || !Wanted()) return;
    g_presents.fetch_add(1, std::memory_order_relaxed);
    if (!tag.Usable()) {
        g_dropped[static_cast<int>(tag.status)].fetch_add(1, std::memory_order_relaxed);
        g_lastEye = aer::kNoEye;
        return;
    }
    const int eye = tag.eye;
    if (tag.status == aer::TagStatus::Ok && eye == g_lastEye) g_repeats.fetch_add(1, std::memory_order_relaxed);
    g_lastEye = eye;
    ComPtr<ID3D12Device> device;
    if (FAILED(backbuffer->GetDevice(IID_PPV_ARGS(&device)))) return;
    State& s = S();
    std::unique_lock lock(s.mutex);
    if (!UseQueue(s, device.Get(), queue)) {
        g_noSlot.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint64_t gameDone = s.fence->GetCompletedValue();
    const uint64_t xrDone = s.readFence ? s.readFence->GetCompletedValue() : UINT64_MAX;
    const int pick = ring::PickWrite(s.slots[eye], pace::Buffering() ? kEyeSlots : ring::kSlots, gameDone, xrDone);
    if (pick < 0) {
        g_noSlot.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    ring::Slot& slot = s.slots[eye][pick];
    slot.written = 0;
    slot.recording = true;
    lock.unlock();

    SlotGpu& g = s.gpu[eye][pick];
    const D3D12_RESOURCE_DESC source = backbuffer->GetDesc();
    bool ok = PrepareSlot(g, device.Get(), source, eye, pick);
    const bool withDepth = ok && depth.resource && PrepareDepth(g, device.Get(), depth.resource->GetDesc(), source);
    if (!depth.resource && g.depth) g.depth.Reset();  // not wanted any more (this slot is free: nobody reads it)
    HRESULT hr = S_OK;
    if (ok && FAILED(hr = g.allocator->Reset())) {
        LogFailure("the allocator's reset", hr);
        ok = false;
    }
    if (ok && FAILED(hr = g.list->Reset(g.allocator.Get(), nullptr))) {
        LogFailure("the list's reset", hr);
        g.list.Reset();
        g.allocator.Reset();
        ok = false;
    }
    if (ok) {
        D3D12_RESOURCE_BARRIER begin[2] = {
            Transition(backbuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
            Transition(g.texture.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
        g.list->ResourceBarrier(2, begin);
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = g.texture.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = backbuffer;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        D3D12_RESOURCE_BARRIER end[2] = {
            Transition(backbuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT),
            Transition(g.texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
        g.list->ResourceBarrier(2, end);
        if (withDepth) {
            // The depth's plane alone (subresource 0): out of the state the frame's own lists left it in, and back into it.
            const auto state = static_cast<D3D12_RESOURCE_STATES>(depth.state);
            D3D12_RESOURCE_BARRIER b[2] = {Transition(depth.resource, state, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                           Transition(g.depth.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
            b[0].Transition.Subresource = 0;
            const UINT skip = (depth.state & D3D12_RESOURCE_STATE_COPY_SOURCE) ? 1 : 0;  // it can be read by a copy as it is
            g.list->ResourceBarrier(2 - skip, b + skip);
            to.pResource = g.depth.Get();
            from.pResource = depth.resource;
            g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            for (D3D12_RESOURCE_BARRIER& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
            g.list->ResourceBarrier(2 - skip, b + skip);
        }
        if (FAILED(hr = g.list->Close())) {
            LogFailure("the list's close", hr);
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
        g_noSlot.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    slot.written = ++s.lastValue;
    queue->Signal(s.fence.Get(), slot.written);
    g.width = static_cast<uint32_t>(source.Width);
    g.height = source.Height;
    g.format = static_cast<int64_t>(source.Format);
    g.tag = tag;
    g.haveDepth = withDepth;
    g.captureQpc = Qpc();
    g_images[eye].fetch_add(1, std::memory_order_relaxed);
}

bool Drain(unsigned ms) {
    State& s = S();
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;
    {
        std::lock_guard lock(s.mutex);
        fence = s.fence;
        value = s.lastValue;
    }
    if (!fence || fence->GetCompletedValue() >= value) return true;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return false;
    fence->SetEventOnCompletion(value, event);
    WaitForSingleObject(event, ms);
    CloseHandle(event);
    return fence->GetCompletedValue() >= value;
}

std::unique_ptr<EyeSource> MakeSource() { return std::make_unique<GameSource>(); }

}  // namespace rv::stereo::gameeyes
