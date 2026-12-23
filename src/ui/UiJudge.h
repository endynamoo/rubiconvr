#pragma once

// The VR UI: which render target is the game's UI target, by evidence over many frames (docs/VR-UI.md 1b, 2b).
// Pure (no Windows, D3D or OpenXR code): tests/ui_judge_selftest.cpp, on pass lists the native-stereo probe
// recorded (D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log).
//
// Why (runs 53 to 55, 2026-12-22): a target was learned for good from ONE clear to (0, 0, 0, 1) at the output's
// size. Three of the game's targets get that very clear: the UI target (U), the G-buffer's second target (every
// frame with a scene) and the scene's final image (S: at the title, where no scene is drawn into it). S, learned at
// the title, was then redirected in play: the tone map wrote the scene into our HUD texture, the game's composite
// went on reading the S of before the split, and the picture froze while the game ran.
//
// The rule. A clear only makes a target a CANDIDATE. Of what the recorded frames show, for U in every one of them
// (title, menu, garage, mission) and for no scene target:
//   for:      cleared once a frame to (0, 0, 0, 1), and drawn into with a depth-stencil bound, every frame;
//   against:  (each one alone is enough, and U never does it)
//             bound as one of several targets (the G-buffer), bound with no depth-stencil (the tone map and every
//             post pass write S so), cleared to another colour (the masks), cleared more than once a frame, bound
//             by more than kMaxThreads recording threads (S is every scene list's resting target; U is bound by
//             the thread that clears it and by the UI's recorder), bound more than kMaxBinds times a frame.
// Learned: kLearnFrames frames of "for" with nothing against, and only while exactly ONE candidate is so (two: the
// evidence says nothing, none is taken). Anything against unlearns it at once, inside the very call that shows it,
// and it must then stay clean for kCleanFrames. And whatever was learned, a bind with no depth or with several
// targets is never redirected (Bind returns false before it looks at what is learned): the scene's final write can
// not go to our texture.
//
// Lists are recorded on many threads before their order on the queue is known, and a frame's lists may be recorded
// before the last frame's Present: so nothing here needs an order. The counts are kept over windows of kWindow
// Presents, where a frame's overlap is one part in ten, and what a bind does is decided by the windows before it.
//
// Threads: Clear, Bind and Draw from any thread (atomics; adding a candidate takes a short spin lock); EndFrame,
// Take and Counts from the Present thread only.

#include <atomic>
#include <cstdint>
#include <string>

namespace rv::ui {

// What a target did that the UI's never does (bits), and why a learned one was let go.
enum Fault : uint32_t {
    kFaultNone = 0,
    kFaultManyTargets = 1u << 0,  // bound as one of several render targets
    kFaultNoDepth = 1u << 1,      // bound with no depth-stencil
    kFaultOtherClear = 1u << 2,   // cleared to another colour
    kFaultManyClears = 1u << 3,   // cleared more than once a frame
    kFaultManyThreads = 1u << 4,  // bound by many recording threads
    kFaultManyBinds = 1u << 5,    // bound very often
    kFaultQuiet = 1u << 6,        // (let go only) no longer cleared every frame
    kFaultTwo = 1u << 7,          // (let go only) another target looks like the UI's too
};

inline std::string FaultText(uint32_t faults) {
    static constexpr const char* kText[8] = {
        "one of several render targets (a G-buffer)", "bound with no depth-stencil (a post pass writes it)",
        "cleared to another colour", "cleared more than once a frame", "bound by many recording threads",
        "bound very often", "no longer cleared every frame", "two targets look like the UI's"};
    std::string s;
    for (int i = 0; i < 8; ++i) {
        if (!(faults & (1u << i))) continue;
        if (!s.empty()) s += ", ";
        s += kText[i];
    }
    return s;
}

class UiJudge {
public:
    static constexpr int kMost = 8;                // candidates kept (the title and a mission make 4)
    static constexpr int kWindow = 10;             // Presents a count is judged over
    static constexpr int kLearnFrames = 30;        // clean frames before a new candidate is taken
    static constexpr int kCleanFrames = 600;       // and before one with something against it is
    static constexpr uint32_t kMinClears = 7;      // a window's clears: "once a frame", with a frame's overlap
    static constexpr uint32_t kMaxClears = 13;
    static constexpr uint32_t kManyClears = 15;    // more: twice a frame, at least now and then
    static constexpr uint32_t kMinDraws = 5;       // a window's draws: the UI draws at least one thing a frame
    static constexpr uint32_t kMaxBinds = 64;      // binds a frame: U has 21 in the pause menu, S about 80 in play
    static constexpr uint32_t kMaxThreads = 5;     // recording threads in a window: U has 2 (3 when its recorder moves)
    static constexpr int kQuietWindows = 2;        // windows without its clears before it is let go

    // The learned UI target (0: none).
    uint64_t Ui() const { return ui_.load(std::memory_order_acquire); }

    // A clear of the whole of `id`; `uiClear`: IsUiClear (UiPass.h). True: `id` is the learned UI target.
    bool Clear(uint64_t id, bool uiClear) {
        if (!id) return false;
        Candidate* c = Find(id);
        if (!uiClear) {
            if (c) Blame(*c, id, kFaultOtherClear);
            return false;
        }
        if (!c) c = Add(id);
        if (!c) return false;
        c->lastClear.store(frame_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        if (c->clears.fetch_add(1, std::memory_order_relaxed) + 1 > kManyClears) Blame(*c, id, kFaultManyClears);
        return Ui() == id;
    }

    // A bind of `n` render targets (`ids`: 0 for one not known), on the recording thread `thread`. True: the one
    // target is the learned UI target and this bind may go to our texture. `slot` (optional): for Draw, the
    // candidate the draws after this bind go to (-1: none).
    bool Bind(const uint64_t* ids, unsigned n, bool hasDepth, uint32_t thread, int* slot = nullptr) {
        if (slot) *slot = -1;
        if (!ids || !n) return false;
        if (n > 1) {
            for (unsigned i = 0; i < n; ++i) {
                if (Candidate* c = Find(ids[i])) {
                    c->many.fetch_add(1, std::memory_order_relaxed);
                    Blame(*c, ids[i], kFaultManyTargets);
                }
            }
            return false;
        }
        const uint64_t id = ids[0];
        Candidate* c = Find(id);
        if (!c) return false;
        const uint32_t binds = c->binds.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!hasDepth) {
            c->noDepth.fetch_add(1, std::memory_order_relaxed);
            Blame(*c, id, kFaultNoDepth);
            return false;
        }
        if (slot) *slot = static_cast<int>(c - candidates_);
        if (NoteThread(*c, thread) > kMaxThreads) Blame(*c, id, kFaultManyThreads);
        if (binds > kMaxBinds * kWindow) Blame(*c, id, kFaultManyBinds);
        return Ui() == id;
    }

    // A draw into the candidate `slot` Bind gave.
    void Draw(int slot) {
        if (slot >= 0 && slot < kMost) candidates_[slot].draws.fetch_add(1, std::memory_order_relaxed);
    }

    // The Present: a frame ended.
    void EndFrame() {
        frame_.fetch_add(1, std::memory_order_relaxed);
        if (const uint32_t why = lostWhy_.exchange(0, std::memory_order_acq_rel))
            Say(Event::kLost, lostId_.load(std::memory_order_relaxed), why);
        if (++inWindow_ < kWindow) return;
        inWindow_ = 0;
        countedFrames_ += kWindow;
        int eligible = 0;
        Candidate* pick = nullptr;
        for (Candidate& c : candidates_) {
            const uint64_t id = c.id.load(std::memory_order_acquire);
            if (!id) continue;
            Weigh(c, id);
            if (c.clean < c.need) continue;
            ++eligible;
            pick = &c;
        }
        const uint64_t want = eligible == 1 ? pick->id.load(std::memory_order_relaxed) : 0;
        const uint64_t was = ui_.exchange(want, std::memory_order_acq_rel);
        // Something against it since its counts were taken: not this one.
        if (want && pick->faults.load(std::memory_order_acquire)) {
            uint64_t v = want;
            ui_.compare_exchange_strong(v, 0, std::memory_order_acq_rel);
        }
        if (was && was != want) Say(Event::kLost, was, eligible > 1 ? kFaultTwo : kFaultQuiet);
        if (want && was != want) Say(Event::kLearned, want, 0);
        if (eligible > 1 && !saidTwo_) Say(Event::kTwo, 0, kFaultTwo);
        saidTwo_ = eligible > 1;
    }

    // What changed, for the log: one at a time, oldest first. False: nothing more.
    struct Event {
        enum Kind { kLearned, kLost, kRefused, kTwo } kind = kLearned;
        uint64_t id = 0;
        uint32_t why = 0;  // Fault bits (kLost, kRefused)
    };
    bool Take(Event* out) {
        if (!events_) return false;
        *out = event_[0];
        for (int i = 1; i < events_; ++i) event_[i - 1] = event_[i];
        --events_;
        return true;
    }

    // Each candidate's totals since the last Counts, over whole windows (`frames` of them). Returns how many.
    struct Count {
        uint64_t id = 0;
        bool ui = false;
        uint32_t against = 0;  // Fault bits in those frames
        int clean = 0, need = 0;
        uint64_t clears = 0, binds = 0, noDepth = 0, many = 0, draws = 0;
        uint32_t threads = 0;  // the most in a window
    };
    int Counts(Count* out, int max, uint64_t* frames) {
        *frames = countedFrames_;
        countedFrames_ = 0;
        int n = 0;
        for (Candidate& c : candidates_) {
            const uint64_t id = c.id.load(std::memory_order_relaxed);
            if (!id) continue;
            Count t = c.total;
            c.total = Count{};
            t.id = id;
            t.ui = Ui() == id;
            t.clean = c.clean;
            t.need = c.need;
            if (n < max) out[n++] = t;
        }
        return n;
    }

    // The output's size changed: everything is learned again.
    void Reset() {
        ui_.store(0, std::memory_order_release);
        for (Candidate& c : candidates_) c.id.store(0, std::memory_order_release);
        inWindow_ = 0;
        saidTwo_ = false;
    }

private:
    struct Candidate {
        std::atomic<uint64_t> id{0};
        std::atomic<bool> fresh{false};  // just added: the Present thread's part starts over
        std::atomic<uint64_t> lastClear{0};
        // This window's.
        std::atomic<uint32_t> faults{0}, clears{0}, binds{0}, noDepth{0}, many{0}, draws{0};
        std::atomic<uint32_t> threads[kMaxThreads + 1]{};
        // The Present thread's.
        int clean = 0;             // frames of "for" with nothing against, in a row (held at `need`)
        int need = kLearnFrames;
        int quiet = 0;             // windows without its clears, in a row
        uint32_t said = 0;         // faults already told (Refused)
        Count total;               // since the last Counts
    };

    Candidate* Find(uint64_t id) {
        if (!id) return nullptr;
        for (Candidate& c : candidates_)
            if (c.id.load(std::memory_order_acquire) == id) return &c;
        return nullptr;
    }

    // A new candidate: a free place, else the one cleared longest ago (never the learned one).
    Candidate* Add(uint64_t id) {
        while (adding_.test_and_set(std::memory_order_acquire)) {
        }
        Candidate* c = Find(id);
        if (!c) {
            for (Candidate& x : candidates_) {
                const uint64_t had = x.id.load(std::memory_order_relaxed);
                if (!had) {
                    c = &x;
                    break;
                }
                if (had == Ui()) continue;
                if (!c || x.lastClear.load(std::memory_order_relaxed) < c->lastClear.load(std::memory_order_relaxed)) c = &x;
            }
            c->id.store(0, std::memory_order_release);
            c->fresh.store(true, std::memory_order_relaxed);
            for (auto* n : {&c->faults, &c->clears, &c->binds, &c->noDepth, &c->many, &c->draws})
                n->store(0, std::memory_order_relaxed);
            for (auto& t : c->threads) t.store(0, std::memory_order_relaxed);
            c->id.store(id, std::memory_order_release);
        }
        adding_.clear(std::memory_order_release);
        return c;
    }

    // Something the UI's target never does: let go at once if it is the learned one.
    void Blame(Candidate& c, uint64_t id, Fault f) {
        c.faults.fetch_or(f, std::memory_order_acq_rel);
        uint64_t v = id;
        if (ui_.compare_exchange_strong(v, 0, std::memory_order_acq_rel)) {
            lostId_.store(id, std::memory_order_relaxed);
            lostWhy_.store(f, std::memory_order_release);
        }
    }

    // The threads that bound it this window, this one included (kMaxThreads + 1: more than allowed).
    static uint32_t NoteThread(Candidate& c, uint32_t thread) {
        for (uint32_t i = 0; i <= kMaxThreads; ++i) {
            uint32_t had = c.threads[i].load(std::memory_order_relaxed);
            if (!had && c.threads[i].compare_exchange_strong(had, thread, std::memory_order_relaxed)) return i + 1;
            if (had == thread) return i + 1;  // (`had` is now what another thread put there, if one did)
        }
        return kMaxThreads + 1;
    }

    // A window's counts into what is known of the candidate.
    void Weigh(Candidate& c, uint64_t id) {
        if (c.fresh.exchange(false, std::memory_order_acq_rel)) {
            c.clean = 0;
            c.need = kLearnFrames;
            c.quiet = 0;
            c.said = 0;
            c.total = Count{};
        }
        const uint32_t faults = c.faults.exchange(0, std::memory_order_acq_rel);
        const uint32_t clears = c.clears.exchange(0, std::memory_order_relaxed);
        const uint32_t draws = c.draws.exchange(0, std::memory_order_relaxed);
        uint32_t threads = 0;
        for (auto& t : c.threads)
            if (t.exchange(0, std::memory_order_relaxed)) ++threads;
        c.total.clears += clears;
        c.total.draws += draws;
        c.total.binds += c.binds.exchange(0, std::memory_order_relaxed);
        c.total.noDepth += c.noDepth.exchange(0, std::memory_order_relaxed);
        c.total.many += c.many.exchange(0, std::memory_order_relaxed);
        c.total.against |= faults;
        if (threads > c.total.threads) c.total.threads = threads;
        if (faults) {
            c.clean = 0;
            c.need = kCleanFrames;
            if (faults & ~c.said) Say(Event::kRefused, id, faults);
            c.said |= faults;
            return;
        }
        if (clears < kMinClears) {
            if (++c.quiet >= kQuietWindows) c.clean = 0;
            return;
        }
        c.quiet = 0;
        // Drawn into: more is known. A UI that draws nothing for a while keeps what it had.
        if (clears <= kMaxClears && draws >= kMinDraws) c.clean = c.clean + kWindow < c.need ? c.clean + kWindow : c.need;
    }

    void Say(Event::Kind kind, uint64_t id, uint32_t why) {
        if (events_ < kEvents) event_[events_++] = Event{kind, id, why};
    }

    Candidate candidates_[kMost];
    std::atomic<uint64_t> ui_{0};
    std::atomic<uint64_t> frame_{1};
    std::atomic<uint64_t> lostId_{0};
    std::atomic<uint32_t> lostWhy_{0};
    std::atomic_flag adding_ = ATOMIC_FLAG_INIT;
    // The Present thread's.
    int inWindow_ = 0;
    uint64_t countedFrames_ = 0;
    bool saidTwo_ = false;
    static constexpr int kEvents = 24;
    Event event_[kEvents];
    int events_ = 0;
};

}  // namespace rv::ui
