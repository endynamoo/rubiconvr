// The camera's path (docs/CAMERA-PATH.md): the AC's place taken as the camera is written (src/body/LivePlace.h), the
// box that never sends a reader away (src/common/NewestBox.h), and the meter (src/camwrite/AcPath.h).
//
// The main part plays the game against the anchor thread as run53's trace shows them: a frame every 8.3 to 9.5 ms, the
// AC moved about 1 ms before the camera, the three cameras written 37 microseconds apart (slot 3, 1, then 0, the drawn
// one), each write waking the anchor thread, whose read takes 20 to 60 microseconds, and now and then much longer. The
// frame's AC is drawn at the place it had when the camera was written. Asked of each way: how far from that place is
// the drawn camera's? Run:
//   build\bin\ac_path_selftest.exe
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "body/LivePlace.h"
#include "camwrite/AcPath.h"
#include "common/NewestBox.h"

using namespace rv;
using namespace rv::liveplace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr double kPerSec = 1e7;  // QueryPerformanceCounter's usual rate
constexpr uint64_t kPhysics = 0x7FF400001000ull, kVt = 0x143700000ull;
int64_t Ticks(double seconds) { return static_cast<int64_t>(std::llround(seconds * kPerSec)); }

// The physics module's first bytes with the AC at `p`, turned by `yaw` (radians).
void Block(uint8_t* b, V3 p, float yaw) {
    std::memset(b, 0, kBlock);
    std::memcpy(b, &kVt, 8);
    const float q[4] = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}, t[4] = {p.x, p.y, p.z, 1};
    std::memcpy(b + kRotAt, q, 16);
    std::memcpy(b + kPosAt, t, 16);
}

enum class Physics { PerFrame, LastFramesTime, Fixed60, Fixed120 };
enum class Flight { Steady, BoostFromStanding, StopAndGo };

struct Play {
    Physics physics = Physics::PerFrame;
    Flight flight = Flight::Steady;
    double speed = 220, msLo = 8.33, msHi = 9.52;  // 120 to 105 frames a second
    double late = 0.08;                            // of the frames: the anchor thread gets its core late
    double missed = 0.01;                          // of the reads fail
    int frames = 4000;
    unsigned seed = 1;
};

struct Result {
    double worstCm = 0, sumCm = 0, firstBoostCm = 0;
    int frames = 0, off = 0, oldReads = 0, boosts = 0;  // off: over 5 cm
    int before = 0;                                     // ... with the camera before the AC, not behind it
    std::vector<acpath::Note> notes;
};

struct Read {
    double at = 0, out = 0;  // when the place was read, when it was published
    bool valid = false;
    int64_t kick = 0;
    V3 place, oldVel;
    Source src;
};

// The speed the game gives the AC in frame i.
double SpeedOf(const Play& p, int i) {
    if (p.flight == Flight::Steady) return p.speed;
    if (p.flight == Flight::BoostFromStanding) return (i / 60) % 2 ? p.speed : 0.0;  // on and off in one frame
    return p.speed * (0.5 + 0.5 * std::sin(i * 0.35));                              // changing all the time
}

Result Run(const Play& p, Step mode) {
    std::mt19937 rng(p.seed);
    std::uniform_real_distribution<double> u(0, 1);
    Result r;
    double t = 1.0, lastMs = 8.7, along = 0, worked = 0, x = 0;
    V3 place{0, 0, 0}, before{0, 0, 0};
    Travel travel;
    OldTravel old;
    double freeAt = 0;
    std::vector<Read> reads;
    for (int i = 0; i < p.frames; ++i) {
        const double ms = p.msLo + (p.msHi - p.msLo) * u(rng);
        t += ms / 1000.0;
        // The game's step for this frame.
        const double v = SpeedOf(p, i);
        if (p.physics == Physics::PerFrame) along += v * ms / 1000.0;
        else if (p.physics == Physics::LastFramesTime) along += v * lastMs / 1000.0;
        else {
            const double h = p.physics == Physics::Fixed60 ? 1.0 / 60 : 1.0 / 120;
            x += ms / 1000.0;
            while (worked + h <= x) {
                worked += h;
                along += v * h;
            }
        }
        lastMs = ms;
        before = place;
        // A long circle, 400 m out: big coordinates, and it turns.
        const double a = along / 400.0;
        place = {static_cast<float>(400 * std::cos(a)), 0.0f, static_cast<float>(400 * std::sin(a))};
        const float yaw = static_cast<float>(-a);
        const double moved = t - 0.001;  // the place changes 1 ms before the camera is written
        auto placeAt = [&](double when) { return when >= moved ? place : before; };
        // The three writes, each waking the anchor thread; this frame's reads.
        const double w[3] = {t, t + 37e-6, t + 75e-6};
        const bool late = u(rng) < p.late;
        double event = w[0];
        int next = 1;
        while (event > 0) {
            const double wake = late ? 100e-6 + 3e-3 * u(rng) : 3e-6 + 12e-6 * u(rng);
            const double start = std::max(event, freeAt) + wake;
            Read d;
            d.at = start + 5e-6;
            d.out = start + 15e-6 + 25e-6 * u(rng);
            d.valid = u(rng) >= p.missed;
            while (next < 3 && w[next] <= start) ++next;
            d.kick = Ticks(w[next - 1]);
            d.place = placeAt(d.at);
            if (d.valid) {
                d.oldVel = old.Read(d.place, Ticks(d.out), kPerSec);
                d.src.physics = kPhysics;
                d.src.physicsVt = kVt;
                const float q[4] = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
                d.src.at = body::PlaceXf(d.place, q);
                d.src.turns = true;
                d.src.vel = travel.Read(d.place, d.kick, kPerSec);
                d.src.qpc = d.kick;
            } else {
                old.Missed();
            }
            reads.push_back(d);
            freeAt = d.out;
            event = next < 3 && w[next] <= d.out ? w[next] : 0;  // woken again by a write during the read
            if (event == 0 && next < 3) event = w[next];         // or by the next one
            if (event > 0) ++next;
        }
        if (reads.size() > 16) reads.erase(reads.begin(), reads.end() - 16);
        // The drawn camera (slot 0), written at w[2]: the newest good read that is out.
        const Read* from = nullptr;
        for (const Read& d : reads)
            if (d.valid && d.out <= w[2]) from = &d;
        if (!from || i < 20) continue;
        V3 used = from->place, bone = used + V3{0, 9.5f, 0.1f}, ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
        Source src = from->src;
        const int64_t now = Ticks(w[2]);
        bool taken = false;
        if (mode == Step::Live) {
            uint8_t b[kBlock];
            Block(b, place, yaw);
            Xf at;
            taken = FromBlock(b, sizeof(b), src, &at) && Reachable(src, at);
            if (taken) Carry(&src, at, &used, &bone, &ax, &ay, &az);
        } else if (mode == Step::Ahead) {
            used = used + AheadBy(src, now, kPerSec);
        } else {
            used = used + OldAheadBy(from->oldVel, Ticks(from->out), now, kPerSec);
        }
        const double cm = camwrite::Len(used - place) * 100.0;
        ++r.frames;
        r.sumCm += cm;
        r.worstCm = std::max(r.worstCm, cm);
        if (cm > 5) ++r.off;
        if (cm > 5 && r.notes.size() >= 4 && i < p.frames - 4 && camwrite::Dot(used - place, place - before) > 0) {
            ++r.before;
            if (mode == Step::Old && p.flight == Flight::Steady)  // the velocity by when our thread got to run
                std::printf("      frame %d: the camera %.1f cm BEFORE the AC: the read's velocity %.1f m/s, stepped %.2f ms\n", i, cm,
                            static_cast<double>(camwrite::Len(from->oldVel)), (w[2] - from->out) * 1000);
        }
        if (w[2] - from->out > 0.002) ++r.oldReads;
        if (p.flight == Flight::BoostFromStanding && v > 0 && SpeedOf(p, i - 1) == 0) {
            ++r.boosts;
            r.firstBoostCm = std::max(r.firstBoostCm, cm);
        }
        acpath::Note n;
        n.qpc = now;
        n.present = static_cast<uint64_t>(i);
        n.used = used;
        n.body = place;
        n.bodyOk = true;
        n.taken = taken;
        n.readQpc = Ticks(from->out);
        n.watched = true;
        n.moves = camwrite::Len(place - before) > 0 ? 1 : 0;
        n.firstMove = n.moves ? Ticks(moved) : 0;
        n.lastMove = Ticks(moved);
        r.notes.push_back(n);
    }
    return r;
}

void Say(const char* what, const Result& r) {
    std::printf("      %-34s worst %7.2f cm, avg %6.2f, over 5 cm in %4d of %d frames (a frame-old read in %d)%s", what, r.worstCm,
                r.frames ? r.sumCm / r.frames : 0.0, r.off, r.frames, r.oldReads, r.boosts ? "" : "\n");
    if (r.boosts) std::printf("; worst first frame of %d boosts %.1f cm\n", r.boosts, r.firstBoostCm);
}

// What the owner's flicker needs: never more than a few centimetres.
bool FewCentimetres(const Result& r) { return r.frames > 1000 && r.worstCm <= 3.0; }

acpath::Second Measure(const std::vector<acpath::Note>& notes) {
    acpath::Book book(kPerSec);
    for (const auto& n : notes) book.Add(n, [](const acpath::Row&) {});
    return book.Take();
}
}  // namespace

int main() {
    // ---- The place in the module's bytes ----
    Source s;
    s.physics = kPhysics;
    s.physicsVt = kVt;
    uint8_t b[kBlock];
    Block(b, {100, 2, -300}, 0.5f);
    Xf at;
    Check(FromBlock(b, sizeof(b), s, &at) && at.t.x == 100 && at.t.y == 2 && at.t.z == -300, "the place read from the module's bytes");
    s.up = 1.5f;
    Check(FromBlock(b, sizeof(b), s, &at) && at.t.y == 3.5f, "... with the height its state adds");
    s.up = 0;
    Check(!FromBlock(b, kBlock - 1, s, &at) && !FromBlock(nullptr, kBlock, s, &at), "too few bytes, none: no place");
    s.physicsVt = kVt + 8;
    Check(!FromBlock(b, sizeof(b), s, &at), "another vtable (the module is gone): no place");
    s.physicsVt = kVt;
    Block(b, {NAN, 0, 0}, 0);
    Check(!FromBlock(b, sizeof(b), s, &at), "not a number: no place");
    Block(b, {1, 2, 3}, 0);
    std::memset(b + kRotAt, 0, 16);
    Check(!FromBlock(b, sizeof(b), s, &at), "no unit quaternion: no place");

    // ---- The anchor carried as one rigid piece ----
    {
        const float q0[4] = {0, std::sin(0.2f), 0, std::cos(0.2f)}, q1[4] = {0, std::sin(0.45f), 0, std::cos(0.45f)};
        const Xf a = body::PlaceXf({200, 0, 100}, q0), to = body::PlaceXf({201.8f, 0.3f, 100.4f}, q1);
        const V3 head{0.1f, 9.57f, -0.4f};
        V3 place = a.t + V3{0, 6, 0}, bone = body::Apply(a, head), ax = a.r0, ay = a.r1, az = a.r2;
        Source c = s;
        c.at = a;
        c.turns = true;
        Carry(&c, to, &place, &bone, &ax, &ay, &az);
        Check(camwrite::Len(bone - body::Apply(to, head)) < 2e-4f && camwrite::Len(place - (to.t + V3{0, 6, 0})) < 1e-4f,
              "carried: the bone where the new matrix puts it, the place with it");
        Check(camwrite::Len(ax - to.r0) < 1e-5f && camwrite::Len(az - to.r2) < 1e-5f, "... and its axes turned");
        const V3 once = bone;
        Carry(&c, to, &place, &bone, &ax, &ay, &az);
        Check(camwrite::Len(bone - once) < 1e-4f, "carried to where it stands: it stays");
        c.at = a;
        c.turns = false;
        bone = a.t + V3{0, 9, 0};
        Carry(&c, to, &place, &bone, &ax, &ay, &az);
        Check(camwrite::Len(bone - (to.t + V3{0, 9, 0})) < 1e-4f, "`source rest`: moved, not turned");
        c.at = a;
        Check(Reachable(c, to) && !Reachable(c, body::PlaceXf({260, 0, 100}, q0)), "60 m in one go is a load, not a move");
    }

    // ---- The yaw ----
    {
        float deg = 0;
        const float q[4] = {0, std::sin(0.5f), 0, std::cos(0.5f)};
        const Xf turned = body::PlaceXf({0, 0, 0}, q);
        Source y;
        Check(!YawOf(y, turned, true, 1.0f, &deg), "no yaw source: none");
        y.yawFrom = YawFrom::Physics;
        y.yawOffset = 180;
        Check(YawOf(y, turned, false, 0, &deg) && std::fabs(deg - (57.29578f + 180)) < 0.01f, "the matrix's own +Z, and the offset");
        y.yawFrom = YawFrom::Address;
        y.yawOffset = 0;
        Check(YawOf(y, turned, true, 1.5f, &deg) && std::fabs(deg - 85.9437f) < 0.01f, "radians from the camera's own field");
        Check(!YawOf(y, turned, false, 1.5f, &deg) && !YawOf(y, turned, true, NAN, &deg) && !YawOf(y, turned, true, 55.0f, &deg),
              "unread, not a number, not an angle: none");
    }

    // ---- The velocity ----
    {
        Travel t;
        OldTravel o;
        Check(camwrite::Len(t.Read({0, 0, 0}, Ticks(1), kPerSec)) == 0, "the first read: no velocity");
        o.Read({0, 0, 0}, Ticks(1), kPerSec);
        V3 v = t.Read({2, 0, 0}, Ticks(1.01), kPerSec), ov = o.Read({2, 0, 0}, Ticks(1.01), kPerSec);
        Check(std::fabs(v.x - 200) < 0.1f && std::fabs(ov.x - 200) < 0.1f, "2 m in 10 ms: 200 m/s, the new way and the old");
        v = t.Read({2, 0, 0}, Ticks(1.01004), kPerSec);
        ov = o.Read({2, 0, 0}, Ticks(1.01004), kPerSec);
        Check(std::fabs(v.x - 200) < 0.1f, "read again 40 microseconds later: still 200 m/s");
        Check(ov.x == 0, "THE FAULT: the old way says 0 there, in every frame (the game writes its cameras three times)");
        v = t.Read({6, 0, 0}, Ticks(1.03), kPerSec);
        Check(std::fabs(v.x - 200) < 0.1f, "a missed read between: the travel of both frames over the time of both");
        v = t.Read({6, 0, 0}, Ticks(1.04), kPerSec);
        Check(v.x == 0, "the next frame at the same place: it stands");
        v = t.Read({500, 0, 0}, Ticks(1.05), kPerSec);
        Check(v.x == 0, "a load: no velocity from it");
        Source a;
        a.vel = {200, 0, 0};
        a.qpc = Ticks(2);
        Check(AheadBy(a, Ticks(2.00007), kPerSec).x == 0, "a read of this frame is this frame's place: no step");
        Check(std::fabs(AheadBy(a, Ticks(2.009), kPerSec).x - 1.8f) < 1e-3f, "a read of the frame before: 9 ms at 200 m/s is 1.8 m");
        Check(AheadBy(a, Ticks(2.2), kPerSec).x == 0, "an old one: no step");
    }

    // ---- The three ways, against the same game ----
    std::printf("the drawn camera's place from the drawn AC's, 105 to 120 frames a second, the anchor thread late in 8 %% of the frames, "
                "1 %% of its reads missed:\n");
    for (double speed : {90.0, 220.0}) {
        Play p;
        p.speed = speed;
        std::printf("  steady flight at %.0f m/s\n", speed);
        const Result live = Run(p, Step::Live), ahead = Run(p, Step::Ahead), old = Run(p, Step::Old);
        Say("step live", live);
        Say("step ahead", ahead);
        Say("step old", old);
        Check(FewCentimetres(live), "step live: never more than a few centimetres");
        Check(!FewCentimetres(old) && old.off * 100 > old.frames * 4 && old.worstCm > speed * 8.0 / 10,
              "step old FAILS the same test: a whole frame's travel behind, in 4 % of the frames or more");
        Check(FewCentimetres(ahead), "step ahead: a few centimetres, IF the game moves the AC by each frame's own time");
        p.physics = Physics::LastFramesTime;
        const Result lag = Run(p, Step::Ahead);
        Say("step ahead, AC by last frame's time", lag);
        Check(!FewCentimetres(lag) && lag.worstCm > speed * 0.15 && lag.worstCm < old.worstCm / 3,
              "step ahead: far better than old, but not centimetres, when it moves it by the frame before's");
        Check(FewCentimetres(Run(p, Step::Live)), "step live: the same when the game moves the AC by the frame before's time");
    }
    {
        Play p;
        p.flight = Flight::BoostFromStanding;
        p.frames = 24000;  // 200 boosts, some of them with a late read
        std::printf("  boosts from standing to 220 m/s in one frame, and stops in one\n");
        const Result live = Run(p, Step::Live), ahead = Run(p, Step::Ahead), old = Run(p, Step::Old);
        Say("step live", live);
        Say("step ahead", ahead);
        Say("step old", old);
        Check(FewCentimetres(live) && live.firstBoostCm <= 3.0, "step live: the boost's first frame too");
        Check(ahead.worstCm > 150 && old.worstCm > 150, "a prediction cannot know the boost's first frame: a frame's travel off when its read is late");
        p.flight = Flight::StopAndGo;
        const Result live2 = Run(p, Step::Live), ahead2 = Run(p, Step::Ahead);
        std::printf("  the speed between 0 and 220 m/s, changing all the time\n");
        Say("step live", live2);
        Say("step ahead", ahead2);
        Check(FewCentimetres(live2), "step live: changing speeds");
    }
    for (Physics ph : {Physics::Fixed60, Physics::Fixed120}) {
        Play p;
        p.speed = 90;
        p.physics = ph;
        const Result live = Run(p, Step::Live), ahead = Run(p, Step::Ahead);
        std::printf("  physics in fixed steps of 1/%d s, 90 m/s\n", ph == Physics::Fixed60 ? 60 : 120);
        Say("step live", live);
        Say("step ahead", ahead);
        Check(FewCentimetres(live), "step live: fixed physics steps");
        const acpath::Second m = Measure(live.notes);
        std::printf("      the meter: the AC's step against the clock %.1f cm rms; moved 0/1/2+ times in %u/%u/%u frames\n", m.clock.Value(),
                    m.moves[0], m.moves[1], m.moves[2]);
        // At 105 to 120 frames a second a step of 1/120 s falls into every frame, one of 1/60 s into about every second.
        Check(m.clock.Value() > 10 && (m.moves[0] > 0) == (ph == Physics::Fixed60) && m.off == 0,
              "... and the meter tells them: steps uneven against the clock, frames without one, the camera still on the AC");
    }
    {
        // Would an acceleration term help `step ahead`? The change of speed carried on for one more frame.
        std::mt19937 rng(7);
        std::uniform_real_distribution<double> u(8.33, 9.52);
        double worst[2] = {}, boost[2] = {};
        double v1 = 0, v0 = 0, x = 0;
        for (int i = 0; i < 4000; ++i) {
            const double ms = u(rng), v = (i / 60) % 2 ? 220.0 : 0.0, step = v * ms / 1000.0;
            const double plain = v1 * ms / 1000.0, more = (2 * v1 - v0) * ms / 1000.0;
            const int k = i % 60;
            if (k > 3) {
                worst[0] = std::max(worst[0], std::fabs(plain - step));
                worst[1] = std::max(worst[1], std::fabs(more - step));
            } else if (i > 60 && k == 1) {
                boost[0] = std::max(boost[0], std::fabs(plain - step));
                boost[1] = std::max(boost[1], std::fabs(more - step));
            }
            v0 = v1;
            v1 = v;
            x += step;
        }
        std::printf("  an acceleration term: the frame after the boost's first is off by %.0f cm with it, %.0f without\n", boost[1] * 100, boost[0] * 100);
        Check(boost[1] > 1.5 && boost[0] < 0.1 && x > 0, "an acceleration term hurts: the boost jumps to its speed in a frame, and the term runs on by a frame's travel");
    }

    // ---- The meter ----
    {
        Play p;
        p.speed = 90;
        const Result old = Run(p, Step::Old), live = Run(p, Step::Live);
        const acpath::Second mo = Measure(old.notes), ml = Measure(live.notes);
        Check(mo.off + 8 >= static_cast<uint32_t>(old.off) && mo.off <= static_cast<uint32_t>(old.off) && mo.off > 100,
              "the meter counts the old way's frames off the AC");
        Check(mo.off - mo.late == static_cast<uint32_t>(old.before) && mo.late * 100 > mo.off * 95,
              "... and says in which the camera is behind: all but the few in which the simulation itself has it before the AC");
        Check(mo.gap.hi > 70 && mo.shake.hi > 70 && std::fabs(mo.speedSum / mo.moving - 90) < 2, "... how far, how it shakes, how fast it flew");
        Check(ml.off == 0 && ml.gap.hi < 1 && ml.shake.hi < 1 && ml.taken == ml.frames, "... and none with the live way");
        Check(ml.moves[1] == ml.moving && std::fabs(ml.beforeLo - 1.075) < 0.01 && std::fabs(ml.beforeHi - 1.075) < 0.01,
              "the place changed once a frame, 1.075 ms before the drawn camera's write");
        const std::string line = acpath::SecondText(mo, "old");
        Check(line.find("step old") == 0 && line.find("nan") == std::string::npos && line.size() < 1100, "the line of a second");
        std::printf("      path: %s\n", line.c_str());

        acpath::Book book(kPerSec);
        size_t rows = 0, drawn = 0;
        double gap = -1;
        std::string csv;
        for (size_t i = 0; i < 40; ++i) {
            acpath::Note n = live.notes[i];
            book.Add(n, [&](const acpath::Row& r) {
                ++rows;
                if (r.drawnOk) {
                    ++drawn;
                    gap = std::max(gap, r.drawnGapCm);
                }
                char t[640];
                const int len = acpath::CsvRow(t, sizeof(t), r, live.notes[0].qpc, 0, kPerSec);
                if (len > 0 && len < static_cast<int>(sizeof(t))) csv = t;
            });
            book.Drawn(n.present, n.body + V3{0.3f, 0, 0}, n.body + V3{0.1f, 0, 0});
        }
        Check(rows == 40 - 8 && drawn == rows && std::fabs(gap - 30) < 0.1, "a drawn root goes to the frame it was drawn for");
        const auto commas = [](const std::string& t) { size_t c = 0; for (char ch : t) c += ch == ','; return c; };
        Check(commas(csv) == commas(acpath::kCsvHeader), "a CSV row has the header's columns");
    }
    {
        acpath::MoveWatch w;
        acpath::Note n;
        Check(!w.Changed({1, 2, 3}) && !w.Changed({1, 2, 3}) && w.Changed({1, 2, 4}), "the first look is no change; another place is");
        w.Moved(100);
        if (w.Changed({1, 2, 5})) w.Moved(200);
        w.Take(&n);
        Check(n.moves == 2 && n.firstMove == 100 && n.lastMove == 200, "two changes, the first and the newest");
        w.Take(&n);
        Check(n.moves == 0 && n.firstMove == 0 && n.lastMove == 200, "none since: the newest stays known");
        static acpath::Ring<int, 4> ring;
        int got = 0;
        for (int i = 0; i < 6; ++i) ring.Push(i);
        Check(ring.TakeDropped() == 2 && ring.Pop(&got) && got == 0 && ring.Push(9), "a full ring drops the new ones and goes on");
    }

    // ---- The box ----
    {
        struct Big {
            uint64_t v[60];
        };
        static NewestBox<Big> box;
        static stereo::SeqBox<Big> seq;
        Big out{};
        Check(!box.Read(&out), "nothing written: nothing read");
        std::atomic<bool> stop{false};
        std::thread writer([&] {
            Big w{};
            for (uint64_t i = 1; !stop.load(std::memory_order_relaxed); ++i) {
                for (uint64_t& v : w.v) v = i;
                box.Write(w);
                seq.Write(w);
            }
        });
        while (!box.Read(&out)) std::this_thread::yield();
        uint64_t last = 0;
        int refused = 0, torn = 0, back = 0, seqRefused = 0;
        for (int i = 0; i < 300000; ++i) {
            if (!box.Read(&out)) {
                ++refused;
                continue;
            }
            for (uint64_t v : out.v) torn += v != out.v[0];
            back += out.v[0] < last;
            last = out.v[0];
            seqRefused += seq.Read(&out) ? 0 : 1;
        }
        stop = true;
        writer.join();
        std::printf("      300000 reads against a writer that never rests: refused %d (the old box %d), torn %d, back in time %d\n", refused,
                    seqRefused, torn, back);
        Check(refused == 0 && torn == 0 && back == 0, "the newest whole value, every time");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall ok\n", g_failures);
    return g_failures ? 1 : 0;
}
