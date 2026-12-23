#pragma once

// How long the game's frames take, every one of them counted: the `frames:` line in the log, with every other part of the mod
// on or off (docs/PERF-MISSION.md). It is what tools/mission_budget.py measures the goal by: a steady 72 frames a second, the
// slowest counted, not the average. A frame runs from the end of one Present to the end of the next, before our hold; what
// the hold took of it is ours (a fast game waits there for the headset) and is also told without.
// Pure (tests/frame_times_selftest.cpp). FrameRing: one thread puts, one takes.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rv::pace {

inline constexpr int64_t kGoalNs = 1000000000ll / 72;  // the alpha's goal

struct FrameSpan {
    int64_t ns = 0;      // from the end of one Present to the end of the next
    int64_t heldNs = 0;  // of it, in our hold
};

class FrameRing {
public:
    // False: full, the frame is counted by nobody.
    bool Put(const FrameSpan& f) {
        const uint32_t put = put_.load(std::memory_order_relaxed);
        if (put - got_.load(std::memory_order_acquire) >= kSize) return false;
        ring_[put % kSize] = f;
        put_.store(put + 1, std::memory_order_release);
        return true;
    }
    template <typename Fn>
    void Take(Fn&& fn) {
        for (uint32_t got = got_.load(std::memory_order_relaxed); got != put_.load(std::memory_order_acquire);) {
            fn(ring_[got % kSize]);
            got_.store(++got, std::memory_order_release);
        }
    }

private:
    static constexpr uint32_t kSize = 1024;
    FrameSpan ring_[kSize];
    std::atomic<uint32_t> put_{0}, got_{0};
};

class FrameTimes {
public:
    void Add(const FrameSpan& f) {
        if (f.ns <= 0) return;
        all_.push_back(f.ns);
        const int64_t own = f.ns - std::clamp<int64_t>(f.heldNs, 0, f.ns);
        own_.push_back(own);
        if (own > kGoalNs) ++over_;
    }
    bool Empty() const { return all_.empty(); }
    // After "frames: ", and starts the next period: "1.0 s, 38 frames; ms each: median 26.21, slowest tenth from 30.10,
    // worst 36.90; without our hold: median 26.21, slowest tenth from 30.10, worst 36.90; 38 over 13.9 (72 a second)".
    std::string Take(double seconds) {
        std::string t;
        char b[160];
        std::snprintf(b, sizeof(b), "%.1f s, %zu frames; ms each: ", seconds, all_.size());
        t += b;
        t += Three(&all_);
        t += "; without our hold: ";
        t += Three(&own_);
        std::snprintf(b, sizeof(b), "; %zu over %.1f (72 a second)", over_, static_cast<double>(kGoalNs) / 1e6);
        t += b;
        all_.clear();
        own_.clear();
        over_ = 0;
        return t;
    }

private:
    static std::string Three(std::vector<int64_t>* v) {
        if (v->empty()) return "none";
        std::sort(v->begin(), v->end());
        const size_t n = v->size();
        const auto ms = [&](size_t i) { return static_cast<double>((*v)[i]) / 1e6; };
        char b[96];
        std::snprintf(b, sizeof(b), "median %.2f, slowest tenth from %.2f, worst %.2f", ms(n / 2), ms(n - 1 - (n - 1) / 10), ms(n - 1));
        return b;
    }
    std::vector<int64_t> all_, own_;
    size_t over_ = 0;
};

}  // namespace rv::pace
