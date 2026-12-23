#pragma once

// Each eye's temporal inputs (docs/EYE-TEMPORAL.md): what the threads tell one another. The XR thread says it wants each
// eye's depth and a jitter (upscale/EyeTemporal.h); the camera write asks which jitter a frame gets; native stereo's worker
// says which jitter and depth the frame was REALLY drawn with (read out of its constants); the XR thread gives that one to the
// upscaler, never the one asked for. Atomics only: nobody waits, nothing is allocated. A want runs out by itself half a second
// after the XR thread last said it, so a session that ends leaves nothing switched on. Pure (no Windows or D3D code):
// tests/eye_inputs_selftest.cpp.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "upscale/TemporalMath.h"

namespace rv::eyeinputs {

// What a frame was drawn with.
struct Drawn {
    upscale::Jitter jitter;            // the picture's own offset, in the image's pixels, right and down
    upscale::temporal::DepthLens lens;
};

class Board {
public:
    static constexpr uint64_t kWantMs = 500;
    static constexpr int kFrames = 32;

    // The XR thread, with every pair.
    void Want(bool depth, bool jitter, int32_t phases, uint64_t nowMs) {
        phases_.store(phases < 1 ? 1 : phases, std::memory_order_relaxed);
        jitter_.store(jitter, std::memory_order_relaxed);
        if (jitter) jitterAt_.store(nowMs, std::memory_order_relaxed);
        wantAt_.store(nowMs, std::memory_order_relaxed);
        depth_.store(depth, std::memory_order_release);
    }
    void Stop() {
        depth_.store(false, std::memory_order_relaxed);
        jitter_.store(false, std::memory_order_relaxed);
    }
    // The Present thread, once a frame: a want that nobody renews ends.
    void Tick(uint64_t nowMs) {
        if ((depth_.load(std::memory_order_relaxed) || jitter_.load(std::memory_order_relaxed)) &&
            nowMs - wantAt_.load(std::memory_order_relaxed) > kWantMs)
            Stop();
    }
    // The recording threads, at each pass: one load.
    bool WantsDepth() const { return depth_.load(std::memory_order_relaxed); }
    bool WantsJitter() const { return jitter_.load(std::memory_order_relaxed); }

    // The Present thread: the size of the image the game draws (its back buffer), for the shift's units. 0: not known, no jitter.
    void NoteImage(uint32_t width, uint32_t height) {
        imageW_.store(width, std::memory_order_relaxed);
        imageH_.store(height, std::memory_order_relaxed);
    }
    uint32_t ImageWidth() const { return imageW_.load(std::memory_order_relaxed); }
    uint32_t ImageHeight() const { return imageH_.load(std::memory_order_relaxed); }

    // The camera write: whether the shift was written. 0: never tried, 1: written, 2: refused (what is there is no lens shift).
    void NoteShift(int state) { shift_.store(state, std::memory_order_relaxed); }
    int Shift() const { return shift_.load(std::memory_order_relaxed); }

    // The camera write, while the probe is on: what the lens shift's place holds. 1: as expected, 2: not a lens shift.
    void NoteShiftSeen(float x, float y, bool good) {
        seen_.store(Pack(x, y), std::memory_order_relaxed);
        seenHow_.store(good ? 1 : 2, std::memory_order_release);
    }
    int ShiftSeen(float* x, float* y) const {
        const int how = seenHow_.load(std::memory_order_acquire);
        Unpack(seen_.load(std::memory_order_relaxed), x, y);
        return how;
    }

    // The camera write: `frame`'s jitter. False: none is wanted. The same frame gets the same one however often it is asked.
    bool JitterFor(uint64_t frame, upscale::Jitter* out) const {
        if (!jitter_.load(std::memory_order_relaxed) || !frame) return false;
        *out = upscale::JitterOffset(static_cast<int64_t>(frame % 0x40000000u), phases_.load(std::memory_order_relaxed));
        return true;
    }

    // The XR thread: is the offset a frame was drawn with one of ours? `Asked`: its own. `Other`: a neighbour's (a frame drawn from
    // the camera of the one before: docs/CAMERA-GUARD.md). `Turned`: with a sign the other way (which way the lens shift moves the
    // picture is [static]). Whichever it is, what was drawn is what an upscaler has to be told. No: the game's own, or none of ours is
    // under way (a frame drawn up to kWantMs after the last want still counts: it was on its way).
    enum class Whose { No = 0, Asked, Other, Turned };
    Whose WhoseJitter(uint64_t frame, const upscale::Jitter& drawn, uint64_t nowMs) const {
        const uint64_t at = jitterAt_.load(std::memory_order_relaxed);
        if (!frame || !at || nowMs - at > kWantMs) return Whose::No;
        const int32_t phases = phases_.load(std::memory_order_relaxed);
        for (const int64_t step : {0, -1, -2, 1}) {
            const int64_t n = static_cast<int64_t>(frame % 0x40000000u) + step;
            if (n >= 0 && upscale::temporal::SameJitter(upscale::JitterOffset(n, phases), drawn)) return step ? Whose::Other : Whose::Asked;
        }
        const upscale::Jitter own = upscale::JitterOffset(static_cast<int64_t>(frame % 0x40000000u), phases);
        for (const upscale::Jitter& j : {upscale::Jitter{-own.x, own.y}, upscale::Jitter{own.x, -own.y}, upscale::Jitter{-own.x, -own.y}})
            if (upscale::temporal::SameJitter(j, drawn)) return Whose::Turned;
        return Whose::No;
    }

    // Native stereo's worker, when a frame's constants are read: the main projection's [0][2] and [1][2] and its depth, on an
    // image of imgW x imgH.
    void NoteDrawn(uint64_t frame, float p02, float p12, float a, float b, uint32_t imgW, uint32_t imgH) {
        if (!frame || !imgW || !imgH) return;
        const upscale::Jitter j = upscale::temporal::JitterOf(p02, p12, imgW, imgH);
        Entry& e = ring_[frame % kFrames];
        e.frame.store(0, std::memory_order_release);
        e.jitter.store(Pack(j.x, j.y), std::memory_order_release);
        e.lens.store(Pack(a, b), std::memory_order_release);
        e.frame.store(frame, std::memory_order_release);
    }
    // The XR thread. False: that frame was not noted (or is long gone).
    bool Find(uint64_t frame, Drawn* out) const {
        if (!frame) return false;
        const Entry& e = ring_[frame % kFrames];
        if (e.frame.load(std::memory_order_acquire) != frame) return false;
        Drawn d;
        Unpack(e.jitter.load(std::memory_order_acquire), &d.jitter.x, &d.jitter.y);
        Unpack(e.lens.load(std::memory_order_acquire), &d.lens.a, &d.lens.b);
        if (e.frame.load(std::memory_order_acquire) != frame) return false;  // written over while it was read
        if (!std::isfinite(d.jitter.x) || !std::isfinite(d.jitter.y) || !d.lens.Ok()) return false;
        *out = d;
        return true;
    }

private:
    static uint64_t Pack(float x, float y) {
        uint32_t a, b;
        std::memcpy(&a, &x, 4);
        std::memcpy(&b, &y, 4);
        return static_cast<uint64_t>(a) << 32 | b;
    }
    static void Unpack(uint64_t v, float* x, float* y) {
        const uint32_t a = static_cast<uint32_t>(v >> 32), b = static_cast<uint32_t>(v);
        std::memcpy(x, &a, 4);
        std::memcpy(y, &b, 4);
    }
    struct Entry {
        std::atomic<uint64_t> frame{0}, jitter{0}, lens{0};
    };
    std::atomic<bool> depth_{false}, jitter_{false};
    std::atomic<int32_t> phases_{1};
    std::atomic<uint32_t> imageW_{0}, imageH_{0};
    std::atomic<int> shift_{0}, seenHow_{0};
    std::atomic<uint64_t> seen_{0};
    std::atomic<uint64_t> wantAt_{0}, jitterAt_{0};
    Entry ring_[kFrames];
};

// The one the mod's threads share.
inline constinit Board g_board;
inline Board& Live() { return g_board; }

// The jitter a frame's projections agree on (nstereo/EyeScan.h ScanDiag::offsets): the most common one; the one asked for, when
// it is among them, or that one with a sign turned (the game may keep its own projection without a jitter beside the one it draws with).
struct Offset {
    float x = 0, y = 0;  // the projection's [0][2] and [1][2]
    uint32_t n = 0;
};
inline int PickOffset(const Offset* o, int count, const Offset* asked) {
    for (int way = 0; asked && way < 4; ++way) {
        const float x = way & 1 ? -asked->x : asked->x, y = way & 2 ? -asked->y : asked->y;
        for (int i = 0; i < count; ++i)
            if (std::fabs(o[i].x - x) < 2e-5f && std::fabs(o[i].y - y) < 2e-5f) return i;
    }
    int best = -1;
    for (int i = 0; i < count; ++i)
        if (best < 0 || o[i].n > o[best].n) best = i;
    return best;
}

}  // namespace rv::eyeinputs
