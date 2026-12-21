#pragma once

// M1's frame pacing: the ring of copies between the game's present thread and the XR thread.
// Pure (no Windows, D3D or OpenXR code): frame_ring_selftest.
//
// Carried over in idea from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) at
// commit 088f0ed6b, src/render/CaptureRecovery.h (PickSlot) and src/render/PairPick.h, cut down to
// one image a frame (no stereo pairs yet):
// - the game's thread never waits: with no free slot, that present's image is skipped (counted);
// - the XR thread runs at the headset's rate (xrWaitFrame) whatever the game does: each XR frame it
//   shows the newest finished image, or shows the last one again (the game's rate never lowers
//   the headset's, docs/XR-ENDFRAME-STALL.md);
// - a slot is never written while the XR queue may still read it, nor its allocator reset while
//   the game's queue may still run its copy.

#include <cstdint>

namespace rv::framering {

inline constexpr int kSlots = 4;

struct Slot {
    uint64_t written = 0;    // the game-queue fence value of its image; 0: none
    bool recording = false;  // the present thread is recording into it (outside the lock)
    bool reading = false;    // the XR thread is recording a read of it (outside the lock)
    uint64_t readFence = 0;  // the XR-queue fence value of its last read; 0: never read
};

// The present thread's slot for a new image, or -1 (skip this image). `gameDone` and `xrDone`
// are the two fences' completed values. Never: one being recorded or read, one whose copy or read
// may still run on the GPU, or the one holding the newest image (the headset may want it next).
// Of the rest: an empty one first, else the oldest image.
inline int PickWrite(const Slot* s, int n, uint64_t gameDone, uint64_t xrDone) {
    int newest = -1;
    for (int i = 0; i < n; ++i) {
        if (s[i].written && (newest < 0 || s[i].written > s[newest].written)) newest = i;
    }
    int pick = -1;
    for (int i = 0; i < n; ++i) {
        const Slot& x = s[i];
        if (x.recording || x.reading || i == newest) continue;
        if (x.written > gameDone || x.readFence > xrDone) continue;
        if (pick < 0 || x.written < s[pick].written) pick = i;
    }
    return pick;
}

// The XR thread's image: the newest finished one newer than `shown` (the last image it copied),
// or -1 when there is none new (the screen keeps the last image).
inline int PickShow(const Slot* s, int n, uint64_t gameDone, uint64_t shown) {
    int pick = -1;
    for (int i = 0; i < n; ++i) {
        const Slot& x = s[i];
        if (x.recording || !x.written || x.written > gameDone || x.written <= shown) continue;
        if (pick < 0 || x.written > s[pick].written) pick = i;
    }
    return pick;
}

// The log's rate line: due every `intervalMs`; counts become per-second rates.
inline bool Due(uint64_t nowMs, uint64_t lastMs, uint64_t intervalMs) {
    return nowMs - lastMs >= intervalMs;
}
inline double PerSecond(uint64_t count, uint64_t ms) {
    return ms ? static_cast<double>(count) * 1000.0 / static_cast<double>(ms) : 0.0;
}

// The XR loop's stall watch (the owner's earlier AC6 project logged "no present for 3172 ms - stuck
// in stage 'xrEndFrame'" before a crash): a stage running longer than `stallMs` is reported once.
enum class Stage : int { Idle = 0, WaitFrame, BeginFrame, Copy, EndFrame, Events };
inline const char* StageName(Stage s) {
    switch (s) {
        case Stage::Idle: return "idle";
        case Stage::WaitFrame: return "xrWaitFrame";
        case Stage::BeginFrame: return "xrBeginFrame";
        case Stage::Copy: return "the copy";
        case Stage::EndFrame: return "xrEndFrame";
        case Stage::Events: return "xrPollEvent";
    }
    return "?";
}
inline bool Stalled(Stage s, uint64_t nowMs, uint64_t enteredMs, uint64_t stallMs) {
    return s != Stage::Idle && nowMs - enteredMs >= stallMs;
}

}  // namespace rv::framering
