// The one-pair buffer (`buffer` in rubiconvr_pace.txt, src/pace/PaceMath.h PickPair and PlanSteady) against the
// pacing before it, on timings like run61's (2026-12-22, 120 Hz, docs/FRAME-PACING.md "Run61"): a game with its own
// 120 fps limiter, its frame's CPU part, both eyes' GPU parts with the scan and the patch between them, spikes, the
// headset thread's jitter and its missed frames. Counts what the headset frames got: pairs shown twice (repeated) and
// never (skipped). The eye slots are the real ring's rules (src/render/FrameRing.h), so a waiting pair that is written
// over would show. Run:
//   build\bin\pace_replay_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "pace/PaceMath.h"
#include "render/FrameRing.h"

using namespace rv::pace;
namespace ring = rv::framering;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Random {
    uint64_t s = 0x9E3779B97F4A7C15ull;
    explicit Random(uint64_t seed) { s ^= seed * 0xD1342543DE82EF95ull; }
    double Next() {  // [0, 1)
        s ^= s >> 12, s ^= s << 25, s ^= s >> 27;
        return static_cast<double>((s * 0x2545F4914F6CDD1Dull) >> 11) / 9007199254740992.0;
    }
    double Normal() {
        double t = -6.0;
        for (int i = 0; i < 12; ++i) t += Next();
        return t;
    }
    double Exp() { return -std::log(1.0 - Next()); }
};
int64_t Ns(double ms) { return static_cast<int64_t>(ms * 1e6); }

// Everything in ms.
struct Scene {
    double hz = 120.0;
    double limiter = 1000.0 / 120.0;  // the game's own cap: from one frame's start to the next (0: none)
    double cpu = 6.0, cpuJitter = 1.0;
    double spikes = 0.0, spikeMs = 3.0;  // the share of frames with a spike, and its mean
    double left = 2.6, right = 2.75, gpuJitter = 0.12;
    double scan = 0.85, patch = 0.09, restore = 0.08;
    double pickJitter = 0.15;
    double headsetStalls = 0.0;   // a second: the XR thread away for 8 to 20 ms (xrEndFrame)
    double firstFrame = 0.0;      // where in the headset's period the game starts
};

struct Outcome {
    double fps = 0, repeated = 0, skipped = 0, margin = 0, wait = 0, waiting = 0, held = 0, spread = 0;
    double lost = 0, headset = 0;
    int64_t heldMax = 0;
    uint64_t outOfOrder = 0, overwritten = 0, noSlot = 0;
};

constexpr int kNone = 0, kBefore = 1, kBuffer = 2;  // no pacing; the pacing as it was; with `buffer`

Outcome Play(const Scene& c, int mode, double seconds, uint64_t seed) {
    Random rnd(seed);
    const int64_t T = Ns(1000.0 / c.hz);
    const int slots = mode == kBuffer ? 6 : ring::kSlots;
    const double warm = 2.0;
    Outcome o;

    PhaseLock lock;
    Grid grid;
    FrameTime frame;
    Steady steady;
    Settings settings;
    settings.on = mode != kNone;

    // The game.
    int64_t release = Ns(1000.0 + c.firstFrame), prevRelease = 0, lastStart = 0;
    int64_t done1 = 0, done2 = 0;  // the last two frames' ends on the GPU
    struct Pending {
        int64_t done, frameNs;
    };
    std::vector<Pending> pending;
    size_t pendingAt = 0;
    std::vector<int64_t> doneOf(1, 0);  // by frame id (from 1)
    ring::Slot slot[8] = {};
    std::vector<char> seen(1, 0);

    auto doneBy = [&](int64_t t) {  // the fence's completed value at `t`: the queue is in order
        uint64_t v = 0;
        for (size_t i = doneOf.size(); i-- > 1;)
            if (doneOf[i] <= t) return static_cast<uint64_t>(i);
        return v;
    };
    std::vector<std::pair<uint64_t, int64_t>> reads;  // the XR queue: its fence value, when it is reached
    uint64_t readValue = 0;
    auto readBy = [&](int64_t t) {
        uint64_t v = 0;
        for (const auto& r : reads)
            if (r.second <= t) v = std::max(v, r.first);
        return v;
    };

    uint64_t shown = 0, headsetFrames = 0, repeated = 0, gameFrames = 0, framesAtWarm = 0, heldFrames = 0, lostAtWarm = 0;
    double marginSum = 0, waitSum = 0, heldSum = 0;
    uint64_t marginN = 0, waitN = 0, waiting = 0, freshN = 0;
    const int64_t begin = Ns(1003.0), warmEnd = begin + Ns(warm * 1000.0), end = begin + Ns((warm + seconds) * 1000.0);

    // The next game frame, worked out ahead of its Present.
    int64_t present = 0, done = 0;
    auto plan = [&] {
        const double cpu = std::max(0.3, c.cpu + rnd.Normal() * c.cpuJitter) + (rnd.Next() < c.spikes ? rnd.Exp() * c.spikeMs : 0.0);
        int64_t start = release;
        if (c.limiter > 0 && lastStart) start = std::max(start, lastStart + Ns(c.limiter));
        start = std::max(start, done2);  // two frames in flight at most
        lastStart = start;
        present = start + Ns(cpu);
        auto part = [&](double ms) { return Ns(ms * (1.0 + (rnd.Next() * 2.0 - 1.0) * c.gpuJitter)); };
        const int64_t leftDone = std::max(present, std::max(done1, start + Ns(cpu * 0.4)) + part(c.left));
        const int64_t scanDone = present + Ns(c.scan * (0.8 + rnd.Next() * 0.5));
        done = std::max(leftDone, scanDone) + Ns(c.patch + c.restore + 0.1) + part(c.right);
    };
    plan();

    int64_t due = begin;
    while (due < end) {
        const int64_t pick = due + Ns(std::fabs(rnd.Normal()) * c.pickJitter);
        while (present <= pick) {
            // The frame's Present: its pair goes into a slot (GameEyeSource Submit), finished at `done`.
            const uint64_t id = doneOf.size();
            doneOf.push_back(done);
            seen.push_back(0);
            const int at = ring::PickWrite(slot, slots, doneBy(present), readBy(present));
            if (at < 0) {
                ++o.noSlot;
            } else {
                if (slot[at].written > shown) ++o.overwritten;
                slot[at].written = id;
                slot[at].readFence = 0;
            }
            done2 = done1;
            done1 = done;
            ++gameFrames;
            if (prevRelease) pending.push_back({done, done - prevRelease});
            while (pendingAt < pending.size() && pending[pendingAt].done <= present) frame.Add(pending[pendingAt++].frameNs);
            HoldIn in;
            in.on = settings.on;
            in.grid = grid;
            in.nowNs = present;
            in.prevReleaseNs = prevRelease;
            in.frameNs = frame.Ready() ? frame.MeanNs() : 0;
            in.leadNs = LeadNs(settings, frame.DevNs());
            const Hold h = mode == kBuffer ? PlanSteady(in, &steady) : PlanHold(in);
            o.heldMax = std::max(o.heldMax, h.holdNs);
            if (h.holdNs > 0 && present >= warmEnd) ++heldFrames, heldSum += static_cast<double>(h.holdNs);
            release = prevRelease = present + h.holdNs;
            plan();
        }
        // The headset frame's pick (GameEyeSource NewestPair).
        lock.Update(pick, T);
        grid = lock.Get(true);
        const uint64_t finished = doneBy(pick);
        uint64_t ids[8] = {};
        for (int i = 0; i < slots; ++i)
            if (slot[i].written && slot[i].written <= finished) ids[i] = slot[i].written;
        const PairChoice choice = PickPair(ids, slots, shown, mode == kBuffer ? kKeepWaiting : 0);
        const bool count = pick >= warmEnd;
        if (count && !headsetFrames) framesAtWarm = gameFrames, lostAtWarm = steady.lost;
        if (count) ++headsetFrames;
        if (choice.at >= 0) {
            const uint64_t id = ids[choice.at];
            if (id <= shown || seen[id]) ++o.outOfOrder;
            seen[id] = 1;
            shown = id;
            slot[choice.at].readFence = ++readValue;
            reads.push_back({readValue, pick + Ns(1.0)});
            if (reads.size() > 64) reads.erase(reads.begin(), reads.begin() + 32);
            if (count) {
                ++freshN;
                waitSum += static_cast<double>(pick - doneOf[id]), ++waitN;
                marginSum += static_cast<double>(pick - doneOf[finished]), ++marginN;
                if (choice.waiting) ++waiting;
            }
        } else if (count) {
            ++repeated;
        }
        due += T;
        if (rnd.Next() < c.headsetStalls / c.hz) due += T * (1 + static_cast<int64_t>(rnd.Next() * 2.0));
    }
    const double s = static_cast<double>(end - warmEnd) / 1e9;
    const double frames = static_cast<double>(gameFrames - framesAtWarm);
    o.fps = frames / s;
    o.headset = static_cast<double>(headsetFrames) / s;
    o.repeated = static_cast<double>(repeated) / s;
    o.skipped = std::max(0.0, frames - static_cast<double>(freshN)) / s;
    o.margin = marginN ? marginSum / static_cast<double>(marginN) / 1e6 : 0;
    o.wait = waitN ? waitSum / static_cast<double>(waitN) / 1e6 : 0;
    o.waiting = static_cast<double>(waiting) / s;
    o.held = heldFrames ? heldSum / static_cast<double>(heldFrames) / 1e6 : 0;
    o.spread = static_cast<double>(frame.DevNs()) / 1e6;
    o.lost = static_cast<double>(steady.lost - lostAtWarm) / s;
    return o;
}

// The mean of a few runs.
Outcome Runs(const Scene& c, int mode, double seconds = 40.0, int runs = 6) {
    Outcome m;
    for (int i = 0; i < runs; ++i) {
        const Outcome o = Play(c, mode, seconds, static_cast<uint64_t>(i) + 1);
        m.fps += o.fps / runs, m.repeated += o.repeated / runs, m.skipped += o.skipped / runs, m.margin += o.margin / runs;
        m.wait += o.wait / runs, m.waiting += o.waiting / runs, m.held += o.held / runs, m.spread += o.spread / runs;
        m.lost += o.lost / runs, m.headset += o.headset / runs;
        m.heldMax = std::max(m.heldMax, o.heldMax);
        m.outOfOrder += o.outOfOrder, m.overwritten += o.overwritten, m.noSlot += o.noSlot;
    }
    return m;
}
void Print(const char* what, const Outcome& o) {
    std::printf("      %-10s game %5.1f fps, repeated %4.1f, skipped %4.1f a second | the pair shown was done %5.2f ms before; "
                "one waiting %5.1f a second; held %.2f ms\n",
                what, o.fps, o.repeated, o.skipped, o.wait, o.waiting, o.held);
}
}  // namespace

int main() {
    // ---- Which pair a headset frame shows ----
    {
        const uint64_t one[] = {0, 4, 6, 8};
        PairChoice c = PickPair(one, 4, 8, 1);
        Check(c.at == -1 && !c.waiting && !c.passed, "nothing newer than the last one shown: that one again");
        c = PickPair(one, 4, 6, 1);
        Check(c.at == 3 && c.waiting == 0 && c.passed == 0, "one new pair: shown, none waits");
        c = PickPair(one, 4, 4, 1);
        Check(c.at == 2 && c.waiting == 1 && c.passed == 0, "two new pairs: the older one, the newer waits");
        c = PickPair(one, 4, 0, 1);
        Check(c.at == 2 && c.waiting == 1 && c.passed == 1, "three: the oldest is passed over, never more than one waits");
        c = PickPair(one, 4, 0, 0);
        Check(c.at == 3 && c.waiting == 0 && c.passed == 2, "without `buffer`: the newest, the others are never shown");
        const uint64_t mixed[] = {9, 3, 0, 5, 7, 1};
        c = PickPair(mixed, 6, 4, 1);
        Check(c.at == 4 && c.waiting == 1 && c.passed == 1, "slots in any order");
        const uint64_t none[] = {0, 0, 0};
        Check(PickPair(none, 3, 0, 1).at == -1, "empty slots");
    }

    // ---- The schedule ----
    {
        const int64_t T = 8333333, F = 7 * kMs, L = 1 * kMs, pick0 = 1000 * kMs;
        HoldIn in;
        in.grid.anchorNs = in.grid.lastNs = pick0;
        in.grid.periodNs = T;
        in.grid.showing = 1;
        in.frameNs = F;
        in.leadNs = L;
        const int64_t r0 = pick0 - L - F;
        Steady s;
        auto at = [&](int64_t now) {  // the game's Present, a headset frame just before it
            in.nowNs = in.grid.lastNs = now;
            return PlanSteady(in, &s);
        };
        Hold h = at(r0 - 2 * kMs);
        Check(h.why == Why::Held && h.releaseNs == r0 && s.slotNs == r0, "the first hold: the next slot");
        in.prevReleaseNs = r0;
        h = at(r0 + 5 * kMs);
        Check(h.why == Why::Held && h.releaseNs == r0 + T, "early: held until its slot, one period on");
        // 6 ms late (more than half a period): released at once, and so are the next ones until it has caught up.
        h = at(r0 + 2 * T + 6 * kMs);
        Check(h.why == Why::Late && !h.holdNs && s.slotNs == r0 + 2 * T && !s.lost, "6 ms late: released at once, its slot kept");
        in.prevReleaseNs = in.nowNs;
        h = at(in.nowNs + 6 * kMs);
        const Hold before = PlanHold(in);
        Check(h.why == Why::Late && !h.holdNs, "the next one, 3.7 ms behind: at once too");
        Check(before.why == Why::Held && before.holdNs > 4 * kMs, "... where the hold before it waited for the next grid point (a frame lost)");
        h = at(in.nowNs + 4 * kMs);
        Check(h.why == Why::Held && h.releaseNs == r0 + 4 * T, "caught up: back on its slots");
        // A hitch of three periods.
        h = at(r0 + 8 * T + 1 * kMs);
        Check(h.why == Why::Late && s.slotNs == r0 + 8 * T && s.lost == 3, "a hitch: three slots missed, counted, no catching up over them");
        h = at(r0 + 9 * T - 1 * kMs);
        Check(h.why == Why::Held && h.releaseNs == r0 + 9 * T, "... and the next frame is held for its own slot");
        // The frame time jumps by 3 ms: the releases move 50 us a frame, not at once.
        in.frameNs = F + 3 * kMs;
        h = at(r0 + 10 * T - 3 * kMs);
        Check(h.releaseNs == r0 + 10 * T - kPhaseStepNs, "a longer frame time moves the slots 50 us a frame");
        // One period more is the same grid.
        in.frameNs = F + T;
        s.phaseNs = L + F;
        h = at(r0 + 11 * T - 3 * kMs);
        Check(h.releaseNs == r0 + 11 * T && s.phaseNs == L + F, "a frame time one period longer moves nothing");
        in.frameNs = 0;
        Check(PlanSteady(in, &s).why == Why::Measuring && !s.have, "no frame time: no hold, no schedule");
        in.frameNs = F;
        in.grid.showing = 0;
        Check(PlanSteady(in, &s).why == Why::NoHeadset, "no image in the headset: no hold");
        in.grid.showing = 1;
        in.grid.lastNs = in.nowNs - 3 * T;
        Check(PlanSteady(in, &s).why == Why::Stalled && !s.have, "the XR thread stalled: no hold");
        in.on = false;
        Check(PlanSteady(in, &s).why == Why::Off, "off: no hold");
        // Whatever comes in, never held longer than a period.
        Random rnd(7);
        int64_t most = 0, least = 0;
        Steady any;
        int64_t now = pick0;
        for (int i = 0; i < 50000; ++i) {
            HoldIn r;
            now += Ns(rnd.Next() * 20.0);
            r.grid.anchorNs = now - Ns(rnd.Next() * 30.0);
            r.grid.lastNs = now - Ns(rnd.Next() * 15.0);
            r.grid.periodNs = T;
            r.grid.showing = 1;
            r.nowNs = now;
            r.frameNs = Ns(1.0 + rnd.Next() * 40.0);
            r.leadNs = Ns(rnd.Next() * 10.0);
            const Hold rh = PlanSteady(r, &any);
            most = std::max(most, rh.holdNs);
            least = std::min(least, rh.holdNs);
            if (rh.releaseNs != r.nowNs + rh.holdNs) most = INT64_MAX;
            now = rh.releaseNs;
        }
        Check(least == 0 && most <= T, "50000 random inputs: every hold within 0..one period");
    }

    // ---- Run61 again: before and with `buffer` ----
    uint64_t outOfOrder = 0, overwritten = 0, noSlot = 0;
    int64_t heldMax = 0;
    auto both = [&](const char* name, const Scene& s, Outcome* before, Outcome* buffer) {
        std::printf("  %s\n", name);
        *before = Runs(s, kBefore);
        *buffer = Runs(s, kBuffer);
        Print("before:", *before);
        Print("buffer:", *buffer);
        outOfOrder += buffer->outOfOrder;
        // (While the XR thread is away more pairs pile up than there are slots: the oldest go, which it would pass over.)
        if (s.headsetStalls == 0) overwritten += buffer->overwritten, noSlot += buffer->noSlot;
        heldMax = std::max(heldMax, buffer->heldMax);
    };
    Outcome a, b;
    {
        // 11:38:34: 120.0 fps, never held ("late, released at once"), frame time 8.6 ms (spread 0.24), and still 28
        // repeated and 28 skipped: every frame ended within a few tenths of a ms of the pick, and the game's own
        // limiter leaves no time to move away from it.
        // When each frame is late for its pick or not by its own small jitter, with the chance p, a second has
        // 120 p (1 - p) skips and as many repeats: 30 at most. 28 is that worst case, so nothing else has to add to it.
        // The band of phases where it happens is as narrow as the jitter (about 0.4 ms of the 8.3): the steps here
        // must be finer than that (20 steps of 0.42 ms went past it and found 9).
        Scene s;
        s.cpu = 1.2, s.cpuJitter = 0.2, s.left = 0.6, s.right = 0.3, s.scan = 0.06, s.patch = s.restore = 0.0;
        constexpr int kPhases = 100;
        double worst = 0, worstRepeat = 0, spread = 0, worstNew = 0, skipNew = 0;
        int bad = 0;
        for (int i = 0; i < kPhases; ++i) {  // wherever the game's limiter happens to stand
            s.firstFrame = i * 8.3333 / kPhases;
            const Outcome x = Play(s, kNone, 10.0, 3), y = Play(s, kBuffer, 10.0, 3);
            if (x.skipped > worst) worst = x.skipped, worstRepeat = x.repeated;
            spread += x.spread / kPhases;
            bad += x.skipped >= 15.0 ? 1 : 0;
            worstNew = std::max(worstNew, y.repeated);
            skipNew = std::max(skipNew, y.skipped);
        }
        std::printf("  a steady game at 120 fps that nothing holds (spread %.2f ms), over %d phases: the newest pair skips up to "
                    "%.1f and repeats %.1f a second (15 or more in %d phases); with `buffer` at most %.1f repeated, %.1f skipped\n",
                    spread, kPhases, worst, worstRepeat, bad, worstNew, skipNew);
        Check(worst >= 25.0 && worstRepeat >= 25.0 && worst < 33.0,
              "the phase alone does it: 120 fps, steady, and about 28 pairs a second never shown, as many shown twice (run61: 28 and 28)");
        Check(bad >= 1 && bad <= 15, "... only where the frames end within a few tenths of a ms of the pick");
        Check(worstNew <= 1.0 && skipNew <= 1.0, "`buffer`: at most one repeat and one skip a second at any phase");
    }
    {
        // 11:37:29-36: 117-120 fps, spread 0.4-1.7 ms, 2-21 repeated and 2-18 skipped (9.1 and 8.7 in the seconds at
        // 119 fps and over).
        Scene s;
        s.cpu = 5.9, s.cpuJitter = 1.5, s.gpuJitter = 0.25;
        both("in play, light (run61: 119.6 fps, 9.1 repeated, 8.7 skipped)", s, &a, &b);
        Check(a.repeated > 6.0 && a.skipped > 5.0, "the pacing before: repeats and skips as in the log");
        Check(b.repeated <= 2.0 && b.skipped <= 0.5, "`buffer`: at most 2 repeats a second and no skips at (nearly) 120 fps");
        Check(b.fps >= a.fps - 0.05, "... and no fewer game frames");
        Check(b.wait < 9.0, "... the pair shown finished less than one headset frame and 1 ms ago, on average");
    }
    {
        // The same with time to spare: no frame is missed, so nothing may repeat.
        Scene s;
        s.cpu = 4.5, s.cpuJitter = 0.9, s.limiter = 0.0;
        both("a game with time to spare", s, &a, &b);
        Check(b.fps > 119.9 && b.fps < 120.1, "`buffer`: exactly the headset's rate");
        Check(b.repeated <= 0.1 && b.skipped <= 0.1, "... every pair shown once");
    }
    {
        // Boosting: 105-118 fps, 11.4 repeated and 5.6 skipped on average, spread 1.3 ms.
        Scene s;
        s.cpu = 6.3, s.cpuJitter = 1.0, s.spikes = 0.1, s.spikeMs = 4.0, s.gpuJitter = 0.2;
        s.left = 4.3, s.right = 3.1, s.scan = 1.8, s.patch = 0.33, s.restore = 0.34;
        both("boosting (run61: 113.6 fps, 11.4 repeated, 5.6 skipped)", s, &a, &b);
        Check(a.skipped > 1.5, "the pacing before: skips while the game is too slow already");
        Check(b.skipped <= 0.3, "`buffer`: no skips");
        Check(b.repeated <= b.headset - b.fps + 0.5, "... and only the repeats of the frames the game did not make");
        Check(b.fps > a.fps + 0.5, "... of which it makes more: a late game is not held");
        // What costs the game frames under 120: not our own time after the Present, the game's own long frames. Run61's
        // log says so (docs/FRAME-PACING.md "Where the frames under 120 go"), and the made-up game must say the same.
        auto lighter = [](Scene x) {  // half the scan, and the writes and their undoing 0.37 ms shorter
            x.scan = 0.9, x.patch = 0.15, x.restore = 0.15;
            return x;
        };
        const Outcome light = Runs(lighter(s), kBuffer);
        Print("  ours less:", light);
        Check(std::fabs(light.fps - b.fps) < 0.6, "half our own part: no more game frames (run61: 0.05 ms of frame for each ms of ours)");
        Scene calm = s;
        calm.spikes = 0.0;
        const Outcome even = Runs(calm, kBuffer);
        Print("  no spikes:", even);
        Check(even.fps > 119.0 && even.repeated < 1.0, "without the game's long frames, with all of our part: the headset's rate");
        // It would be game frames if the GPU were the limit: a left eye that takes the GPU 0.9 ms longer.
        Scene heavy = s;
        heavy.left = 5.2;
        const Outcome full = Runs(heavy, kBuffer), fullLess = Runs(lighter(heavy), kBuffer);
        Print("  GPU full:", full);
        Print("  ours less:", fullLess);
        Check(fullLess.fps > full.fps + 2.0, "with the GPU full our own part would count: the model can tell the two apart");
    }
    {
        // A game that makes 110.
        Scene s;
        s.limiter = 1000.0 / 110.0, s.cpu = 6.5, s.cpuJitter = 1.0;
        both("110 fps", s, &a, &b);
        Check(b.fps > 109.0 && b.fps <= 110.1, "110 game frames a second, never held below that");
        Check(b.repeated > 9.0 && b.repeated < 11.5 && b.skipped <= 0.2, "`buffer`: about 10 repeats and no skips");
    }
    {
        // The XR thread loses headset frames (xrEndFrame up to 29 ms in run61): what it missed cannot be shown.
        Scene s;
        s.cpu = 5.9, s.cpuJitter = 1.0, s.headsetStalls = 0.5;
        both("the XR thread away twice every four seconds", s, &a, &b);
        Check(b.skipped <= 1.0 && b.repeated <= a.repeated, "`buffer`: only the headset's own missed frames are passed over");
    }
    {
        // 72 and 90 Hz, the headset slower than the game.
        for (const double hz : {72.0, 90.0}) {
            Scene s;
            s.hz = hz;
            s.cpuJitter = 1.5, s.spikes = 0.03, s.spikeMs = 3.0;
            char name[64];
            std::snprintf(name, sizeof(name), "%.0f Hz, the game good for 120", hz);
            both(name, s, &a, &b);
            Check(b.fps > hz - 0.3 && b.fps < hz + 0.1, "the headset's rate, no more, no less");
            Check(b.repeated <= 0.5 && b.skipped <= 0.3, "`buffer`: every pair shown once");
        }
        Scene s;
        s.hz = 90.0, s.cpu = 7.5, s.cpuJitter = 1.5, s.spikes = 0.08, s.spikeMs = 5.0, s.left = 5.0, s.right = 4.5, s.scan = 1.8;
        s.patch = 0.33, s.restore = 0.34, s.gpuJitter = 0.2;
        both("90 Hz, a heavy scene", s, &a, &b);
        Check(b.skipped <= 0.3 && b.repeated <= b.headset - b.fps + 0.5, "`buffer`: only what the game did not make is repeated");
        // Far below the headset's rate: nothing waits, nothing is held.
        Scene slow;
        slow.limiter = 1000.0 / 60.0;
        both("60 fps on 120 Hz", slow, &a, &b);
        Check(std::fabs(b.fps - 60.0) < 0.5 && b.skipped <= 0.1, "a 60 fps game: its own rate, every frame shown");
        Check(b.wait < 8.4, "... each at the first pick after it was done");
    }
    Check(outOfOrder == 0, "no pair is ever shown twice after another one, or out of order");
    Check(overwritten == 0 && noSlot == 0, "six slots: a waiting pair is never written over, a free slot is always there");
    Check(heldMax <= Ns(1000.0 / 72.0), "no hold is longer than one headset period");

    // ---- The line ----
    {
        Summary s;
        s.periodNs = 8333333;
        s.gameFrames = 115;
        for (int i = 0; i < 120; ++i) s.show.Frame(i % 24 != 0);
        const std::string before = SummaryText(s);
        s.buffer = true;
        s.waited = 60, s.passed = 1, s.late = 40, s.lost = 5;
        const std::string t = SummaryText(s);
        std::printf("      pace: %s\n", t.c_str());
        Check(before.find("buffer") == std::string::npos && t.rfind(before, 0) == 0, "without `buffer` the line is as it was; with it, the same and more");
        Check(t.find("; buffer ON: a pair waited for the next headset frame 60.0 times a second, 1.0 passed over; the game behind "
                     "its slot in 40.0 frames, 5.0 slots missed; the fewest repeats possible 5.0") != std::string::npos,
              "... the buffer's own counts");
        // Run63: skipped, though the rule passed none over.
        s.gameFrames = 123, s.passed = 1, s.withheld = 5;
        Check(SummaryText(s).find("not our rule's: 5.0 pairs kept back (the camera guard), 2.0 frames without a right eye") != std::string::npos,
              "... and which of the skipped were not its doing");
        s.withheld = 40;
        Check(SummaryText(s).find("40.0 pairs kept back (the camera guard), 0.0 frames without") != std::string::npos, "... never below none");
    }
    // ---- The word, and the pose with it ----
    {
        Check(!Parse(false, "").buffer && !Parse(true, "on log").buffer, "`buffer` is off unless the file says it");
        Check(Parse(true, "on\nlog\nbuffer").buffer && Parse(true, "buffer on").buffer, "buffer, buffer on");
        Settings s = Parse(true, "on buffer off log");
        Check(s.on && !s.buffer && s.log, "buffer off leaves the pacing on");
        Check(!(Parse(true, "buffer") == Parse(true, "")), "a changed word is noticed");
        Check(Parse(true, "on log buffer").longMs == 0 && Parse(true, "long").longMs == 11.0 && Parse(true, "long on").longMs == 11.0,
              "`long` is off unless the file says it, then 11 ms");
        s = Parse(true, "buffer long 9.5 log");
        Check(s.longMs == 9.5 && s.on && s.buffer && s.log, "long 9.5");
        s = Parse(true, "on long off");
        Check(s.longMs == 0 && s.on, "long off leaves the pacing on");
        s = Parse(true, "long 0 buffer");
        Check(s.longMs == 0 && s.on && s.buffer, "long 0 is long off, never the pacing");
        s = Parse(true, "long 1 buffer");
        Check(s.longMs == 4.0 && s.on && s.buffer && Parse(true, "long 9999").longMs == 200.0, "a limit out of range: the nearest");
        Check(!(Parse(true, "long") == Parse(true, "long 12")), "a changed limit is noticed");
        PoseAhead p;
        for (int i = 0; i < 110; ++i) p.Note(2);
        Check(p.Decide(true, true, true) == 2, "the pose: 2 headset frames ahead");
        for (int i = 0; i < 110; ++i) p.Note(i % 9 < 4 ? 2 : 3);
        Check(p.Decide(true, true, true) == 2, "a pair waiting in half the frames does not move it");
        for (int i = 0; i < 110; ++i) p.Note(i % 10 < 3 ? 2 : 3);
        Check(p.Decide(true, true, true) == 3, "one waiting nearly always: 3 ahead");
        ShowStats w;
        for (int i = 0; i < 120; ++i) w.Frame(i % 10 != 0);
        Check(!w.Locked(108) && w.Following(), "108 of 120: the pose stays predicted (before, it fell back to 0 each such second)");
        ShowStats half;
        for (int i = 0; i < 120; ++i) half.Frame(i % 2 == 0);
        Check(!half.Following(), "a game at half the headset's rate: the current frame's pose");
    }

    std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "PASSED", g_failures);
    return g_failures ? 1 : 0;
}
