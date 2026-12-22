#pragma once
// The game waiting on the CPU for a fence signal the mod keeps back (SignalHold.h), told within a few milliseconds.
//
// Run58 and run60 (2026-12-22): when the scene gets heavy the game now and then waits for work of the SAME frame, by
// reading a fence again and again, before it presents. Its signal is held until the Present, so nothing moved until
// the 100 ms limit let it go: a frozen tenth of a second (docs/NATIVE-STEREO-RESEARCH.md 8w, docs/DROPOUTS.md).
//
// The sign: the game reads a fence again and again, submits nothing meanwhile, and the fence HAS reached every value
// that was let through. Then only a value we keep can be what it reads for. While it has not, the game waits for the
// GPU, as it would without the mod: the clock starts after that.
//
// It may also read the fence only to look what is done yet (a ring buffer does, at every allocation). How long that
// goes on in good frames is learned, and the limit is just over it. What a release was, the reads cannot say; the next
// one can: it comes later on purpose. If the game's pause grew with it, the game was waiting for us, and from then on
// it is let go at the limit (every kCheck-th later again, to be sure). If the pause ended when it would have anyway,
// that long is normal here: learned. So a wrong guess costs one or two right eyes, never every frame's. (The first
// version learned from the pauses the 100 ms limit had ended: "good frames" of 87 to 134 ms, run61.)
//
// A second limit, for a wait we cannot see (an event, another thread in between): nothing submitted for much longer
// than good frames ever are quiet, with signals held.
//
// Times in any one unit (the caller's ticks), `perMs` of them a millisecond. Any thread. The lock guards the few
// numbers here only, never a call out.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace rv::nstereo {

class StallWatch {
public:
    static constexpr double kLeastMs = 3.0, kMostMs = 60.0;  // the limit on reading stays between these
    static constexpr double kPlusMs = 1.0;    // ... this much over the longest of the good frames
    static constexpr double kGapMs = 3.0;     // reads further apart are not one wait (a thread that was not running)
    static constexpr uint32_t kReads = 6;     // the fewest reads that are a wait
    static constexpr double kKeep = 0.997;    // a frame's share of what is learned that stays (half in ~230 frames)
    static constexpr double kLaterOver = 1.5, kLaterPlusMs = 2.0, kLaterMostMs = 8.0;  // the one that asks: later by this
    static constexpr int kAskFrames = 60;     // a release is remembered this long
    static constexpr int kCheck = 8;
    static constexpr double kQuietLeastMs = 30.0, kQuietMostMs = 100.0, kQuietOver = 2.0, kQuietPlusMs = 5.0;

    // One fence's reads (the caller keeps one per fence).
    struct Spin {
        std::atomic<int64_t> last{0};
        std::atomic<uint32_t> reads{0}, work{0};
    };

    explicit StallWatch(double perMs = 1.0) : perMs_(perMs) {}
    void SetRate(double perMs) { perMs_.store(perMs, std::memory_order_relaxed); }

    // The game submitted lists or signalled a fence on the queue, or presents. `held`: signals were held until now.
    void Work(int64_t now, bool held = true) {
        const int64_t last = work_.exchange(now, std::memory_order_acq_rel);
        const int64_t from = from_.exchange(now, std::memory_order_acq_rel);
        works_.fetch_add(1, std::memory_order_acq_rel);  // every wait up to here is over
        const int64_t read = read_.exchange(0, std::memory_order_acq_rel);
        const int64_t released = released_.exchange(0, std::memory_order_acq_rel);
        if (!last) return;
        if (!released) {
            Most(readNow_, read);
            if (held) Most(quietNow_, now - last);
            if (asking_.load(std::memory_order_acquire)) EndedAlone(Ms(read));
        } else if (byQuiet_.load(std::memory_order_acquire)) {
            Most(quietNow_, now - last);  // its limit doubles, up to the most: never worse than the most
        } else {
            Ended(Ms(released - from), Ms(now - from));
        }
    }

    // The game read a fence of which a signal is held. `ours`: it has reached every value let through, so only a held
    // one can be waited for. True: this is a wait for us, past the limit: let the signals go (Released first).
    bool Read(Spin& s, int64_t now, bool ours) {
        if (Awaiting()) return false;
        if (!ours) {  // the GPU is behind: not our doing
            s.reads.store(0, std::memory_order_release);
            from_.store(now, std::memory_order_release);
            return false;
        }
        const uint32_t work = works_.load(std::memory_order_acquire);
        const int64_t last = s.last.exchange(now, std::memory_order_acq_rel);
        if (!s.reads.load(std::memory_order_acquire) || s.work.load(std::memory_order_acquire) != work ||
            Ms(now - last) > kGapMs) {
            s.work.store(work, std::memory_order_release);
            s.reads.store(1, std::memory_order_release);
            return false;
        }
        if (s.reads.fetch_add(1, std::memory_order_acq_rel) + 1 < kReads) return false;
        const int64_t span = now - from_.load(std::memory_order_acquire);
        Most(read_, span);
        return Ms(span) > LimitMs();
    }
    // That wait still goes on (for the thread that releases on another's behalf).
    bool Waiting(const Spin& s, int64_t now) const {
        return s.reads.load(std::memory_order_acquire) >= kReads && !Awaiting() &&
               s.work.load(std::memory_order_acquire) == works_.load(std::memory_order_acquire) &&
               Ms(now - s.last.load(std::memory_order_acquire)) <= kGapMs && WaitedMs(now) > LimitMs();
    }
    // With signals held: nothing submitted for longer than any good frame is quiet.
    bool TooQuiet(int64_t now) const {
        return work_.load(std::memory_order_acquire) && !Awaiting() && QuietMs(now) > QuietLimitMs();
    }

    // The signals go out now, for a wait seen (`byQuiet`: for the quiet). Said before they go: the game may go on at
    // once. False: another thread is at it. NotReleased: there was nothing to let go.
    bool Released(int64_t now, bool byQuiet = false) {
        if (int64_t none = 0; !released_.compare_exchange_strong(none, now, std::memory_order_acq_rel)) return false;
        byQuiet_.store(byQuiet, std::memory_order_release);
        return true;
    }
    void NotReleased() { released_.store(0, std::memory_order_release); }
    bool Awaiting() const { return released_.load(std::memory_order_acquire) != 0; }  // released, not gone on yet

    // A frame ended (after its Work).
    void Frame() {
        std::lock_guard lock(m_);
        learned_ = (std::max)(learned_ * kKeep, Ms(readNow_.exchange(0, std::memory_order_acq_rel)));
        const double quiet = Ms(quietNow_.exchange(0, std::memory_order_acq_rel));
        quietMs_.store((std::max)(quietMs_.load(std::memory_order_relaxed) * kKeep, quiet), std::memory_order_relaxed);
        if (askFrames_ > 0 && --askFrames_ == 0) Forget();
        SetLimit();
    }
    double LearnedMs() const { return learnedSaid_.load(std::memory_order_relaxed); }
    double LimitMs() const { return limit_.load(std::memory_order_relaxed); }
    double LearnedQuietMs() const { return quietMs_.load(std::memory_order_relaxed); }
    double QuietLimitMs() const { return (std::clamp)(LearnedQuietMs() * kQuietOver + kQuietPlusMs, kQuietLeastMs, kQuietMostMs); }
    double QuietMs(int64_t now) const { return Ms(now - work_.load(std::memory_order_acquire)); }
    double WaitedMs(int64_t now) const { return Ms(now - from_.load(std::memory_order_acquire)); }
    uint64_t Stalls() const { return stalls_.load(std::memory_order_relaxed); }  // let go for reads, so far
    uint64_t Wrong() const { return wrong_.load(std::memory_order_relaxed); }    // ... of those, for nothing

private:
    double Ms(int64_t t) const { return static_cast<double>(t) / perMs_.load(std::memory_order_relaxed); }
    static void Most(std::atomic<int64_t>& to, int64_t v) {
        int64_t was = to.load(std::memory_order_relaxed);
        while (v > was && !to.compare_exchange_weak(was, v, std::memory_order_acq_rel)) {
        }
    }
    // The game went on `pauseMs` after it had stopped; we had let go at `letGoMs`.
    void Ended(double letGoMs, double pauseMs) {
        std::lock_guard lock(m_);
        stalls_.fetch_add(1, std::memory_order_relaxed);
        askFrames_ = kAskFrames;
        if (!asking_.load(std::memory_order_relaxed)) {
            asking_.store(true, std::memory_order_release);
            letGo_ = letGoMs;
            pause_ = pauseMs;
        } else if (letGoMs - letGo_ < 1.0) {  // at the limit again
            letGo_ = letGoMs;
            pause_ = pauseMs;
            --check_;
        } else if (pauseMs - pause_ < 0.5 * (letGoMs - letGo_)) {  // let go later, and it went on as before
            Normal(pauseMs);
        } else {
            sure_ = true;
            check_ = kCheck;
        }
        SetLimit();
    }
    // It read for `readMs` and went on without a release.
    void EndedAlone(double readMs) {
        std::lock_guard lock(m_);
        if (!asking_.load(std::memory_order_relaxed) || readMs <= letGo_) return;
        Normal(readMs);
        SetLimit();
    }
    void Normal(double ms) {
        wrong_.fetch_add(1, std::memory_order_relaxed);
        learned_ = (std::max)(learned_, ms);
        Forget();
    }
    void Forget() {
        asking_.store(false, std::memory_order_release);
        sure_ = false;
        askFrames_ = check_ = 0;
    }
    void SetLimit() {
        double limit = (std::clamp)(learned_ + kPlusMs, kLeastMs, kMostMs);
        if (asking_.load(std::memory_order_relaxed) && !(sure_ && check_ > 0)) {
            limit = (std::max)(limit, letGo_);
            limit = (std::min)({limit * kLaterOver + kLaterPlusMs, limit + kLaterMostMs, kMostMs});
        }
        limit_.store(limit, std::memory_order_relaxed);
        learnedSaid_.store(learned_, std::memory_order_relaxed);
    }

    std::atomic<double> perMs_, limit_{kLeastMs}, learnedSaid_{0}, quietMs_{0};
    std::atomic<int64_t> work_{0};      // the last thing submitted
    std::atomic<int64_t> from_{0};      // ... or the last read that found the GPU behind
    std::atomic<int64_t> read_{0}, readNow_{0}, quietNow_{0};  // the longest of this pause; of this frame
    std::atomic<int64_t> released_{0};  // when, until the game goes on
    std::atomic<bool> byQuiet_{false}, asking_{false};
    std::atomic<uint32_t> works_{0};
    std::atomic<uint64_t> stalls_{0}, wrong_{0};
    std::mutex m_;
    double learned_ = 0, letGo_ = 0, pause_ = 0;  // `asking_`: the release remembered
    bool sure_ = false;                           // the game does wait for us
    int check_ = 0, askFrames_ = 0;
};

}  // namespace rv::nstereo
