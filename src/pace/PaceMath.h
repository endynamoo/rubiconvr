#pragma once

// Frame pacing: ONE game frame per headset frame, in phase with the headset (rubiconvr_pace.txt).
//
// Why (run49, 2026-12-22): the game ran 120 frames a second, the headset 72. Each headset frame then showed a
// game frame that had advanced by one or by two game steps in turn (8.3 or 16.7 ms of the AC's travel): the
// world's place in the headset jumped back and forth ("the camera ping-pongs") whenever the AC moved, and
// the runtime's reprojection, which only turns the image, cannot hide a step in position. The faster native
// stereo got, the more game frames there were and the plainer the beat.
//
// The rule: the game's Present (our hook in dxgi.dll, render/PresentHook.cpp) is held, after the frame's
// images were queued and the game's own Present returned, until a RELEASE time chosen so that the NEXT
// frame's images are finished on the GPU `lead` before the XR thread next picks a pair to submit:
//
//     release = pick - lead - frame        on the grid of the headset's picks (one a period)
//
// - `pick`: when the XR thread takes the newest pair, once a headset frame, right after xrWaitFrame and
//   xrBeginFrame. Its times are followed by a phase lock (PhaseLock: a grid one period apart, pulled an
//   eighth of the way to each pick, so one late wake never moves it).
// - `frame`: measured, from a release to the moment that frame's work is done on the game's present queue (a
//   fence signalled after the frame's last copy; FrameTime keeps its mean and its spread).
// - `lead`: how long before the pick the frame should be done: 1 ms + twice the frame time's spread, 1..3 ms
//   (`lead <ms>` in the file fixes it).
// The grid point taken is the one nearest to the last release + one period: on time, the game is released
// exactly one period after the last release; late (a hitch), at once, and the next frame is back on the grid.
// A game slower than the headset (its own frame longer than a period) is NEVER held, so the cap is exactly
// the headset's rate and never below it; the headset's own rate is never touched. No hold without fresh
// headset frames (no session, a stalled XR thread, a menu before the session runs) and never longer than one
// period + 2 ms.
//
// `buffer` in the file (run61, 2026-12-22): the hold above aims at one phase, and the headset takes the NEWEST
// finished pair. In play the game's frame ends anywhere within a few ms of that, and at 120 fps on a 120 Hz
// headset the game has no time left to catch up with, so frames end just before a pick or just after it: two in
// one interval (the older is never shown) and none in the next (the pair before it is shown twice). With
// `buffer` a finished pair is not passed over for a newer one: it is shown next, and ONE newer pair may wait for
// the headset frame after (PickPair); and a late game is released at once until it is back on its schedule, never
// held for the next grid point (PlanSteady). See "The one-pair buffer" below.
//
// Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author) caps at the headset's rate too
// (src/xr/FpsCap.h, HeadTracking.cpp PaceGamePresent): from it come the rule "a cap AT the headset's rate,
// never lower, never dynamic", the timer-then-spin wait (TimerPart100ns, copied) and the grid that starts
// again after a hitch instead of catching up (its Pacer). Genkō's grid runs free (it did not know when a
// frame is done on the GPU); here that moment is measured with a fence, so the grid is locked to the headset.
//
// Pure (no Windows, D3D or OpenXR code): tests/pace_selftest.cpp. Times are nanoseconds of one clock.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "pace/LongFrame.h"

namespace rv::pace {

inline constexpr const wchar_t* kFile = L"rubiconvr_pace.txt";

inline constexpr int64_t kUs = 1000;
inline constexpr int64_t kMs = 1000000;
inline constexpr int64_t kWatchdogNs = 2 * kMs;   // a hold is never longer than one period + this
inline constexpr int64_t kLeadMinNs = 1 * kMs;    // the measured lead's range
inline constexpr int64_t kLeadMaxNs = 3 * kMs;
inline constexpr int64_t kLeadMostNs = 10 * kMs;  // `lead <ms>` at most
inline constexpr int kAheadMax = 3;               // headset frames the pose is predicted ahead, at most
inline constexpr int kMeasureFrames = 8;          // frames measured before the first hold

// ---- rubiconvr_pace.txt ----------------------------------------------------------------------------
// No file: on, the lead measured, a line every 5 s. Words (any order, `#` starts a comment):
//   on | off         the pacing
//   lead <ms>|auto   how long before the headset's pick the frame should be done (0..10 ms)
//   log              the line every second
//   ahead on|off     the game's camera gets the head pose predicted for the headset frame that will show
//                    the image (on), or for the headset's current frame as before (off)
//   buffer on|off    one finished pair may wait for the next headset frame, so none is passed over, and a late
//                    game is never held (on); or the newest finished pair, as before (off, the default)

struct Settings {
    bool on = true;
    int64_t leadNs = -1;  // -1: measured
    bool log = false;
    bool ahead = true;
    bool buffer = false;
    double longMs = 0;  // `long`: a log line for each game frame over this (pace/LongFrame.h); 0: off

    bool operator==(const Settings& o) const {
        return on == o.on && leadNs == o.leadNs && log == o.log && ahead == o.ahead && buffer == o.buffer &&
               longMs == o.longMs;
    }
};

inline bool OnOff(std::string_view w, bool* value) {
    if (w == "on" || w == "1" || w == "true" || w == "yes") return *value = true, true;
    if (w == "off" || w == "0" || w == "false" || w == "no") return *value = false, true;
    return false;
}

inline Settings Parse(bool there, std::string_view text) {
    Settings s;
    if (!there) return s;
    std::string words[32];
    int n = 0;
    bool comment = false;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty() && n < 32) words[n++] = cur;
        cur.clear();
    };
    for (char c : text) {
        if (c == '#') comment = true;
        if (c == '\n') comment = false;
        if (comment || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '=' || c == ':' || c == ',') {
            flush();
            continue;
        }
        cur += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    flush();
    for (int i = 0; i < n; ++i) {
        const std::string& w = words[i];
        bool b = false;
        if (w == "lead" && i + 1 < n) {
            const std::string& v = words[++i];
            if (v == "auto") {
                s.leadNs = -1;
            } else {
                char* end = nullptr;
                const double ms = std::strtod(v.c_str(), &end);
                if (end != v.c_str() && *end == '\0' && ms >= 0.0 && ms <= static_cast<double>(kLeadMostNs / kMs))
                    s.leadNs = static_cast<int64_t>(ms * static_cast<double>(kMs) + 0.5);
            }
        } else if (w == "ahead" && i + 1 < n) {
            if (OnOff(words[i + 1], &b)) s.ahead = b, ++i;
        } else if (w == "buffer") {  // alone: on
            s.buffer = true;
            if (i + 1 < n && (words[i + 1] == "on" || words[i + 1] == "off")) s.buffer = words[++i] == "on";
        } else if (w == "long") {  // alone: the usual limit; or ms, on, off
            s.longMs = longframe::kDefaultMs;
            if (i + 1 < n) {
                const std::string& v = words[i + 1];
                char* end = nullptr;
                const double ms = std::strtod(v.c_str(), &end);
                if (v == "on" || v == "off") {
                    if (words[++i] == "off") s.longMs = 0;
                } else if (end != v.c_str() && *end == '\0') {  // taken in any case: a 0 left over would mean "pacing off"
                    s.longMs = !(ms > 0) ? 0 : ms < longframe::kLeastMs ? longframe::kLeastMs : ms > longframe::kMostMs ? longframe::kMostMs : ms;
                    ++i;
                }
            }
        } else if (w == "log") {
            s.log = true;
        } else if (OnOff(w, &b)) {
            s.on = b;
        }
    }
    return s;
}

// ---- The headset's grid ----------------------------------------------------------------------------

// 10..500 Hz.
inline bool PeriodValid(int64_t periodNs) { return periodNs >= 2 * kMs && periodNs <= 100 * kMs; }

inline int64_t FloorDiv(int64_t a, int64_t b) {
    const int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}
// The grid point (g0 + k * period) nearest to x, and the first one at or after x.
inline int64_t NearestGrid(int64_t g0, int64_t period, int64_t x) {
    return g0 + FloorDiv(x - g0 + period / 2, period) * period;
}
inline int64_t FirstGridAtOrAfter(int64_t g0, int64_t period, int64_t x) {
    return g0 + FloorDiv(x - g0 + period - 1, period) * period;
}

// What the XR thread publishes for the Present thread: the grid of its picks.
struct Grid {
    int64_t anchorNs = 0;  // a point of the grid (the newest pick, filtered)
    int64_t periodNs = 0;  // the headset's frame period, as measured (HeadsetRate.h)
    int64_t lastNs = 0;    // the newest pick itself (stale: the XR thread stalled or the session stopped)
    uint32_t showing = 0;  // 1: the session is running and the game's image is in the headset
};

// The XR thread's: follows its own pick times. The grid keeps the runtime's period and is pulled an eighth
// of the way to each pick; it starts again from the pick when the period changes (72 -> 90 Hz), after more
// than `kMissedMost` missed frames, or when a pick comes more than half a period early.
class PhaseLock {
public:
    static constexpr int64_t kMissedMost = 4;

    // One pick. Returns how far it was from the grid (ns; 0 on a restart).
    int64_t Update(int64_t pickNs, int64_t periodNs) {
        if (!PeriodValid(periodNs)) {
            have_ = false;
            return 0;
        }
        const bool samePeriod = have_ && std::llabs(periodNs - period_) * 100 <= period_;
        const int64_t n = samePeriod ? FloorDiv(pickNs - anchor_ + periodNs / 2, periodNs) : 0;
        last_ = pickNs;
        if (!samePeriod || n < 1 || n > kMissedMost) {
            have_ = true;
            anchor_ = pickNs;
            period_ = periodNs;
            ++restarts_;
            return 0;
        }
        period_ = periodNs;
        const int64_t expected = anchor_ + n * periodNs;
        const int64_t err = pickNs - expected;
        anchor_ = expected + err / 8;
        return err;
    }
    void Reset() { have_ = false; }
    bool Have() const { return have_; }
    uint64_t Restarts() const { return restarts_; }
    Grid Get(bool showing) const {
        Grid g;
        if (!have_) return g;
        g.anchorNs = anchor_;
        g.periodNs = period_;
        g.lastNs = last_;
        g.showing = showing ? 1u : 0u;
        return g;
    }

private:
    bool have_ = false;
    int64_t anchor_ = 0, period_ = 0, last_ = 0;
    uint64_t restarts_ = 0;
};

// ---- The game's frame time -------------------------------------------------------------------------

// From a release to that frame's work done on the GPU: a running mean and mean deviation (an eighth of each
// new frame). A frame of 100 ms or more (a load, a hitch) is not a measurement.
class FrameTime {
public:
    void Add(int64_t ns) {
        if (ns <= 0 || ns >= 100 * kMs) return;
        if (n_ == 0) {
            mean_ = ns;
            dev_ = 0;
        } else {
            const int64_t d = ns - mean_;
            mean_ += d / 8;
            dev_ += (std::llabs(d) - dev_) / 8;
        }
        ++n_;
    }
    void Reset() { n_ = 0, mean_ = 0, dev_ = 0; }
    bool Ready() const { return n_ >= static_cast<uint64_t>(kMeasureFrames); }
    int64_t MeanNs() const { return mean_; }
    int64_t DevNs() const { return dev_; }
    uint64_t Count() const { return n_; }

private:
    uint64_t n_ = 0;
    int64_t mean_ = 0, dev_ = 0;
};

// The lead: the file's, else 1 ms + twice the frame time's spread, within 1..3 ms.
inline int64_t LeadNs(const Settings& s, int64_t devNs) {
    if (s.leadNs >= 0) return s.leadNs > kLeadMostNs ? kLeadMostNs : s.leadNs;
    const int64_t lead = kLeadMinNs + 2 * (devNs > 0 ? devNs : 0);
    return lead > kLeadMaxNs ? kLeadMaxNs : lead;
}

// ---- The hold --------------------------------------------------------------------------------------

enum class Why : int {
    Held = 0,     // released on the grid
    Late,         // the grid point had passed: released at once (the next frame is back on the grid)
    Off,          // rubiconvr_pace.txt says off
    NoHeadset,    // no session running, or the game's image is not in the headset
    Stalled,      // no headset frame for 2.5 periods: the XR thread stalled
    Measuring,    // the frame time is not known yet
    Slow,         // the game's own frame took longer than a headset period: never held
};
inline constexpr int kWhyCount = 7;

inline const char* WhyName(Why w) {
    switch (w) {
        case Why::Held: return "held on the headset's grid";
        case Why::Late: return "late, released at once";
        case Why::Off: return "off";
        case Why::NoHeadset: return "no game image in the headset";
        case Why::Stalled: return "the XR thread stalled";
        case Why::Measuring: return "measuring the frame time";
        case Why::Slow: return "the game is slower than the headset: not held";
    }
    return "?";
}

struct HoldIn {
    bool on = true;
    Grid grid;
    int64_t nowNs = 0;          // the game's Present has returned
    int64_t prevReleaseNs = 0;  // when the last frame was released (0: none)
    int64_t frameNs = 0;        // the measured frame time (0: not known yet)
    int64_t leadNs = 0;
};

struct Hold {
    int64_t holdNs = 0;      // how long this Present is held (0: not at all)
    int64_t releaseNs = 0;   // nowNs + holdNs
    int64_t pickNs = 0;      // the headset pick the NEXT frame is aimed at (0 when not on the grid)
    Why why = Why::NoHeadset;
};

inline Hold PlanHold(const HoldIn& in) {
    Hold h;
    h.releaseNs = in.nowNs;
    const Grid& g = in.grid;
    if (!in.on) return h.why = Why::Off, h;
    if (!PeriodValid(g.periodNs) || !g.showing) return h.why = Why::NoHeadset, h;
    const int64_t T = g.periodNs;
    // The watchdog: with no headset frame for two and a half periods, nothing is held.
    if (in.nowNs - g.lastNs > T * 5 / 2 || in.nowNs < g.lastNs - T) return h.why = Why::Stalled, h;
    if (in.frameNs <= 0) return h.why = Why::Measuring, h;
    const int64_t cycle = in.prevReleaseNs ? in.nowNs - in.prevReleaseNs : 0;
    // Never below the headset's rate: a frame that took the game longer than a period on its own is not held.
    if (cycle > T) return h.why = Why::Slow, h;
    // The releases' grid: each a frame time and the lead before a pick.
    const int64_t r0 = g.anchorNs - in.leadNs - in.frameNs;
    int64_t target = in.prevReleaseNs ? NearestGrid(r0, T, in.prevReleaseNs + T)
                                      : FirstGridAtOrAfter(r0, T, in.nowNs);
    // Never a whole period or more from now (the last release was early: the grid has moved since).
    if (target - in.nowNs > T) target -= T;
    h.pickNs = target + in.frameNs + in.leadNs;
    int64_t hold = target - in.nowNs;
    if (hold <= 0) return h.why = Why::Late, h;
    if (hold > T + kWatchdogNs) hold = T + kWatchdogNs;
    h.holdNs = hold;
    h.releaseNs = in.nowNs + hold;
    h.why = Why::Held;
    return h;
}

// ---- The one-pair buffer (`buffer`) -------------------------------------------------------------------
//
// Pair n is finished at some time and shown at a pick. Taking the newest each time, every pair is shown once only
// while each one ends in an interval of its own: a window of ONE period, and the hold puts the frames 1 to 3 ms
// before its end. A frame 3 ms late falls in the next interval, together with the next frame: one repeat and one
// skip. Showing them in order, with at most ONE left waiting, the window is TWO periods: the late frame is one
// repeat, the two that follow are both shown, and from then on a pair is waiting, so the next late frame costs
// nothing. The wait ends by itself when the game misses a frame (that gap is not seen either).
// The price: while a pair waits, the picture is up to one headset frame older.

// Which of the finished pairs `ids[0..n)` (0: none; any order) this headset frame shows: of those newer than
// `shown`, the oldest that leaves at most `keep` newer ones waiting (0: the newest). -1: none is new.
struct PairChoice {
    int at = -1;
    int waiting = 0;  // newer pairs left for the next headset frame
    int passed = 0;   // pairs never shown: more than `keep` were waiting (the XR thread missed headset frames)
};
inline PairChoice PickPair(const uint64_t* ids, int n, uint64_t shown, int keep) {
    PairChoice c;
    int fresh = 0;
    for (int i = 0; i < n; ++i)
        if (ids[i] > shown) ++fresh;
    if (!fresh) return c;
    c.waiting = fresh - 1 < keep ? fresh - 1 : keep;
    c.passed = fresh - 1 - c.waiting;
    for (int i = 0; i < n; ++i) {
        if (ids[i] <= shown) continue;
        int newer = 0;
        for (int k = 0; k < n; ++k)
            if (ids[k] > ids[i]) ++newer;
        if (newer == c.waiting) return c.at = i, c;
    }
    return c;
}
inline constexpr int kKeepWaiting = 1;

// The hold that goes with it. The game has a schedule: one release a period, on the same grid as PlanHold's.
// - Early: held until its slot (the cap at the headset's rate, exactly).
// - Late by less than a period: released at once, frame after frame, until it is back on its slots. PlanHold holds
//   such a frame for the NEXT grid point when it is late by more than half a period, which costs a game frame;
//   here the buffer takes the two frames that then end close together.
// - Late by a period or more: that slot is lost (`lost`: the game was slower than the headset; one repeat each).
// The grid's phase follows the measured frame time slowly (kPhaseStepNs a frame), so one slow frame does not move
// the releases, and with them the game's own steps.
inline constexpr int64_t kPhaseStepNs = 50 * kUs;

struct Steady {
    bool have = false;
    int64_t slotNs = 0;    // the last release's slot
    int64_t phaseNs = 0;   // lead + frame time, followed slowly
    uint64_t lost = 0;     // slots the game missed, since the start
    void Reset() { have = false; }
};

inline Hold PlanSteady(const HoldIn& in, Steady* s) {
    Hold h;
    h.releaseNs = in.nowNs;
    const Grid& g = in.grid;
    auto none = [&](Why w) { return s->Reset(), h.why = w, h; };
    if (!in.on) return none(Why::Off);
    if (!PeriodValid(g.periodNs) || !g.showing) return none(Why::NoHeadset);
    const int64_t T = g.periodNs;
    if (in.nowNs - g.lastNs > T * 5 / 2 || in.nowNs < g.lastNs - T) return none(Why::Stalled);
    if (in.frameNs <= 0) return none(Why::Measuring);
    const int64_t want = in.leadNs + in.frameNs;
    int64_t target;
    if (!s->have) {
        s->have = true;
        s->phaseNs = want;
        target = FirstGridAtOrAfter(g.anchorNs - s->phaseNs, T, in.nowNs);
    } else {
        // The short way round: a frame time one period longer is the same grid.
        int64_t d = want - s->phaseNs;
        d -= FloorDiv(d + T / 2, T) * T;
        s->phaseNs += d > kPhaseStepNs ? kPhaseStepNs : (d < -kPhaseStepNs ? -kPhaseStepNs : d);
        target = NearestGrid(g.anchorNs - s->phaseNs, T, s->slotNs + T);
        if (in.nowNs - target >= T) {
            const int64_t missed = (in.nowNs - target) / T;
            target += missed * T;
            s->lost += static_cast<uint64_t>(missed);
        }
        if (target - in.nowNs > T) target -= T;  // the grid has moved (it started again): never more than a period
    }
    s->slotNs = target;
    h.pickNs = target + want;
    const int64_t hold = target - in.nowNs;
    if (hold <= 0) return h.why = Why::Late, h;
    h.holdNs = hold;
    h.releaseNs = in.nowNs + hold;
    h.why = Why::Held;
    return h;
}

// How a wait of `remainingNs` is spent (Genkō's xr/FpsCap.h TimerPart100ns): the waitable timer for all but
// the last `spinNs` (a timer can wake late), then a spin on the clock. The timer's part in 100 ns units
// (0: spin only).
inline int64_t TimerPart100ns(int64_t remainingNs, int64_t spinNs = 500 * kUs) {
    if (remainingNs <= spinNs) return 0;
    return (remainingNs - spinNs) / 100;
}

// ---- The proof: what each headset frame got ----------------------------------------------------------

struct ShowStats {
    uint64_t headset = 0;   // headset frames with the game's image
    uint64_t fresh = 0;     // of them, with a new pair (or image)
    uint64_t once = 0;      // pairs shown for exactly one headset frame
    uint64_t repeated = 0;  // headset frames that showed the last pair again
    bool pending = false;   // the last frame had a new pair (shown once if the next one has one too)
    uint64_t marginN = 0;
    int64_t marginSum = 0, marginMin = 0, marginMax = 0;  // the frame done this long before the pick

    void Frame(bool newPair) {
        ++headset;
        if (newPair) {
            ++fresh;
            if (pending) ++once;
            pending = true;
        } else {
            ++repeated;
            pending = false;
        }
    }
    void Margin(int64_t ns) {
        marginMin = marginN ? (ns < marginMin ? ns : marginMin) : ns;
        marginMax = marginN ? (ns > marginMax ? ns : marginMax) : ns;
        marginSum += ns;
        ++marginN;
    }
    // Game frames whose pair never reached the headset.
    uint64_t Skipped(uint64_t gameFrames) const { return gameFrames > fresh ? gameFrames - fresh : 0; }
    // One game frame for every headset frame, or nearly (the pose is predicted ahead only then).
    bool Locked(uint64_t gameFrames) const {
        return headset >= 10 && once * 10 >= headset * 9 && Skipped(gameFrames) * 10 <= headset;
    }
    // With `buffer`: the game may miss frames and the pairs still come in order, each shown (`once` counts a
    // repeated pair out, and the frame before it): new pairs in most headset frames are enough.
    bool Following() const { return headset >= 10 && fresh * 10 >= headset * 7; }
    // A new period: the counts go, the last frame's state stays.
    void Next() {
        const bool p = pending;
        *this = {};
        pending = p;
    }
};

// ---- The pose's display time -------------------------------------------------------------------------

// A pair shown in headset frame k was drawn with the pose published in headset frame j: the pose should have
// been predicted k - j periods further ahead. That depth is the engine's pipeline (camera write, draw,
// render thread, Present) on the grid, a small constant: the most common value of a period is taken (when it
// holds for half the pairs or more) and only while the pacing is locked; else 0 (as before).
class PoseAhead {
public:
    void Note(int64_t ageFrames) {
        if (ageFrames < 0) return;
        ++hist_[ageFrames > kAheadMax ? kAheadMax + 1 : ageFrames];
        ++n_;
    }
    // The end of a period. Returns the frames ahead to predict from now on. `steady` (with `buffer`): a value in
    // force changes only for one that three pairs in five had (a pair that waits is one frame older).
    int Decide(bool wanted, bool locked, bool steady = false) {
        int best = 0;
        for (int i = 1; i <= kAheadMax + 1; ++i)
            if (hist_[i] > hist_[best]) best = i;
        const bool clear = n_ >= 10 && (steady && held_ > 0 ? hist_[best] * 5 >= n_ * 3 : hist_[best] * 2 >= n_);
        if (!wanted || !locked) held_ = 0;
        else if (clear) held_ = best > kAheadMax ? kAheadMax : best;
        for (uint64_t& h : hist_) h = 0;
        n_ = 0;
        return held_;
    }
    int Held() const { return held_; }

private:
    uint64_t hist_[kAheadMax + 2] = {};
    uint64_t n_ = 0;
    int held_ = 0;
};

// ---- The log line ------------------------------------------------------------------------------------

struct Summary {
    double seconds = 1.0;
    int64_t periodNs = 0;
    uint64_t gameFrames = 0;   // the game's Presents in the period
    uint64_t heldFrames = 0;
    int64_t heldSumNs = 0, heldMaxNs = 0;
    ShowStats show;
    int64_t frameNs = 0, frameDevNs = 0, leadNs = 0;
    int ahead = 0;
    Why why = Why::NoHeadset;  // the newest frame's
    bool buffer = false;       // `buffer` is on: its own part at the end of the line
    uint64_t waited = 0;       // headset frames that left a finished pair waiting for the next one
    uint64_t passed = 0;       // finished pairs never shown (more than one was waiting)
    uint64_t late = 0;         // game frames released at once, behind their slot
    uint64_t lost = 0;         // slots the game missed
    uint64_t withheld = 0;     // pairs never offered: kept back by the camera guard, or the scene stands still
};

// After "pace: ": "headset 72.0 Hz; game frames 72.0; held avg 4.81 ms (max 5.60); frame done 1.12/1.58/2.31
// ms before the submit (min/avg/max); pairs shown once 72.0, repeated 0.0, skipped 0.0 a second; ...".
inline std::string SummaryText(const Summary& s) {
    const double sec = s.seconds > 0 ? s.seconds : 1.0;
    const double ms = static_cast<double>(kMs);
    const ShowStats& w = s.show;
    char t[640];
    std::snprintf(t, sizeof(t),
                  "headset %.1f Hz; game frames %.1f; held avg %.2f ms (max %.2f); frame done %.2f/%.2f/%.2f ms "
                  "before the submit (min/avg/max); pairs shown once %.1f, repeated %.1f, skipped %.1f a second; "
                  "frame time %.2f ms (spread %.2f), lead %.2f ms, pose %d headset frame(s) ahead; %s",
                  PeriodValid(s.periodNs) ? 1e9 / static_cast<double>(s.periodNs) : 0.0,
                  static_cast<double>(s.gameFrames) / sec,
                  s.heldFrames ? static_cast<double>(s.heldSumNs) / static_cast<double>(s.heldFrames) / ms : 0.0,
                  static_cast<double>(s.heldMaxNs) / ms, static_cast<double>(w.marginMin) / ms,
                  w.marginN ? static_cast<double>(w.marginSum) / static_cast<double>(w.marginN) / ms : 0.0,
                  static_cast<double>(w.marginMax) / ms, static_cast<double>(w.once) / sec,
                  static_cast<double>(w.repeated) / sec, static_cast<double>(w.Skipped(s.gameFrames)) / sec,
                  static_cast<double>(s.frameNs) / ms, static_cast<double>(s.frameDevNs) / ms,
                  static_cast<double>(s.leadNs) / ms, s.ahead, WhyName(s.why));
    if (!s.buffer) return t;
    // The repeats no pacing can avoid: headset frames the game made no frame for.
    const uint64_t least = w.headset > s.gameFrames ? w.headset - s.gameFrames : 0;
    // Why the skipped were: passed over by the rule here, kept back, or no pair was ever made (no right eye).
    const uint64_t skipped = w.Skipped(s.gameFrames), known = s.withheld + s.passed;
    const uint64_t unmade = skipped > known ? skipped - known : 0;
    char b[512];
    std::snprintf(b, sizeof(b),
                  "; buffer ON: a pair waited for the next headset frame %.1f times a second, %.1f passed over; the "
                  "game behind its slot in %.1f frames, %.1f slots missed; the fewest repeats possible %.1f; not our rule's: %.1f pairs kept back (the camera guard), "
                  "%.1f frames without a right eye",
                  static_cast<double>(s.waited) / sec, static_cast<double>(s.passed) / sec,
                  static_cast<double>(s.late) / sec, static_cast<double>(s.lost) / sec, static_cast<double>(least) / sec,
                  static_cast<double>(s.withheld) / sec, static_cast<double>(unmade) / sec);
    return std::string(t) + b;
}

}  // namespace rv::pace
