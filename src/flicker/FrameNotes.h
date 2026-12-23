#pragma once

// The flicker meter's notebook (docs/FLICKER-METER.md): what the rest of the mod knows about each game frame, kept by
// the frame's number (xr/AerTag.h Tag::frame, the number both eyes' images carry), so a frame that flickered in the
// headset can be looked up afterwards. Lock-free: the writers are the game's Present thread and native stereo's
// worker, which must never wait; the reader is the meter's own low-priority thread. Pure: tests/flicker_selftest.cpp.

#include <atomic>
#include <cstdint>

namespace rv::flicker {

enum Note : uint32_t {
    // The arms in the bone palettes (render/Palette.h).
    kNoteArms = 1u << 0,         // at least one palette was given our pose
    kNoteArmsNoPose = 1u << 1,   // one was left the game's: no snapshot of the pose fits it
    kNoteArmsNone = 1u << 2,     // ... the VRIK body had no arms for it
    kNoteArmsDoubt = 1u << 3,    // ... its bones are not told apart yet
    kNoteArmsReach = 1u << 4,    // ... out of reach (the GPU's own memory, its copy already submitted, unreadable)
    kNoteArmsRough = 1u << 5,    // written, with the AC's place only roughly known
    // The camera guard (nstereo/CamGuard.h).
    kNoteOtherCamera = 1u << 6,  // drawn with another camera than the one it is shown with, and shown all the same
    kNoteNoCamera = 1u << 7,     // no camera found in its constants
    kNoteWithheld = 1u << 8,     // kept from the headset
    // The right eye (render/NsReplay.cpp).
    kNoteRightAsLeft = 1u << 9,  // drawn with the left eye's constants (patching paused, refused or not in time)
    kNoteRightPart = 1u << 10,   // some of its constants had changed under us and were left alone
    kNoteEarly = 1u << 11,       // the game's fence signals were let go before the frame's replay
    kNoteNoRight = 1u << 12,     // not drawn again: no right eye, so no pair for the headset
    kNoteHudIn = 1u << 13,       // the HUD is in the game's picture (the split is asked for and not running)
    kNoteCarried = 1u << 14,     // no camera of ours was written for it: it carries an earlier frame's
    kNoteRelabelled = 1u << 15,  // the camera guard gave it the pose of another frame's camera
};
inline constexpr uint32_t kNotesArms =
    kNoteArms | kNoteArmsNoPose | kNoteArmsNone | kNoteArmsDoubt | kNoteArmsReach | kNoteArmsRough;
inline constexpr uint32_t kNotesCamera = kNoteOtherCamera | kNoteNoCamera | kNoteCarried | kNoteRelabelled;
inline constexpr uint32_t kNotesRight = kNoteRightAsLeft | kNoteRightPart;

struct FrameNote {
    uint32_t bits = 0;
    bool haveCamera = false;
    float world[16] = {};  // the left eye's camera (rows right, up, forward, position)
    float shift = 0;       // the right eye along its right axis, game units
};

class NoteBook {
public:
    static constexpr int kSize = 256;  // two seconds at 120 frames a second

    // A new frame. One thread only (the Present thread). `world`: nullptr when no camera of ours is known.
    void Open(uint64_t frame, uint32_t bits, const float* world, float shift) {
        if (!frame) return;
        Slot& s = slots_[frame % kSize];
        s.frame.store(0, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        s.bits.store(bits, std::memory_order_relaxed);
        s.camera.store(world != nullptr, std::memory_order_relaxed);
        for (int i = 0; i < 16; ++i) s.world[i].store(world ? world[i] : 0.0f, std::memory_order_relaxed);
        s.shift.store(shift, std::memory_order_relaxed);
        s.frame.store(frame, std::memory_order_release);
    }

    // More about an open frame, from any thread. A frame not open (any more) is left alone.
    void Add(uint64_t frame, uint32_t bits) {
        if (!frame || !bits) return;
        Slot& s = slots_[frame % kSize];
        if (s.frame.load(std::memory_order_acquire) == frame) s.bits.fetch_or(bits, std::memory_order_relaxed);
    }

    bool Read(uint64_t frame, FrameNote* out) const {
        if (!frame) return false;
        const Slot& s = slots_[frame % kSize];
        if (s.frame.load(std::memory_order_acquire) != frame) return false;
        FrameNote n;
        n.bits = s.bits.load(std::memory_order_relaxed);
        n.haveCamera = s.camera.load(std::memory_order_relaxed);
        for (int i = 0; i < 16; ++i) n.world[i] = s.world[i].load(std::memory_order_relaxed);
        n.shift = s.shift.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (s.frame.load(std::memory_order_relaxed) != frame) return false;  // another frame took the place meanwhile
        *out = n;
        return true;
    }

private:
    struct Slot {
        std::atomic<uint64_t> frame{0};
        std::atomic<uint32_t> bits{0};
        std::atomic<bool> camera{false};
        std::atomic<float> world[16]{};
        std::atomic<float> shift{0.0f};
    };
    Slot slots_[kSize];
};

// The process's one, and whether the meter measures now (rubiconvr_flicker.txt): nobody writes a note otherwise.
inline NoteBook g_notes;
inline std::atomic<bool> g_asked{false};
inline bool Asked() { return g_asked.load(std::memory_order_relaxed); }

}  // namespace rv::flicker
