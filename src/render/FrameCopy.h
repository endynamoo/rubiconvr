#pragma once

// M1: the game's back buffer, copied at each Present into a ring of the mod's own textures, for the
// XR thread to copy into the headset's screen. The slot rules are in render/FrameRing.h.
//
// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/render/FrameCapture.h/.cpp at commit 088f0ed6b (Submit, Acquire, UseQueue, PrepareSlot),
// with everything game-specific left out (Genkō's HUD split, depth, overlays, stereo pairs).

#include <d3d12.h>

#include <cstdint>

namespace rv::framecopy {

// Copies are made only while the headset's session runs (no GPU work for nothing otherwise).
void SetWanted(bool on);
bool Wanted();

// The present thread, before the game's Present: the back buffer (in PRESENT) into a free slot,
// on `queue` (the swap chain's own), with a fence signalled after it. Never waits.
// `guardFrame`: the game frame the image shows when native stereo's scan will judge it (render/NsReplay.h
// GuardFrame; 0: none).
void Submit(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue, uint64_t guardFrame = 0);
// The camera guard (nstereo/CamGuard.h): the image of game frame `guardFrame` was drawn with the game's own
// camera, not ours: it is never handed to the XR thread (the screen keeps the image before it).
void Withhold(uint64_t guardFrame);

// ResizeBuffers: the game's buffers are about to go. Waits (at most `ms`) for the copies already
// queued on the game's queue. Returns whether they finished.
bool Drain(unsigned ms);

struct Image {
    int slot = -1;
    ID3D12Resource* texture = nullptr;  // in D3D12_RESOURCE_STATE_COMMON
    uint32_t width = 0;
    uint32_t height = 0;
    int64_t format = 0;  // DXGI_FORMAT
    uint64_t sequence = 0;
};

// The XR thread: the newest finished image newer than `shown` (false: none). The slot is held
// until DoneReading gives the XR queue's fence value after its read.
bool TakeNewest(uint64_t shown, Image* out);
void DoneReading(int slot, uint64_t xrFenceValue);
// The XR queue's fence (the slots' reads are tracked on it); nullptr when the session ends.
void SetReadFence(ID3D12Fence* fence);

struct Stats {
    uint64_t presents = 0;  // real presents seen
    uint64_t copied = 0;    // images copied into a slot
    uint64_t skipped = 0;   // images not copied (no free slot, or a failure)
};
Stats GetStats();
void NotePresent();

}  // namespace rv::framecopy
