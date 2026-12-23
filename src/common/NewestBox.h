#pragma once

// The newest value of one writer, for any number of readers that must never be told "not now" (docs/CAMERA-PATH.md).
//
// A SeqBox (xr/StereoPose.h) has one place: a reader that comes while the writer is in it goes away empty-handed
// after some tries, and the camera watcher, which looks a million times a second, comes exactly then once or twice a
// second. Here the writer fills one of N places that is not the newest and then says which one is: a reader finds a
// whole value at once. It has to look again only when the writer wrote N - 1 newer values during its copy.
// Pure: ac_path_selftest.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "xr/StereoPose.h"

namespace rv {

template <typename T, uint32_t N = 4>
class NewestBox {
    static_assert(N >= 2);

public:
    // One writer only.
    void Write(const T& value) {
        const uint32_t at = newest_.load(std::memory_order_relaxed);  // the place after the newest (the first: 0)
        const uint32_t next = at % N;
        places_[next].Write(value);
        newest_.store(next + 1, std::memory_order_release);
    }

    // Any thread. False only when nothing was written yet (or the writer lapped the reader 64 times).
    bool Read(T* out) const {
        for (int t = 0; t < 64; ++t) {
            const uint32_t at = newest_.load(std::memory_order_acquire);
            if (at == 0) return false;
            if (places_[at - 1].Read(out, 1)) return true;
        }
        return false;
    }

private:
    stereo::SeqBox<T> places_[N];
    std::atomic<uint32_t> newest_{0};  // 1 + the newest place; 0: none
};

}  // namespace rv
