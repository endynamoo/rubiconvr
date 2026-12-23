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
// What counts is the time it READS: from one read to the next, where they come within kNearMs (run58's waits: 240 reads in 100 ms). Until
// 2026-12-22's evening it was the time since the last submit: in a mission the game computes 10 to 80 ms before it submits again, and
// the first six looks it then took were called a wait. 170 of run77's 1806 frames and 52 of run78's 2375 lost their right eye to that;
// where the log has both, the game had read for 0.2 to 1.0 ms when it was let go after "8.5 to 79 ms" (docs/DROPOUTS.md 8).
//
// A thread that sleeps between two reads (Sleep(1), 1 to 16 ms: Windows 11 takes the fine timer from a program that is not in front)
// is told from one that computes by its processor time: kSleeps sleeps and kPollMs, and it ran for less than kIdleShare of them.
//
// It may also read the fence only to look what is done yet (a ring buffer does, at every allocation). How long that
// goes on in good frames is learned, and the limit is just over it. What a release was, the reads cannot say; the next
// one can: it comes later on purpose. If the game's pause grew with it, the game was waiting for us, and from then on
// it is let go at the limit (every kCheck-th later again, to be sure). If the pause ended when it would have anyway,
// that long is normal here: learned. So a wrong guess costs one or two right eyes, never every frame's. (The first
// version learned from the pauses the 100 ms limit had ended: "good frames" of 87 to 134 ms, run61.)
//
// A second limit, for a wait we cannot see (an event, another thread in between): nothing submitted for kQuietLeastMs with signals held.
// A frame that computes for longer without us (a heavy scene, every frame) must not lose every right eye, so this one learns too, but only
// from pauses that ended with NO release: kQuietPlusMs over the longest. A pause that a release ended proves nothing (run79: the limit had
// taught itself up to 100 ms from those, and stood there for most of a mission). When it lets go again (kRowAt times), the next one
// comes kQuietAskMs later, once: the pause grew with it, then the game waits for us, and it is not asked again for kSureFrames.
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
    static constexpr double kGapMs = 17.0;    // reads further apart are not one wait (a sleep on the coarse timer: 15.6)
    static constexpr double kStillMs = 3.0;   // read after read: this long without one, and it is over
    static constexpr uint32_t kReads = 6;     // the fewest reads that are a wait
    static constexpr double kNearMs = 1.0;    // the time between two reads counts up to here
    static constexpr uint32_t kSleeps = 3;    // a wait of reads further apart: so many times,
    static constexpr double kPollMs = 15.0, kIdleShare = 0.25;  // ... over this long, running for this share of it at most
    static constexpr double kKeep = 0.997;    // a frame's share of what is learned that stays (half in ~230 frames)
    static constexpr double kLaterOver = 1.5, kLaterPlusMs = 2.0, kLaterMostMs = 8.0;  // the one that asks: later by this
    static constexpr int kAskFrames = 60;     // a release is remembered this long
    static constexpr int kCheck = 8;
    static constexpr double kQuietLeastMs = 30.0, kQuietMostMs = 100.0, kQuietPlusMs = 5.0, kQuietAskMs = 15.0;
    static constexpr int kRowAt = 3, kRowFrames = 600;  // so many let go for the quiet, none of them so many frames after the one before
    static constexpr int kSureFrames = 3000;

    // The reading thread's own processor time, in the units of `all` (NsReplay.cpp: QueryThreadCycleTime and __rdtsc). Asked for only
    // where a run of reads begins and after a gap over kNearMs.
    struct Clock {
        uint64_t ran = 0, all = 0;
        uint32_t thread = 0;
    };
    using ClockOf = Clock (*)();

    // One fence's reads (the caller keeps one per fence).
    struct Spin {
        std::atomic<int64_t> from{0}, last{0};  // the first of the reads that hang together, the newest
        std::atomic<int64_t> readFor{0};        // ... the time from one to the next, where that is short
        std::atomic<uint32_t> reads{0}, work{0};
        std::atomic<uint64_t> ranFrom{0}, allFrom{0};  // the thread's clock at the first of them
        std::atomic<uint32_t> thread{0}, sleeps{0};    // gaps over kNearMs
        std::atomic<bool> idle{false};                 // it slept in them
    };

    explicit StallWatch(double perMs = 1.0) : perMs_(perMs) {}
    void SetRate(double perMs) { perMs_.store(perMs, std::memory_order_relaxed); }

    // The game submitted lists or signalled a fence on the queue, or presents. `held`: signals were held until now.
    void Work(int64_t now, bool held = true) {
        const int64_t last = work_.exchange(now, std::memory_order_acq_rel);
        const int64_t from = from_.load(std::memory_order_acquire);
        works_.fetch_add(1, std::memory_order_acq_rel);  // every wait up to here is over
        const int64_t read = read_.exchange(0, std::memory_order_acq_rel);
        const int64_t released = released_.exchange(0, std::memory_order_acq_rel);
        if (!last) return;
        if (!released) {
            Most(readNow_, read);
            if (held) Most(quietNow_, now - last);
            if (asking_.load(std::memory_order_acquire)) EndedAlone(Ms(read));
        } else if (byQuiet_.load(std::memory_order_acquire)) {
            QuietEnded(Ms(released - last), Ms(now - last));
        } else {
            Ended(Ms(released - from), Ms(now - from));
        }
    }

    // The game read a fence of which a signal is held. `ours`: it has reached every value let through, so only a held
    // one can be waited for. True: this is a wait for us, past the limit: let the signals go (Released first).
    bool Read(Spin& s, int64_t now, bool ours, ClockOf clock = nullptr) {
        if (Awaiting()) return false;
        if (!ours) {  // the GPU is behind: not our doing
            s.reads.store(0, std::memory_order_release);
            return false;
        }
        const uint32_t work = works_.load(std::memory_order_acquire);
        const int64_t last = s.last.exchange(now, std::memory_order_acq_rel);
        if (!s.reads.load(std::memory_order_acquire) || s.work.load(std::memory_order_acquire) != work ||
            Ms(now - last) > kGapMs) {
            s.work.store(work, std::memory_order_release);
            s.from.store(now, std::memory_order_release);
            s.readFor.store(0, std::memory_order_release);
            s.sleeps.store(0, std::memory_order_release);
            s.idle.store(false, std::memory_order_release);
            const Clock c = clock ? clock() : Clock{};
            s.ranFrom.store(c.ran, std::memory_order_release);
            s.allFrom.store(c.all, std::memory_order_release);
            s.thread.store(c.thread, std::memory_order_release);
            s.reads.store(1, std::memory_order_release);
            return false;
        }
        if (now > last && Ms(now - last) <= kNearMs) {
            s.readFor.fetch_add(now - last, std::memory_order_acq_rel);
        } else if (now > last && clock) {
            s.sleeps.fetch_add(1, std::memory_order_acq_rel);
            const Clock c = clock();
            const double all = static_cast<double>(c.all - s.allFrom.load(std::memory_order_acquire));
            s.idle.store(c.thread == s.thread.load(std::memory_order_acquire) && all > 0 &&
                             static_cast<double>(c.ran - s.ranFrom.load(std::memory_order_acquire)) <= all * kIdleShare,
                         std::memory_order_release);
        }
        const uint32_t reads = s.reads.fetch_add(1, std::memory_order_acq_rel) + 1;
        const int64_t readFor = s.readFor.load(std::memory_order_acquire);
        const bool slept = Slept(s, now);
        if (reads < kReads && !slept) return false;
        const int64_t waited = slept ? now - s.from.load(std::memory_order_acquire) : readFor;
        Most(read_, waited);
        if (Ms(waited) <= LimitMs()) return false;
        from_.store(now - waited, std::memory_order_release);
        return true;
    }
    // That wait still goes on (for the thread that releases on another's behalf).
    bool Waiting(const Spin& s, int64_t now) const {
        if (Awaiting() || s.work.load(std::memory_order_acquire) != works_.load(std::memory_order_acquire)) return false;
        const double since = Ms(now - s.last.load(std::memory_order_acquire));
        if (since <= kGapMs && Slept(s, now) && SpanMs(s, now) > LimitMs()) return true;
        return since <= kStillMs && s.reads.load(std::memory_order_acquire) >= kReads && ReadMs(s) > LimitMs();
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
        if (quietSure_ > 0) --quietSure_;
        if (rowFrames_ > 0 && --rowFrames_ == 0) row_ = 0;
        if (quiet > quietLetGo_ && quietAsk_) row_ = 0, quietAsk_ = false;  // the later one was not needed: that long is normal
        if (row_ >= kRowAt && !quietSure_) quietAsk_ = true;
        SetQuiet();
        if (askFrames_ > 0 && --askFrames_ == 0) Forget();
        SetLimit();
    }
    double LearnedMs() const { return learnedSaid_.load(std::memory_order_relaxed); }
    double LimitMs() const { return limit_.load(std::memory_order_relaxed); }
    double LearnedQuietMs() const { return quietMs_.load(std::memory_order_relaxed); }
    double QuietLimitMs() const { return quietLimit_.load(std::memory_order_relaxed); }
    // How long after the newest release for the quiet the game submitted again (-1: none yet), and how many there were.
    double AfterQuietMs() const { return afterQuiet_.load(std::memory_order_relaxed); }
    uint64_t Quiets() const { return quiets_.load(std::memory_order_relaxed); }
    double QuietMs(int64_t now) const { return Ms(now - work_.load(std::memory_order_acquire)); }
    double ReadMs(const Spin& s) const { return Ms(s.readFor.load(std::memory_order_acquire)); }  // from read to read, the near ones
    double SpanMs(const Spin& s, int64_t now) const { return Ms(now - s.from.load(std::memory_order_acquire)); }
    // How long after the newest release for reads the game submitted again (-1: none yet).
    double AfterMs() const { return after_.load(std::memory_order_relaxed); }
    uint64_t Stalls() const { return stalls_.load(std::memory_order_relaxed); }  // let go for reads, so far
    uint64_t Wrong() const { return wrong_.load(std::memory_order_relaxed); }    // ... of those, for nothing

private:
    double Ms(int64_t t) const { return static_cast<double>(t) / perMs_.load(std::memory_order_relaxed); }
    bool Slept(const Spin& s, int64_t now) const {
        return s.sleeps.load(std::memory_order_acquire) >= kSleeps && s.idle.load(std::memory_order_acquire) && SpanMs(s, now) > kPollMs;
    }
    static void Most(std::atomic<int64_t>& to, int64_t v) {
        int64_t was = to.load(std::memory_order_relaxed);
        while (v > was && !to.compare_exchange_weak(was, v, std::memory_order_acq_rel)) {
        }
    }
    // The game went on `pauseMs` after it had stopped; we had let go at `letGoMs`.
    void Ended(double letGoMs, double pauseMs) {
        std::lock_guard lock(m_);
        stalls_.fetch_add(1, std::memory_order_relaxed);
        after_.store(pauseMs - letGoMs, std::memory_order_relaxed);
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
    // Nothing was submitted for `pauseMs`; let go for the quiet at `letGoMs`. Nothing is learned but by asking.
    void QuietEnded(double letGoMs, double pauseMs) {
        std::lock_guard lock(m_);
        quiets_.fetch_add(1, std::memory_order_relaxed);
        afterQuiet_.store(pauseMs - letGoMs, std::memory_order_relaxed);
        row_ = (std::min)(row_ + 1, kRowAt);
        rowFrames_ = kRowFrames;
        if (quietAsk_ && letGoMs > quietLetGo_ + 1.0) {
            quietAsk_ = false;
            row_ = 0;
            if (pauseMs - quietPause_ < 0.5 * (letGoMs - quietLetGo_)) Most(quietNow_, Ticks(pauseMs));  // it did not wait for us
            else quietSure_ = kSureFrames;
        } else {
            quietLetGo_ = letGoMs;
            quietPause_ = pauseMs;
        }
        SetQuiet();
    }
    void SetQuiet() {
        const double limit = (std::clamp)(LearnedQuietMs() + kQuietPlusMs, kQuietLeastMs, kQuietMostMs);
        quietLimit_.store(quietAsk_ ? (std::min)(limit + kQuietAskMs, kQuietMostMs) : limit, std::memory_order_relaxed);
    }
    int64_t Ticks(double ms) const { return static_cast<int64_t>(ms * perMs_.load(std::memory_order_relaxed)); }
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

    std::atomic<double> perMs_, limit_{kLeastMs}, learnedSaid_{0}, quietMs_{0}, after_{-1}, quietLimit_{kQuietLeastMs}, afterQuiet_{-1};
    std::atomic<int64_t> work_{0};      // the last thing submitted
    std::atomic<int64_t> from_{0};      // when the wait last let go would have begun, had it only been reads
    std::atomic<int64_t> read_{0}, readNow_{0}, quietNow_{0};  // the longest of this pause; of this frame
    std::atomic<int64_t> released_{0};  // when, until the game goes on
    std::atomic<bool> byQuiet_{false}, asking_{false};
    std::atomic<uint32_t> works_{0};
    std::atomic<uint64_t> stalls_{0}, wrong_{0}, quiets_{0};
    std::mutex m_;
    double learned_ = 0, letGo_ = 0, pause_ = 0;  // `asking_`: the release remembered
    bool sure_ = false;                           // the game does wait for us
    int check_ = 0, askFrames_ = 0;
    double quietLetGo_ = 0, quietPause_ = 0;  // the newest release for the quiet that was not asked for
    int row_ = 0, rowFrames_ = 0, quietSure_ = 0;
    bool quietAsk_ = false;
};

}  // namespace rv::nstereo
