#pragma once

// The headset's REAL frame period, measured, whatever the runtime says (docs/PACING.md).
//
// Why (run79 and run80, 2026-12-22): the headset ran at 72 Hz while its OpenXR runtime said 120 in every xrWaitFrame
// (predictedDisplayPeriod 8.33 ms; the rate had been changed in the streaming program). We paced for 120: the game drew 120 pictures a
// second for 72 places, 48 of them were thrown away in an uneven beat, and the head's and hands' poses were predicted for the wrong
// moment. "Flicker is back."
//
// xrWaitFrame itself cannot lie about it: it lets the XR thread go once for each frame the headset takes, and that thread waits for
// nothing of the game's. So the time from one return to the next IS the period. Measured over the last second: the middle one of the
// intervals, then the mean of those near it (a missed frame or a late wake does not count). A usual rate within 1.5 % is taken exactly.
//
// The runtime's word stands until kLeast intervals are there, when it agrees within 3 %, and whenever the intervals are no clean beat (most
// of them must lie close together). Another rate is taken only when kAgree looks in a row say the same one: about half a second after a
// change in the middle of a game. And every second or third frame of the claimed rate is no other rate: some runtimes let only those through
// while the picture comes too late. Following that down would keep it there, so the runtime's word stands. The period only tells the pacing where the headset's frames are: nothing here slows the headset.
//
// Pure: headset_rate_selftest. One thread (the XR thread).

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace rv::pace {

class HeadsetRate {
public:
    static constexpr int kKept = 72, kLeast = 36, kAgree = 24;
    static constexpr int64_t kShortest = 4'000'000, kLongest = 34'000'000;  // 250 to 30 Hz: past that it is no headset's frame
    static constexpr int64_t kGap = 250'000'000;                            // a stop (loading, another program): begin again

    void Reset() {
        const int64_t kept = measured_;
        *this = HeadsetRate{};
        measured_ = kept;  // the headset is the same one: its last rate stands until a new one is measured
    }

    // xrWaitFrame returned at `nowNs` and says `claimedNs`. Returns the period to work with.
    int64_t Step(int64_t nowNs, int64_t claimedNs) {
        claimed_ = claimedNs;
        const int64_t gap = nowNs - last_;
        const bool first = last_ == 0;
        last_ = nowNs;
        if (first) return Period();
        if (gap <= 0 || gap > kGap) {
            n_ = at_ = agree_ = 0;
            return Period();
        }
        gap_[at_] = gap;
        at_ = (at_ + 1) % kKept;
        n_ = std::min(n_ + 1, kKept);
        if (n_ < kLeast) return Period();
        const int64_t found = Look();
        if (!found) {
            agree_ = 0;
            return Period();
        }
        agree_ = Near(found, candidate_, 15) ? agree_ + 1 : 1;
        candidate_ = found;
        if (agree_ >= kAgree) measured_ = found;
        return Period();
    }

    // What was measured, or the runtime's word: before there is a measure, and where the two agree.
    int64_t Period() const { return measured_ == 0 || Same() ? claimed_ : measured_; }
    int64_t MeasuredNs() const { return measured_; }  // 0: not yet
    bool Differs() const { return measured_ != 0 && claimed_ > 0 && !Same(); }

private:
    // Within so many thousandths.
    static bool Near(int64_t a, int64_t b, int64_t thousandths) { return b > 0 && std::llabs(a - b) * 1000 <= b * thousandths; }

    bool Same() const { return Near(measured_, claimed_, 30) || Near(measured_, claimed_ * 2, 30) || Near(measured_, claimed_ * 3, 30); }

    // The period the kept intervals show; 0: no clean beat.
    int64_t Look() const {
        int64_t sorted[kKept];
        std::copy(gap_, gap_ + n_, sorted);
        std::nth_element(sorted, sorted + n_ / 2, sorted + n_);
        const int64_t middle = sorted[n_ / 2];
        if (middle < kShortest || middle > kLongest) return 0;
        int64_t sum = 0;
        int close = 0;
        for (int i = 0; i < n_; ++i) {
            if (!Near(gap_[i], middle, 200)) continue;
            sum += gap_[i];
            ++close;
        }
        if (close * 10 < n_ * 7) return 0;
        const int64_t mean = sum / close;
        for (const int64_t hz : {60, 72, 80, 90, 120, 144, 165}) {
            const int64_t usual = 1'000'000'000 / hz;
            if (Near(mean, usual, 15)) return usual;
        }
        return mean;
    }

    int64_t gap_[kKept] = {};
    int n_ = 0, at_ = 0, agree_ = 0;
    int64_t last_ = 0, claimed_ = 0, candidate_ = 0, measured_ = 0;
};

}  // namespace rv::pace
