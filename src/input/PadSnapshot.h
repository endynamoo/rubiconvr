#pragma once

// The VR pad, from the XR thread (one writer) to the game's input calls (any thread, many
// readers): a sequence lock over atomic words, so neither side ever waits on a lock and a reader
// never sees half of an update. Pure: pad_map_selftest.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "input/PadMap.h"

namespace rv::padsnapshot {

// What the XR thread publishes each headset frame.
struct Published {
    padmap::XPad pad;
    uint32_t flags = 0;   // kFocused when the session had input focus at the sync
    uint32_t changes = 0; // how many times the pad has changed (XInput's packet number)
    uint64_t tickMs = 0;  // GetTickCount64 at the sync
};
inline constexpr uint32_t kFocused = 1;

template <typename T>
class SeqSnapshot {
    static_assert(std::is_trivially_copyable_v<T>);
    static constexpr size_t kWords = (sizeof(T) + 7) / 8;

public:
    void Write(const T& value) {
        uint64_t words[kWords]{};
        std::memcpy(words, &value, sizeof(T));
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);  // odd: writing
        std::atomic_thread_fence(std::memory_order_release);
        for (size_t i = 0; i < kWords; ++i) words_[i].store(words[i], std::memory_order_relaxed);
        seq_.store(s + 2, std::memory_order_release);
    }

    // False when nothing was ever written, or a write kept overlapping (then `out` is untouched).
    bool Read(T& out) const {
        for (int attempt = 0; attempt < 64; ++attempt) {
            const uint32_t before = seq_.load(std::memory_order_acquire);
            if (before == 0) return false;
            if (before & 1) continue;
            uint64_t words[kWords];
            for (size_t i = 0; i < kWords; ++i) words[i] = words_[i].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == before) {
                std::memcpy(&out, words, sizeof(T));
                return true;
            }
        }
        return false;
    }

private:
    std::atomic<uint32_t> seq_{0};
    std::atomic<uint64_t> words_[kWords]{};
};

// Whether a published pad is live: focused, and synced within `maxAgeMs` of `nowMs`.
inline bool Live(const Published& p, uint64_t nowMs, uint64_t maxAgeMs) {
    return (p.flags & kFocused) && p.tickMs && nowMs >= p.tickMs && nowMs - p.tickMs <= maxAgeMs;
}

}  // namespace rv::padsnapshot
