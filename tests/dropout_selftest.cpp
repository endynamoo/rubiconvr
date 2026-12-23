// Slow stretches (docs/DROPOUTS.md): the timing of runs 53, 60 and 61 played through the load rule (nstereo/LoadWatch.h),
// the headset's choice (xr/PairHold.h) and the wait for held signals (nstereo/StallWatch.h), the old rules beside the
// new ones. No game, no headset. Run: build\bin\dropout_selftest.exe
#include <algorithm>
#include <cstdio>
#include <deque>
#include <vector>

#include "nstereo/LoadWatch.h"
#include "nstereo/StallWatch.h"
#include "xr/PairHold.h"

using namespace rv;
using nstereo::LoadWatch;
using nstereo::ReplaySkip;
using stereo::PairHold;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- The game's frames to what the headset shows -----------------------------------------------------------

struct GameFrame {
    double ms;
    bool camera = true, unsafe = false, gate = true;
    size_t lists = 51;
    uint64_t copies = 0;
};

struct Shown {
    int headset = 0, fresh = 0, kept = 0, flat = 0, flatTimes = 0, gameFrames = 0, rightEyes = 0, longestSkip = 0;
    uint64_t oldest = 0;
    double flatMs = 0;
};

// The headset at 72 Hz over the game's frames. `old`: the rules until now (150 ms -> 120 frames; 300 ms -> flat).
Shown Play(const std::vector<GameFrame>& frames, bool old) {
    LoadWatch load;
    nstereo::FrameSafety was;
    PairHold hold;
    Shown s;
    double now = 10000, xr = now;
    const double step = 1000.0 / 72.0;
    bool fresh = false, have = false, ever = false, wasFlat = true, started = false;
    double lost = 0;
    int skipped = 0;
    auto headsetUntil = [&](double to) {
        for (; xr < to; xr += step) {
            have |= fresh;
            PairHold::In in;
            in.nowMs = static_cast<uint64_t>(xr);
            in.newPair = fresh;
            in.havePair = have;
            in.everCamera = ever;
            in.cameraLostMs = lost > 0 ? static_cast<uint64_t>(xr - lost) : 0;
            in.staleMs = 300;
            in.playMs = old ? 0 : PairHold::kPlayMs;
            const bool flat = hold.Frame(in) != PairHold::Flat::No;
            started |= !flat;
            if (started) {
                ++s.headset;
                if (flat) {
                    ++s.flat;
                    s.flatMs += step;
                    if (!wasFlat) ++s.flatTimes;
                } else {
                    ++(fresh ? s.fresh : s.kept);
                    s.oldest = (std::max)(s.oldest, hold.AgeMs());
                }
                wasFlat = flat;
            }
            fresh = false;
        }
    };
    for (const GameFrame& f : frames) {
        headsetUntil(now + f.ms);
        now += f.ms;
        ++s.gameFrames;
        if (f.camera) ever = true, lost = 0;
        else if (lost == 0) lost = now;
        ReplaySkip skip = old ? was.Judge(f.ms, f.unsafe, 150.0)
                              : load.Judge({f.ms, f.unsafe, f.camera, f.gate, f.lists, f.copies, static_cast<uint64_t>(now)});
        if (skip == ReplaySkip::None && f.camera) {
            ++s.rightEyes;
            fresh = true;
            skipped = 0;
        } else {
            s.longestSkip = (std::max)(s.longestSkip, ++skipped);
        }
    }
    headsetUntil(now + 1);
    return s;
}

void Print(const char* name, const Shown& o, const Shown& n) {
    for (int i = 0; i < 2; ++i) {
        const Shown& s = i ? n : o;
        std::printf("      %-26s %s: %d of %d game frames with a right eye; headset: %d new, %d kept (oldest %llu ms), %d flat "
                    "(%.1f s, %d times)\n",
                    name, i ? "new" : "old", s.rightEyes, s.gameFrames, s.fresh, s.kept,
                    static_cast<unsigned long long>(s.oldest), s.flat, s.flatMs / 1000.0, s.flatTimes);
    }
}

std::vector<GameFrame> Steady(double ms, double seconds) {
    return std::vector<GameFrame>(static_cast<size_t>(seconds * 1000.0 / ms), GameFrame{ms});
}
void Append(std::vector<GameFrame>& to, const std::vector<GameFrame>& more) { to.insert(to.end(), more.begin(), more.end()); }

// ---- A game that waits for its own signals, with the mod holding them ----------------------------------------

enum class Mod { None, Fixed100, Watch };
struct Run {
    double ms = 0;  // the whole time
    int early = 0;  // frames whose signals went early: no right eye
    uint64_t stalls = 0, wrong = 0;
};

// `frames` of `segments` stretches of computing (`cpuMs` each), each submitted and signalled; the GPU takes `gpuMs` for
// each. In every `waitEvery`-th frame the game reads the fence after the 7th until it is done, before it goes on. After
// the Present it waits for the frame before. `looks`: a thread also reads the fence, all the time, only to look.
Run PlayGame(Mod mod, int frames, int segments, double cpuMs, double gpuMs, int waitEvery, bool looks, int bigEvery = 0) {
    constexpr double kStep = 0.05;  // ms
    constexpr double kTicks = 100.0;
    nstereo::StallWatch w{kTicks};
    nstereo::StallWatch::Spin spin;
    struct Sig {
        uint64_t value;
        double gpuDone;
    };
    std::deque<Sig> kept, sent;
    uint64_t next = 0, issued = 0, completed = 0, lastFrame = 0;
    double t = 1000, gpu = t, oldest = 0, lastLook = 0;
    bool earlyNow = false;
    Run r;
    auto ticks = [&] { return static_cast<int64_t>(t * kTicks); };
    auto release = [&](bool early) {
        for (const Sig& s : kept) {
            sent.push_back({s.value, (std::max)(s.gpuDone, t)});
            issued = s.value;
        }
        if (early && !kept.empty()) earlyNow = true;
        kept.clear();
    };
    auto reached = [&] {
        while (!sent.empty() && sent.front().gpuDone <= t) {
            completed = sent.front().value;
            sent.pop_front();
        }
        return completed;
    };
    auto read = [&] {
        const uint64_t v = reached();
        if (mod == Mod::Watch && !kept.empty() && w.Read(spin, ticks(), v >= issued) && w.Released(ticks())) release(true);
        return v;
    };
    auto step = [&] {
        t += kStep;
        if (looks && t - lastLook >= 0.4) {
            lastLook = t;
            read();
        }
        if (kept.empty()) return;
        if (mod == Mod::Fixed100 && t - oldest > 100.0) release(true);
        if (mod == Mod::Watch && w.TooQuiet(ticks()) && w.Released(ticks(), true)) release(true);
    };
    auto wait = [&](uint64_t value) {
        while (read() < value) step();
    };
    const double from = t;
    for (int f = 1; f <= frames; ++f) {
        earlyNow = false;
        for (int s = 0; s < segments; ++s) {
            const double cpu = bigEvery && f % bigEvery == 0 && s == 5 ? cpuMs * 8 : cpuMs;
            for (const double to = t + cpu; t < to;) step();
            gpu = (std::max)(gpu, t) + gpuMs;
            const Sig sig{++next, gpu};
            if (mod == Mod::None) {
                sent.push_back(sig);
                issued = sig.value;
            } else {
                if (kept.empty()) oldest = t;
                kept.push_back(sig);
                w.Work(ticks(), true);
            }
            if (waitEvery && f % waitEvery == 0 && s == 6) wait(next);
        }
        w.Work(ticks(), !kept.empty());
        w.Frame();
        release(false);  // the Present
        const uint64_t before = lastFrame;
        lastFrame = next;
        wait(before);
        r.early += earlyNow;
    }
    r.ms = t - from;
    r.stalls = w.Stalls();
    r.wrong = w.Wrong();
    return r;
}

void Compare(const char* name, const Run& none, const Run& fixed, const Run& watch, int frames) {
    std::printf("      %-34s %.1f fps without the mod; held, 100 ms: %.1f; now: %.1f (%d frames without a right eye, "
                "let go %llu times for reads, %llu of them for nothing)\n",
                name, frames * 1000.0 / none.ms, frames * 1000.0 / fixed.ms, frames * 1000.0 / watch.ms, watch.early,
                static_cast<unsigned long long>(watch.stalls), static_cast<unsigned long long>(watch.wrong));
}
}  // namespace

int main() {
    std::printf("-- what the headset shows\n");
    {
        const auto f = Steady(1000.0 / 120.0, 30);
        const Shown o = Play(f, true), n = Play(f, false);
        Print("steady 120", o, n);
        Check(n.rightEyes == n.gameFrames && n.flat == 0 && n.kept == 0, "120 fps: every frame a pair, every headset frame a new one");
    }
    {
        // 30 s between 20 and 50 fps, with frames past 150 ms now and then, as in run53's fights.
        std::vector<GameFrame> f = Steady(1000.0 / 120.0, 5);
        for (double at = 0; at < 30000;) {
            const int i = static_cast<int>(f.size());
            const double ms = i % 37 == 0 ? 170.0 : 20.0 + (i * 7) % 31;
            f.push_back({ms});
            at += ms;
        }
        const Shown o = Play(f, true), n = Play(f, false);
        Print("20-50 fps, 30 s", o, n);
        Check(o.flatTimes > 0 && o.flatMs > 5000, "the old rules: run53's fights (the flat screen for seconds)");
        Check(n.rightEyes == n.gameFrames, "now every slow frame has its right eye");
        Check(n.flat == 0 && n.oldest <= 200, "never flat, and no pair older than the slowest frame");
    }
    {
        std::vector<GameFrame> f;
        for (int i = 0; i < 6; ++i) {
            Append(f, Steady(1000.0 / 120.0, 4));
            f.push_back({200.0});
        }
        Append(f, Steady(1000.0 / 120.0, 4));
        const Shown o = Play(f, true), n = Play(f, false);
        Print("200 ms spikes", o, n);
        Check(o.longestSkip == 120, "the old rule: one spike cost 120 frames");
        Check(n.flat == 0 && n.rightEyes == n.gameFrames && n.oldest <= 220, "now it costs nothing after itself");
    }
    {
        // Run60, 11:26:38: a 184 ms frame (its signals let go: unsafe), then about 60 fps.
        std::vector<GameFrame> f = Steady(1000.0 / 60.0, 5);
        f.push_back({184.0, true, true});
        Append(f, Steady(1000.0 / 60.0, 5));
        const Shown o = Play(f, true), n = Play(f, false);
        Print("run60's dropout", o, n);
        Check(o.flatTimes == 1 && o.flatMs > 1500 && o.flatMs < 2100, "the old rules give run60's 1.75 s on the flat screen");
        Check(n.flat == 0 && n.longestSkip == 1, "now only that frame has no right eye, and the pair before it stays");
    }
    {
        // Every second frame's signals went early for 5 s.
        std::vector<GameFrame> f = Steady(1000.0 / 60.0, 2);
        for (int i = 0; i < 200; ++i) f.push_back({25.0, true, i % 2 == 0});
        Append(f, Steady(1000.0 / 60.0, 2));
        const Shown n = Play(f, false);
        Check(n.flat == 0 && n.oldest <= 70, "half of the frames unsafe: the last pair fills in, never one eye and never flat");
    }
    {
        // A real load: play, the camera gone, slow frames with uploads, play again.
        std::vector<GameFrame> f = Steady(1000.0 / 120.0, 5);
        GameFrame loading{60.0, false, false, false, 8, 0};
        for (int i = 0; i < 50; ++i) {
            loading.ms = i % 5 == 0 ? 400.0 : 60.0;
            loading.copies = i % 5 == 0 ? 500 : 20;
            f.push_back(loading);
        }
        const size_t loaded = f.size();
        Append(f, Steady(1000.0 / 120.0, 5));
        const Shown o = Play(f, true), n = Play(f, false);
        Print("a load", o, n);
        LoadWatch w;
        double now = 0;
        int during = 0, until = 0;
        bool holds = true;
        for (size_t i = 0; i < f.size(); ++i) {
            now += f[i].ms;
            const ReplaySkip s = w.Judge({f[i].ms, f[i].unsafe, f[i].camera, f[i].gate, f[i].lists, f[i].copies, static_cast<uint64_t>(now)});
            if (!f[i].camera && s == ReplaySkip::None) ++during;
            if (i == loaded - 1) holds = w.Hold();
            if (i >= loaded && s != ReplaySkip::None) ++until;
        }
        Check(during == 0, "no frame of the load runs again");
        Check(!holds && w.Hold(), "the load's signals are not held, and play's are again");
        Check(until <= LoadWatch::kSettle, "the right eye is back within 3 frames of play");
        Check(n.flatTimes == 1 && n.flatMs > 3000, "the load is on the flat screen, once");
    }
    {
        LoadWatch w;
        uint64_t now = 1000;
        auto judge = [&](double ms, size_t lists, uint64_t copies, bool gate = true, bool unsafe = false) {
            now += static_cast<uint64_t>(ms);
            return w.Judge({ms, unsafe, true, gate, lists, copies, now});
        };
        for (int i = 0; i < 200; ++i) judge(8.3, 51, i % 3 ? 0 : 22);
        Check(judge(200, 51, 22) == ReplaySkip::None, "a slow frame that streams a little (22 copies): play");
        Check(judge(200, 51, 400) == ReplaySkip::Loading && w.Began() && w.Reason() == LoadWatch::Why::Copies,
              "a slow frame with 400 copy lists, our camera still there: a load");
        int n = 1;
        while (judge(8.3, 51, 0) == ReplaySkip::Loading) ++n;
        Check(n == 1 + LoadWatch::kSettle, "back after 3 normal frames");
        Check(judge(200, 20, 0) == ReplaySkip::Loading, "a slow frame with less than half of the lists: a load");
        for (int i = 0; i < 5; ++i) judge(8.3, 51, 0);
        Check(judge(1100, 51, 0) == ReplaySkip::Loading, "over a second: a load");
        for (int i = 0; i < 5; ++i) judge(8.3, 51, 0);
        Check(judge(8.3, 51, 0, true, true) == ReplaySkip::Unsafe, "an unsafe frame is still never run again");
        Check(judge(200, 51, 0, false) == ReplaySkip::None, "the gate missed a beat (under 2 s): still play");
        now += 3000;
        Check(judge(200, 51, 0, false) == ReplaySkip::Loading, "no gate for 3 s: not known to be play, the old rule");
        n = 1;
        while (judge(8.3, 51, 0, false) == ReplaySkip::Loading) ++n;
        Check(n == nstereo::kLoadingCooldown + 1, "with its 120 frames");
        judge(200, 51, 0, false);
        n = 1;
        while (judge(8.3, 51, 0) == ReplaySkip::Loading) ++n;
        Check(n <= LoadWatch::kSettle + 1, "the gate comes on during them: 3 frames, not 120");
    }
    {
        nstereo::PatchPause p;
        bool any = false;
        for (int i = 0; i < 600; ++i) any |= p.Ran(28.0, 1000 + static_cast<uint64_t>(i) * 50);
        Check(!any, "30 s at 20 fps with a right eye of 28 ms: never paused (three frames over 50 ms were enough before)");
        Check(!p.Ran(120, 50000) && !p.Ran(120, 53000) && !p.Ran(120, 56000), "long ones 3 s apart: no");
        Check(!p.Ran(900, 60000) && !p.Ran(900, 60900) && p.Ran(900, 61800), "run23's: the third within 2 s pauses it");
        Check(!p.Ran(900, 61900), "and the count starts over");
    }
    {
        PairHold h;
        PairHold::In in;
        in.staleMs = 300;
        in.everCamera = true;
        auto at = [&](uint64_t ms, bool fresh) {
            in.nowMs = ms;
            in.newPair = fresh;
            in.havePair |= fresh;
            return h.Frame(in);
        };
        Check(at(1000, false) == PairHold::Flat::NoPair, "nothing yet: flat");
        at(1010, true);
        at(1020, true);
        Check(at(1030, true) == PairHold::Flat::No && h.Changed(), "the third pair brings the eyes");
        Check(at(3030, false) == PairHold::Flat::No && h.AgeMs() == 2000, "in play the pair stays for 2 s");
        Check(at(3031, false) == PairHold::Flat::TooOld && h.Changed(), "then the flat screen, and says why");
        Check(at(3100, true) == PairHold::Flat::Settling && at(3900, true) == PairHold::Flat::Settling,
              "a stray pair, and one 0.8 s later: still flat");
        at(3920, true);
        Check(at(3940, true) == PairHold::Flat::No, "three together: back");
        in.cameraLostMs = 900;
        Check(at(4840, false) == PairHold::Flat::No, "our camera missing for 0.9 s: the pair stays");
        in.cameraLostMs = 1010;
        Check(at(4950, false) == PairHold::Flat::NotInPlay, "for over a second: a menu or a load, flat");
        in.cameraLostMs = 0;
        at(5000, true), at(5010, true), at(5020, true);
        in.paused = true;
        Check(at(5310, false) == PairHold::Flat::No && at(5330, false) == PairHold::Flat::NotInPlay,
              "the pause menu in the picture: the flat screen after 300 ms, as before");
        in.paused = false;
        at(6000, true), at(6010, true), at(6020, true);
        in.paused = in.panel = true;
        Check(at(60000, false) == PairHold::Flat::No, "the pause menu on its own panel: the pair stays for as long as it takes");
        // The director gives the view to the game (docs/DIRECTOR.md): at once, in any of these, and back with new pairs only.
        in.theater = true;
        Check(at(60010, true) == PairHold::Flat::Theater && h.Changed(), "a scene, a movie, a load: no old pair, not even for a frame");
        Check(at(60020, true) == PairHold::Flat::Theater && at(60030, true) == PairHold::Flat::Theater, "... nor new ones");
        in.theater = in.paused = in.panel = false;
        Check(at(60040, false) != PairHold::Flat::No, "handed back: not the pair from before");
        Check(at(60050, true) != PairHold::Flat::No && at(60060, true) != PairHold::Flat::No && at(60070, true) == PairHold::Flat::No,
              "... but the third one drawn after it, 30 ms later");
        in = {};
        in.nowMs = 1;
        in.havePair = in.newPair = true;
        PairHold test;
        Check(test.Frame(in) == PairHold::Flat::No, "the test pattern: always");
    }
    std::printf("-- what holding the signals costs the game\n");
    {
        const int n = 600;  // 30 s at 20 fps
        // 12 stretches of 4 ms, the GPU 3 ms for each.
        const Run none = PlayGame(Mod::None, n, 12, 4.0, 3.0, 0, false), fixed = PlayGame(Mod::Fixed100, n, 12, 4.0, 3.0, 0, false),
                  watch = PlayGame(Mod::Watch, n, 12, 4.0, 3.0, 0, false);
        Compare("20 fps, never waits", none, fixed, watch, n);
        Check(watch.ms <= none.ms * 1.001 && watch.early == 0, "a 20 fps game that never waits: not slower, every right eye");
    }
    {
        const int n = 600;
        const Run none = PlayGame(Mod::None, n, 12, 4.0, 3.0, 20, false), fixed = PlayGame(Mod::Fixed100, n, 12, 4.0, 3.0, 20, false),
                  watch = PlayGame(Mod::Watch, n, 12, 4.0, 3.0, 20, false);
        Compare("waits once a second", none, fixed, watch, n);
        Check(fixed.ms > none.ms * 1.05, "with the 100 ms limit it was slower");
        Check(watch.ms <= none.ms * 1.005, "now within half a percent");
        Check(watch.early == n / 20 && watch.wrong == 0, "and only the frames it waited in have no right eye");
    }
    {
        const int n = 600;
        const Run none = PlayGame(Mod::None, n, 12, 4.0, 3.0, 1, false), fixed = PlayGame(Mod::Fixed100, n, 12, 4.0, 3.0, 1, false),
                  watch = PlayGame(Mod::Watch, n, 12, 4.0, 3.0, 1, false);
        Compare("waits in every frame", none, fixed, watch, n);
        Check(watch.ms <= none.ms * 1.03, "the worst case: within 3 percent");
    }
    {
        const int n = 600;
        const Run none = PlayGame(Mod::None, n, 12, 4.0, 3.0, 20, true), fixed = PlayGame(Mod::Fixed100, n, 12, 4.0, 3.0, 20, true),
                  watch = PlayGame(Mod::Watch, n, 12, 4.0, 3.0, 20, true);
        Compare("... and a thread always looks", none, fixed, watch, n);
        Check(watch.ms <= none.ms * 1.02, "a thread that reads the fence all the time: within 2 percent");
        Check(watch.wrong <= 3 && watch.early <= n / 20 + 3, "and it costs a right eye three times at most");
    }
    {
        const int n = 600;  // every 10th frame computes for 32 ms at once
        const Run none = PlayGame(Mod::None, n, 12, 4.0, 3.0, 0, false, 10), fixed = PlayGame(Mod::Fixed100, n, 12, 4.0, 3.0, 0, false, 10),
                  watch = PlayGame(Mod::Watch, n, 12, 4.0, 3.0, 0, false, 10);
        Compare("computes 32 ms now and then", none, fixed, watch, n);
        // (It took one until run79: the quiet limit learned from the pause its own release had ended, and climbed to 100 ms in a mission.)
        Check(watch.ms <= none.ms * 1.001 && watch.early <= 3, "a long stretch of computing: three right eyes, then it has asked and learned");
    }
    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
