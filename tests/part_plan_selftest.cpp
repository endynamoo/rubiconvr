// A weapon's plan, built from one watched reload (src/reload/PartPlan.h, docs/RELOAD-PARTS.md): made-up guns of every kind
// whose parts move as the game would move them, clean and with noise and lost samples, every number of the plan checked;
// and the tracks no plan may come of. The book of learned plans (PartPlanStore.h): written, read back, corrected by hand,
// thrown away. No number here is the game's but the rifle's times, seen in run68's picture. Run:
//   build\bin\part_plan_selftest.exe
// First, as in AsiMain.cpp: its macros (far, near, ...) must not break the headers.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "bridge_fake.h"
#include "reload/PartPlan.h"
#include "reload/PartKnown.h"
#include "reload/PartPlain.h"
#include "reload/PartPlanStore.h"
#include "reload/PartSlide.h"

using bridgetest::Check;
using namespace rv::reload;
using rv::body::Xf;
using rv::camwrite::Cross;
using rv::camwrite::Dot;
using rv::camwrite::Len;

namespace {

constexpr uint32_t kGun = 10020100;

bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
bool Near(V3 a, V3 b, float eps) { return Len(a - b) <= eps; }

// Right-handed, about a unit axis.
Xf Turned(V3 axis, float deg) {
    const float h = deg * 0.008726646f, s = std::sin(h);
    return rv::body::FromQs({{0, 0, 0}, {axis.x * s, axis.y * s, axis.z * s, std::cos(h)}, {1, 1, 1}});
}
Xf At(V3 t) {
    Xf x;
    x.t = t;
    return x;
}
// A place turned about a hinge.
Xf Swung(Xf home, V3 hinge, V3 axis, float deg) {
    Xf turn = Turned(axis, deg);
    turn.t = hinge - rv::body::ApplyDir(turn, hinge);
    return rv::body::Compose(home, turn);
}

// 0 before a, 1 after b, smooth between.
float Ramp(float s, float a, float b) {
    const float x = s <= a ? 0 : s >= b ? 1 : (s - a) / (b - a);
    return x * x * (3 - 2 * x);
}
float Trip(float s, float a, float b, float c, float d) { return Ramp(s, a, b) - Ramp(s, c, d); }

// Its place in the weapon's frame with its parents at home, `s` seconds after the reload began; false: not drawn.
using Move = std::function<bool(float s, Xf* x)>;
struct Bone {
    std::string name;
    int parent = -1;
    V3 place;  // in the weapon's frame, shut
    Move move;
};
struct Gun {
    std::vector<Bone> bones;
    float seconds = 1.5f;
    Arm arm = Arm::Right;
};

struct How {
    float noise = 0;                     // m, and 50 times that in degrees
    float lost = 0;                      // the share of samples that is missing
    unsigned seed = 1;
    float begins = -0.15f, ends = 2.4f;  // seconds
    float fps = 60;
    float heldAt = -1, heldFor = 0;      // `hold on`: the count stands at this share, for these seconds
    bool followsCount = false;           // ... and the animation with it
    bool runsOn = false;                 // ... then the count goes on from there (else it is put to its end)
    bool counts = true, rest = true;
};

PartTrack Watch(const Gun& g, const How& how = {}) {
    PartTrack t;
    t.model = g.arm == Arm::Left ? "WP_L_1" : "WP_R_1";
    t.arm = g.arm;
    t.weapon = kGun;
    t.measured = true;
    t.seconds = g.seconds;
    std::vector<Xf> home;
    for (const Bone& b : g.bones) {
        t.names.push_back(b.name);
        t.parents.push_back(static_cast<int16_t>(b.parent));
        home.push_back(At(b.place));
    }
    if (how.rest) {
        t.rest = t.stand = home;
        t.stood.assign(home.size(), 20.0f);
    }
    std::mt19937 rng(how.seed);
    std::normal_distribution<float> shake(0.0f, 1.0f);
    std::uniform_real_distribution<float> dice(0.0f, 1.0f);
    const float ends = std::max(how.ends, how.ends == How{}.ends ? g.seconds + 0.4f : 0.0f);
    const int n = static_cast<int>((ends - how.begins) * how.fps);
    for (int i = 0; i <= n; ++i) {
        const float s = how.begins + static_cast<float>(i) / how.fps;
        if (how.lost > 0 && dice(rng) < how.lost) continue;
        TrackSample k;
        k.at = s / g.seconds;
        k.weapon = kGun;
        float count = s;  // seconds of the game's count
        const float stands = how.heldAt * g.seconds;
        if (how.heldFor > 0 && s > stands) count = s < stands + how.heldFor ? stands : how.runsOn ? s - how.heldFor : g.seconds + 1;
        k.count = !how.counts || s < 0 || count > g.seconds ? -1 : count / g.seconds;
        const float shown = how.followsCount ? count : s;
        for (size_t b = 0; b < g.bones.size(); ++b) {
            const Bone& bone = g.bones[b];
            Xf x = home[b];
            if (bone.move && !bone.move(shown, &x)) k.hidden |= 1ull << b;
            // Along with the moving parent: `x` is told with the parent at home.
            if (bone.parent >= 0) {
                const size_t p = static_cast<size_t>(bone.parent);
                x = rv::body::Compose(rv::body::RelTo(x, home[p]), k.bone[p]);
            }
            k.bone.push_back(x);
        }
        if (how.noise > 0)
            for (Xf& x : k.bone) {
                const V3 at = x.t;
                x.t = {};
                const V3 about = planning::UnitOr({shake(rng), shake(rng), shake(rng)}, {1, 0, 0});
                x = rv::body::Compose(x, Turned(about, how.noise * 50 * shake(rng)));
                x.t = at + V3{shake(rng), shake(rng), shake(rng)} * how.noise;
            }
        t.sample.push_back(k);
    }
    return t;
}

// The same track with the model standing so in the weapon bone's frame.
PartTrack Put(PartTrack t, const Xf& toWeapon) {
    t.toWeapon = toWeapon;
    for (Xf& x : t.rest) x = rv::body::Compose(x, toWeapon);
    for (Xf& x : t.stand) x = rv::body::Compose(x, toWeapon);
    for (TrackSample& s : t.sample)
        for (Xf& x : s.bone) x = rv::body::Compose(x, toWeapon);
    return t;
}

PlanMade Made(const Gun& g, const How& how = {}) { return MakePlan(Watch(g, how), kGun, Feed::Magazine, 24); }

// ---- The guns -----------------------------------------------------------------------------------------------------

// Thrown out and tumbling, then somewhere else, and in from there: the usual magazine. Times in seconds.
Move Magazine(V3 seat, float out, float gone, float comes, float in, V3 from = {0, -1.2f, 0}) {
    return [=](float s, Xf* x) {
        if (s <= out || s >= in) return true;
        if (s < gone) {
            const float d = s - out;
            *x = Turned({0, 0, 1}, -200 * d);
            x->t = seat + V3{0.5f * d, -4.0f * d - 5.0f * d * d, 0};
        } else {
            x->t = seat + from * (1 - Ramp(s, comes, in));
        }
        return true;
    };
}
Move Slide(V3 by, float a, float b, float c, float d) {
    return [=](float s, Xf* x) {
        x->t = x->t + by * Trip(s, a, b, c, d);
        return true;
    };
}
Move Swing(V3 hinge, V3 axis, float deg, float a, float b, float c, float d) {
    return [=](float s, Xf* x) {
        *x = Swung(*x, hinge, axis, deg * Trip(s, a, b, c, d));
        return true;
    };
}

constexpr V3 kWell{1.8f, -0.35f, 0};
const V3 kDown{0, -1, 0}, kUp{0, 1, 0};

// The true one, as run68 shows it: the magazine out by 0.3 s, the cover up from 0.6 s on, the new magazine in at 1.1 s, the
// cover down at 1.35 s of 1.50 s.
Gun Rifle() {
    Gun g;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr},
               {"Body", 0, {1.0f, 0.3f, 0}, nullptr},
               {"Mag", 1, kWell, Magazine(kWell, 0.1f, 0.55f, 0.75f, 1.1f)},
               {"Cover", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.5f, 0.6f, 1.2f, 1.35f)},
               {"Cover_Latch", 3, {1.6f, 0.80f, 0}, nullptr},
               {"Trigger", 1, {0.1f, 0.1f, 0}, Slide({-0.03f, 0, 0}, 0.0f, 0.1f, 0.2f, 0.3f)},
               {"Muzzle", 1, {3.6f, 0.37f, 0}, nullptr}};
    return g;
}
Gun Plain(float magIn = 1.0f) {  // a body and a magazine, for the rest to be added to
    Gun g;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr}, {"Body", 0, {1.0f, 0.3f, 0}, nullptr}, {"Mag", 1, kWell, Magazine(kWell, 0.1f, 0.4f, magIn - 0.3f, magIn)}};
    return g;
}
Gun With(Gun g, const Bone& b) {
    g.bones.push_back(b);
    return g;
}
Gun Handgun() {  // its slide stands back from the last shot on
    Gun g = With(Plain(0.9f), {"Slide", 1, {0.8f, 0.5f, 0}, Slide({-0.45f, 0, 0}, -9, -8, 1.1f, 1.2f)});
    g.seconds = 1.4f;
    return g;
}
Gun Bolt() { return With(Plain(0.9f), {"Handle", 1, {0.9f, 0.25f, -0.35f}, Slide({-0.5f, 0, 0}, 1.0f, 1.12f, 1.15f, 1.3f)}); }

constexpr V3 kDrum{1.0f, -0.1f, -0.2f}, kDrumHinge{1.0f, -0.1f, 0.3f};
// Rounds that leave backwards, are gone, and come in from behind.
Move Rounds(V3 seat, float out, float gone, float comes, float in) {
    return [=](float s, Xf* x) {
        if (s > out && s < gone) x->t = seat + V3{-3.5f * (s - out), 0, 0};
        if (s >= gone && s < comes) return false;
        if (s >= comes) x->t = seat + V3{-1.0f, 0, 0} * (1 - Ramp(s, comes, in));
        return true;
    };
}
Gun Drum() {  // swings out to a side, the rounds go into it from behind
    Gun g;
    g.seconds = 2.2f;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr},
               {"Body", 0, {1.0f, 0.3f, 0}, nullptr},
               {"Cylinder", 1, kDrum, Swing(kDrumHinge, {1, 0, 0}, -70, 0.1f, 0.4f, 1.6f, 1.9f)},
               {"Rounds", 2, kDrum, Rounds(kDrum, 0.5f, 0.8f, 1.0f, 1.4f)}};
    return g;
}
constexpr V3 kBreech{0.6f, 0.1f, 0}, kMuzzle{2.6f, 0.3f, 0}, kShell{0.7f, 0.3f, 0};
Gun BreakOpen() {  // a bazooka: the barrel tips down about the breech, one shell
    Gun g;
    g.seconds = 3.0f;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr},
               {"Barrel", 0, kBreech, Swing(kBreech, {0, 0, 1}, -40, 0.2f, 0.6f, 2.3f, 2.7f)},
               {"Muzzle", 1, kMuzzle, nullptr},
               {"Round", 1, kShell, Rounds(kShell, 0.7f, 1.0f, 1.4f, 2.0f)}};
    return g;
}
constexpr V3 kTwinA{1.5f, -0.2f, 0.4f}, kTwinB{1.5f, -0.2f, -0.4f};
Gun Twin() {
    Gun g;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr},
               {"Mag_L", 0, kTwinA, Magazine(kTwinA, 0.1f, 0.4f, 0.7f, 1.0f)},
               {"Mag_R", 0, kTwinB, Magazine(kTwinB, 0.12f, 0.4f, 0.72f, 1.02f)}};
    return g;
}
Gun Vents(const std::string& name) {  // four slats, each its own way, and nothing else
    Gun g;
    g.seconds = 2.0f;
    g.bones = {{"Root", -1, {0, 0, 0}, nullptr}, {"Body", 0, {1.0f, 0.3f, 0}, nullptr}};
    for (int i = 0; i < 4; ++i) {
        const float f = static_cast<float>(i);
        g.bones.push_back({name + std::to_string(i), 1, {0.8f + 0.2f * f, 0.7f, 0}, Slide(V3{0.05f * f, 0.18f, 0}, 0.1f, 0.3f, 1.7f, 1.9f)});
    }
    return g;
}
// The left arm's gun: the right one's mirrored in y, as docs/HAND-RAY.md has it.
Gun Mirrored(Gun g) {
    g.arm = Arm::Left;
    auto flip = [](Xf x) {
        x.r0.y = -x.r0.y;
        x.r1.x = -x.r1.x;
        x.r1.z = -x.r1.z;
        x.r2.y = -x.r2.y;
        x.t.y = -x.t.y;
        return x;
    };
    for (Bone& b : g.bones) {
        b.place.y = -b.place.y;
        if (!b.move) continue;
        b.move = [move = b.move, flip](float s, Xf* x) {
            *x = flip(*x);
            const bool drawn = move(s, x);
            *x = flip(*x);
            return drawn;
        };
    }
    return g;
}

// ---- What is wanted of a plan ----------------------------------------------------------------------------------------

struct Want {
    int bone = 0;
    PartKind kind = PartKind::Press;
    V3 along;
    float travel = 0;
    V3 touch;
    float openAt = 0, shutAt = 0;
    bool tap = false;
    float deg = 0;
    V3 axis{};
};
struct WantPlan {
    Feed feed = Feed::Magazine;
    int magazine = 2;
    V3 seat = kWell, well = kWell, into{0, 1, 0};
    uint64_t with = 0;
    float back = 0;  // the magazine is in, share of the reload
    std::vector<Want> parts;
};

void Wrong(std::string* what, const char* k, float a, float b) {
    char t[160];
    std::snprintf(t, sizeof(t), " [%s %.3f, wanted %.3f]", k, a, b);
    *what += t;
}
void Compare(const PartStep& s, const Want& w, float slack, std::string* what) {
    if (s.bone != w.bone) Wrong(what, "bone", static_cast<float>(s.bone), static_cast<float>(w.bone));
    if (s.kind != w.kind) Wrong(what, "kind", static_cast<float>(s.kind), static_cast<float>(w.kind));
    if (Dot(s.along, w.along) < 1 - 0.005f * slack) Wrong(what, "along, cos", Dot(s.along, w.along), 1);
    if (!Near(s.travel, w.travel, 0.012f * slack)) Wrong(what, "travel", s.travel, w.travel);
    if (!Near(s.touch, w.touch, 0.015f * slack)) Wrong(what, "touch off by", Len(s.touch - w.touch), 0);
    if (!Near(s.openAt, w.openAt, 0.012f * slack)) Wrong(what, "openAt", s.openAt, w.openAt);
    if (!Near(s.shutAt, w.shutAt, 0.012f * slack)) Wrong(what, "shutAt", s.shutAt, w.shutAt);
    if (s.tap != w.tap) Wrong(what, "tap", s.tap, w.tap);
    if (!Near(s.turnDeg, w.deg, 1.0f * slack) && w.deg > 0) Wrong(what, "degrees", s.turnDeg, w.deg);
    if (w.deg > 0 && Dot(s.axis, w.axis) < 1 - 0.005f * slack) Wrong(what, "axis, cos", Dot(s.axis, w.axis), 1);
}

// Clean, then twelve times with 1 or 2 mm of noise and up to a quarter of the samples lost, every number each time.
void Judge(const char* name, const Gun& g, const WantPlan& want) {
    constexpr int kRuns = 13;
    int good = 0;
    std::string wrong;
    for (int i = 0; i < kRuns; ++i) {
        How how;
        how.seed = static_cast<unsigned>(i) * 977 + 5;
        if (i) how.noise = i % 2 ? 0.001f : 0.002f, how.lost = 0.25f * static_cast<float>(i) / kRuns;
        if (i == 5) how.counts = false;
        if (i == 7) how.fps = 120;
        const float slack = i ? 3.0f : 1.0f;
        const PlanMade m = MakePlan(Watch(g, how), kGun, want.feed, want.feed == Feed::Single ? 1 : 24);
        const WeaponPlan& p = m.plan;
        std::string what;
        if (!p.ok) what = " no plan: " + m.why;
        if (p.weapon != kGun || !Near(p.seconds, g.seconds, 1e-4f)) what += " [weapon or seconds]";
        if (p.magazineBone != want.magazine) Wrong(&what, "magazine bone", static_cast<float>(p.magazineBone), static_cast<float>(want.magazine));
        if (p.magazineWith != want.with) Wrong(&what, "with it", static_cast<float>(p.magazineWith), static_cast<float>(want.with));
        if (want.magazine >= 0) {
            if (!Near(p.magazineIn.t, want.seat, 0.005f * slack)) Wrong(&what, "its place off by", Len(p.magazineIn.t - want.seat), 0);
            if (!Near(p.well, want.well, 0.015f * slack)) Wrong(&what, "the well off by", Len(p.well - want.well), 0);
            if (Dot(p.into, want.into) < 0.99f) Wrong(&what, "the way in, cos", Dot(p.into, want.into), 1);
            if (!Near(m.magazineBack, want.back, 0.015f * slack)) Wrong(&what, "back at", m.magazineBack, want.back);
        }
        if (p.parts != static_cast<int>(want.parts.size())) Wrong(&what, "parts", static_cast<float>(p.parts), static_cast<float>(want.parts.size()));
        for (int k = 0; k < p.parts && k < static_cast<int>(want.parts.size()); ++k) Compare(p.part[k], want.parts[static_cast<size_t>(k)], slack, &what);
        good += what.empty();
        if (!what.empty() && wrong.empty()) wrong = "run " + std::to_string(i) + ":" + what;
        if (i) continue;
        std::printf("      %s\n", PlanText(p, g.arm).c_str());
        for (const std::string& s : m.notes) std::printf("        (%s)\n", s.c_str());
    }
    if (!wrong.empty()) std::printf("      %d of %d; %s\n", good, kRuns, wrong.c_str());
    Check(good == kRuns, (std::string(name) + ": the same plan 13 times, clean and with noise and lost samples").c_str());
}

void Refuse(const char* name, const PartTrack& t, const char* why, uint32_t weapon = kGun, Feed feed = Feed::Magazine, int size = 24) {
    const PlanMade m = MakePlan(t, weapon, feed, size);
    std::printf("      %s\n", m.plan.ok ? ("A PLAN: " + PlanText(m.plan, t.arm)).c_str() : m.why.c_str());
    Check(!m.plan.ok && m.why.find(why) != std::string::npos, (std::string("no plan: ") + name).c_str());
}

// ---- The tests --------------------------------------------------------------------------------------------------------

void TheKinds() {
    const char* const said = ": magazine out under the barrel, then press the part on top down 0.42 m";
    Check(PlanText(Made(Rifle()).plan, Arm::Right) == std::string("R arm 10020100") + said, "the rifle, in plain words");
    WantPlan w;
    w.back = 1.07f / 1.5f;
    w.parts = {{3, PartKind::Press, kDown, 0.42f, {1.4f, 1.17f, 0}, 0.581f / 1.5f, 1.32f / 1.5f}};
    Judge("the rifle with a top cover", Rifle(), w);

    w.seat = w.well = {1.8f, 0.35f, 0};  // its upper side is at -y
    w.into = kDown;
    w.parts = {{3, PartKind::Press, kUp, 0.42f, {1.4f, -1.17f, 0}, 0.581f / 1.5f, 1.32f / 1.5f}};
    Judge("the rifle in the left hand", Mirrored(Rifle()), w);
    Check(PlanText(Made(Mirrored(Rifle())).plan, Arm::Left) == std::string("L arm 10020100") + said, "... in the same words");

    w = WantPlan{};
    w.back = 0.87f / 1.4f;
    w.parts = {{3, PartKind::Press, {1, 0, 0}, 0.45f, {0.35f, 0.5f, 0}, 0, 1.18f / 1.4f}};
    Judge("a handgun, its slide back since the last shot", Handgun(), w);

    w.back = 0.87f / 1.5f;
    w.parts = {{3, PartKind::Pull, {-1, 0, 0}, 0.5f, {0.4f, 0.25f, -0.35f}, 1.097f / 1.5f, 1.27f / 1.5f}};
    Judge("a bolt, drawn after the magazine is in", Bolt(), w);

    const V3 out = Swung(At(kDrum), kDrumHinge, {1, 0, 0}, -70).t;
    w.magazine = 3;
    w.seat = kDrum;
    w.well = out;  // where the drum stands as the rounds go in
    w.into = {1, 0, 0};
    w.back = 1.345f / 2.2f;
    w.parts = {{2, PartKind::Turn, planning::UnitOr(Cross({1, 0, 0}, out - kDrumHinge), kUp), 0.5f * 70 * planning::kRad, out, 0.34f / 2.2f, 1.85f / 2.2f, false, 70, {1, 0, 0}}};
    Judge("a drum that swings out, the rounds from behind while it stands open", Drum(), w);

    const V3 muzzle = Swung(At(kMuzzle), kBreech, {0, 0, 1}, -40).t;
    w.feed = Feed::Single;
    w.seat = kShell;
    w.well = Swung(At(kShell), kBreech, {0, 0, 1}, -40).t;
    w.into = rv::body::ApplyDir(Turned({0, 0, 1}, -40), {1, 0, 0});
    w.back = 1.92f / 3;
    w.parts = {{1, PartKind::Turn, planning::UnitOr(Cross({0, 0, 1}, muzzle - kBreech), kUp), Len(kMuzzle - kBreech) * 40 * planning::kRad, muzzle, 0.52f / 3, 2.62f / 3, false, 40, {0, 0, 1}}};
    Judge("a barrel that breaks open, one shell", BreakOpen(), w);

    w = WantPlan{};
    w.magazine = 1;
    w.with = 1ull << 2;
    w.seat = w.well = kTwinA;
    w.back = 0.97f / 1.5f;
    Judge("twin magazines: one seats both, and nothing else to work", Twin(), w);
}

void MoreGuns() {
    constexpr float kOpen = 0.481f / 1.5f, kShut = 1.36f / 1.5f;
    WantPlan w;
    w.back = 0.97f / 1.5f;
    // A lid in two halves, side by side; the second is no child of the first.
    Gun g = Plain();
    for (float z : {-0.2f, 0.2f}) g.bones.push_back({"Lid", 1, {1.4f, 0.7f, z}, Slide({0, 0.5f, 0}, 0.4f, 0.5f, 1.2f, 1.4f)});
    w.parts = {{3, PartKind::Press, kDown, 0.5f, {1.4f, 1.2f, -0.2f}, kOpen, kShut}};
    Judge("two halves that move as one", g, w);
    Check(Made(g).plan.part[0].with == 1ull << 4, "... are one part, the other half goes with it");

    g = With(Plain(), {"Hatch", 1, {1.4f, 0.7f, 0}, Slide({0, 0.2f, 0}, 0.4f, 0.5f, 1.2f, 1.4f)});
    w.parts = {{3, PartKind::Press, kDown, 0.2f, {1.4f, 0.9f, 0}, kOpen, kShut, true}};
    Judge("0.2 m is 2.4 cm for the player: a tap", g, w);
    Check(PlanText(Made(g).plan, Arm::Right).find("then tap the part on top down 0.20 m") != std::string::npos, "... and it says so");

    // A lid hinged at its own bone with nothing on it: where a hand meets it is a guess, on the side that rises.
    const V3 hinge{1.0f, 0.7f, 0};
    g = With(Plain(), {"Lid", 1, hinge, Swing(hinge, {0, 0, 1}, 60, 0.4f, 0.5f, 1.2f, 1.4f)});
    const V3 edge = Swung(At(hinge + V3{0.6f, 0, 0}), hinge, {0, 0, 1}, 60).t;
    w.parts = {{3, PartKind::Turn, planning::UnitOr(Cross({0, 0, -1}, edge - hinge), kDown), 0.6f * 60 * planning::kRad, edge, kOpen, kShut, false, 60, {0, 0, -1}}};
    Judge("a lid on its own hinge", g, w);
    Check(Made(g).plan.part[0].touchSure == 0.3f, "... whose touch says that it is a guess");

    // A cover that leans 15 degrees as it folds: pushed like any other.
    const V3 cover{1.8f, 0.7f, 0}, back{0.4f, 0.6f, 0};
    g = With(Plain(), {"Cover", 1, cover, Swing(back, {0, 0, 1}, 15, 0.4f, 0.5f, 1.2f, 1.4f)});
    const V3 raised = Swung(At(cover), back, {0, 0, 1}, 15).t;
    w.parts = {{3, PartKind::Press, planning::UnitOr(cover - raised, kDown), Len(cover - raised), raised, kOpen, kShut, false, 15, {0, 0, -1}}};
    Judge("a cover that folds by 15 degrees is pushed", g, w);

    // Two things to do, in the game's order, whatever the bones' order.
    g = With(Plain(0.8f), {"Bolt", 1, {0.9f, 0.3f, -0.35f}, Slide({-0.4f, 0, 0}, 1.15f, 1.25f, 1.27f, 1.4f)});
    g.bones.push_back({"Cover", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.3f, 0.4f, 0.9f, 1.05f)});
    w.back = 0.77f / 1.5f;
    w.parts = {{4, PartKind::Press, kDown, 0.42f, {1.4f, 1.17f, 0}, 0.381f / 1.5f, 1.02f / 1.5f},
               {3, PartKind::Pull, {-1, 0, 0}, 0.4f, {0.5f, 0.3f, -0.35f}, 1.231f / 1.5f, 1.375f / 1.5f}};
    Judge("a cover, then a bolt", g, w);
}

void TheMagazine() {
    // The new one is a bone of its own, parked 3 m behind while the gun is whole; the old one leaps back at the end.
    Gun g = Plain();
    g.bones[2].move = [](float s, Xf* x) {
        if (s > 0.1f && s < 1.3f) x->t = kWell + V3{0, -5.0f * std::min(s - 0.1f, 0.5f), 0};
        return true;
    };
    g.bones.push_back({"MagB", 0, {-3, 0, 0}, [](float s, Xf* x) {
                           if (s > 0.6f && s < 1.3f) x->t = kWell + V3{-1.0f, 0, 0} * (1 - Ramp(s, 0.7f, 1.0f));
                           return true;
                       }});
    WantPlan w;
    w.into = {1, 0, 0};
    w.with = 1ull << 3;
    w.back = 0.96f / 1.5f;
    Judge("the new magazine is another bone, from the side", g, w);

    // It only vanishes, and is back: the well is known, the way in is not.
    g = Plain();
    g.bones[2].name = "a";
    g.bones[2].move = [](float s, Xf*) { return s < 0.2f || s > 1.0f; };
    g.bones.push_back({"b", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.4f, 0.5f, 1.2f, 1.35f)});
    w = WantPlan{};
    w.back = 1.0f / 1.5f;
    w.parts = {{3, PartKind::Press, kDown, 0.42f, {1.4f, 1.17f, 0}, 0.481f / 1.5f, 1.32f / 1.5f}};
    Judge("a magazine that only vanishes, no name to go by", g, w);
    PartTrack t = Watch(g);
    for (TrackSample& s : t.sample)
        if (s.hidden) s.hidden = 0, s.bone[2].r0 = s.bone[2].r1 = s.bone[2].r2 = {0, 0, 0};
    Check(MakePlan(t, kGun, Feed::Magazine, 24).plan.magazineBone == 2, "scaled to nothing is as good as hidden");

    // No bone moves for it, but the cover does: the plan is the cover's, the well stays the file's.
    g = Plain();
    g.bones[2].move = nullptr;
    g.bones.push_back({"Cover", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.4f, 0.5f, 1.2f, 1.35f)});
    w.magazine = -1;
    Judge("a magazine nobody saw move, and a cover", g, w);

    g = With(Rifle(), {"Casing", 1, {0.8f, 0.5f, 0}, [](float s, Xf* x) {
                           if (s > 0.02f && s < 0.4f) x->t = x->t + V3{0, 1, -4} * (s - 0.02f);
                           return true;
                       }});
    PlanMade m = Made(g);
    Check(m.plan.ok && m.plan.magazineBone == 2 && !m.plan.magazineWith && m.plan.parts == 1, "a casing that flies off is not the magazine, nor a part");

    // Two that leave alike at different times, neither named: which is it?
    g = Plain(0.8f);
    g.bones[2].name = "a";
    const V3 other{0.6f, -0.35f, 0};
    g.bones.push_back({"b", 1, other, Magazine(other, 0.5f, 0.8f, 1.05f, 1.35f)});
    Refuse("two alike, one after the other, no names", Watch(g), "which one is the magazine is not clear");
    g.bones[3].name = "Magazine_01";
    m = Made(g);
    Check(m.plan.ok && m.plan.magazineBone == 3, "... a name settles it");
}

void LeftOut() {
    auto parts = [](const Gun& g, const char* note, const char* name, int want = 0) {
        How how;
        how.noise = 0.002f;
        how.lost = 0.1f;
        const PlanMade m = Made(g, how);
        bool said = false;
        for (const std::string& s : m.notes) said = said || s.find(note) != std::string::npos;
        const bool ok = m.plan.ok && m.plan.magazineBone == 2 && m.plan.parts == want && said;
        if (!ok) {
            std::printf("      ok %d, %d parts, %s\n", m.plan.ok, m.plan.parts, m.why.c_str());
            for (const std::string& s : m.notes) std::printf("        (%s)\n", s.c_str());
        }
        Check(ok, name);
    };
    auto turning = [](std::function<float(float)> deg) {
        return Move([deg](float s, Xf* x) {
            *x = Swung(*x, x->t, {1, 0, 0}, deg(s));
            return true;
        });
    };
    parts(With(Plain(), {"Barrels", 1, {2.5f, 0.3f, 0}, turning([](float s) { return 900 * s; })}), "turns on its spot",
          "barrels that spin on are left out, and the gun is at rest all the same");
    parts(With(Plain(), {"Drum", 1, {1.2f, 0.3f, 0}, turning([](float s) { return 60 * Ramp(s, 0.5f, 0.7f); })}), "turns on its spot",
          "a drum that steps on by 60 degrees is left out");
    parts(With(Plain(), {"Spring", 1, {1.2f, 0.6f, 0}, [](float s, Xf* x) {
                             x->t.y += s > 0 && s < 1.3f ? 0.12f * std::fabs(std::sin(s * 12)) : 0;
                             return true;
                         }}), "shakes", "a part that shakes is left out");
    parts(With(Plain(), {"Bolt", 1, {0.9f, 0.3f, -0.3f}, Slide({-0.5f, 0, 0}, 0.05f, 0.15f, 0.2f, 0.4f)}), "not open once the magazine is in",
          "a bolt thrown and home before the magazine is in is left out");
    parts(With(Plain(), {"HeatVent", 1, {0.9f, 0.7f, 0}, Slide({0, 0.4f, 0}, 0.1f, 0.2f, 1.3f, 1.4f)}), "sounds like a vent", "a vent by its name is left out");
    Gun g = Plain();
    g.seconds = 2.0f;
    for (const Bone& b : Vents("Slat").bones)
        if (b.move) g.bones.push_back(b);
    parts(g, "small flaps move together", "slats by their way are left out");
    g = Plain();
    for (int i = 0; i < 5; ++i) {
        const float f = static_cast<float>(i);
        g.bones.push_back({"Hatch", 1, {1.0f + 0.3f * f, 0.7f, 0}, Slide({0, 0.40f + 0.1f * f, 0}, 0.4f, 0.5f, 1.35f - 0.05f * f, 1.45f - 0.05f * f)});
    }
    parts(g, "is one too many", "five hatches: three are the player's", 3);
    const WeaponPlan p = Made(g).plan;
    Check(p.part[0].bone == 7 && p.part[1].bone == 6 && p.part[2].bone == 5, "... the biggest, in the order the game shuts them");
    g = With(Rifle(), {"Barrel", 1, {2.5f, 0.35f, 0}, [](float s, Xf* x) {
                           x->t.x -= s > 1.75f ? 0.3f * std::fabs(std::sin(s * 20)) : 0;
                           return true;
                       }});
    Check(Made(g).plan.parts == 1, "the shots after the reload are no part of it");
    g.bones.back().move = [](float s, Xf* x) {
        x->t.x -= s > 1.5f || s < -0.05f ? 0.3f * std::fabs(std::sin(s * 20)) : 0;
        return true;
    };
    PlanMade m = Made(g);
    Check(m.plan.ok && m.plan.parts == 1 && Near(m.plan.part[0].travel, 0.42f, 0.01f), "... nor those from its very end on, nor the kick of the last one before");
    g.bones[3].move = Slide({0, 0.42f, 0}, 0.5f, 0.6f, 1.35f, 1.49f);
    m = Made(g);
    Check(!m.plan.ok, "... but with no moment of rest between the cover and the shot there is no plan");
}

How Until(float ends) {
    How h;
    h.ends = ends;
    return h;
}

void NoPlan() {
    Gun still = Rifle();
    for (Bone& b : still.bones) b.move = nullptr;
    How noisy;
    noisy.noise = 0.002f;
    noisy.lost = 0.2f;
    Refuse("noise only", Watch(still, noisy), "no part of it was seen to move");
    Refuse("slats only, on a gun with a magazine", Watch(Vents("Slat")), "no part of it was seen to move");
    Refuse("vents only, on an energy weapon", Watch(Vents("Vent")), "nothing to load by hand", kGun, Feed::Heat, 0);
    Gun lid = Plain();
    lid.bones[2].move = nullptr;
    lid.bones.push_back({"Vent", 1, {0.9f, 0.7f, 0}, Slide({0, 0.4f, 0}, 0.1f, 0.2f, 1.3f, 1.4f)});
    const PlanMade heat = MakePlan(Watch(lid), kGun, Feed::Heat, 0);
    Check(!heat.plan.ok && heat.plan.parts == 1 && heat.plan.part[0].kind == PartKind::Press, "... whose lid is found all the same, for the log");

    Refuse("cut off half way", Watch(Rifle(), Until(0.8f)), "breaks off at 0.5");
    Refuse("cut off as the cover goes down", Watch(Rifle(), Until(1.3f)), "breaks off at 0.8");
    Gun late = Rifle();
    late.bones[3].move = Slide({0, 0.42f, 0}, 0.5f, 0.6f, 1.2f, 2.2f);
    Refuse("cut off while the cover still moves", Watch(late, Until(1.7f)), "still moves");
    Gun open = Rifle();
    open.bones[3].move = Slide({0, 0.42f, 0}, 0.5f, 0.6f, 99, 100);
    Refuse("a cover that stays open", Watch(open), "bone 3 Cover did not come back: 0.42 m off its rest");
    How restless;
    restless.rest = false;
    Refuse("a gun nobody has seen at rest", Watch(Handgun(), restless), "not known yet how the gun stands at rest");
    Check(!Made(Handgun(), restless).wantsFree, "... which asks for no free reload: the next one will do");
    // A flap that sinks into the gun: to shut it a hand would have to pull it out by its face.
    Refuse("a part that shuts away from the gun", Watch(With(Plain(), {"Flap", 1, {1.4f, 0.8f, 0}, Slide({0, -0.4f, 0}, 0.4f, 0.5f, 1.2f, 1.4f)})),
           "would have to be pressed away from the gun, 0.40 m up");

    PartTrack t = Watch(Rifle());
    for (TrackSample& s : t.sample)
        if (s.at > 0.5f) s.weapon = 10030100;
    Refuse("another weapon half way", t, "the weapon was changed at 0.5");
    t = Watch(Rifle());
    for (TrackSample& s : t.sample)
        if (s.at > 0.5f) s.bone.resize(4);
    Refuse("another skeleton half way", t, "its skeleton changed at 0.5");
    t = Watch(Rifle());
    std::erase_if(t.sample, [](const TrackSample& s) { return s.at > 0.4f && s.at < 0.6f; });
    Refuse("a fifth of the reload is missing", t, "nothing was read from 0.4");
    t = Watch(Rifle());
    for (TrackSample& s : t.sample)
        if (s.at > 0.4f && s.at < 0.6f) s.unread |= 1ull << 3;
    Refuse("one bone is missing for as long", t, "bone 3 Cover could not be read");
    t = Watch(Plain());
    t.left = 5;
    const PlanMade early = MakePlan(t, kGun, Feed::Magazine, 24);
    std::printf("      %s\n", early.why.c_str());
    Check(!early.plan.ok && !early.wantsFree && early.why.find("still 5 rounds in it") != std::string::npos, "only the magazine moved, with rounds left in it: no plan yet");
    t.left = 0;
    Check(MakePlan(t, kGun, Feed::Magazine, 24).plan.ok, "... from empty: a plan");
    t = Watch(Rifle());
    t.left = 5;
    Check(MakePlan(t, kGun, Feed::Magazine, 24).plan.ok, "... and with a part seen it is one either way");
    t = Watch(Rifle());
    t.ours = true;
    Refuse("our own doing", t, "we moved its parts ourselves");
    Refuse("another weapon's track", Watch(Rifle()), "of another weapon", 4711);
    Refuse("a blade", Watch(Rifle()), "takes no magazine", kGun, Feed::Melee, 0);
    Refuse("a size that is not known", Watch(Rifle()), "size is not known", kGun, Feed::Magazine, 0);
    How odd;
    odd.begins = 0.35f;
    Refuse("begun too late", Watch(Rifle(), odd), "the track begins only at 0.2");
    odd = How{};
    odd.fps = 6;
    Refuse("nine samples", Watch(Rifle(), odd), "too few samples");
    t = Watch(Rifle());
    std::swap(t.sample[10], t.sample[20]);
    Refuse("a clock that runs back", t, "clock is wrong");
    t = Watch(Rifle());
    t.parents[2] = 5;
    Refuse("parents out of order", t, "parents are not in order");
    Refuse("nothing at all", PartTrack{}, "of another weapon");
    t = Watch(Rifle());
    for (TrackSample& s : t.sample) s.bone[2].t.y -= 9;
    t.stand[2].t.y -= 9;
    Refuse("a magazine nine metres down", t, "cannot be true");
}

void BadReads() {
    auto rifle = [](const PartTrack& t, float slack) {
        const PlanMade m = MakePlan(t, kGun, Feed::Magazine, 24);
        return m.plan.ok && m.plan.magazineBone == 2 && m.plan.parts == 1 && Near(m.plan.part[0].travel, 0.42f, slack);
    };
    PartTrack t = Watch(Rifle());
    int torn = 0;
    for (size_t k = 5; k < t.sample.size(); k += 17, ++torn) t.sample[k].bone[3] = Turned({0, 0, 1}, 90);
    Check(torn >= 5 && rifle(t, 0.01f), "poses read half written are dropped");
    t = Watch(Rifle());
    for (size_t k = 0; k < t.sample.size(); k += 3) t.sample[k].unread = ~0ull, t.sample[k].bone.assign(7, Xf{});
    Check(rifle(t, 0.01f), "every third sample unread");
    t = Watch(Rifle());
    for (TrackSample& s : t.sample)
        for (Xf& x : s.bone) x.r0 = x.r0 * 1.2f, x.r1 = x.r1 * 1.2f, x.r2 = x.r2 * 1.2f;
    Check(rifle(t, 0.01f) && Near(Len(BuildPlan(t, kGun, Feed::Magazine, 24).part[0].open.r1), 1, 1e-4f), "a scale of 1.2 on every bone: unit axes in the plan");
    t = Watch(Rifle());
    t.sample[30].bone[3].t.x = std::nanf("");
    Check(rifle(t, 0.01f), "a number that is none is only a lost sample");
}

void Held() {
    // The player's magazine is waited for: the count stands at a third for four seconds.
    How how = Until(6.2f);
    how.heldAt = 0.33f;
    how.heldFor = 4;
    const PlanMade own = Made(Rifle(), how);
    Check(own.plan.ok && own.clock == PlanMade::Clock::Own && own.plan.parts == 1 && Near(own.plan.part[0].shutAt, 0.88f, 0.02f),
          "held, and the animation runs on by its own clock: the plan is as good");
    how.followsCount = true;
    const PlanMade cut = Made(Rifle(), how);  // the count was put to its end: what the animation showed in between is missing
    std::printf("      %s\n", cut.why.c_str());
    Check(!cut.plan.ok && cut.wantsFree && cut.clock == PlanMade::Clock::Count, "held, the animation waits for the count, and that leaps to its end: no plan");
    // Loaded by hand, and all the rest of the count runs: as much is seen as in a reload that nobody held.
    for (const Gun& g : {Rifle(), Mirrored(Rifle()), Handgun(), Bolt(), Drum(), Twin()})
        for (float at : {0.2f, 0.33f, 0.5f, 0.75f}) {
            How h = Until(g.seconds + 9.4f);
            h.heldAt = at;
            h.heldFor = 9;
            h.followsCount = h.runsOn = true;
            const PlanMade held = Made(g, h), free = Made(g);
            bool same = held.plan.ok && free.plan.ok && held.clock == PlanMade::Clock::Count && held.plan.magazineBone == free.plan.magazineBone && held.plan.parts == free.plan.parts &&
                        Near(held.plan.well, free.plan.well, 0.01f) && Dot(held.plan.into, free.plan.into) > 0.999f && Near(held.plan.closesAt, free.plan.closesAt, 0.03f);
            for (int i = 0; i < free.plan.parts && same; ++i) {
                const PartStep &a = held.plan.part[i], &b = free.plan.part[i];
                same = a.bone == b.bone && a.kind == b.kind && Near(a.travel, b.travel, 0.02f) && Near(a.touch, b.touch, 0.02f) && Near(a.openAt, b.openAt, 0.03f) && Near(a.shutAt, b.shutAt, 0.03f);
            }
            if (!same || at == 0.5f) Check(same, ("held for 9 s, then its count runs on: the same plan as from a free reload: " + g.bones.back().name).c_str());
            if (!same) std::printf("      at %.2f: %s\n", at, held.why.c_str());
        }
    // Nobody comes: the watch gives up at 2.5 times the reload while the count still stands.
    how = Until(3.7f);
    how.heldAt = 0.33f;
    how.heldFor = 99;
    PlanMade alone = Made(Rifle(), how);
    Check(alone.plan.ok && alone.plan.parts == 1 && Near(alone.plan.part[0].travel, 0.42f, 0.01f) && Near(alone.magazineBack, 1.07f / 1.5f, 0.02f),
          "held to the track's end, but the gun came to rest by itself: a plan");
    how.followsCount = true;
    alone = Made(Rifle(), how);
    Check(!alone.plan.ok && alone.wantsFree, "held to the track's end and frozen: a free one is asked for");
    how.followsCount = false;
    Gun waits = Rifle();  // it stands open until the magazine comes
    waits.bones[3].move = Slide({0, 0.42f, 0}, 0.5f, 0.6f, 50, 51);
    alone = Made(waits, how);
    std::printf("      %s\n", alone.why.c_str());
    Check(!alone.plan.ok && !alone.plan.parts && alone.wantsFree, "held to the track's end with the cover still up: no plan, and a free one is asked for");
    Check(Made(Rifle()).clock == PlanMade::Clock::Unknown, "a free reload does not tell the clocks apart");
}

// A bolt that a shot throws back, and the reload too.
void Shots() {
    auto thrown = [](Move move, bool kicks, V3 kick = {-0.45f, 0, 0}) {
        PartTrack t = Watch(With(Plain(0.9f), {"Bolt", 1, {0.8f, 0.5f, 0}, std::move(move)}));
        t.kick = t.stand;
        t.kick[3].t = t.kick[3].t + kick;
        t.kicks = kicks ? 1ull << 3 : 0;
        t.shots = 30;
        return MakePlan(t, kGun, Feed::Magazine, 24);
    };
    auto note = [](const PlanMade& m, const char* what) {
        for (const std::string& s : m.notes)
            if (s.find(what) != std::string::npos) return true;
        return false;
    };
    const Move pulled = Slide({-0.45f, 0, 0}, 0.5f, 0.6f, 1.1f, 1.25f), found = Slide({-0.45f, 0, 0}, -9, -8, 1.1f, 1.25f);
    PlanMade m = thrown(pulled, true);
    Check(m.plan.ok && !m.plan.parts && note(m, "bone 3 Bolt goes there with every shot too"), "the reload pulls the bolt as a shot does: the game's own, no part for the hand");
    m = thrown(pulled, false);
    Check(m.plan.ok && m.plan.parts == 1, "... no shot moves it: a part");
    m = thrown(found, true);
    Check(m.plan.ok && m.plan.parts == 1 && m.plan.part[0].bone == 3 && m.plan.part[0].along.x > 0.99f,
          "the last shot leaves it back, the reload finds it there and shuts it: a part, pressed forward");
    m = thrown(pulled, true, {0.1f, 0, 0});
    Check(m.plan.ok && m.plan.parts == 1, "a shot moves it another way: a part");
    m = thrown([](float s, Xf* x) {  // the last shot's kick runs into the reload, then the reload pulls it
        x->t.x -= 0.45f * std::max(1 - Ramp(s, -0.1f, 0.06f), Trip(s, 0.5f, 0.6f, 1.1f, 1.25f));
        return true;
    }, true);
    Check(m.plan.ok && !m.plan.parts, "the kick of the last shot runs into the reload: still the game's");
    m = Made(Rifle());
    const PartStep& s = m.plan.part[0];
    Check(Near(s.startsAt, 0.51f / 1.5f, 0.01f) && s.startsAt < s.openAt && Near(s.closesAt, 1.22f / 1.5f, 0.02f) && s.closesAt < s.shutAt, "when the cover begins to open and to shut");
    std::printf("      the first closes at %.3f and %.3f of the reload\n", m.plan.closesAt, Made(Bolt()).plan.closesAt);
    Check(Near(m.plan.closesAt, 0.79f / 1.5f, 0.03f) && Near(Made(Bolt()).plan.closesAt, 0.6f / 1.5f, 0.03f), "the first that closes is the magazine");
}

// Which part is the rack (reload/PartSlide.h), by what was learned of the weapon alone.
void TheRack() {
    auto shot = [](Gun g, std::vector<std::pair<int, V3>> kicks, int shots = 30) {
        PartTrack t = Watch(g);
        t.kick = t.stand;
        for (const auto& [b, by] : kicks) t.kick[static_cast<size_t>(b)].t = t.kick[static_cast<size_t>(b)].t + by, t.kicks |= 1ull << b;
        t.shots = shots;
        return MakePlan(t, kGun, Feed::Magazine, 24).plan;
    };
    auto rack = [](const WeaponPlan& p) { return p.parts > 0 && p.part[p.parts - 1].kind == PartKind::Pull ? p.part[p.parts - 1] : PartStep{}; };
    const V3 back{-1, 0, 0};
    for (Arm arm : {Arm::Right, Arm::Left}) {
        const float up = arm == Arm::Left ? -1.0f : 1.0f;
        auto of = [&](Gun g) { return arm == Arm::Left ? Mirrored(g) : g; };
        // The rifle: every shot throws its cover 0.27 m back.
        WeaponPlan p = shot(of(Rifle()), {{3, back * 0.27f}});
        PartStep s = rack(AsSlide(p, arm));
        Check(p.part[0].kind == PartKind::Press && Near(p.part[0].back, 0.27f, 0.01f) && s.bone == 3 && Near(s.travel, 0.27f, 0.01f) && Near(s.along, back, 1e-4f) &&
                  Near(s.open.t, p.part[0].shut.t + back * 0.27f, 0.01f) && Near(s.touch, s.open.t, 0.02f),
              "a cover on top that springs up: the rack, straight back as far as its shots throw it");
        p = BuildPlan(Watch(of(Rifle())), kGun, Feed::Magazine, 24);
        Check(p.part[0].back == 0 && Near(rack(AsSlide(p, arm)).travel, kSlideGuess, 1e-4f), "... no shot seen, as in a plan from before: 0.3 m");
        Check(Near(rack(AsSlide(shot(of(Rifle()), {{3, back * 1.2f}}), arm)).travel, kSlideMost, 1e-4f), "... never further than 0.45 m");
        Check(shot(of(Rifle()), {{3, V3{-0.2f, 0.2f * up, 0}}}).part[0].back == 0 && shot(of(Rifle()), {{3, back * 0.27f}}, 2).part[0].back == 0,
              "... a shot that throws it another way, or only two of them, say nothing");
        // A pistol: its slide stands back on the last shot.
        s = rack(AsSlide(shot(of(Handgun()), {{3, back * 0.45f}}), arm));
        Check(s.bone == 3 && Near(s.travel, 0.45f, 0.01f) && Near(s.shut.t.x, 0.8f, 0.01f), "a slide the last shot leaves open: at home, and racked");
        // A bolt that the game itself pulls stays as it is; with a cover on top as well, the cover stays at home.
        p = BuildPlan(Watch(of(Bolt())), kGun, Feed::Magazine, 24);
        s = rack(AsSlide(p, arm));
        Check(s.bone == 3 && Near(s.travel, p.part[0].travel, 1e-4f) && Near(s.touch, p.part[0].touch, 1e-4f), "a bolt the game draws back: just so");
        const Gun two = With(Bolt(), {"Lid", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.3f, 0.4f, 1.2f, 1.35f)});
        p = BuildPlan(Watch(of(two)), kGun, Feed::Magazine, 24);
        WeaponPlan q = AsSlide(p, arm);
        Check(p.parts == 2 && q.parts == 1 && q.part[0].bone == 3 && q.still == 1ull << 4, "... and a cover beside it: the bolt is the rack, the cover is held at home");
        // A bolt the reload cycles as a shot does is no part, but must not run beside a rack that stays at home.
        const Gun cycles = With(Rifle(), {"Bolt", 1, {0.8f, 0.5f, 0}, Slide({-0.45f, 0, 0}, 0.5f, 0.9f, 1.1f, 1.3f)});
        p = shot(of(cycles), {{3, back * 0.27f}, {7, back * 0.45f}});
        q = AsSlide(p, arm);
        Check(p.parts == 1 && p.itsOwn == 1ull << 7 && !p.still && q.parts == 1 && q.part[0].bone == 3 && q.still == 1ull << 7, "a bolt that cycles by itself: held at home while the cover is the rack");
        // Two covers: the one further out. One under the barrel is no rack.
        const Gun lids = With(Rifle(), {"High", 1, {0.9f, 1.1f, 0}, Slide({0, 0.4f, 0}, 0.3f, 0.4f, 1.3f, 1.45f)});  // not together: they would be one
        q = AsSlide(BuildPlan(Watch(of(lids)), kGun, Feed::Magazine, 24), arm);
        Check(q.parts == 1 && q.part[0].bone == 7 && q.still == 1ull << 3, "two covers on top: the higher one");
        const Gun hatch = With(Plain(0.9f), {"Hatch", 1, {0.9f, -0.5f, 0}, Slide({0, -0.4f, 0}, 0.2f, 0.3f, 1.1f, 1.3f)});
        p = BuildPlan(Watch(of(hatch)), kGun, Feed::Magazine, 24);
        q = AsSlide(p, arm);
        Check(p.parts == 1 && q.parts == 1 && q.part[0].kind == PartKind::Press && !q.still, "only a hatch under the barrel: pressed shut, as the game has it");
        // What turns stands open for the magazine, and is shut before the rack.
        p = BuildPlan(Watch(of(Drum())), kGun, Feed::Magazine, 24);
        q = AsSlide(p, arm);
        Check(p.parts == 1 && q.parts == 1 && q.part[0].kind == PartKind::Turn, "a drum that swings out: swung shut, and loaded");
        const Gun both = With(Drum(), {"Lid", 1, {1.4f, 0.75f, 0}, Slide({0, 0.42f, 0}, 0.3f, 0.4f, 1.2f, 1.35f)});
        p = BuildPlan(Watch(of(both)), kGun, Feed::Magazine, 24);
        q = AsSlide(p, arm);
        Check(p.parts == 2 && q.parts == 2 && q.part[0].kind == PartKind::Turn && q.part[1].kind == PartKind::Pull && q.part[1].bone == 4,
              "... with a cover on top: first the drum, then the rack");
        // Nothing opens. Its shots show a slide, a barrel, or neither.
        const Gun shoots = With(With(Plain(0.9f), {"Barrel", 1, {1.8f, 0.25f, 0}, nullptr}), {"Slide", 1, {0.8f, 0.6f, 0}, nullptr});
        p = shot(of(shoots), {{3, back * 0.5f}, {4, back * 0.35f}});
        q = AsSlide(p, arm);
        Check(p.ok && p.parts == 0 && p.slideBone == 4 && Near(p.slideBack, 0.35f, 0.01f) && q.parts == 1 && q.part[0].bone == 4 && Near(q.part[0].travel, 0.35f, 0.01f),
              "nothing opens in its reload, and its shots throw a slide back: the rack; not the barrel, which recoils too");
        p = shot(of(shoots), {{3, back * 0.5f}});
        Check(p.ok && p.slideBone < 0 && AsSlide(p, arm).parts == 0, "... only the barrel recoils: none, its magazine loads it");
        p = BuildPlan(Watch(of(Plain())), kGun, Feed::Magazine, 24);
        Check(p.ok && AsSlide(p, arm).parts == 0, "... nothing does: the magazine loads it");
    }
    Check(!AsSlide(WeaponPlan{}, Arm::Right).ok && !AsSlide(WeaponPlan{}, Arm::Right).parts, "no plan is none");
    // Whatever was learned: at most one rack, the last; every way finite and no longer than the game's own or 0.45 m; nobody lost.
    std::mt19937 rng(11);
    auto r = [&](float a, float b) { return a + (b - a) * static_cast<float>(rng() % 1000) / 999.0f; };
    int good = 0;
    for (int n = 0; n < 3000; ++n) {
        WeaponPlan p;
        p.ok = true;
        p.weapon = kGun;
        p.parts = static_cast<int>(rng() % 4);
        uint64_t bones = 0;
        for (int i = 0; i < p.parts; ++i) {
            PartStep& s = p.part[i];
            s.bone = 3 + i;
            s.kind = static_cast<PartKind>(1 + rng() % 3);
            s.shut.t = {r(-0.5f, 3), r(-1, 1), r(-1, 1)};
            s.along = planning::UnitOr(V3{r(-1, 1), r(-1, 1), r(-1, 1)}, back);
            s.travel = r(0.05f, 1.5f);
            s.open.t = s.shut.t + s.along * s.travel;
            s.touch = s.open.t + V3{0, r(-0.3f, 0.3f), 0};
            s.back = rng() % 2 ? r(0.05f, 1.5f) : 0;
            bones |= 1ull << s.bone;
        }
        const WeaponPlan q = AsSlide(p, n % 2 ? Arm::Left : Arm::Right);
        bool ok = (q.parts > 0) == (p.parts > 0) && q.parts <= p.parts;
        uint64_t has = q.still;
        for (int i = 0; i < q.parts; ++i) {
            const PartStep& s = q.part[i];
            const PartStep& was = p.part[s.bone - 3];
            has |= 1ull << s.bone;
            ok = ok && (s.kind == PartKind::Turn || i == q.parts - 1 || !q.still) && s.travel <= std::max(was.travel, kSlideMost) && Near(Len(s.open.t - s.shut.t), s.travel, 1e-3f);
        }
        good += ok && has == bones;
    }
    Check(good == 3000, "3000 plans of any kind: one rack, the last, no longer than it may be, and every part is worked or held");
}

void Geometry() {
    V3 axis, hinge;
    float deg = 0, slide = 0;
    const V3 a = planning::UnitOr({0.3f, 0.8f, -0.5f}, {}), at{1, 2, 3};
    Xf home = Turned({0, 1, 0}, 25);
    home.t = {2, 0.5f, 1};
    Xf to = Swung(home, at, a, 130);
    to.t = to.t + a * 0.2f;
    Check(SwingOf(home, to, &axis, &deg, &hinge, &slide) && Near(axis, a, 1e-3f) && Near(deg, 130, 0.05f) && Near(slide, 0.2f, 1e-3f) &&
              Near(Cross(hinge - at, a), {0, 0, 0}, 2e-3f), "a swing's axis, degrees, hinge and slide, from its two ends");
    Check(Near(planning::TurnOf(Turned({0, 0, -1}, 180), &axis), 180, 0.1f) && Near(std::fabs(axis.z), 1, 1e-3f), "half a turn has an axis too");
    // A cover whose bone sits at its model's own origin says nothing of where the cover is, wherever that model stands.
    Gun bare = Rifle();
    bare.bones[3].place = {0, 0, 0};
    const PartStep there = MakePlan(Put(Watch(bare), At({0.4f, -0.2f, 0.1f})), kGun, Feed::Magazine, 24).plan.part[0];
    const PartStep here = MakePlan(Watch(bare), kGun, Feed::Magazine, 24).plan.part[0];
    Check(there.bone == 3 && here.bone == 3 && Near(there.touchSure, 0.1f, 1e-4f) && Near(here.touchSure, 0.1f, 1e-4f) && Near(there.travel, 0.42f, 0.01f),
          "a bone at the gun's origin, or at its model's: the touch is a guess, and says so");
    // As the hands read a Turn: `shut` is `open` turned by +turnDeg about `axis`.
    const PartStep s = MakePlan(Watch(BreakOpen()), kGun, Feed::Single, 1).plan.part[0];
    const Xf again = Swung(s.open, kBreech, s.axis, s.turnDeg);
    Check(Near(again.t, s.shut.t, 0.01f) && Near(again.r0, s.shut.r0, 0.01f), "from open to shut it turns by +turnDeg about the axis");
}

// ---- The book -----------------------------------------------------------------------------------------------------------

plans::Card CardOf(const Gun& g, Feed feed = Feed::Magazine, int size = 24) {
    plans::Card c;
    const PartTrack t = Watch(g);
    c.arm = g.arm;
    c.model = t.model;
    c.bones = static_cast<int>(t.names.size());
    c.mark = plans::MarkOf(t.names, t.parents);
    c.size = size;
    c.plan = BuildPlan(t, kGun, feed, size);
    c.magazineName = t.names[static_cast<size_t>(std::max(0, c.plan.magazineBone))];
    for (int i = 0; i < c.plan.parts; ++i) c.partName[i] = t.names[static_cast<size_t>(c.plan.part[i].bone)];
    return c;
}
bool Same(const Xf& a, const Xf& b) { return planning::Apart(a, b) < 2e-3f; }
bool Same(const plans::Card& a, const plans::Card& b) {
    const WeaponPlan &p = a.plan, &q = b.plan;
    bool same = a.arm == b.arm && a.model == b.model && a.bones == b.bones && a.mark == b.mark && a.size == b.size && a.magazineName == b.magazineName &&
                Same(a.toWeapon, b.toWeapon) && p.ok == q.ok && p.weapon == q.weapon && p.magazineBone == q.magazineBone && p.magazineWith == q.magazineWith && p.parts == q.parts &&
                Same(p.magazineIn, q.magazineIn) && Near(p.well, q.well, 1e-3f) && Near(p.into, q.into, 1e-3f) && Near(p.seconds, q.seconds, 1e-3f);
    for (int i = 0; same && i < p.parts; ++i) {
        const PartStep &s = p.part[i], &t = q.part[i];
        same = a.partName[i] == b.partName[i] && s.bone == t.bone && s.kind == t.kind && s.with == t.with && s.tap == t.tap && Same(s.shut, t.shut) &&
               Same(s.open, t.open) && Near(s.along, t.along, 1e-3f) && Near(s.travel, t.travel, 1e-3f) && Near(s.touch, t.touch, 1e-3f) &&
               Near(s.touchSure, t.touchSure, 1e-3f) && Near(s.openAt, t.openAt, 1e-3f) && Near(s.shutAt, t.shutAt, 1e-3f) && Near(s.turnDeg, t.turnDeg, 1e-2f) &&
               (s.turnDeg == 0 || Near(s.axis, t.axis, 1e-3f)) && Near(s.back, t.back, 1e-3f);
    }
    return same && p.itsOwn == q.itsOwn && p.slideBone == q.slideBone && p.slideWith == q.slideWith && a.slideName == b.slideName && Same(p.slideAt, q.slideAt) && Near(p.slideBack, q.slideBack, 1e-3f);
}
std::string Swapped(std::string s, const std::string& a, const std::string& b) {
    const size_t at = s.find(a);
    if (at == std::string::npos) {
        Check(false, ("the test's own text has \"" + a + "\"").c_str());
        return s;
    }
    return s.replace(at, a.size(), b);
}

void TheBook() {
    Gun two = Plain();
    for (float z : {-0.2f, 0.2f}) two.bones.push_back({"Lid 1", 1, {1.4f, 0.7f, z}, Slide({0, 0.2f, 0}, 0.4f, 0.5f, 1.2f, 1.4f)});
    int good = 0, all = 0;
    for (const auto& [g, feed] : std::vector<std::pair<Gun, Feed>>{{Rifle(), Feed::Magazine}, {Mirrored(Rifle()), Feed::Magazine}, {Handgun(), Feed::Magazine},
             {Bolt(), Feed::Magazine}, {Drum(), Feed::Magazine}, {BreakOpen(), Feed::Single}, {Twin(), Feed::Magazine}, {two, Feed::Magazine}}) {
        plans::Card c = CardOf(g, feed, feed == Feed::Single ? 1 : 24);
        for (std::string& n : c.partName) n = plans::book::Word(n);
        const plans::BookParse p = plans::ParseBook(plans::BookText({c}));
        for (const std::string& e : p.errors) std::printf("      %s\n", e.c_str());
        ++all;
        good += c.plan.ok && p.errors.empty() && p.cards.size() == 1 && Same(p.cards[0], c);
    }
    Check(good == all, "eight kinds of plans, written and read back");
    {
        plans::Card c = CardOf(Rifle()), d = CardOf(Plain());
        c.plan.part[0].back = 0.27f;
        d.plan.slideBone = 1;
        d.plan.slideAt = At({0.8f, 0.6f, 0});
        d.plan.slideBack = 0.35f;
        d.plan.slideWith = 1;
        c.plan.itsOwn = 1ull << 5 | 1ull << 6;
        d.slideName = "Body";
        d.plan.weapon = 7;
        const std::string both = plans::BookText({c, d});
        plans::BookParse p = plans::ParseBook(both);
        Check(p.errors.empty() && p.cards.size() == 2 && Same(p.cards[0], c) && Same(p.cards[1], d), "how far the shots throw a part, and a slide: written and read back");
        int left = 0;
        for (const auto& [a, b] : std::vector<std::pair<const char*, const char*>>{{"slide_back 0.35\n", ""}, {"slide_back 0.35", "slide_back 9"}, {"slide 1 Body", "slide 2"},
                 {"slide_with 0", "slide_with 1"}, {"slide_at 0.8", "slide_at 80"}, {"  back 0.27", "  back -1"}, {"its_own 5 6", "its_own 3 6"}}) {
            p = plans::ParseBook(Swapped(both, a, b));
            left += p.cards.size() == 1 && p.errors.size() == 1;
        }
        Check(left == 7, "... and what does not add up is left out");
    }
    const plans::Card rifle = CardOf(Rifle());
    const std::string text = plans::BookText({rifle, CardOf(Mirrored(Rifle()))});
    std::printf("%s", plans::CardText(rifle).c_str());
    plans::BookParse p = plans::ParseBook(text);
    Check(p.cards.size() == 2 && p.cards[0].arm == Arm::Right && p.cards[1].arm == Arm::Left, "one weapon in both arms: two plans");
    p = plans::ParseBook(Swapped(Swapped(text, "travel 0.42", "travel 0.6   # further"), "along 0 -1 0", "along 0 -2 0"));
    Check(p.errors.empty() && p.cards.size() == 2 && Near(p.cards[0].plan.part[0].travel, 0.6f, 1e-4f) && Near(p.cards[0].plan.part[0].along, kDown, 1e-4f),
          "corrected by hand, a comment behind it, a direction made unit");
    std::string dos;
    for (char ch : "\xEF\xBB\xBF" + text) dos += ch == '\n' ? std::string("\r\n") : std::string(1, ch);
    Check(plans::ParseBook(dos).cards.size() == 2, "saved by an editor with its mark and its line ends");
    const std::pair<const char*, const char*> bad[] = {
        {"travel 0.42", "travel 0,42"}, {"travel 0.42", "travel"}, {"travel 0.42", "travl 0.42"}, {"travel 0.42", "travel 40"}, {"travel 0.42", "travel nan"},
        {"  travel 0.42\n", ""}, {"bone 3 Cover", "bone 2 Cover"}, {"bone 3 Cover", "bone 7"}, {"bone 3 Cover", "bone -1"}, {"part press", "part push"},
        {"along 0 -1 0", "along 0 0 0"}, {"open_at 0.3", "open_at 0.99"}, {"magazine 2 Mag", "magazine 2 Mag\nmagazine_with 3"}, {"skeleton 7", "skeleton 1"},
        {"size 24", "size 0"}, {"weapon 10020100", "weapon x"}, {"end\n", ""}, {"size 24\n", ""}, {"arm right", "arm left"}, {"seconds 1.5", "seconds 1.5 2"},
        {"stands 0 0 0 0 0 0 1\n", ""}, {"stands 0 0 0 0 0 0 1", "stands 0 0 0 0 0 0 2"}, {"stands 0 0 0 0 0 0 1", "stands 90 0 0 0 0 0 1"},
        {"\ncloses_at", "\n# closes_at"}, {"starts_at 0.", "starts_at 0.9"}, {"  closes_at 0.8", "  closes_at 0.9"}};
    int refused = 0;
    for (const auto& [a, b] : bad) {
        p = plans::ParseBook(Swapped(text, a, b));
        const bool ok = p.cards.size() == 1 && p.errors.size() == 1;
        if (!ok) std::printf("      \"%s\" for \"%s\": %d cards\n", b, a, static_cast<int>(p.cards.size()));
        refused += ok;
    }
    std::printf("      %s\n", p.errors.empty() ? "" : p.errors[0].c_str());
    Check(refused == static_cast<int>(std::size(bad)), "26 slips (a plan from before `closes_at` is one): that weapon is left out with a reason, the other one stays");
    p = plans::ParseBook("");
    Check(p.cards.empty() && p.errors.empty(), "an empty file is no error");
    // Any text at all: nothing breaks.
    std::mt19937 rng(7);
    size_t cards = 0;
    for (int i = 0; i < 3000; ++i) {
        std::string s = text;
        for (int k = 0; k < 1 + i % 6; ++k) {
            const size_t at = rng() % s.size();
            if (rng() % 3 == 0) s.erase(at, rng() % 40);
            else s[at] = static_cast<char>(rng() % 256);
        }
        for (const plans::Card& c : plans::ParseBook(s).cards) cards += plans::WhyNotSound(c).empty() ? 0 : 1;
    }
    Check(cards == 0, "3000 damaged files: whatever is read is sound");
    uint32_t n = 9;
    Check(plans::LearnWord("hold on\nParts Learn  # now\n", &n) && n == 0 && plans::LearnWord("parts learn 10020100", &n) && n == kGun &&
              !plans::LearnWord("parts off\n# parts learn\nparts learn all", &n), "the word, for all and for one");
}

void TheShelf() {
    struct Desk {
        bool has = false;
        std::string file, kept;
        int writes = 0;
        Ammo ammo[kArms];
        plans::Rigged rig[kArms];
        bool rigged = true;
        std::vector<std::string> log;
    } d;
    auto said = [&d](const char* what) {
        for (const std::string& s : d.log)
            if (s.find(what) != std::string::npos) return true;
        return false;
    };
    plans::Shelf::World w{[&d](std::string* o) { *o = d.file; return d.has; },
                          [&d](const std::string& s) { d.file = s; d.has = true; ++d.writes; return true; },
                          [&d](const std::string& s) { d.kept = s; return true; },
                          [&d](Arm a, Ammo* o) { *o = d.ammo[static_cast<int>(a)]; return o->ok; },
                          [&d](Arm a, plans::Rigged* o) { *o = d.rig[static_cast<int>(a)]; return d.rigged && o->weapon; },
                          [&d](const std::string& s) { d.log.push_back(s); }};
    auto hold = [&d](const PartTrack& t, uint32_t weapon) {  // this weapon in its arm
        const int i = static_cast<int>(t.arm);
        d.ammo[i] = {true, Feed::Magazine, weapon, 0, 24, 240, false, 0, 0};
        d.rig[i] = {weapon, t.model, t.names, t.parents, t.toWeapon, t.measured};
    };
    const PartTrack track = Watch(Rifle()), left = Watch(Mirrored(Rifle()));
    plans::Shelf shelf(w);
    hold(track, kGun);
    hold(left, kGun);
    shelf.Look("");
    Check(!shelf.Shown(Arm::Right).ok && d.log.empty() && !d.writes, "nothing learned: nothing given, nothing written, nothing said");
    shelf.Learn(track);
    for (const std::string& s : d.log) std::printf("      %s\n", s.c_str());
    Check(shelf.Shown(Arm::Right).ok && !shelf.Shown(Arm::Left).ok && d.writes == 1 && said("NEW PLAN, R arm 10020100: magazine out under the barrel, then press the part on top down 0.42 m"),
          "one watched reload: the plan is there at once, kept, and said");
    d.log.clear();
    shelf.Learn(track);
    shelf.Look("");
    Check(d.writes == 1 && d.log.empty() && shelf.Shown(Arm::Right).ok, "learned once: another reload changes nothing");
    shelf.Learn(left);
    Check(shelf.Shown(Arm::Left).ok && shelf.Count() == 2 && Dot(shelf.Shown(Arm::Left).part[0].along, kUp) > 0.99f, "the other arm's is a plan of its own");

    // The next day.
    plans::Shelf next(w);
    d.rigged = false;
    next.Look("");
    Check(next.Count() == 2 && !next.Shown(Arm::Right).ok, "read again, but not given out before the weapon's bones were seen");
    d.rigged = true;
    next.Look("");
    Check(next.Shown(Arm::Right).ok && next.Shown(Arm::Right).parts == 1, "... and then given");
    d.rigged = false;
    next.Look("");
    Check(next.Shown(Arm::Right).ok, "a look that finds nothing for a moment takes nothing away");
    d.rigged = true;
    d.file = Swapped(d.file, "travel 0.42", "travel 0.5");
    next.Look("");
    Check(Near(next.Shown(Arm::Right).part[0].travel, 0.5f, 1e-4f), "a number corrected while the game runs counts at the next look");
    hold(track, 4711);
    next.Look("");
    Check(!next.Shown(Arm::Right).ok && next.Count() == 2, "another weapon in the arm: no plan for it, and none is lost");

    // Another model under the same id.
    hold(track, kGun);
    next.Look("");
    d.rig[1].names[3] = "Lid";
    d.log.clear();
    next.Look("");
    Check(!next.Shown(Arm::Right).ok && next.Count() == 1 && said("learned again"), "another skeleton: forgotten, to be learned again");
    d.rig[1].names[3] = "Cover";
    next.Learn(track);
    d.ammo[1].magazineSize = 30;
    next.Look("");
    Check(!next.Shown(Arm::Right).ok && next.Count() == 1, "another magazine size: the same");
    next.Learn(track);
    d.ammo[1].reloading = true;
    d.ammo[1].total = 2.5f;
    next.Look("");
    Check(next.Shown(Arm::Right).ok, "another reload time in one look only: an old number, nothing happens");
    next.Look("");
    Check(!next.Shown(Arm::Right).ok && next.Count() == 1, "... in two: learned again");
    d.ammo[1].reloading = false;

    // The word.
    next.Learn(track);
    Check(next.Count() == 2, "both again");
    next.Look("parts learn");
    Check(next.Count() == 0 && !next.Shown(Arm::Left).ok, "`parts learn` forgets them");
    next.Learn(track);
    next.Look("parts learn");
    Check(next.Shown(Arm::Right).ok, "... once, while the word stands there");
    next.Look("");
    next.Look("parts learn 4711");
    Check(next.Count() == 1, "... or only the one with that id");

    // Lines the player broke are kept in a copy before the file is written again.
    d.file = Swapped(d.file, "travel 0.42", "travel much");
    d.log.clear();
    next.Look("");
    Check(!next.Shown(Arm::Right).ok && said("weapon 10020100 is left out: line") && d.kept.empty(), "a slip: said, and that weapon has no plan");
    const std::string broken = d.file;
    next.Learn(track);
    Check(next.Shown(Arm::Right).ok && d.kept == broken && d.file != broken, "... learned again, the broken lines in a copy");

    // No plan: why, once; and the free reloads.
    plans::Shelf other(w);
    d.has = false;
    d.file.clear();
    d.log.clear();
    How how = Until(6.2f);
    how.heldAt = 0.33f;
    how.heldFor = 4;
    how.followsCount = true;
    const PartTrack held = Watch(Rifle(), how);
    other.Learn(held);
    other.Learn(held);
    Check(d.log.size() == 1 && said("a plain rack") && !said("by itself") && other.Free(Arm::Right) == 0, "held, and nothing seen of it: said once, and no reload runs by itself for that");
    other.Look("parts free");
    d.log.clear();
    other.Learn(held);
    Check(said("its next reload runs by itself") && other.Free(Arm::Right) == kGun && other.Free(Arm::Left) == 0, "`parts free`: it asks for a free one, said once");
    other.Learn(track);
    Check(other.Shown(Arm::Right).ok && other.Free(Arm::Right) == 0, "... learns from it, and asks no more");
    plans::Shelf never(w);
    d.has = false;
    d.file.clear();
    Gun still = Rifle();
    for (Bone& b : still.bones) b.move = nullptr;
    const PartTrack nothing = Watch(still);
    never.Look("parts free");
    never.Learn(held);
    never.Learn(nothing);
    const bool once = never.Free(Arm::Right) == kGun;
    never.Learn(nothing);
    const bool twice = never.Free(Arm::Right) == kGun;
    never.Learn(held);
    Check(once && !twice && never.Free(Arm::Right) == 0, "two free reloads that show nothing: never again");
    plans::Shelf blind(w);
    blind.Look("parts free");
    blind.Learn(held);
    int free = 0;
    for (int i = 0; i < 6; ++i) {
        d.ammo[1].reloading = true;
        blind.Look("parts free");
        free += blind.Free(Arm::Right) == kGun;
        blind.Look("parts free");
        d.ammo[1].reloading = false;
        blind.Look("parts free");
    }
    Check(free == 3, "free reloads the watch never brings: three, then held again");

    // How the model stands in the hand: a track from before it was measured is told and not kept, a plan waits for the
    // measure, and it is given out for the rig as it was measured in this run.
    PartTrack raw = track;
    raw.measured = false;
    hold(raw, kGun);
    d.has = false;
    d.file.clear();
    d.log.clear();
    d.writes = 0;
    plans::Shelf early(w);
    early.Look("parts free");
    early.Learn(raw);
    early.Learn(raw);
    int told = 0;
    for (const std::string& s : d.log) told += s.find("NOT KEPT") != std::string::npos && s.find("press the part on top down 0.42 m") != std::string::npos;
    std::printf("      %s\n", d.log.empty() ? "" : d.log[0].c_str());
    Check(told == 1 && !early.Count() && !d.writes && !early.Shown(Arm::Right).ok, "a track from before the measuring: told once, not kept");
    PartTrack stuck = held;
    stuck.measured = false;
    early.Learn(stuck);
    Check(early.Free(Arm::Right) == 0, "... and no free reload is asked for that would teach nothing");
    early.Learn(held);
    Check(early.Free(Arm::Right) == kGun && said("; its next reload runs by itself"), "... only once it is measured");
    auto stands = [&](V3 at, float deg) {
        Xf x = Turned(planning::UnitOr({0.2f, 0.3f, 0.9f}, {}), deg);
        x.t = at;
        return x;
    };
    const Xf then = stands({0.3f, -0.1f, 0.05f}, 20), now = stands({0.32f, -0.1f, 0.04f}, 21);
    const PartTrack put = Put(track, then);
    hold(put, kGun);
    early.Learn(put);
    d.log.clear();
    early.Look("");  // the word is gone again
    const std::string file = d.file;
    Check(early.Shown(Arm::Right).ok && d.log.empty(), "measured: learned, and given out at once");
    plans::Shelf day(w);
    d.rig[1].measured = false;
    d.rig[1].toWeapon = Xf{};
    day.Look("");
    day.Look("");
    day.Learn(raw);
    day.Learn(put);
    told = 0;
    for (const std::string& s : d.log) told += s.find("it waits until it is measured") != std::string::npos;
    Check(!day.Shown(Arm::Right).ok && told == 1 && d.file == file && day.Count() == 1, "the next day, not measured yet: not given out, said once, and not learned over");
    d.rig[1].measured = true;
    d.rig[1].toWeapon = now;
    day.Look("");
    const WeaponPlan p = day.Shown(Arm::Right), q = BuildPlan(track, kGun, Feed::Magazine, 24);
    const Xf back = rv::body::InvRigid(now);
    Check(p.ok && p.parts == 1 && Same(rv::body::Compose(p.part[0].shut, back), q.part[0].shut) && Same(rv::body::Compose(p.part[0].open, back), q.part[0].open) &&
              Same(rv::body::Compose(p.magazineIn, back), q.magazineIn) && Near(rv::body::Apply(back, p.part[0].touch), q.part[0].touch, 2e-3f) &&
              Near(rv::body::ApplyDir(back, p.part[0].along), q.part[0].along, 2e-3f) && Near(rv::body::Apply(back, p.well), q.well, 2e-3f) &&
              Near(p.part[0].travel, 0.42f, 2e-3f) && d.file == file,
          "measured a little differently: every place still goes back to the very same bones, and the file stays as it is");
    d.rig[1].measured = false;
    day.Look("");
    Check(!day.Shown(Arm::Right).ok, "not measured any more: not given out");
    hold(track, kGun);
    d.has = false;
    d.file.clear();

    d.ammo[1].feed = Feed::Heat;
    d.log.clear();
    never.Learn(track);
    Check(d.log.empty() && !never.Shown(Arm::Right).ok, "an energy weapon is not learned");
}

// What the hands are given for every weapon there is, whether or not anybody knows its parts.
void EveryGun() {
    struct Desk {
        std::string file;
        bool has = false;
        Ammo ammo[kArms];
        plans::Rigged rig[kArms];
        std::vector<std::string> log;
    } d;
    const plans::Shelf::World w{[&d](std::string* o) { *o = d.file; return d.has; }, [&d](const std::string& s) { d.file = s; d.has = true; return true; },
                                [](const std::string&) { return true; }, [&d](Arm a, Ammo* o) { *o = d.ammo[static_cast<int>(a)]; return o->ok; },
                                [&d](Arm a, plans::Rigged* o) { *o = d.rig[static_cast<int>(a)]; return o->weapon != 0; },
                                [&d](const std::string& s) { d.log.push_back(s); }};
    auto hold = [&d](const PartTrack& t, uint32_t weapon, int size = 24) {
        const int i = static_cast<int>(t.arm);
        d.ammo[i] = {true, Feed::Magazine, weapon, size, size, 240, false, 0, 0};
        d.rig[i] = {weapon, t.model, t.names, t.parents, t.toWeapon, t.measured, t.rest};
    };
    auto plain = [](const WeaponPlan& p, uint32_t weapon, Arm arm) {
        const PartStep& s = p.part[0];
        return p.ok && p.plain && p.weapon == weapon && p.magazineBone < 0 && p.parts == 1 && s.bone < 0 && s.kind == PartKind::Pull && Near(s.along, {-1, 0, 0}, 1e-5f) &&
               Near(s.travel, 0.3f, 1e-4f) && Near(s.touch, s.shut.t + V3{-0.3f, 0, 0}, 1e-4f) && s.shut.t.y * (arm == Arm::Left ? -1 : 1) >= 0.35f && !s.tap;
    };
    const PartTrack track = Watch(Rifle()), left = Watch(Mirrored(Rifle()));
    {
        plans::Shelf s(w);
        s.Look("");
        Check(!s.Handed(Arm::Right, true).ok && !s.Learning(Arm::Right), "nothing read yet: nothing handed out");
        hold(track, kGun);
        hold(left, 4711);
        d.rig[0] = {};  // its bones are not found
        s.Look("");
        Check(plain(s.Handed(Arm::Right, true), kGun, Arm::Right) && plain(s.Handed(Arm::Left, true), 4711, Arm::Left), "no plan, and even no bones: the plain reload, in either arm");
        Check(Near(s.Handed(Arm::Right, true).part[0].shut.t.y, 0.75f, 1e-3f) && Near(s.Handed(Arm::Left, true).part[0].shut.t.y, -kPlainUp, 1e-3f),
              "... its rack on the gun's highest bone, or where the rifle's is");
        Check(s.Learning(Arm::Right) == kGun && !s.Learning(Arm::Left), "... the one whose bones are known is learned from its next reload");
        Check(!s.Handed(Arm::Right, false).ok, "`slide off`: loaded with its magazine alone, as before");
        s.Learn(track);
        const WeaponPlan p = s.Handed(Arm::Right, true);
        Check(p.ok && !p.plain && p.magazineBone == 2 && p.parts == 1 && p.part[0].bone == 3 && p.part[0].kind == PartKind::Pull && !s.Learning(Arm::Right), "learned: its own part is the rack from then on");
    }
    // Guns that give no plan: each keeps the plain one, whatever was watched, and is not learned from for ever.
    Gun still = Rifle(), turns = Rifle();
    for (Bone& b : still.bones) b.move = nullptr;
    for (Bone& b : turns.bones) b.move = nullptr;
    turns.bones[2].move = Swing(kWell, {1, 0, 0}, 170, 0.1f, 1.3f, 50, 51);  // a drum that turns on and never back
    Gun odd = Rifle();
    odd.bones[3].move = Slide({0, 0.42f, 0}, 0.5f, 0.6f, 50, 51);              // a cover that stays open
    const std::pair<const char*, Gun> guns[] = {{"nothing on it moves (a belt, a drum inside)", still}, {"a drum that turns", turns}, {"a cover that stays open", odd}};
    for (const auto& [name, g] : guns) {
        d.has = false;
        d.file.clear();
        d.log.clear();
        const PartTrack t = Watch(g);
        hold(t, kGun);
        plans::Shelf s(w);
        s.Look("");
        int learns = 0;
        bool ok = true;
        for (int k = 0; k < 6; ++k) {
            learns += s.Learning(Arm::Right) == kGun;
            s.Learn(t);
            s.Look("");
            ok = ok && plain(s.Handed(Arm::Right, true), kGun, Arm::Right) && !s.Free(Arm::Right);
        }
        Check(ok && learns == 3 && !d.has, (std::string("no plan can be made of it: ") + name + ": the plain reload each time, and after three it is let be").c_str());
    }
    {
        // Two magazines, and only a magazine: what was learned is used, the rack is there all the same.
        d.has = false;
        d.file.clear();
        const PartTrack t = Watch(Twin());
        hold(t, kGun);
        plans::Shelf s(w);
        s.Look("");
        s.Learn(t);
        const WeaponPlan p = s.Handed(Arm::Right, true);
        Check(s.Shown(Arm::Right).ok && plain(p, kGun, Arm::Right) && p.closesAt > 0.4f && Near(p.seconds, 1.5f, 1e-3f), "twin magazines and no part to pull: the plain rack, with the moment they are in");
        Check(s.Handed(Arm::Right, false).ok && !s.Handed(Arm::Right, false).parts, "... `slide off`: the learned plan as it is");
    }
    // Every other kind of weapon, and an empty hand: nothing, also when a plan is there for it.
    d.has = false;
    d.file.clear();
    hold(track, kGun);
    plans::Shelf s(w);
    s.Look("");
    s.Learn(track);
    for (Feed f : {Feed::Unknown, Feed::None, Feed::Single, Feed::Heat, Feed::Melee}) {
        d.ammo[1].feed = f;
        s.Look("");
        Check(!s.Handed(Arm::Right, true).ok && !s.Learning(Arm::Right), "a weapon that is not loaded by hand: nothing is handed out");
    }
    d.ammo[1] = {true, Feed::None, 0, 0, 0, 0, false, 0, 0};
    s.Look("");
    Check(!s.Handed(Arm::Right, true).ok, "the arm is empty, shot off or thrown away: nothing");
    hold(track, kGun);
    s.Look("");
    Check(s.Handed(Arm::Right, true).ok && !s.Handed(Arm::Right, true).plain, "... and there again: its own plan");
    hold(track, 99);
    s.Look("");
    Check(plain(s.Handed(Arm::Right, true), 99, Arm::Right), "another gun between two sorties: that one's, at the next look");

    // The plans that come with the mod.
    const plans::BookParse known = plans::ParseBook(plans::kKnown);
    Check(known.errors.empty() && known.cards.size() == 1, "the mod's own plans: every row adds up");
    bool names = false;
    for (const plans::Card& c : known.cards) {
        names = names || !c.model.empty() || !c.magazineName.empty() || !c.slideName.empty();
        for (const std::string& n : c.partName) names = names || !n.empty();
        Check(AsSlide(c.plan, c.arm).parts >= 1, "... with something to pull");
    }
    Check(!names, "... and no name of the game's in it");
    // The rifle's row against a weapon with its skeleton: its mark is made of the names, so one is made up here.
    plans::Card c = known.cards.at(0);
    PartTrack like = track;
    c.mark = plans::MarkOf(like.names, like.parents);
    c.bones = static_cast<int>(like.names.size());
    const std::string text = plans::CardText(c);
    d.has = false;
    d.file.clear();
    d.log.clear();
    hold(like, kGun, 30);
    plans::Shelf m(w, text);
    m.Look("");
    Check(m.Handed(Arm::Right, true).ok && !m.Handed(Arm::Right, true).plain && !m.Learning(Arm::Right) && !d.has, "a weapon the mod knows: its own rack from the first reload on, and nothing is written for it");
    d.ammo[1].magazineSize = 45;
    m.Look("");
    m.Look("");
    Check(plain(m.Handed(Arm::Right, true), kGun, Arm::Right) && m.Learning(Arm::Right) == kGun, "... with another magazine than it was measured with: not that one, it is learned");
    plans::Shelf again(w, text);
    hold(like, kGun, 30);
    d.has = false;
    d.file.clear();
    again.Look("parts learn");
    Check(m.Count() == 0 && plain(again.Handed(Arm::Right, true), kGun, Arm::Right) && again.Learning(Arm::Right) == kGun, "`parts learn` puts the mod's own aside too");
    again.Learn(like);
    Check(again.Count() == 1 && !again.Handed(Arm::Right, true).plain, "... and this PC's own takes its place");
}

void TheWell() {
    // The numbers the picture takes give back the place and the way in, in either hand, however the weapon is held.
    Xf bone = Turned(planning::UnitOr({0.2f, 0.9f, -0.4f}, {}), 77);
    bone.t = {10, 20, 30};
    int good = 0, all = 0;
    for (Arm arm : {Arm::Right, Arm::Left})
        for (V3 into : {V3{0, 1, 0}, V3{0, -1, 0}, V3{1, 0, 0}, V3{0, 0, 1}, V3{0, 0, -1}, V3{0.3f, 0.8f, 0.2f}, V3{-0.5f, -0.6f, 0.4f}}) {
            WeaponPlan p;
            p.well = {1.8f, -0.35f, 0.1f};
            p.into = planning::UnitOr(into, {});
            const Place w = WellPlace(GunOf(bone, arm), WellOfPlan(p, arm));
            ++all;
            good += w.ok && Near(w.pos, rv::body::Apply(bone, p.well), 1e-3f) && Near(w.z, rv::body::ApplyDir(bone, p.into), 1e-3f);
        }
    Check(good == all, "the plan's well in the picture's own numbers: the same place, the same way in");
    const Well w = WellOfPlan(Made(Rifle()).plan, Arm::Right);
    Check(Near(w.forward, 1.8f, 0.01f) && Near(w.up, -0.35f, 0.01f) && Near(w.right, 0, 0.01f) && Near(w.tilt, 0, 1) && Near(w.roll, 0, 1), "... the rifle's: 0.35 down, 1.80 ahead, straight up");
}

}  // namespace

int main() {
    TheKinds();
    MoreGuns();
    TheMagazine();
    LeftOut();
    NoPlan();
    BadReads();
    Held();
    Shots();
    TheRack();
    Geometry();
    TheWell();
    EveryGun();
    TheBook();
    TheShelf();
    std::printf("%d failure(s)\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
