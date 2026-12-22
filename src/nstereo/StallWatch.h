#pragma once
// The game waiting on the CPU for a fence signal the mod keeps back (SignalHold.h), told within a few milliseconds.
//
// Run58 and run60 (2026-12-22): when the scene gets heavy the game now and then waits for work of the SAME frame, by
// reading a fence again and again, before it presents. Its signal is held until the Present, so nothing moved until
// the 100 ms limit let it go: a frozen tenth of a second, in 113 of run58's 391 seconds (docs 8w).
//
// The sign of it: signals are held, the game submits nothing any more, and it keeps reading a held fence. How long
// it is quiet in good frames is learned from them, so a slow machine or a heavy scene moves the limit.
//
// Times in any one unit (the caller's ticks), `perMs` of them a millisecond. Work and Poll come from any thread;
// Stalled and Released from one (the worker); Frame from one (the Present).
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace rv::nstereo {

class StallWatch {
public:
    static constexpr double kLeastMs = 3.0, kMostMs = 25.0;  // the limit stays between these
    static constexpr double kOver = 1.5;      // times the longest quiet of the good frames ...
    static constexpr double kPlusMs = 1.0;    // ... and this much
    static constexpr double kFreshMs = 3.0;   // the last read is not older: it is still waiting
    static constexpr uint32_t kReads = 6;     // reads since the last submit
    static constexpr double kResumeMs = 2.0;  // it goes on this soon after the release: it was waiting for it
    static constexpr double kKeep = 0.997;    // a frame's share of the learned quiet that stays (half in ~230 frames)

    explicit StallWatch(double perMs = 1.0) : perMs_(perMs) {}
    void SetRate(double perMs) { perMs_.store(perMs, std::memory_order_relaxed); }

    // The game submitted lists or signalled a fence on the queue, or presents.
    void Work(int64_t now) {
        const int64_t last = work_.exchange(now, std::memory_order_acq_rel);
        const int64_t poll = poll_.load(std::memory_order_acquire), released = released_.exchange(0, std::memory_order_acq_rel);
        reads_.store(0, std::memory_order_release);
        if (!last) return;
        if (released) {
            if (Ms(now - released) <= kResumeMs) {
                stalls_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            wrong_.fetch_add(1, std::memory_order_relaxed);  // it was not waiting for us: a quiet to learn from
            Note(now - last);
        } else if (poll > last) {
            Note(poll - last);
        }
    }
    // The game read a fence of which a signal is held.
    void Poll(int64_t now) {
        poll_.store(now, std::memory_order_release);
        reads_.fetch_add(1, std::memory_order_acq_rel);
    }
    // With signals held: it waits for one of them.
    bool Stalled(int64_t now) const {
        const int64_t last = work_.load(std::memory_order_acquire);
        return last && !released_.load(std::memory_order_acquire) && reads_.load(std::memory_order_acquire) >= kReads &&
               Ms(now - poll_.load(std::memory_order_acquire)) <= kFreshMs && Ms(now - last) > LimitMs();
    }
    void Released(int64_t now) { released_.store(now, std::memory_order_release); }
    // A frame ended (after its Work).
    void Frame() {
        const double q = Ms(quiet_.exchange(0, std::memory_order_acq_rel));
        learned_.store((std::max)(learned_.load(std::memory_order_relaxed) * kKeep, q), std::memory_order_relaxed);
    }
    double LearnedMs() const { return learned_.load(std::memory_order_relaxed); }
    double LimitMs() const { return (std::clamp)(LearnedMs() * kOver + kPlusMs, kLeastMs, kMostMs); }
    double QuietMs(int64_t now) const { return Ms(now - work_.load(std::memory_order_acquire)); }
    uint64_t Stalls() const { return stalls_.load(std::memory_order_relaxed); }  // so far
    uint64_t Wrong() const { return wrong_.load(std::memory_order_relaxed); }    // released for nothing, so far

private:
    double Ms(int64_t t) const { return static_cast<double>(t) / perMs_.load(std::memory_order_relaxed); }
    void Note(int64_t quiet) {
        int64_t was = quiet_.load(std::memory_order_relaxed);
        while (quiet > was && !quiet_.compare_exchange_weak(was, quiet, std::memory_order_acq_rel)) {
        }
    }
    std::atomic<double> perMs_, learned_{0};
    std::atomic<int64_t> work_{0}, poll_{0}, released_{0}, quiet_{0};
    std::atomic<uint32_t> reads_{0};
    std::atomic<uint64_t> stalls_{0}, wrong_{0};
};

}  // namespace rv::nstereo
