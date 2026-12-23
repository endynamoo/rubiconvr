#pragma once

// The breadcrumb (docs/CRASH-REPORT.md): what the mod was doing last, kept where a crash cannot take it.
//
// The launcher makes a small piece of shared memory for each start (launcher/RunWatch.cpp); the mod writes its last
// steps into it, and the launcher's watcher, a process of its own, reads it when the game is gone. A step costs one
// or two plain stores: no lock, no wait, no system call, nothing on the disk. Without the launcher's piece the mod
// writes into one of its own, and nobody reads it.
//
// There is no crash handler in the game, on purpose: its exe is protected and may use exceptions itself, and one of
// ours could swallow, change or slow one. This only ever writes down; it never looks at an exception.
//
// Pure (atomics only, no Windows code): crumb_selftest.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace rv::crumb {

constexpr uint32_t kMagic = 0x42435652;  // "RVCB"
constexpr uint32_t kVersion = 1;         // another layout: another number (the launcher then says it cannot read it)
constexpr int kSeconds = 64;             // the last minute, second by second
constexpr size_t kTail = 32 * 1024;      // the log's last lines, for those a crash kept from the disk

// Where the thread that presents was last, in the order of a frame.
enum class Place : uint32_t { None, Game, Camera, Body, Screen, Hud, RightEye, Copy, GamePresent, Pace, kCount };
inline const char* PlaceName(uint32_t p) {
    switch (static_cast<Place>(p)) {
        case Place::None: return "before the first frame";
        case Place::Game: return "the game's own work";
        case Place::Camera: return "the mod's camera";
        case Place::Body: return "the mod's body and arms";
        case Place::Screen: return "the mod's look at the picture";
        case Place::Hud: return "the mod's HUD";
        case Place::RightEye: return "the mod's right eye";
        case Place::Copy: return "the mod's copy for the headset";
        case Place::GamePresent: return "the game's Present";
        case Place::Pace: return "the mod's frame pacing";
        case Place::kCount: break;
    }
    return "?";
}

// All zero is a valid start: Windows hands the memory out as zeros.
struct Box {
    std::atomic<uint32_t> magic, version, size, pid;
    // The thread that presents.
    std::atomic<uint64_t> frames, frameAt, frameUs;  // how many, GetTickCount64 and the clock in us of the last one
    std::atomic<uint32_t> place, lastUs;             // where it is; how long the last whole frame took
    std::atomic<uint64_t> window;                    // the game's window
    // The thread that draws the right eye.
    std::atomic<uint32_t> eyeBusy, pad0;
    std::atomic<uint64_t> eyeAt, eyeJobs;
    // The headset's thread.
    std::atomic<uint32_t> xrStage, xrState;          // framering::Stage, XrSessionState (0: no session)
    std::atomic<uint64_t> xrAt, xrFrames, xrPictures;  // pictures: headset frames with something in them
    // What the game was doing.
    std::atomic<uint32_t> scene, sceneOn;            // director::State; whether the director knows
    // How it ended.
    std::atomic<uint32_t> closeAsked, windowGone, exitCalled, exitCode, detached;
    std::atomic<uint32_t> deviceLost;                // GetDeviceRemovedReason, once it says something
    // The last minute: frames in the high half, the longest frame in tenths of a millisecond in the low one.
    std::atomic<uint64_t> second;                    // the newest second's number, plus 1
    std::atomic<uint32_t> seconds[kSeconds];
    // The log's end, a ring: `tailEnd` counts every byte ever written.
    std::atomic<uint64_t> tailEnd;
    char tail[kTail];
};
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<uint32_t>::is_always_lock_free);

inline Box g_own{};
inline std::atomic<Box*> g_box{&g_own};
inline Box& Here() { return *g_box.load(std::memory_order_acquire); }

inline void Put(std::atomic<uint32_t>& to, uint32_t v) { to.store(v, std::memory_order_relaxed); }
inline void Put(std::atomic<uint64_t>& to, uint64_t v) { to.store(v, std::memory_order_relaxed); }

// --- The writer: the mod --------------------------------------------------------------------------------------

// The shared piece is there: from now on it is written. The log's lines so far are taken along; the caller holds the
// log's lock, or no other thread logs yet. `box` stays mapped until the process ends.
inline void Use(Box* box, uint32_t pid) {
    Put(box->version, kVersion);
    Put(box->size, static_cast<uint32_t>(sizeof(Box)));
    Put(box->pid, pid);
    std::memcpy(box->tail, g_own.tail, kTail);
    Put(box->tailEnd, g_own.tailEnd.load(std::memory_order_relaxed));
    box->magic.store(kMagic, std::memory_order_release);
    g_box.store(box, std::memory_order_release);
}

inline void At(Place p) { Put(Here().place, static_cast<uint32_t>(p)); }

// A frame begins: `tick` GetTickCount64, `us` a clock in microseconds. One thread at a time (the game's Present).
inline void Frame(uint64_t tick, uint64_t us) {
    Box& b = Here();
    const uint64_t before = b.frameUs.load(std::memory_order_relaxed);
    const uint64_t took = before && us > before ? us - before : 0;
    Put(b.frameUs, us);
    Put(b.frameAt, tick);
    Put(b.lastUs, static_cast<uint32_t>((std::min<uint64_t>)(took, 0xFFFFFFFFu)));
    Put(b.frames, b.frames.load(std::memory_order_relaxed) + 1);
    const uint64_t now = us / 1000000 + 1;
    const uint64_t newest = b.second.load(std::memory_order_relaxed);
    if (now != newest) {
        // Seconds without a frame are zeros, not what stood there a minute ago.
        const uint64_t missed = newest && now > newest ? (std::min<uint64_t>)(now - newest, kSeconds) : kSeconds;
        for (uint64_t i = 0; i < missed; ++i) Put(b.seconds[(now + kSeconds - i) % kSeconds], 0);
        Put(b.second, now);
    }
    std::atomic<uint32_t>& cell = b.seconds[now % kSeconds];
    const uint32_t have = cell.load(std::memory_order_relaxed);
    const uint32_t count = (std::min<uint32_t>)((have >> 16) + 1, 0xFFFFu);
    const uint32_t worst =
        (std::max<uint32_t>)(have & 0xFFFFu, static_cast<uint32_t>((std::min<uint64_t>)(took / 100, 0xFFFFu)));
    Put(cell, count << 16 | worst);
}

inline void Eye(bool busy, uint64_t tick) {
    Box& b = Here();
    Put(b.eyeAt, tick);
    Put(b.eyeBusy, busy ? 1u : 0u);
    if (busy) Put(b.eyeJobs, b.eyeJobs.load(std::memory_order_relaxed) + 1);
}
inline void Headset(uint32_t stage, uint64_t tick) {
    Box& b = Here();
    Put(b.xrAt, tick);
    Put(b.xrStage, stage);
}
inline void HeadsetState(uint32_t state) { Put(Here().xrState, state); }
inline void HeadsetFrame(bool picture) {
    Box& b = Here();
    Put(b.xrFrames, b.xrFrames.load(std::memory_order_relaxed) + 1);
    if (picture) Put(b.xrPictures, b.xrPictures.load(std::memory_order_relaxed) + 1);
}
inline void Scene(uint32_t state) {
    Box& b = Here();
    Put(b.scene, state);
    Put(b.sceneOn, 1u);
}
inline void Window(uint64_t hwnd) { Put(Here().window, hwnd); }
inline void CloseAsked() { Put(Here().closeAsked, 1u); }
inline void CloseRefused() { Put(Here().closeAsked, 0u); }
inline void WindowGone() { Put(Here().windowGone, 1u); }
inline void ExitCalled(uint32_t code) {
    Box& b = Here();
    Put(b.exitCode, code);
    Put(b.exitCalled, 1u);
}
inline void Detached() { Put(Here().detached, 1u); }
inline void DeviceLost(uint32_t why) { Put(Here().deviceLost, why); }

// The log's lines as they are made (common/Log.cpp, under its lock: one thread at a time).
inline void Line(const char* text, size_t length) {
    Box& b = Here();
    if (length > kTail) {
        text += length - kTail;
        length = kTail;
    }
    const uint64_t end = b.tailEnd.load(std::memory_order_relaxed);
    const size_t at = static_cast<size_t>(end % kTail);
    const size_t first = (std::min)(length, kTail - at);
    std::memcpy(b.tail + at, text, first);
    std::memcpy(b.tail, text + first, length - first);
    b.tailEnd.store(end + length, std::memory_order_release);
}

// --- The reader: the launcher's watcher ------------------------------------------------------------------------

struct Seen {
    bool there = false;     // the mod wrote here
    bool readable = false;  // ... in the layout this launcher knows
    uint64_t frames = 0, frameAt = 0, window = 0, eyeAt = 0, eyeJobs = 0, xrAt = 0, xrFrames = 0, xrPictures = 0;
    uint32_t place = 0, lastUs = 0, eyeBusy = 0, xrStage = 0, xrState = 0, scene = 0, exitCode = 0, deviceLost = 0;
    bool sceneOn = false, closeAsked = false, windowGone = false, exitCalled = false, detached = false;
};

inline Seen Look(const Box& b) {
    Seen s;
    s.there = b.magic.load(std::memory_order_acquire) == kMagic;
    s.readable = s.there && b.version.load() == kVersion && b.size.load() == sizeof(Box);
    if (!s.readable) return s;
    s.frames = b.frames, s.frameAt = b.frameAt, s.window = b.window, s.eyeAt = b.eyeAt, s.eyeJobs = b.eyeJobs;
    s.xrAt = b.xrAt, s.xrFrames = b.xrFrames, s.xrPictures = b.xrPictures;
    s.place = b.place, s.lastUs = b.lastUs, s.eyeBusy = b.eyeBusy, s.xrStage = b.xrStage, s.xrState = b.xrState;
    s.scene = b.scene, s.exitCode = b.exitCode, s.deviceLost = b.deviceLost;
    s.sceneOn = b.sceneOn != 0, s.closeAsked = b.closeAsked != 0, s.windowGone = b.windowGone != 0;
    s.exitCalled = b.exitCalled != 0, s.detached = b.detached != 0;
    return s;
}

// The last minute in which the game showed frames, oldest first: "60/17 58/22 ..." (frames/longest in ms).
inline std::string LastMinute(const Box& b) {
    std::string out;
    const uint64_t newest = b.second.load();
    for (uint64_t i = kSeconds; i-- > 0;) {
        if (newest <= i) continue;
        const uint32_t v = b.seconds[(newest - i) % kSeconds].load();
        if (out.empty() && !v) continue;  // before the first frame
        if (!out.empty()) out += ' ';
        out += std::to_string(v >> 16) + "/" + std::to_string(((v & 0xFFFFu) + 5) / 10);
    }
    return out;
}

// The log's last lines, whole ones only: the ring's first may be cut.
inline std::string LastLines(const Box& b) {
    const uint64_t end = b.tailEnd.load(std::memory_order_acquire);
    const size_t have = static_cast<size_t>((std::min<uint64_t>)(end, kTail));
    std::string out(have, '\0');
    for (size_t i = 0; i < have; ++i) out[i] = b.tail[(end - have + i) % kTail];
    if (end > kTail) {
        const size_t cut = out.find('\n');
        out.erase(0, cut == std::string::npos ? out.size() : cut + 1);
    }
    const size_t last = out.rfind('\n');
    out.resize(last == std::string::npos ? 0 : last + 1);
    return out;
}

}  // namespace rv::crumb
