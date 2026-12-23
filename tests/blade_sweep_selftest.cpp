// The blade's hits, all but the thread (docs/BLADE.md "The hits"): the swept beam against capsules (src/blade/BladeSweep.h),
// who is hit how often and for how much, the words (HitsConfig.h), and the whole of it over fake memory shaped like the
// game's (HitEngine.h, src/bridge/TargetObjects.h, TargetWrite.h): what is written, and above all what never is. Run:
//   build\bin\blade_sweep_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "blade/BladeSweep.h"
#include "blade/HitEngine.h"
#include "blade/HitsConfig.h"
#include "bridge/Status.h"
#include "bridge/TargetObjects.h"
#include "bridge/TargetWrite.h"
#include "bridge_fake.h"

using namespace rv;
using namespace rv::blade;
using namespace rv::blade::hits;
using bridgetest::Check;

namespace {

constexpr float kPi = 3.14159265f;
bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

Stroke Held(P3 root, P3 tip, float half = 0.2f) {
    Stroke s;
    s.root = s.rootBefore = root;
    s.tip = s.tipBefore = tip;
    s.half = half;
    s.swept = true;
    return s;
}
Body At(P3 now, float r = 3.5f, float h = 10) { return {now, now, r, h}; }

// ---- The sweep ---------------------------------------------------------------------------------------------------------

void SweepTests() {
    float s = 0, t = 0;
    Check(Near(SegmentGap({0, 0, 0}, {10, 0, 0}, {5, 3, -5}, {5, 3, 5}, &s, &t), 3) && Near(s, 0.5f) && Near(t, 0.5f), "gap: crossing lines");
    Check(Near(SegmentGap({0, 0, 0}, {10, 0, 0}, {12, 0, 0}, {20, 0, 0}, &s, &t), 2) && Near(s, 1) && Near(t, 0), "gap: end to end");
    Check(Near(SegmentGap({0, 0, 0}, {10, 0, 0}, {2, 4, 0}, {8, 4, 0}, &s, &t), 4), "gap: side by side");
    Check(Near(SegmentGap({1, 1, 1}, {1, 1, 1}, {1, 1, 4}, {1, 1, 4}, &s, &t), 3), "gap: two points");

    // Still against still.
    Contact c = Cut(Held({0, 5, 0}, {9, 5, 0}), At({10, 0, 0}));
    Check(c.hit && c.when == 0 && c.depth > 0.6f && Near(c.at.x, 9, 0.05f), "still: the tip is 1 m from the middle of a 7 m body");
    Check(!Cut(Held({0, 5, 0}, {9, 5, 0}), At({13, 0, 0})).hit, "still: 4 m from the middle is a miss");
    Check(!Cut(Held({0, 14, 0}, {9, 14, 0}), At({5, 0, 0})).hit, "still: over its head");
    Check(!Cut(Held({0, -4, 0}, {9, -4, 0}), At({5, 0, 0})).hit, "still: under its feet");

    // A target boosts through a held blade at 200 m/s. 1 m thin, 20 looks a second: 10 m between two, never near at either.
    Body b = At({5, 0, 5}, 1, 4);
    b.before = {5, 0, -5};
    c = Cut(Held({0, 2, 0}, {9, 2, 0}), b);
    Check(c.hit && Near(c.when, (5 - 1.2f) / 10, 0.01f) && c.depth > 0.9f, "200 m/s: a thin target through a held blade between two looks");
    Stroke still = Held({0, 2, 0}, {9, 2, 0});
    still.swept = false;
    Check(!Cut(still, b).hit, "200 m/s: ... which only looking at the two ends would miss");
    // The pilot boosts as well: 200 m/s each way, both past each other.
    b = At({5, 0, -10}, 1, 4);
    b.before = {5, 0, 10};
    Stroke k = Held({0, 2, 10}, {9, 2, 10});
    k.rootBefore = {0, 2, -10};
    k.tipBefore = {9, 2, -10};
    c = Cut(k, b);
    Check(c.hit && Near(c.when, (20 - 1.2f) / 40, 0.01f) && Near(c.at.z, 0, 0.8f), "400 m/s of closing: met half way, in the world's own place");
    // Side by side at 200 m/s, 12 m apart: nothing moves between them.
    b = At({12.5f, 0, 10});
    b.before = {12.5f, 0, 0};
    k = Held({0, 5, 10}, {8, 5, 10});
    k.rootBefore = {0, 5, 0};
    k.tipBefore = {8, 5, 0};
    Check(!Cut(k, b).hit, "200 m/s side by side: a gap stays a gap");

    // A quarter turn between two looks: the tip goes round, not straight across.
    k = Held({0, 5, 0}, {0, 5, 9});
    k.tipBefore = {9, 5, 0};
    b = At({6.0f, 0, 6.0f}, 0.5f);
    Check(Cut(k, b).hit, "a quarter turn: a body out at the arc is cut (the straight line between the tips is 2 m short)");
    b = At({-3, 0, -3}, 0.5f);
    Check(!Cut(k, b).hit, "a quarter turn: not one behind");

    // Nonsense in, nothing out.
    k = Held({NAN, 5, 0}, {9, 5, 0});
    Check(!Cut(k, At({5, 0, 0})).hit && !Cut(Held({0, 5, 0}, {9, 5, 0}), At({5, 0, INFINITY})).hit &&
              !Cut(Held({0, 5, 0}, {9, 5, 0}), At({5, 0, 0}, 0)).hit,
          "not a number, no size: no hit");

    // Against looking at 4000 moments of the sweep.
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-1, 1);
    int missed = 0, made = 0, hit = 0, late = 0;
    for (int i = 0; i < 3000; ++i) {
        Stroke q;
        q.rootBefore = {u(rng) * 4, 5 + u(rng) * 4, u(rng) * 4};
        q.root = q.rootBefore + P3{u(rng), u(rng), u(rng)} * 8;
        P3 d0{u(rng), u(rng), u(rng)}, d1 = d0 + P3{u(rng), u(rng), u(rng)};
        if (Len(d0) < 0.1f || Len(d1) < 0.1f) continue;
        d0 = d0 * (1 / Len(d0));
        d1 = d1 * (1 / Len(d1));
        q.tipBefore = q.rootBefore + d0 * 9;
        q.tip = q.root + d1 * 9;
        q.half = 0.2f;
        q.swept = true;
        Body body = At({u(rng) * 8, u(rng) * 3, u(rng) * 8}, 0.6f + 1.5f * std::fabs(u(rng)), 4 + 3 * u(rng));
        body.before = body.now + P3{u(rng), u(rng) * 0.2f, u(rng)} * 10;
        const Contact r = Cut(q, body);
        const hits::detail::Path path(q, body);
        const float low = std::min(body.radius, body.height * 0.5f), high = std::max(body.height - body.radius, body.height * 0.5f);
        float least = 1e9f, first = 2;
        for (int j = 0; j <= 4000; ++j) {
            P3 a, z;
            path.At(j / 4000.0f, &a, &z);
            const float g = SegmentGap(a, z, {0, low, 0}, {0, high, 0}, nullptr, nullptr);
            least = std::min(least, g);
            if (first > 1 && g <= body.radius + q.half) first = j / 4000.0f;
        }
        const float touch = body.radius + q.half;
        if (r.hit) ++hit;
        if (!r.hit && least <= touch) ++missed;
        if (r.hit && least > touch + kTouch + 0.01f) ++made;
        if (r.hit && first <= 1 && r.when > first + 0.002f) ++late;
    }
    Check(hit > 300 && missed == 0 && made == 0 && late == 0, "3000 random sweeps: the same as looking at 4000 moments of each");
    std::printf("      %d of them touch; missed %d, made up %d, late %d\n", hit, missed, made, late);
}

Blade Lit(P3 root, P3 tip, uint64_t tick, float swing = 0, uint32_t swings = 0) {
    Blade b;
    b.there = b.on = true;
    b.lit = 1;
    b.root = root;
    b.tip = tip;
    b.tickMs = tick;
    b.swing = swing;
    b.swings = swings;
    return b;
}

void TrackerTests() {
    StrokeTracker t;
    Stroke k;
    bool again = false;
    Check(t.Next(Lit({0, 5, 0}, {9, 5, 0}, 1000), 0.2f, &k, &again) && again && !k.swept, "stroke: the first look sweeps nothing");
    Check(t.Next(Lit({0, 5, 1}, {9, 5, 1}, 1022), 0.2f, &k, &again) && !again && k.swept && k.tipBefore.z == 0, "stroke: the next from there");
    // A frame of the hand's was missed: its own word for "before" is one frame old, the last look is two.
    Blade b = Lit({0, 5, 9}, {9, 5, 9}, 1066);
    b.rootBefore = {0, 5, 5};
    b.tipBefore = {9, 5, 5};
    Check(t.Next(b, 0.2f, &k, &again) && k.swept && k.rootBefore.z == 1, "stroke: a missed frame is in the sweep");
    Check(t.Next(Lit({0, 5, 10}, {9, 5, 10}, 1400), 0.2f, &k, &again) && again && !k.swept, "stroke: after a third of a second it starts again");
    Check(t.Next(Lit({300, 5, 10}, {309, 5, 10}, 1422), 0.2f, &k, &again) && again && !k.swept, "stroke: 300 m in one frame is a jump, not a swing");
    Check(t.Next(Lit({300, 5, 10}, {291, 5, 10}, 1444), 0.2f, &k, &again) && again && !k.swept, "stroke: turned about in one frame: the tracking came back");
    b = Lit({300, 5, 10}, {291, 5, 10}, 1466);
    b.lit = 0.2f;
    Check(!t.Next(b, 0.2f, &k, &again), "stroke: a blade not yet out cuts nothing");
    Check(t.Next(Lit({300, 5, 11}, {291, 5, 11}, 1480), 0.2f, &k, &again) && again && !k.swept, "stroke: out again: from there");
    // Boosting at 229 m/s, the clock's tick 16 ms wide: two looks 22 ms apart may read 16.
    Check(t.Next(Lit({300, 5, 16}, {291, 5, 16}, 1496), 0.2f, &k, &again) && k.swept, "stroke: a 229 m/s boost is no jump");
}

// ---- The book -------------------------------------------------------------------------------------------------------------

Contact Touch(float depth) {
    Contact c;
    c.hit = true;
    c.depth = depth;
    return c;
}

void BookTests() {
    HitRules r;
    Check(Near(CutShare(r, 0, 0), 0.25f) && Near(CutShare(r, 1, 1), 1) && CutShare(r, 1, 0.2f) < CutShare(r, 1, 0.8f) &&
              CutShare(r, 0.3f, 0.5f) < CutShare(r, 0.9f, 0.5f) && CutShare(r, 5, 9) <= 1,
          "share: a quarter to the whole, more with speed and depth");

    // One full swing through an enemy, 8 frames in it.
    HitBook book;
    int total = 0, cuts = 0;
    uint64_t now = 1000;
    for (int i = 0; i < 8; ++i, now += 22) {
        const float depth = i < 4 ? i * 0.33f : (7 - i) * 0.33f;
        const HitPay p = book.Step(r, Lit({}, {}, now, 1, 1), 77, Touch(depth), 0.022f, now);
        total += p.ap;
        cuts += p.kind == HitKind::Cut;
    }
    Check(cuts == 1 && total > 3900 && total <= 4000, "book: a swing is one hit, however many frames, and never more than one full hit");
    HitPay p = book.Step(r, Lit({}, {}, now, 1, 1), 77, Touch(1), 0.022f, now);
    Check(p.ap <= 4000 - total + 1, "book: the same swing again adds nothing more than the rest");
    p = book.Step(r, Lit({}, {}, 1100, 1, 2), 77, Touch(1), 0.022f, 1100);
    Check(p.kind == HitKind::None && p.ap == 0, "book: a new swing within 0.3 s of the hit does not count");
    p = book.Step(r, Lit({}, {}, 1400, 1, 2), 77, Touch(1), 0.022f, 1400);
    Check(p.kind == HitKind::Cut && p.ap == 4000, "book: after that it does, in full");
    p = book.Step(r, Lit({}, {}, 1400, 1, 2), 78, Touch(1), 0.022f, 1400);
    Check(p.kind == HitKind::Cut && p.ap == 4000, "book: the next enemy in the same swing is hit too");
    p = book.Step(r, Lit({}, {}, 3000, 0.1f, 3), 77, Touch(0), 0.022f, 3000);
    Check(p.kind == HitKind::Cut && p.ap >= 1000 && p.ap < 1300, "book: a light graze is about a quarter");

    // Held still in it: 5 % of a full hit a second, at any frame rate, in whole points.
    for (int hz : {30, 72, 120}) {
        HitBook q;
        int burnt = 0;
        for (int i = 0; i < hz * 2; ++i) burnt += q.Step(r, Lit({}, {}, 1000), 5, Touch(0.5f), 1.0f / hz, 1000 + i * 1000ull / hz).ap;
        char s[96];
        std::snprintf(s, sizeof(s), "book: a still blade burns 200 AP a second at %d looks a second (%d in 2 s)", hz, burnt);
        Check(burnt >= 398 && burnt <= 401, s);
    }
    p = HitBook{}.Step(r, Lit({}, {}, 1000), 5, Touch(1), 60, 1000);
    Check(p.ap <= 20, "book: a minute between two looks burns a tenth of a second");
    Check(HitBook{}.Step(r, Lit({}, {}, 1000, 1, 1), 5, Contact{}, 0.02f, 1000).kind == HitKind::None, "book: no touch, no hit");
    // More enemies than lines: the oldest line goes.
    HitBook many;
    bool all = true;
    for (uint64_t id = 1; id <= 100; ++id) all &= many.Step(r, Lit({}, {}, 1000 + id, 1, 1), id, Touch(1), 0.02f, 1000 + id).kind == HitKind::Cut;
    Check(all && many.Step(r, Lit({}, {}, 1101, 1, 1), 100, Touch(1), 0.02f, 1101).ap == 0, "book: a hundred enemies in one swing, each once");
}

// ---- The words -------------------------------------------------------------------------------------------------------------

void ConfigTests() {
    ConfigParse p = ParseConfig("");
    Check(p.config.mode == Mode::Log && !p.config.Writes() && !p.config.enemies && p.errors.empty(), "file: empty: log only, nothing written");
    p = ParseConfig("\xEF\xBB\xBFhits kill\r\nenemies\r\nslash 1500 # AP\r\ndamage=2\r\nsize 4 12\r\n");
    Check(p.config.mode == Mode::Kill && p.config.Writes() && p.config.enemies && p.config.Full() == 3000 && p.config.radius == 4 &&
              p.config.height == 12 && p.errors.empty(),
          "file: kill, the probe, the damage and a size");
    p = ParseConfig("HITS ON");
    Check(p.config.mode == Mode::On && p.errors.empty(), "file: hits on");
    p = ParseConfig("hits on\nlength 12\naxis up\nglow 3\ndrain 0.1");
    Check(p.config.mode == Mode::On && p.errors.empty(), "file: the other parts' words are left alone");
    p = ParseConfig("hits on\nsim");
    Check(p.config.mode == Mode::Log, "file: sim: nothing is hit, whatever hits says");
    p = ParseConfig("hits kill\nenemies\noff");
    Check(!p.config.Any(), "file: off ends it all");
    p = ParseConfig("hits maybe\nslash x\ndamage -1\nsize 4\nenemies perhaps");
    Check(p.config.mode == Mode::Log && p.config.Full() == 4000 && p.config.radius == 3.5f && p.errors.find("line 1") == 0 &&
              p.errors.find("line 2") != std::string::npos && p.errors.find("line 3") != std::string::npos &&
              p.errors.find("line 4") != std::string::npos && p.errors.find("line 5") != std::string::npos,
          "file: what is wrong is named by its line and changes nothing");
    Check(!ParseConfig("hits off").config.Any() && ParseConfig("hits off\nenemies").config.Any(), "file: the probe alone");
}

// ---- The game's memory -----------------------------------------------------------------------------------------------------

namespace L = bridge::layout;

struct World {
    static constexpr uintptr_t kHeap = 0x2A000000000ull;
    static constexpr uint64_t kWcm = kHeap + 0x1000, kSets = kHeap + 0x10000, kSetA = kHeap + 0x10800, kSetB = kHeap + 0x10900,
                              kPlacesA = kHeap + 0x11000, kPlacesB = kHeap + 0x12000, kFirst = kHeap + 0x20000;
    static constexpr uint64_t kEach = 0x8000;  // a character and all its parts
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    bridge::AddressTable t;
    bridge::Memory m;
    int count = 0;
    uint64_t player, enemy, ally, far;

    World() : m(&space, img) {
        space.Add(img.base + 0x4E0F000, 0x1000, true, true, false);
        space.Add(img.base + 0x4CB3000, 0x3000, true, true, false);
        space.Add(kHeap, 0x100000, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < bridge::kAddrCount; ++i) t.at[i] = {bridge::AddrState::Ok, bridge::Defs()[i].rva, ""};
        // The sides, as far as the test goes: host 1, support 3, enemies 5 and 6.
        for (int a = 0; a < L::kTeams; ++a)
            for (int b = 0; b < L::kTeams; ++b) {
                const bool ours = a >= 1 && a <= 4, theirs = a == 5 || a == 6, ours2 = b >= 1 && b <= 4, theirs2 = b == 5 || b == 6;
                const uint64_t rule = img.base + ((ours && theirs2) || (theirs && ours2) ? 0x4CB0D88 : (ours && ours2) || (theirs && theirs2) ? 0x4CB0D80 : 0x4CB0D98);
                space.Put<uint64_t>(img.base + bridge::rva1900::kTeamTable + (a * L::kTeams + b) * 8ull, rule);
            }
        space.Put<uint64_t>(img.base + bridge::rva1900::kWorldChrMan, kWcm);
        space.Put<uint64_t>(kWcm, img.base + bridge::rva1900::kWorldChrManVtable);
        player = Add(bridge::rva1900::kPlayerInsVtable, 1, 9000, {0, 0, 0});
        enemy = Add(0x3833BB8, 5, 5000, {0, 0, 8});
        ally = Add(0x3833BB8, 3, 5000, {3, 0, 8});
        far = Add(0x3833BB8, 6, 5000, {0, 0, 900});
        space.Put<uint64_t>(kWcm + L::kWorldChrManPlayer, player);
        space.Put<int32_t>(kWcm + L::kWcmSetCount, 3);
        space.Put<uint64_t>(kWcm + L::kWcmSets, kSets);
        space.Put<uint64_t>(kSets, kSetA);
        space.Put<uint64_t>(kSets + 0x18, 0);  // an empty place among the sets
        space.Put<uint64_t>(kSets + 0x30, kSetB);
        for (uint64_t set : {kSetA, kSetB}) space.Put<uint64_t>(set, img.base + 0x3837A18);
        space.Put<int32_t>(kSetA + L::kSetCount, 2);
        space.Put<uint64_t>(kSetA + L::kSetPlaces, kPlacesA);
        space.Put<uint64_t>(kPlacesA, player);
        space.Put<int32_t>(kSetB + L::kSetCount, 100);  // mostly empty places, more than one read's worth
        space.Put<uint64_t>(kSetB + L::kSetPlaces, kPlacesB);
        space.Put<uint64_t>(kPlacesB + 0x10, enemy);
        space.Put<uint64_t>(kPlacesB + 0x20, ally);
        space.Put<uint64_t>(kPlacesB + 99 * 0x10, far);
    }
    uint64_t Add(uint32_t vt, uint8_t team, int ap, P3 at) {
        const uint64_t c = kFirst + kEach * static_cast<uint64_t>(count++);
        const uint64_t table = c + 0x1000, data = c + 0x1400, action = c + 0x1900, stagger = c + 0x1B00, physics = c + 0x2000, ctrl = c + 0x2800,
                       state = c + 0x2A00, entry = c + 0x2B00, effects = c + 0x2C00;
        space.Put<uint64_t>(c + L::kChrEffects, effects);
        space.Put<uint64_t>(c, img.base + vt);
        space.Put<uint64_t>(c + L::kChrHandle, 0x0000001410000000ull + static_cast<uint64_t>(count));
        space.Put<uint64_t>(c + L::kChrEntry, entry);
        space.Put<uint8_t>(entry + L::kEntryLoad, 4);
        space.Put<uint64_t>(c + L::kChrCtrl, ctrl);
        space.Put<uint64_t>(ctrl + L::kCtrlState, state);
        space.Put<uint8_t>(c + L::kChrTeam, team);
        space.Put<uint64_t>(c + L::kChrLastAttacker, ~0ull);
        space.Put<uint64_t>(c + L::kChrModules, table);
        const struct {
            uint32_t slot;
            uint64_t module;
        } modules[] = {{L::kModuleData, data}, {L::kModuleAction, action}, {L::kModuleStagger, stagger}, {L::kModulePhysics, physics}};
        for (const auto& x : modules) {
            space.Put<uint64_t>(table + x.slot, x.module);
            space.Put<uint64_t>(x.module + L::kModuleChr, c);
        }
        space.Put<uint64_t>(data, img.base + bridge::rva1900::kChrDataVtable);
        space.Put<int32_t>(data + L::kDataAp, ap);
        space.Put<int32_t>(data + L::kDataApMax, ap);
        space.Put<float>(stagger + L::kStaggerNow, 700);
        space.Put<float>(stagger + L::kStaggerMost, 1000);
        space.Put<uint32_t>(physics + L::kPhysicsStateMatch, 9);
        Move(c, at);
        return c;
    }
    void Move(uint64_t c, P3 at) {
        const float p[3] = {at.x, at.y, at.z};
        for (int i = 0; i < 3; ++i) space.Put<float>(c + 0x2000 + L::kPhysicsPos + i * 4ull, p[i]);
    }
    template <class T>
    T Get(uint64_t a) {
        T v{};
        m.Read(static_cast<uintptr_t>(a), &v);
        return v;
    }
    int Ap(uint64_t c) { return Get<int32_t>(c + 0x1400 + L::kDataAp); }
    uint64_t Handle(uint64_t c) { return Get<uint64_t>(c + L::kChrHandle); }
    void Flag(uint64_t c, uint8_t v) { space.Put<uint8_t>(c + 0x1400 + L::kDataFlags, v); }
    bridge::HurtDone Hurt(uint64_t c, int ap, bool kill = true) { return bridge::Hurt(m, t, c, Handle(c), ap, kill); }
    std::vector<uint8_t> All() { return space.regions[2].bytes; }
};

void ReaderTests() {
    using bridge::ReadTarget;
    using bridge::Target;
    using bridge::TargetNo;
    World w;
    uint64_t list[16];
    bridge::RosterCount n;
    Check(bridge::ListCharacters(w.m, w.t, list, 16, &n) == 4 && n.sets == 2 && !n.cut && list[0] == w.player && list[1] == w.enemy && list[3] == w.far,
          "world: every character of every set, empty places skipped");
    Check(bridge::ListCharacters(w.m, w.t, list, 2, &n) == 2 && n.cut, "world: more than fit is said");
    w.space.Put<int32_t>(World::kWcm + L::kWcmSetCount, 99999);
    Check(bridge::ListCharacters(w.m, w.t, list, 16, &n) == -1, "world: a senseless count of sets: nothing");

    World v;
    Target g;
    Check(ReadTarget(v.m, v.t, v.enemy, &g) == TargetNo::None && g.ap == 5000 && g.apMost == 5000 && g.team == 5 && g.loaded && !g.dead &&
              !g.noDamage && !g.noDeath && g.apLeast == 0 && g.pos[2] == 8 && g.staggerNow == 700 && g.classRva == 0x3833BB8,
          "enemy: AP, side, place, stagger");
    v.space.Put<uint32_t>(v.enemy + 0x2000 + L::kPhysicsState, 9);
    v.space.Put<float>(v.enemy + 0x2000 + L::kPhysicsLift, 2.5f);
    Check(ReadTarget(v.m, v.t, v.enemy, &g) == TargetNo::None && g.pos[1] == 2.5f, "enemy: the height added in one state");

    auto refused = [](const char* what, TargetNo want, auto change) {
        World x;
        change(x);
        Target q;
        const TargetNo got = ReadTarget(x.m, x.t, x.enemy, &q);
        Check(got == want, what);
        const auto before = x.All();
        Check(x.Hurt(x.enemy, 1000).no == bridge::HurtNo::Gone && x.All() == before, "... and nothing is written to it");
    };
    // Its size, from the game's own capsule; none there, none here.
    Check(g.radius == 0 && g.height == 0, "enemy: no size that can be believed: none");
    v.space.Put<float>(v.enemy + 0x2000 + L::kPhysicsHeight, 24);
    v.space.Put<float>(v.enemy + 0x2000 + L::kPhysicsRadius, 9);
    Check(ReadTarget(v.m, v.t, v.enemy, &g) == TargetNo::None && g.radius == 9 && g.height == 24, "enemy: its size");

    // Another side for a while: an enemy that fights for the player, and the other way round.
    {
        World x;
        auto side = [&](uint64_t c, uint32_t team, uint8_t live) {
            const uint64_t other = c + 0x5000, s = c + 0x5100, rows = c + 0x5200, row = c + 0x5300;
            x.space.Put<uint64_t>(c + L::kChrStates, other);
            x.space.Put<uint8_t>(other + L::kStateLive, 1);
            x.space.Put<uint32_t>(other + L::kStateKind, 0x11);
            x.space.Put<uint64_t>(other + L::kStateNext, s);
            x.space.Put<uint8_t>(s + L::kStateLive, live);
            x.space.Put<uint32_t>(s + L::kStateKind, L::kKindSide);
            x.space.Put<uint64_t>(s + L::kStateRows, rows);
            x.space.Put<uint64_t>(s + L::kStateRowCount, 1);
            x.space.Put<uint64_t>(rows, row);
            x.space.Put<uint32_t>(row + L::kRowSide, team);
        };
        side(x.enemy, 3, 0);
        Check(ReadTarget(x.m, x.t, x.enemy, &g) == TargetNo::None && g.team == 5, "side: one that is over does not count");
        side(x.enemy, 3, 1);
        const auto was = x.All();
        Check(x.Hurt(x.enemy, 1000).no == bridge::HurtNo::NotAnEnemy && x.All() == was, "never: an enemy that is on the player's side for now");
        side(x.ally, 5, 1);
        Check(ReadTarget(x.m, x.t, x.ally, &g) == TargetNo::None && g.team == 5, "side: an ally turned on the player is an enemy");
        x.space.Put<uint64_t>(x.enemy + 0x5100 + L::kStateLive, 0);
        x.space.Put<uint64_t>(x.enemy + 0x5100 + L::kStateNext, x.enemy + 0x5000);
        Check(ReadTarget(x.m, x.t, x.enemy, &g) == TargetNo::Unreadable, "side: a list that never ends is not believed");
    }

    refused("not one: its class table is not the exe's", TargetNo::NotAnObject, [](World& x) { x.space.Put<uint64_t>(x.enemy, World::kHeap); });
    refused("not one: ... or is code", TargetNo::NotAnObject, [](World& x) { x.space.Put<uint64_t>(x.enemy, x.img.base + 0x2000); });
    refused("not one: no handle", TargetNo::NoHandle, [](World& x) { x.space.Put<uint64_t>(x.enemy + L::kChrHandle, ~0ull); });
    refused("not one: another class of data module", TargetNo::NoData, [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1400, x.img.base + 0x3826580); });
    refused("not one: the data module is another's", TargetNo::NotItsData,
            [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1000, x.ally + 0x1400); });
    refused("not one: the physics module is another's", TargetNo::NoPhysics,
            [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1000 + L::kModulePhysics, x.ally + 0x2000); });
    refused("not one: it stands nowhere", TargetNo::NotAPlace, [](World& x) { x.Move(x.enemy, {NAN, 0, 0}); });
    refused("not one: more AP than its most", TargetNo::NotAp, [](World& x) { x.space.Put<int32_t>(x.enemy + 0x1400 + L::kDataAp, 6000); });

    const bridge::Teams teams(v.m, v.t);
    Check(teams.ok() && teams.Hostile(1, 5) && !teams.Hostile(1, 1) && !teams.Hostile(1, 3) && !teams.Hostile(1, 0) && !teams.Hostile(1, 200),
          "sides: by the game's table");
    v.space.Put<uint64_t>(v.img.base + bridge::rva1900::kTeamTable + (1 * L::kTeams + 3) * 8, v.img.base + 0x4CB0D88);
    Check(!bridge::Teams(v.m, v.t).ok() && v.Hurt(v.enemy, 10).no == bridge::HurtNo::NoTeams, "sides: a table that calls an ally an enemy is not believed");
}

void WriterTests() {
    using bridge::HurtNo;
    World w;
    bridge::HurtDone d = w.Hurt(w.enemy, 1200);
    Check(d.no == HurtNo::None && d.before == 5000 && d.after == 3800 && !d.killed && w.Ap(w.enemy) == 3800, "hurt: the AP goes down");
    Check(w.Get<uint64_t>(w.enemy + L::kChrLastAttacker) == ~0ull && w.Get<uint8_t>(w.enemy + L::kChrDying) == 0, "hurt: and nothing else");
    d = w.Hurt(w.enemy, 99999, false);
    Check(d.after == 1 && d.held && !d.killed && w.Ap(w.enemy) == 1 && !(w.Get<uint8_t>(w.enemy + L::kChrDying) & 1), "hits on: the last point is left");
    Check(w.Hurt(w.enemy, 50, false).no == HurtNo::AtItsLeast, "hits on: and stays");
    w.space.Put<uint8_t>(w.enemy + L::kChrDying, 0x20);
    d = w.Hurt(w.enemy, 50);
    Check(d.killed && w.Ap(w.enemy) == 0 && w.Get<uint8_t>(w.enemy + L::kChrDying) == 0x21 && w.Get<uint64_t>(w.enemy + L::kChrLastAttacker) == w.Handle(w.player),
          "hits kill: no AP, it is to die, by the player; the byte's other bits stay");
    auto before = w.All();
    Check(w.Hurt(w.enemy, 50).no == HurtNo::Dead && w.All() == before, "dead: never written again");

    struct Case {
        const char* what;
        HurtNo want;
        void (*change)(World&);
        uint64_t World::*who;
    };
    const Case never[] = {
        {"never: the player's own AC", HurtNo::Own, [](World&) {}, &World::player},
        {"never: an ally", HurtNo::NotAnEnemy, [](World&) {}, &World::ally},
        {"never: a character of no side", HurtNo::NotAnEnemy, [](World& x) { x.space.Put<uint8_t>(x.enemy + L::kChrTeam, 0); }, &World::enemy},
        {"never: one still loading", HurtNo::NotLoaded, [](World& x) { x.space.Put<uint8_t>(x.enemy + 0x2B00 + L::kEntryLoad, 3); }, &World::enemy},
        {"never: one that is away", HurtNo::NotLoaded, [](World& x) { x.space.Put<uint8_t>(x.enemy + 0x2B00 + L::kEntryBits, 1); }, &World::enemy},
        {"never: one the mission lets nothing hurt", HurtNo::NoDamage, [](World& x) { x.Flag(x.enemy, L::kDataNoLoss); }, &World::enemy},
        {"never: one with No Damage", HurtNo::NoDamage, [](World& x) { x.Flag(x.enemy, L::kDataNoDamage); }, &World::enemy},
        {"never: one that is invincible in its move", HurtNo::NoDamage, [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1900 + L::kActionInvincible, 1); }, &World::enemy},
        {"never: one whose move cannot be read", HurtNo::NoDamage, [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1000 + L::kModuleAction, 0); }, &World::enemy},
        {"never: one that is dying", HurtNo::Dead, [](World& x) { x.space.Put<uint8_t>(x.enemy + L::kChrDying, 1); }, &World::enemy},
        {"never: when the player is gone", HurtNo::NoPlayer, [](World& x) { x.space.Put<uint64_t>(World::kWcm + L::kWorldChrManPlayer, 0); }, &World::enemy},
        {"never: when the player is dead", HurtNo::NoPlayer, [](World& x) { x.space.Put<int32_t>(x.player + 0x1400 + L::kDataAp, 0); }, &World::enemy},
    };
    for (const Case& c : never) {
        World x;
        c.change(x);
        const auto was = x.All();
        Check(x.Hurt(x.*c.who, 1000).no == c.want && x.All() == was, c.what);
    }
    {
        World x;
        const uint64_t old = x.Handle(x.enemy);
        x.space.Put<uint64_t>(x.enemy + L::kChrHandle, 0x1410009999ull);
        const auto was = x.All();
        Check(bridge::Hurt(x.m, x.t, x.enemy, old, 100, true).no == HurtNo::Gone && x.All() == was, "never: another character in the same place");
    }
    // Those that may not die keep 1; floors hold.
    for (uint8_t flag : {L::kDataCannotDie, L::kDataNoDead}) {
        World x;
        x.Flag(x.enemy, flag);
        d = x.Hurt(x.enemy, 99999);
        Check(d.after == 1 && d.held && x.Ap(x.enemy) == 1 && !x.Get<uint8_t>(x.enemy + L::kChrDying), "cannot die: 1 AP, and no death asked");
    }
    {
        World x;
        const uint64_t effects = x.enemy + 0x2C00, e = x.enemy + 0x5000, row = x.enemy + 0x5100;
        x.space.Put<uint64_t>(effects + L::kEffectsMask, 0xFull << 36);
        x.space.Put<uint64_t>(effects + L::kEffectsFirst, e);
        x.space.Put<uint64_t>(e + L::kEffectRow, row);
        x.space.Put<uint16_t>(row + L::kRowState, L::kEffectCannotDie);
        d = x.Hurt(x.enemy, 99999);
        Check(d.after == 1 && d.held && !x.Get<uint8_t>(x.enemy + L::kChrDying), "cannot die: by a special effect");
        x.space.Put<int32_t>(x.enemy + 0x1400 + L::kDataAp, 500);
        x.space.Put<uint32_t>(e + L::kEffectBits, 1);
        Check(x.Hurt(x.enemy, 99999).killed, "... which counts only while it is awake");
    }
    {
        World x;
        const uint64_t stand = x.enemy + 0x5000;
        x.space.Put<uint64_t>(x.enemy + 0x1000 + L::kModuleStand, stand);
        x.space.Put<int32_t>(stand + L::kStandKind, 4);
        d = x.Hurt(x.enemy, 99999);
        Check(d.after == 1 && d.held, "cannot die: one that gets up again keeps 1 (the game's own hit starts that)");
        x.space.Put<int32_t>(stand + L::kStandKind, -1);
        x.space.Put<int32_t>(x.enemy + 0x1400 + L::kDataAp, 500);
        Check(x.Hurt(x.enemy, 99999).killed, "... and dies when it has none of that");
    }
    World x;
    x.Flag(x.enemy, L::kDataHasLeast);
    x.space.Put<int32_t>(x.enemy + 0x1400 + L::kDataLeast, 2000);
    Check(x.Hurt(x.enemy, 99999).after == 2000 && x.Hurt(x.enemy, 5).no == HurtNo::AtItsLeast, "a floor in AP holds, as in the game's own code");
    World y;
    y.Flag(y.enemy, L::kDataHasLeast | L::kDataHasLeastShare);
    y.space.Put<float>(y.enemy + 0x1400 + L::kDataLeastShare, 0.5f);
    Check(y.Hurt(y.enemy, 99999).after == 2500, "a floor in shares holds, and wins over the other");

    // The gate for all of it.
    bridge::AddressTable u = y.t;
    Check(bridge::Available(u, bridge::Defs()) & bridge::Bit(bridge::Feature::TargetWrite), "bridge: target write is on with the known build");
    u.knownBuild = false;
    const uint32_t mask = bridge::Available(u, bridge::Defs());
    Check(!(mask & bridge::Bit(bridge::Feature::TargetWrite)) && (mask & bridge::Bit(bridge::Feature::TargetRead)), "bridge: another build: read, never write");
}

// ---- All of it --------------------------------------------------------------------------------------------------------------

// A swing across the enemy at (0, 0, 8), from the left to the right in `frames`, the blade 9 m from the AC's hand. How many
// events, and the AP they took.
struct Swung {
    int cuts = 0, ap = 0, events = 0, refused = 0;
};
Swung Swing(World& w, HitEngine& e, const Config& c, int arm, uint32_t number, uint64_t* now, int frames = 8) {
    Swung s;
    HitEvent out[32];
    for (int i = 0; i <= frames; ++i, *now += 22) {
        w.space.now = *now;
        const float a = (-60 + 120.0f * static_cast<float>(i) / static_cast<float>(frames)) * kPi / 180;
        const P3 root{0, 5, 1};
        const Blade b = Lit(root, root + P3{std::sin(a), 0, std::cos(a)} * 9, *now, 1, number);
        const int n = e.Step(w.m, w.t, c, arm, b, *now, out, 32);
        for (int k = 0; k < n; ++k) {
            ++s.events;
            s.cuts += out[k].pay.kind == HitKind::Cut;
            s.ap += out[k].done.before - out[k].done.after;
            s.refused += out[k].done.no != bridge::HurtNo::None;
        }
    }
    return s;
}

void EngineTests() {
    uint64_t now = 10000;
    Config c = ParseConfig("hits log").config;
    {
        World w;
        HitEngine e;
        Census s = e.Refresh(w.m, w.t, c);
        Check(s.listed == 4 && s.playerListed && s.whole == 3 && s.enemies == 1 && s.teams && e.Enemies().size() == 1 && e.Mine() && e.Mine()->ap == 9000,
              "near: one enemy; the ally and the one 900 m off are left out");
        const auto before = w.All();
        const Swung g = Swing(w, e, c, 0, 1, &now);
        Check(g.cuts == 1 && g.events >= 1 && !g.refused && w.All() == before, "hits log: the hit is named, and not one byte is written");
    }
    c = ParseConfig("hits on").config;
    {
        World w;
        HitEngine e;
        e.Refresh(w.m, w.t, c);
        const Swung g = Swing(w, e, c, 0, 1, &now);
        Check(g.cuts == 1 && g.ap > 3500 && g.ap <= 4000 && w.Ap(w.enemy) == 5000 - g.ap && w.Ap(w.ally) == 5000 && w.Ap(w.player) == 9000,
              "hits on: a full swing takes about a full hit from the enemy, the ally beside it keeps its AP");
        now += 400;
        const Swung h = Swing(w, e, c, 0, 2, &now);
        Check(h.cuts == 1 && w.Ap(w.enemy) == 1, "hits on: the second leaves the last point");
    }
    {
        // Two blades at once, one in each hand.
        World w;
        HitEngine e;
        w.space.Put<int32_t>(w.enemy + 0x1400 + L::kDataApMax, 50000);
        w.space.Put<int32_t>(w.enemy + 0x1400 + L::kDataAp, 50000);
        e.Refresh(w.m, w.t, c);
        uint64_t left = now, right = now;
        const Swung a = Swing(w, e, c, 0, 1, &left), b = Swing(w, e, c, 1, 1, &right);
        now = left;
        Check(a.cuts == 1 && b.cuts == 1 && w.Ap(w.enemy) == 50000 - a.ap - b.ap, "two blades: each hits once");
    }
    c = ParseConfig("hits kill").config;
    {
        World w;
        HitEngine e;
        w.space.Put<int32_t>(w.enemy + 0x1400 + L::kDataAp, 700);
        e.Refresh(w.m, w.t, c);
        const Swung g = Swing(w, e, c, 1, 1, &now);
        Check(g.events == 1 && w.Ap(w.enemy) == 0 && (w.Get<uint8_t>(w.enemy + L::kChrDying) & 1), "hits kill: one event, and it dies");
        Check(e.Refresh(w.m, w.t, c).enemies == 0, "hits kill: the dead are no targets");
    }
    {
        // A target boosts past at 200 m/s through a blade held still; the hand's frames come 22 ms apart, one is missed.
        World w;
        HitEngine e;
        HitEvent out[8];
        w.Move(w.enemy, {4, 0, -20});
        e.Refresh(w.m, w.t, c);
        int events = 0;
        for (int i = 0; i < 12; ++i) {
            if (i == 4) continue;
            const uint64_t at = now + static_cast<uint64_t>(i) * 22;
            w.space.now = at;
            w.Move(w.enemy, {4, 0, -20 + 4.4f * static_cast<float>(i)});
            events += e.Step(w.m, w.t, c, 0, Lit({0, 5, 0}, {9, 5, 0}, at, 0.8f, 1), at, out, 8);
        }
        now += 1000;
        Check(events >= 1 && w.Ap(w.enemy) < 5000, "200 m/s past the blade, a frame missed: hit");
    }
    {
        // Put 700 m away between two looks: nothing on the way is cut.
        World w;
        HitEngine e;
        HitEvent out[8];
        w.Move(w.enemy, {4, 0, -350});
        e.Refresh(w.m, w.t, c);
        e.Step(w.m, w.t, c, 0, Lit({0, 5, 0}, {9, 5, 0}, now, 1, 1), now, out, 8);
        w.Move(w.enemy, {4, 0, 350});
        Check(e.Step(w.m, w.t, c, 0, Lit({0, 5, 0}, {9, 5, 0}, now + 22, 1, 1), now + 22, out, 8) == 0, "a body put elsewhere is not cut on the way");
        // The blade goes out, and the enemy's memory is freed.
        Blade off = Lit({0, 5, 0}, {9, 5, 0}, now + 44, 1, 1);
        off.on = false;
        Check(e.Step(w.m, w.t, c, 0, off, now + 44, out, 8) == 0, "a blade that is off cuts nothing");
        w.space.regions.erase(w.space.regions.begin() + 2);
        w.space.now += 1000;
        Check(e.Step(w.m, w.t, c, 0, Lit({0, 5, 0}, {9, 5, 0}, now + 66, 1, 1), now + 66, out, 8) == 0 && e.Refresh(w.m, w.t, c).listed == -1 && !e.Mine(),
              "the sortie's memory is gone: nothing, and nobody");
    }
}

// A swing that the push carried to a body lands as it arrives (HitBook::Land), beside the blade's own sweep.
void LandTests() {
    HitRules r;
    HitPay p;
    const int full = 4000;
    {
        HitBook b;
        Check(b.Land(r, 1, 1, 77, 1000, &p) && p.kind == HitKind::Cut && p.ap == full, "land: a full swing, whole");
        Check(b.Land(r, 1, 1, 77, 1020, &p) && p.kind == HitKind::None && p.ap == 0, "land: once");
        Check(b.Step(r, Lit({}, {}, 1040, 1, 1), 77, Touch(1), 0.022f, 1040).ap == 0, "land: the sweep of that swing afterwards takes nothing more");
        Check(b.Land(r, 2, 1, 77, 1100, &p) && p.ap == full, "land: the second swing lands too, however soon");
        Check(b.Land(r, 2, 1, 78, 1100, &p) && p.ap == full, "land: on another enemy as well");
    }
    {
        HitBook b;
        const int first = b.Step(r, Lit({}, {}, 1000, 0.5f, 1), 77, Touch(0.1f), 0.022f, 1000).ap;
        Check(first > 0 && !b.Land(r, 1, 1, 77, 1100, &p) && p.ap == 0, "land: a swing whose sweep was there first does not land again");
    }
    {
        HitBook b;
        b.Land(r, 1, 0.2f, 77, 1000, &p);
        const int weak = p.ap;
        Check(b.Land(r, 1, 0.9f, 77, 1300, &p) && p.kind == HitKind::Deeper && p.ap > 0 && weak + p.ap <= full, "land: a wind-up that became a cut: the difference");
        const int both = weak + p.ap;
        Check(b.Land(r, 1, 0.3f, 77, 1400, &p) && p.ap == 0, "land: ... never downward");
        const int more = b.Step(r, Lit({}, {}, 1420, 1, 1), 77, Touch(1), 0.022f, 1420).ap;
        Check(both + more == full, "land: with the sweep never more than one full hit");
    }
    {
        // The second swing's sweep is there before the first has arrived.
        HitBook b;
        b.Step(r, Lit({}, {}, 1000, 1, 2), 77, Touch(1), 0.022f, 1000);
        Check(b.Land(r, 1, 1, 77, 1050, &p) && p.ap == full && b.Land(r, 1, 1, 77, 1060, &p) == false, "land: a swing overtaken by the next lands once");
        Check(b.Step(r, Lit({}, {}, 1070, 1, 2), 77, Touch(1), 0.022f, 1070).ap == 0 && !b.Land(r, 2, 1, 77, 1080, &p), "land: ... and the later one's line is as it was");
        HitBook c;
        c.Step(r, Lit({}, {}, 1000, 1, 1), 77, Touch(1), 0.022f, 1000);
        c.Step(r, Lit({}, {}, 1400, 1, 2), 77, Touch(1), 0.022f, 1400);
        Check(!c.Land(r, 1, 1, 77, 1450, &p), "land: both swept: nothing is left to land");
    }

    // The engine: with the game's own checks, and only on those that are near.
    using bridge::HurtNo;
    uint64_t now = 50000;
    HitEvent e;
    const Config on = ParseConfig("hits on").config, kill = ParseConfig("hits kill").config, say = ParseConfig("hits log").config;
    {
        World w;
        HitEngine g;
        Check(g.Land(w.m, w.t, on, 0, 1, 1, w.Handle(w.enemy), {0, 5, 4}, now, &e) == LandDone::NotKnown, "land: nobody was looked for yet");
        g.Refresh(w.m, w.t, on);
        Check(g.Land(w.m, w.t, on, 0, 1, 1, w.Handle(w.enemy), {0, 5, 4}, now, &e) == LandDone::Hit && e.written && e.landed && e.number == 1 && e.swing == 1 &&
                  w.Ap(w.enemy) == 1000 && w.Ap(w.ally) == 5000 && w.Ap(w.player) == 9000,
              "land: the AP goes down, once, and nobody else's");
        Check(g.Land(w.m, w.t, on, 0, 1, 1, w.Handle(w.enemy), {}, now + 5, &e) == LandDone::NoMore && w.Ap(w.enemy) == 1000, "land: the same again: nothing");
        Check(g.Land(w.m, w.t, on, 0, 2, 1, w.Handle(w.enemy), {}, now + 9, &e) == LandDone::Hit && w.Ap(w.enemy) == 1 && !e.done.killed, "land: `hits on` leaves the last point");
        const auto was = w.All();
        for (const uint64_t who : {w.ally, w.player, w.far})
            Check(g.Land(w.m, w.t, on, 0, 3, 1, w.Handle(who), {}, now, &e) == LandDone::NotKnown, "land: an ally, the player and one far off are none");
        Check(g.Land(w.m, w.t, on, 5, 3, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::NotKnown && g.Land(w.m, w.t, on, 0, 0, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::NotKnown &&
                  g.Land(w.m, w.t, on, 0, 3, 1, 0, {}, now, &e) == LandDone::NotKnown && w.All() == was,
              "land: no such arm, no swing, no enemy: not one byte is written");
    }
    {
        World w;
        HitEngine g;
        g.Refresh(w.m, w.t, say);
        const auto was = w.All();
        Check(g.Land(w.m, w.t, say, 0, 1, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::Hit && !e.written && e.done.after == 1000 && w.All() == was,
              "land: `hits log` only says what it would be");
    }
    {
        World w;
        HitEngine g;
        g.Refresh(w.m, w.t, kill);
        w.space.Put<int32_t>(w.enemy + 0x1400 + L::kDataAp, 900);
        Check(g.Land(w.m, w.t, kill, 0, 1, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::Hit && e.done.killed && w.Ap(w.enemy) == 0, "land: `hits kill`: it dies");
        Check(g.Land(w.m, w.t, kill, 0, 2, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::NotKnown, "land: the second swing finds it dead");
    }
    {
        World w;
        HitEngine g;
        g.Refresh(w.m, w.t, kill);
        w.space.Put<uint8_t>(w.enemy + L::kChrTeam, 3);  // changed sides on the way
        const auto was = w.All();
        Check(g.Land(w.m, w.t, kill, 0, 1, 1, w.Handle(w.enemy), {}, now, &e) == LandDone::Hit && !e.written && e.done.no == HurtNo::NotAnEnemy && w.All() == was,
              "land: every check of the writer stands");
    }
    {
        // By the sweep of the engine first, then on arrival.
        World w;
        HitEngine g;
        g.Refresh(w.m, w.t, on);
        uint64_t at = now;
        Swing(w, g, on, 0, 1, &at);
        const int left = w.Ap(w.enemy);
        Check(left < 5000 && g.Land(w.m, w.t, on, 0, 1, 1, w.Handle(w.enemy), {}, at, &e) == LandDone::Swept && w.Ap(w.enemy) == left, "land: swept already: nothing more");
    }

    // Alive, in four small reads.
    World w;
    bridge::Target g;
    bridge::ReadTarget(w.m, w.t, w.enemy, &g);
    Check(bridge::StillUp(w.m, g), "up: alive and the same");
    auto not_ = [&](const char* what, auto change) {
        World x;
        change(x);
        Check(!bridge::StillUp(x.m, g), what);
    };
    not_("up: no AP", [](World& x) { x.space.Put<int32_t>(x.enemy + 0x1400 + L::kDataAp, 0); });
    not_("up: dying", [](World& x) { x.space.Put<uint8_t>(x.enemy + L::kChrDying, 1); });
    not_("up: another in its place", [](World& x) { x.space.Put<uint64_t>(x.enemy + L::kChrHandle, 0x1410009999ull); });
    not_("up: its data is another's", [](World& x) { x.space.Put<uint64_t>(x.enemy + 0x1400 + L::kModuleChr, x.ally); });
    Check(!bridge::StillUp(w.m, bridge::Target{}), "up: nobody is not up");
}

}  // namespace

int main() {
    SweepTests();
    TrackerTests();
    BookTests();
    ConfigTests();
    ReaderTests();
    WriterTests();
    EngineTests();
    LandTests();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
