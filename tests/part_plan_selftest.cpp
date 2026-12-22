// A weapon's plan, built from one watched reload (src/reload/PartPlan.h, docs/RELOAD-PARTS.md): made-up guns of every kind
// whose parts move as the game would move them, clean and with noise and lost samples, every number of the plan checked;
// and the tracks no plan may come of. The book of learned plans (PartPlanStore.h): written, read back, corrected by hand,
// thrown away. No number here is the game's but the rifle's times, seen in run68's picture. Run:
//   build\bin\part_plan_selftest.exe
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "bridge_fake.h"
#include "reload/PartPlan.h"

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
    bool counts = true, rest = true;
};

PartTrack Watch(const Gun& g, const How& how = {}) {
    PartTrack t;
    t.model = g.arm == Arm::Left ? "WP_L_1" : "WP_R_1";
    t.arm = g.arm;
    t.weapon = kGun;
    t.seconds = g.seconds;
    std::vector<Xf> home;
    for (const Bone& b : g.bones) {
        t.names.push_back(b.name);
        t.parents.push_back(static_cast<int16_t>(b.parent));
        home.push_back(At(b.place));
    }
    if (how.rest) t.rest = home;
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
        if (how.heldFor > 0 && s > stands) count = s < stands + how.heldFor ? stands : g.seconds + 1;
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
    Refuse("a cover that stays open", Watch(open), "in another shape than it began: bone 3 Cover");
    How restless;
    restless.rest = false;
    Refuse("a slide open from the start, and no rest pose to say so", Watch(Handgun(), restless), "in another shape than it began: bone 3 Slide");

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
    t.rest[2].t.y -= 9;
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
    const PlanMade count = Made(Rifle(), how);
    std::printf("      %s\n", count.why.c_str());
    Check(!count.plan.ok && count.wantsFree && count.clock == PlanMade::Clock::Count, "held, and the animation waits for the count: no plan, it asks for a free reload");
    Check(Made(Rifle()).clock == PlanMade::Clock::Unknown, "a free reload does not tell the clocks apart");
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
    // As the hands read a Turn: `shut` is `open` turned by +turnDeg about `axis`.
    const PartStep s = MakePlan(Watch(BreakOpen()), kGun, Feed::Single, 1).plan.part[0];
    const Xf again = Swung(s.open, kBreech, s.axis, s.turnDeg);
    Check(Near(again.t, s.shut.t, 0.01f) && Near(again.r0, s.shut.r0, 0.01f), "from open to shut it turns by +turnDeg about the axis");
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
    Geometry();
    std::printf("%d failure(s)\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
