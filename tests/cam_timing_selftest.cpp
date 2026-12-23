// M2 P2: the camera write's timing classifier, miss counter and watcher pacing
// (src/camwrite/CamTiming.h). Run:
//   build\bin\cam_timing_selftest.exe
#include <cstdio>
#include <algorithm>
#include <string>
#include <vector>

#include "camwrite/CamTiming.h"
#include "camwrite/OwnCores.h"

using namespace rv::camwrite;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

FrameTimes Frame(double game, double ours, double gx, int held) {
    FrameTimes f;
    if (game >= 0) {
        f.gameWriteFirst = f.gameWriteLast = game;
        f.gameWrites = 1;
    }
    if (ours >= 0) {
        f.ourWriteFirst = f.ourWriteLast = ours;
        f.ourWrites = 1;
    }
    f.gx = gx;
    f.heldAtGx = held;
    return f;
}
}  // namespace

int main() {
    // ---- Classify ----
    Check(Classify(Frame(3.0, 3.01, 4.0, 1)) == FrameClass::kInTime, "game, ours, then the render thread: in time");
    Check(Classify(Frame(-1, -1, 4.0, 1)) == FrameClass::kInTime, "no writes, ours still there: in time");
    Check(Classify(Frame(3.0, 4.5, 4.0, 0)) == FrameClass::kLate, "ours after the render thread began: late");
    FrameTimes over = Frame(3.0, 3.01, 4.0, 0);
    over.gameWriteLast = 3.5;
    over.gameWrites = 2;
    Check(Classify(over) == FrameClass::kOverwritten, "the game wrote again after ours: overwritten");
    Check(Classify(Frame(3.0, -1, 4.0, 0)) == FrameClass::kNoWrite, "the game's value and no write of ours: no write");
    Check(Classify(Frame(3.0, 3.01, -1, -1)) == FrameClass::kNotChecked, "no render-thread start: not checked");
    Check(Classify(Frame(3.0, 3.01, 4.0, -1)) == FrameClass::kNotChecked, "nothing to compare: not checked");
    Check(Classify(Frame(3.0, 3.5, 4.0, 0)) == FrameClass::kLate, "ours in before gx yet gone, no game write seen after: late");
    Check(IsMiss(FrameClass::kLate) && IsMiss(FrameClass::kOverwritten) && IsMiss(FrameClass::kNoWrite) &&
              !IsMiss(FrameClass::kInTime) && !IsMiss(FrameClass::kNotChecked),
          "the misses");

    // ---- Stats over a second ----
    TimingStats s;
    for (int i = 0; i < 96; ++i) s.AddFrame(Frame(3.0 + i * 0.001, 3.01 + i * 0.001, 4.0, 1));
    for (int i = 0; i < 3; ++i) s.AddFrame(Frame(3.0, 4.5, 4.0, 0));
    s.AddFrame(Frame(3.0, -1, 4.0, 0));
    s.AddFrame(Frame(3.0, 3.01, -1, -1));
    Check(s.frames == 101 && s.Checked() == 100, "101 frames, 100 checked");
    Check(s.Misses() == 4, "4 misses (3 late, 1 no write)");
    Check(s.InTimePercent() > 95.99 && s.InTimePercent() < 96.01, "96% in time");
    Check(s.gameWrite.n == 101 && s.gameWrite.lo == 3.0 && s.gameWrite.hi > 3.09, "the game's write times");
    Check(s.framesWithGameWrite == 101 && s.ourWrites == 100, "write counts");
    s.ourDelayUs.Add(4);
    s.ourDelayUs.Add(20);
    Check(s.ourDelayUs.Mean() == 12 && s.ourDelayUs.hi == 20, "our delay's mean and max");
    const std::string text = SummaryText(s, 1.0);
    Check(text.find("101 frames") != std::string::npos && text.find("96.0%") != std::string::npos &&
              text.find("late 3") != std::string::npos && text.find("no write 1") != std::string::npos,
          "the summary line");
    Check(FrameText(Frame(3.0, 3.01, 4.0, 1)).find("in time") != std::string::npos, "a frame's line");
    Spread sp;
    sp.Add(-1);
    Check(sp.n == 0, "a missing time (-1) is not counted");

    // ---- The watcher's pacing ----
    WritePacer p;
    Check(p.SleepMs(0, 2) == 0, "nothing learned: poll");
    p.OnGameWrite(100.0);
    p.OnGameWrite(100.3);  // the same frame's copies
    Check(p.lastMs == 100.0 && p.periodMs == 0, "writes within 1 ms are one frame");
    p.OnGameWrite(108.33);
    Check(p.periodMs > 8.3 && p.periodMs < 8.4, "the period from two frames");
    Check(p.SleepMs(109.0, 0) == 0, "window 0: always poll");
    const double sleep = p.SleepMs(109.0, 2.0);
    Check(sleep > 5.6 && sleep < 5.7, "just after a write: sleep until 2 ms before the next");
    Check(p.SleepMs(115.0, 2.0) == 0, "inside the window before the next write: spin");
    Check(p.SleepMs(117.5, 2.0) == 0, "just after the expected time with no write: still spinning");
    Check(p.SleepMs(120.0, 2.0) > 0, "a frame without a write: sleep to the next window, not spin");
    Check(p.SleepMs(109.0, 5.0) == 0, "a window over half the period: always poll");
    p.OnGameWrite(500.0);
    Check(p.periodMs > 8.3 && p.periodMs < 8.4 && p.lastMs == 500.0, "a long gap (a load) keeps the period");

    // The spinning watcher hands its core away only where a game write is least likely.
    Check(MayYield(-1.0, 30.0), "no game write seen yet: the watcher may yield");
    Check(!MayYield(0.0, 30.0) && !MayYield(0.4, 30.0) && !MayYield(0.99, 30.0), "within 1 ms of a game write (the other slots follow): no yield");
    Check(MayYield(1.0, 30.0) && MayYield(2.0, 30.0) && MayYield(3.0, 30.0), "1 to 3 ms after the frame's write: yield");
    Check(!MayYield(3.1, 12.5) && !MayYield(8.3, 12.5) && !MayYield(12.4, 12.5), "later (the next frame's write may come): no yield");
    Check(MayYield(12.5, 12.5) && MayYield(5000.0, 12.5), "the write is overdue: yield");

    // ---- The rest after a write ----
    {
        // A made-up game played through the rule: the watcher looks, sleeps as told (its timer `lateMs` late), looks again. How long each
        // write waited to be seen, and how much of the time was rested.
        struct Played {
            double worstMs = 0, rested = 0, total = 0;
            int late = 0;
        };
        double clock = 1000.0;  // one clock for all: it never goes back
        auto play = [&clock](const std::vector<double>& gaps, double lateMs, WriteRest* rest) {
            Played r;
            double at = clock;
            rest->OnGameWrite(at);
            for (const double g : gaps) {
                const double next = at + g;
                // The other slots of the same frame, 0.3 ms on.
                rest->OnGameWrite(at + 0.3);
                double now = at + 0.3;
                while (now < next) {
                    const double s = rest->SleepMs(now);
                    if (s > 0) {
                        const double woke = now + s + lateMs;
                        r.rested += std::min(woke, next) - now;
                        now = woke;
                    } else {
                        now += 0.01;
                    }
                }
                // Seen once the watcher looks: `now`.
                if (now - next > 0.05) ++r.late;
                r.worstMs = std::max(r.worstMs, now - next);
                r.total += g;
                at = next;
                rest->OnGameWrite(at);
            }
            clock = at;
            return r;
        };
        WriteRest r;
        Check(r.SleepMs(5.0) == 0, "rest: no write seen yet: it looks");
        r.OnGameWrite(100.0);
        Check(r.SleepMs(102.0) == 0 && r.SleepMs(1099.0) == 0 && r.SleepMs(1100.0) == 1.0, "rest: one write: it looks; none for a second (a menu): once a millisecond");
        WriteRest even;
        const Played learn = play(std::vector<double>(WriteRest::kGaps, 8.33), 0, &even);
        Check(learn.rested < 0.05 * learn.total && learn.late == 0, "rest: the first 120 frames: none (but the last of them)");
        const Played steady = play(std::vector<double>(600, 8.33), 0.5, &even);
        Check(steady.late == 0 && steady.rested > 0.35 * steady.total && steady.rested < 0.5 * steady.total, "rest: 120 frames a second, a timer half a ms late: two fifths of the time, no write late");
        std::vector<double> mission;
        for (int i = 0; i < 2000; ++i) mission.push_back(12.0 + (i * 7919 % 100) * 0.2);  // 12 to 32 ms, as in run 77
        WriteRest m;
        const Played far = play(mission, 1.0, &m);
        Check(far.late == 0 && far.rested > 0.2 * far.total, "rest: the mission's 12 to 32 ms frames, a timer 1 ms late: over a fifth of the time, no write late");
        // The game twice as fast from one frame to the next, and nearly so.
        WriteRest s;
        play(std::vector<double>(200, 12.0), 0, &s);
        Check(s.UntilMs() == 6.0 && s.ShortestMs() == 12.0, "rest: until half of the shortest frame");
        Check(play({6.1, 6.1, 6.1}, 0, &s).late == 0, "rest: a frame at half of the shortest one is still seen at once");
        Check(s.UntilMs() > 3.0 && s.UntilMs() < 3.1, "rest: ... and the rest is shorter from the next frame on");
        play(std::vector<double>(WriteRest::kGaps + 3, 12.0), 0, &s);
        Check(s.UntilMs() == 6.0, "rest: 120 long frames later it is as before");
        // Frames too short to rest in; a load; long frames.
        WriteRest fast;
        const Played quick = play(std::vector<double>(500, 3.5), 0, &fast);
        Check(quick.rested == 0, "rest: 280 frames a second: none");
        play({500.0}, 0, &s);
        Check(s.UntilMs() == 0, "rest: after a load it learns anew");
        WriteRest slow;
        play(std::vector<double>(200, 60.0), 0, &slow);
        Check(slow.UntilMs() == WriteRest::kMostMs, "rest: 8 ms at most");
        // It never stops learning (the ring's counter).
        WriteRest lasting;
        const Played hour = play(std::vector<double>(5000, 10.0), 0.3, &lasting);
        Check(hour.late == 0 && lasting.UntilMs() == 5.0, "rest: 5000 frames: the same rule at the end");
    }

    // ---- A write that is overdue: the core given away ----
    {
        // The next camera write needs `need` ms of a thread that may only run on the watcher's core and is ready `ready` ms after the write
        // before: it runs only while the watcher is away. `naps` false: the watcher until run79 (the core kept until 100 ms).
        struct Seen {
            double gap = 0, wait = 0;  // from write to write; from the game's write to the look that sees it
        };
        double clock = 1000.0;
        auto bound = [&clock](WriteRest& rest, CoreBook& book, double ready, double need, bool naps, double timerLate, CoreBook::Slow* slow, bool* isSlow) {
            const double from = clock;
            double now = from + 0.3, left = need;
            rest.OnGameWrite(from + 0.3);
            for (;;) {
                double s = rest.SleepMs(now);
                bool overdue = false;
                if (s < 0.5 && naps) {
                    s = rest.NapMs(now, true);
                    overdue = s > 0 && now - from >= rest.OverdueMs();
                }
                if (!naps && s < 0.5 && now - from >= 100.0) s = left;  // the old yield: the other thread's time slice
                if (s <= 0) {
                    now += 0.01;
                    continue;
                }
                const double woke = now + s + timerLate;
                const double ran = std::max(0.0, woke - std::max(now, from + ready));
                book.Away(now, woke, overdue, 5);
                if (ran >= left) {
                    const double wrote = std::max(now, from + ready) + left;
                    *isSlow = book.OnGameWrite(woke, rest.UsualMs(), rest.OverdueMs(), 5, slow);
                    rest.OnGameWrite(woke);
                    clock = woke;
                    return Seen{wrote - from, woke - wrote};
                }
                left -= ran;
                now = woke;
            }
        };
        auto usual = [&clock](WriteRest& rest, CoreBook& book, int n, double gap) {
            CoreBook::Slow slow;
            for (int i = 0; i < n; ++i) {
                rest.OnGameWrite(clock);
                book.OnGameWrite(clock, rest.UsualMs(), rest.OverdueMs(), 5, &slow);
                clock += gap;
            }
            rest.OnGameWrite(clock);
            book.OnGameWrite(clock, rest.UsualMs(), rest.OverdueMs(), 5, &slow);
        };
        WriteRest old, now;
        CoreBook book, oldBook;
        CoreBook::Slow slow;
        bool isSlow = false;
        usual(old, oldBook, 200, 8.4);
        const Seen was = bound(old, oldBook, 6.5, 1.5, false, 0.1, &slow, &isSlow);
        Check(was.gap > 100.0 && was.gap < 103.0 && isSlow, "bound to the watcher's core, as it was: 100 to 103 ms, run79's frames");
        usual(now, book, 200, 8.4);
        Check(now.OverdueMs() > 12.5 && now.OverdueMs() < 12.7 && now.UsualMs() > 8.3 && now.UsualMs() < 8.5, "overdue: 1.5 times the usual frame");
        const Seen is = bound(now, book, 6.5, 1.5, true, 0.1, &slow, &isSlow);
        std::printf("      a thread bound to the core: %.1f ms from write to write as it was, %.1f now\n", was.gap, is.gap);
        Check(is.gap < 15.0 && is.wait < 0.7 && !isSlow, "... now: under 15 ms at 120 frames a second");
        uint32_t overdue = 0, soon = 0;
        book.Take(&overdue, &soon);
        Check(overdue == 1 && soon == 1, "the book: one write overdue, and it came right after the core was given away");
        Check(bound(now, book, 2.0, 2.0, true, 0.1, &slow, &isSlow).gap < 6.0, "one that is ready while the watcher rests is done before the usual frame ends");
        WriteRest fresh;
        CoreBook freshBook;
        fresh.OnGameWrite(clock);
        freshBook.OnGameWrite(clock, 0, 30, 5, &slow);
        const Seen first = bound(fresh, freshBook, 6.5, 1.5, true, 0.1, &slow, &isSlow);
        Check(fresh.UsualMs() == 0 && first.gap > 30.0 && first.gap < 33.0, "nothing learned yet (the briefing's first frame): 30 ms, not 100");
        WriteRest heavy;
        CoreBook heavyBook;
        usual(heavy, heavyBook, 200, 26.0);
        Check(heavy.OverdueMs() == 30.0, "a mission at 38 frames a second: overdue after 30 ms, never later");
        for (int i = 0; i < 40; ++i) {
            clock += 101.0;
            heavy.OnGameWrite(clock);
        }
        Check(heavy.OverdueMs() == 30.0 && heavy.UsualMs() == 26.0, "a third of the frames at 101 ms do not move it");

        // No write of the game's may get through more often than before: what an ordinary frame's write waits to be seen.
        // Run79's own gaps in play, from the `long:` lines, among usual ones.
        const double run79[] = {12.4, 11.8, 17.1, 13.3, 11.7, 12.1, 20.8, 27.7, 34.9, 21.2, 15.6, 28.0, 101.7, 102.6, 70.4};
        WriteRest r;
        double at = 10000.0, worst = 0, worstNap = 0;
        int frames = 0, waited = 0, early = 0;
        for (int i = 0; i < 6000; ++i) {
            const double gap = i % 9 == 8 ? run79[(i / 9) % std::size(run79)] : 7.2 + (i * 7919 % 100) * 0.03;
            r.OnGameWrite(at);
            r.OnGameWrite(at + 0.3);
            const double next = at + gap, late = r.OverdueMs();
            double t = at + 0.3, napFrom = 0;
            while (t < next) {
                double s = r.SleepMs(t);
                if (s < 0.5) s = r.NapMs(t, true);
                napFrom = s > 0 ? t : 0;
                t += s > 0 ? s + 0.2 : 0.01;  // a timer 0.2 ms late
            }
            ++frames;
            const double wait = t - next;
            if (wait > 0.02) {
                ++waited;
                if (gap < late) ++early;
                worst = std::max(worst, wait);
                if (napFrom > 0) worstNap = std::max(worstNap, wait);
            }
            at = next;
        }
        std::printf("      %d frames, %d writes in a nap, %d of them not overdue; the longest unseen %.2f ms\n", frames, waited, early, worst);
        Check(early == 0, "a write that is not overdue is seen at once, as before");
        Check(waited > 0 && worst <= 0.72 && worst == worstNap, "one that is: within a nap and the timer's lateness, never a time slice");
        // ... and those are what the visits stand in for.
        constexpr uint32_t kThread = 1, kPresent = 2;
        Check(!Covers(kThread, kPresent, kThread, false) && Covers(kThread, kPresent, kThread, true), "the Present writes for the watcher while it naps, and only then");
        Check(!Covers(0, kPresent, kThread, true) && Covers(kPresent, kPresent, kThread, false), "with the watcher's writes switched off it does not; by its own word it does");
        r.OnGameWrite(at);
        Check(r.NapMs(at + 400.0, false) == WriteRest::kNapMs && r.NapMs(at + 5.0, false) == 0, "`rest off`: no nap after a rest, but overdue is overdue");
        Check(WriteRest{}.NapMs(5.0, false) == WriteRest::kNapMs, "no write seen since the start: it naps");
        // On processors of its own: no nap in play, nor in a hitch.
        WriteRest own;
        double t = 0;
        for (int i = 0; i < 200; ++i) own.OnGameWrite(t += 13.9);
        Check(own.NapMs(t + 21.0, true) == WriteRest::kNapMs, "72 frames a second, any processor: a nap from 20.9 ms on");
        own.OnOwnCores(true);
        bool none = true;
        for (double late = 0.5; late < 249.0; late += 0.25) none = none && own.NapMs(t + late, true) == 0;
        Check(none && own.OverdueMs() == WriteRest::kOwnMs && own.NapMs(t + 250.5, true) == WriteRest::kNapMs,
              "its own processors: none before a quarter of a second without a write");
        WriteRest quick, crawl;
        for (int i = 0; i < 200; ++i) quick.OnGameWrite(i * 8.3), crawl.OnGameWrite(i * 90.0);
        quick.OnOwnCores(true), crawl.OnOwnCores(true);
        Check(quick.OverdueMs() == WriteRest::kOwnMs && crawl.OverdueMs() == WriteRest::kOwnMs, "... at any speed, also before anything is learned");
        // The gaps that ended with a frame of the game's own camera (runs 84 and 85, 72 a second): the watcher was in a nap at each. Now it is
        // looking, and sees the write within a look (10 us here).
        const double through[] = {44.3, 55.3, 59.0, 108.3};
        int inNapWas = 0, inNapNow = 0;
        double longest = 0;
        for (const double gap : through) {
            WriteRest w;
            double at = 0;
            for (int i = 0; i < 200; ++i) w.OnGameWrite(at += 13.9);
            w.OnOwnCores(true);
            inNapWas += gap > 41.7 ? 1 : 0;  // three usual frames, as it was
            double x = at + 0.3;
            while (x < at + gap) {
                double s = w.SleepMs(x);
                if (s < 0.5) s = w.NapMs(x, true);
                if (s > 0 && x + s + 0.2 > at + gap) ++inNapNow;
                x += s > 0 ? s + 0.2 : 0.01;
            }
            longest = std::max(longest, x - at - gap);
        }
        std::printf("      runs 84 and 85, 4 gaps that let the game's camera through: in a nap %d as it was, %d now; the write is seen after %.3f ms at most\n",
                    inNapWas, inNapNow, longest);
        Check(inNapWas == 4 && inNapNow == 0 && longest <= 0.011, "a hitch: the write that ends it is seen at once");
    }
    // ---- Processors no thread of the game's is tied to ----
    {
        std::vector<uint64_t> pairs, threads(130, 0xFFFF);
        for (int i = 0; i < 16; i += 2) pairs.push_back(3ull << i);
        Check(OwnCores(0xFFFF, threads, pairs) == 0, "no thread is tied: no reason to choose");
        for (const uint64_t m : {0xEull, 0x70ull, 0xFull, 0x3Eull, 0x2ull, 0x8ull, 0x4ull, 0x1ull, 0xCull}) threads.push_back(m);
        Check(OwnCores(0xFFFF, threads, pairs) == 0xFF00, "run81's threads: 8 to 15, not 7, whose core has the game's 6");
        Check(OwnCores(0xFF, threads, pairs) == 0x80, "8 logical processors: 7 alone is better than any other");
        Check(OwnCores(0xF, threads, pairs) == 0, "4: the game is tied to all of them: anywhere, and it naps");
        Check(OwnCores(0xFFFF, threads, {}) == 0xFF80, "without the cores' list: whatever is free");
        threads.push_back(0xFFFFFFFFull);
        Check(OwnCores(0xFFFF, threads, pairs) == 0xFF00, "a mask wider than the process is no tie");
    }
    // ---- The line for a long gap ----
    {
        CoreBook b;
        CoreBook::Slow s;
        b.OnGameWrite(100.0, 8.4, 12.6, 3, &s);
        b.Away(101.0, 104.2, false, 3);
        Check(b.OnGameWrite(202.0, 8.4, 12.6, 3, &s) && s.naps == 0, "102 ms, and the watcher never gave its core away");
        const std::string spun = SlowText(s);
        Check(spun.find("SPUN ON") != std::string::npos && spun.find("on core 3 (1 core since") != std::string::npos, "... the line says so");
        b.Away(203.0, 206.2, false, 3);
        for (int i = 0; i < 100; ++i) b.Away(214.6 + i * 0.5, 215.1 + i * 0.5, true, 3 + i / 50);
        Check(b.OnGameWrite(265.0, 8.4, 12.6, CoreBook::kSameCore, &s) && s.naps == 100 && s.cores == 2 && s.core == 4, "63 ms with naps: not the watcher's doing");
        std::printf("      cam: slow: %s\n      cam: slow: %s\n", spun.c_str(), SlowText(s).c_str());
        Check(SlowText(s).find("gave its core away 100 times until the write came, 50.4 ms after the first") != std::string::npos, "... and how long the write still took");
        b.Away(264.9, 265.4, true, 4);
        Check(!b.OnGameWrite(273.4, 8.4, 12.6, 4, &s), "a nap a visit ended does not count for the next frame");
        uint32_t overdue = 0, soon = 0;
        b.Take(&overdue, &soon);
        Check(overdue == 1 && soon == 0, "one overdue, and not soon after");
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
