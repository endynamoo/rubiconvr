// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/render/FrameCapture.cpp at commit 088f0ed6b: Submit (the copy on the present queue, the lock
// held only to pick and publish a slot), Acquire, UseQueue and PrepareSlot. Genkō's HUD split,
// depth copies, overlays and stereo pairs are left out.
#include "render/FrameCopy.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <mutex>

#include "common/Log.h"
#include "nstereo/CamGuard.h"
#include "platform/RealDevice.h"
#include "render/FrameRing.h"

namespace rv::framecopy {
namespace {

using Microsoft::WRL::ComPtr;
namespace ring = rv::framering;

struct SlotGpu {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    Image image;
    uint64_t guardFrame = 0;  // the game frame it shows, when the camera guard judges it (0: not judged)
};

struct State {
    std::mutex mutex;  // held only to pick and publish slots, never while recording
    ring::Slot slots[ring::kSlots];
    SlotGpu gpu[ring::kSlots];
    ComPtr<ID3D12CommandQueue> queue;  // the game's present queue the fence is signalled on
    ComPtr<ID3D12Fence> fence;
    uint64_t lastValue = 0;
    ComPtr<ID3D12Fence> readFence;  // the XR queue's
    nstereo::guard::WithheldSet withheld;  // frames drawn with the game's camera (the camera guard)
};

// Deliberately leaked: D3D objects must not be released from DllMain.
State& S() {
    static State* s = new State;
    return *s;
}

std::atomic<bool> g_wanted{false};
std::atomic<uint64_t> g_presents{0}, g_copied{0}, g_skipped{0};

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
    if (logged.fetch_add(1) < 5) Log("copy: %s failed (0x%08X); that image is skipped", what, static_cast<unsigned>(hr));
}

// Values on the fence are ordered only within one queue: a new present queue is taken only once
// the old one has finished every copy (never waited for here; images are skipped until then).
bool UseQueue(State& s, ID3D12Device* device, ID3D12CommandQueue* queue) {
    if (s.queue.Get() == queue) return true;
    if (s.fence && s.fence->GetCompletedValue() < s.lastValue) return false;
    if (!s.fence) {
        const HRESULT hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence));
        if (FAILED(hr)) {
            LogFailure("the copy fence's creation", hr);
            return false;
        }
    }
    s.queue = queue;
    Log("copy: the game's images are copied on its present queue %p", static_cast<void*>(queue));
    return true;
}

// The slot is free (FrameRing.h PickWrite): its texture can be replaced on a size change.
bool PrepareSlot(SlotGpu& g, ID3D12Device* device, const D3D12_RESOURCE_DESC& source, int index) {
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
    if (FAILED(hr)) return LogFailure("a slot texture's creation", hr), false;
    Log("copy: slot %d texture %llux%u format=%d", index, static_cast<unsigned long long>(source.Width), source.Height,
        static_cast<int>(source.Format));
    return true;
}

}  // namespace

void SetWanted(bool on) { g_wanted.store(on, std::memory_order_release); }
bool Wanted() { return g_wanted.load(std::memory_order_acquire); }
void NotePresent() { g_presents.fetch_add(1, std::memory_order_relaxed); }

void Withhold(uint64_t guardFrame) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.withheld.Add(guardFrame);
}

void Submit(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, uint64_t guardFrame) {
    if (!backbuffer || !queue || !Wanted()) return;
    ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(backbuffer, &device))) return;
    State& s = S();
    std::unique_lock lock(s.mutex);
    if (!UseQueue(s, device.Get(), queue)) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint64_t gameDone = s.fence->GetCompletedValue();
    const uint64_t xrDone = s.readFence ? s.readFence->GetCompletedValue() : UINT64_MAX;
    const int pick = ring::PickWrite(s.slots, ring::kSlots, gameDone, xrDone);
    if (pick < 0) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    ring::Slot& slot = s.slots[pick];
    slot.written = 0;  // its old image is given up: the XR thread no longer sees it
    slot.recording = true;
    lock.unlock();

    SlotGpu& g = s.gpu[pick];
    const D3D12_RESOURCE_DESC source = backbuffer->GetDesc();
    bool ok = PrepareSlot(g, device.Get(), source, pick);
    HRESULT hr = S_OK;
    if (ok && FAILED(hr = g.allocator->Reset())) {
        LogFailure("the allocator's reset", hr);
        ok = false;
    }
    if (ok && FAILED(hr = g.list->Reset(g.allocator.Get(), nullptr))) {
        LogFailure("the list's reset", hr);
        // A list left open can never have its allocator reset again: both are made anew.
        g.list.Reset();
        g.allocator.Reset();
        ok = false;
    }
    if (ok) {
        // Resources pass between queues in COMMON (the owner's earlier AC6 project; Genkō the same).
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
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    slot.written = ++s.lastValue;
    queue->Signal(s.fence.Get(), slot.written);
    g.image.slot = pick;
    g.image.texture = g.texture.Get();
    g.image.width = static_cast<uint32_t>(source.Width);
    g.image.height = source.Height;
    g.image.format = static_cast<int64_t>(source.Format);
    g.image.sequence = slot.written;
    g.guardFrame = guardFrame;
    g_copied.fetch_add(1, std::memory_order_relaxed);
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

bool TakeNewest(uint64_t shown, Image* out) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!s.fence || !out) return false;
    // The newest finished image that the camera guard has not kept back (one it has is as if it were not there).
    ring::Slot shows[ring::kSlots];
    for (int i = 0; i < ring::kSlots; ++i) {
        shows[i] = s.slots[i];
        if (s.withheld.Has(s.gpu[i].guardFrame)) shows[i].written = 0;
    }
    const int pick = ring::PickShow(shows, ring::kSlots, s.fence->GetCompletedValue(), shown);
    if (pick < 0) return false;
    s.slots[pick].reading = true;
    *out = s.gpu[pick].image;
    return true;
}

void DoneReading(int slot, uint64_t xrFenceValue) {
    if (slot < 0 || slot >= ring::kSlots) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.slots[slot].reading = false;
    if (xrFenceValue > s.slots[slot].readFence) s.slots[slot].readFence = xrFenceValue;
}

void SetReadFence(ID3D12Fence* fence) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.readFence = fence;
    // A new XR fence starts from 0: the old reads' values mean nothing on it (the session ended
    // only after its queue went idle).
    for (ring::Slot& slot : s.slots) slot.readFence = 0;
}

Stats GetStats() {
    return {g_presents.load(std::memory_order_relaxed), g_copied.load(std::memory_order_relaxed),
            g_skipped.load(std::memory_order_relaxed)};
}

}  // namespace rv::framecopy
