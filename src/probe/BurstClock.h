#pragma once

// M2 step P1: when the probe records. A burst is kFrames consecutive frames (a frame = from one
// Present to the next), started at the first Present 20 s after the game's first frame, and again
// at the first Present after each request (rubiconvr_ns_burst.txt appeared), once the last burst
// has been written. Stepped only from the Present thread. Pure: ns_burst_selftest.

#include <cstdint>

namespace rv::nsprobe {

inline constexpr int kBurstFrames = 3;
inline constexpr uint64_t kAutoBurstMs = 20000;

enum class BurstAction {
    None,       // not recording, nothing starts
    Start,      // recording starts: this Present opens frame 0
    NextFrame,  // this Present closes frame N and opens N + 1
    Stop,       // this Present closes the last frame: recording stops, the burst is written
};

class BurstClock {
public:
    // A file request (kept until a burst can start).
    void Request() { requested_ = true; }

    // At each real Present. `msSinceFirst`: since the game's first Present; `busy`: the last
    // burst is still being written.
    BurstAction OnPresent(uint64_t msSinceFirst, bool busy) {
        if (recording_) {
            if (++frame_ >= kBurstFrames) {
                recording_ = false;
                frame_ = 0;
                return BurstAction::Stop;
            }
            return BurstAction::NextFrame;
        }
        if (busy) return BurstAction::None;
        const bool autoDue = !autoDone_ && msSinceFirst >= kAutoBurstMs;
        if (!autoDue && !requested_) return BurstAction::None;
        if (autoDue) {
            autoDone_ = true;
            lastWasAuto_ = true;
        } else {
            lastWasAuto_ = false;
        }
        if (!autoDue) requested_ = false;
        recording_ = true;
        frame_ = 0;
        ++bursts_;
        return BurstAction::Start;
    }

    bool Recording() const { return recording_; }
    int Frame() const { return frame_; }
    uint32_t Bursts() const { return bursts_; }
    bool LastWasAuto() const { return lastWasAuto_; }
    bool Requested() const { return requested_; }

private:
    bool recording_ = false;
    bool requested_ = false;
    bool autoDone_ = false;
    bool lastWasAuto_ = false;
    int frame_ = 0;
    uint32_t bursts_ = 0;
};

// The 10 s summary's rates. Zero presents gives zeros.
struct Rates {
    double presentsPerSecond = 0;
    double eclPerPresent = 0;
    double listsPerPresent = 0;
};

inline Rates RatesOver(uint64_t presents, uint64_t ecl, uint64_t lists, uint64_t ms) {
    Rates r;
    if (ms) r.presentsPerSecond = presents * 1000.0 / ms;
    if (presents) {
        r.eclPerPresent = static_cast<double>(ecl) / presents;
        r.listsPerPresent = static_cast<double>(lists) / presents;
    }
    return r;
}

}  // namespace rv::nsprobe
