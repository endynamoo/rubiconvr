// How the pieces of a killed enemy move (src/wreck/PieceMotion.h, PieceConfig.h; docs/WRECK.md "The break and the motion"), with the
// made-up mech of wreck_test_mech.h, broken by src/wreck/Break.h. Run:
//   build\bin\wreck_motion_selftest.exe                  the checks
//   build\bin\wreck_motion_selftest.exe --png <folder>   and contact sheets of five deaths, moment by moment
//   build\bin\wreck_motion_selftest.exe --time           and what a frame costs
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "wreck/Break.h"
#include "wreck/PieceMotion.h"
#include "wreck_picture.h"
#include "wreck_test_mech.h"

using namespace rv::wreck;
using namespace rv::wrecktest;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAILED: %s\n", what.c_str());
}
std::string Num(double v) {
    char s[40];
    std::snprintf(s, sizeof(s), "%.4g", v);
    return s;
}

struct Case {
    const char* name;
    Death death;
};
Death Kill(const Mech& m, By by, V3 at, V3 dir, V3 normal = {}, float strength = 1) {
    Death d;
    d.handle = m.body.handle;
    d.by = by;
    d.place = m.body.origin;
    d.radius = 1.5f;
    d.height = 8;
    d.at = m.body.origin + at;
    d.dir = Unit(dir);
    d.normal = Len2(normal) > 0 ? Unit(normal) : V3{};
    d.stab = by == By::Sword && Len2(normal) == 0;
    d.strength = strength;
    return d;
}
enum { kWaistCut, kDiagonal, kUpright, kStabbed, kRifle, kBazooka, kCases };
std::vector<Case> Cases(const Mech& m) {
    return {
        {"waist", Kill(m, By::Sword, {0, 4.55f, 0.4f}, {1, 0, 0}, {0.02f, 1, 0.03f})},
        {"diagonal", Kill(m, By::Sword, {0, 5.3f, 0.6f}, {-0.75f, -0.7f, 0}, {-0.7f, 0.75f, 0.1f})},
        {"upright", Kill(m, By::Sword, {0.1f, 5, 0.6f}, {0, -1, 0}, {1, 0.06f, 0.02f})},
        {"stab", Kill(m, By::Sword, {0.1f, 5.6f, 1.2f}, {0.05f, -0.1f, -1})},
        {"rifle", Kill(m, By::Gun, {0.3f, 5.6f, 1.0f}, {-0.2f, -0.05f, -1}, {}, 0.4f)},
        {"bazooka", Kill(m, By::Gun, {-0.2f, 5.2f, 1.0f}, {0.1f, 0.05f, -1}, {}, 1)},
    };
}

struct Run {
    Broken broken;
    PieceMotion motion;
};
bool Go(const Mech& m, const Prepared& p, const Death& d, const PieceConfig& c, Run* r, GroundFn ground = nullptr, void* user = nullptr) {
    Breaker b;
    return b.Break(p, m.body, d, c, &r->broken) && r->motion.Begin(r->broken, d, m.body.origin, c, ground, user);
}
V3 Middle(const Run& r, size_t i) { return Apply(r.motion.Now()[i], r.broken.pieces[i].middle); }
// The middle of all of a body's pieces.
V3 BodyAt(const Run& r, int body, float* share = nullptr) {
    V3 at;
    float m = 0;
    for (size_t i = 0; i < r.broken.pieces.size(); ++i)
        if (r.broken.pieces[i].body == body) at += Middle(r, i) * r.broken.pieces[i].share, m += r.broken.pieces[i].share;
    if (share) *share = m;
    return at * (1 / std::max(m, 1e-9f));
}

void TestEach(const Mech& m, const Prepared& p) {
    for (const Case& k : Cases(m)) {
        Run r;
        Check(Go(m, p, k.death, {}, &r), std::string(k.name) + ": it begins");
        const size_t n = r.broken.pieces.size();
        Check(r.motion.Now().size() == n, std::string(k.name) + ": a place for each piece");
        for (const Rigid& q : r.motion.Now()) Check(Len(q.move) < 1e-6f && std::fabs(q.turn.w) > 0.999999f, std::string(k.name) + ": it begins as it stood");
        float deepest = 0, widest = 0, fastest = 0, jump = 0;
        std::vector<V3> was(n);
        for (size_t i = 0; i < n; ++i) was[i] = Middle(r, i);
        float asleepAt = -1, first = -1;
        const float dt = 1.0f / 72;
        for (int f = 0; f < 72 * 14; ++f) {
            r.motion.Step(dt);
            const float t = static_cast<float>(f + 1) * dt;
            bool good = true;
            for (size_t i = 0; i < n; ++i) {
                const V3 at = Middle(r, i);
                good = good && Finite(at) && Len(at) < 200;
                const float v = Len(at - was[i]) / dt;
                fastest = std::max(fastest, v);
                jump = std::max(jump, v);
                if (first < 0 && Len(at - r.broken.pieces[i].middle) > 0.02f) first = t;
                was[i] = at;
            }
            if (!good) {
                Check(false, std::string(k.name) + ": a piece is lost at " + Num(t));
                break;
            }
            if (t > 0.5f) deepest = std::max(deepest, r.motion.Deepest());
            widest = std::max(widest, r.motion.Widest());
            if (asleepAt < 0 && r.motion.Asleep()) asleepAt = t;
        }
        float farthest = 0, low = 1e9f;
        for (size_t i = 0; i < n; ++i) {
            const V3 at = Middle(r, i);
            farthest = std::max(farthest, std::sqrt(at.x * at.x + at.z * at.z));
            low = std::min(low, at.y);
        }
        std::printf("%-9s %2zu pieces, %d joints left of %zu; moves from %.2f s, asleep at %.1f s, fastest %.1f m/s, farthest %.1f m, deepest %.3f m, joints gape %.3f m\n",
                    k.name, n, r.motion.Joined(), r.broken.joints.size(), first, asleepAt, fastest, farthest, deepest, widest);
        Check(deepest < 0.12f, std::string(k.name) + ": a point " + Num(deepest) + " m under the ground");
        Check(widest < 0.12f, std::string(k.name) + ": a joint gapes " + Num(widest) + " m");
        Check(asleepAt > 0 && asleepAt < 12, std::string(k.name) + ": all of it lies still at " + Num(asleepAt) + " s");
        Check(fastest < 35, std::string(k.name) + ": nothing shoots away: " + Num(fastest));
        Check(farthest < (k.death.by == By::Gun ? 45.0f : 10.0f), std::string(k.name) + ": the farthest lies " + Num(farthest) + " m off");
        Check(low > -0.05f && r.motion.Deepest() < 0.03f, std::string(k.name) + ": it lies ON the ground: " + Num(r.motion.Deepest()));
        // The highest of what lies there: nothing stands or hangs in the air.
        float high = 0;
        for (size_t i = 0; i < n; ++i) high = std::max(high, Middle(r, i).y);
        Check(high < 3.2f, std::string(k.name) + ": a piece's middle is still " + Num(high) + " m up");
        const std::vector<Rigid> before = r.motion.Now();
        for (int f = 0; f < 30; ++f) r.motion.Step(dt);
        for (size_t i = 0; i < n; ++i) Check(Len(before[i].move - r.motion.Now()[i].move) < 1e-6f, std::string(k.name) + ": asleep and yet it moves");
    }
}

// The picture the sword's kill is for: a beat, then the top slides off the way the blade went; the legs stand, then buckle.
void TestSword(const Mech& m, const Prepared& p) {
    const PieceConfig c;
    Run r;
    Go(m, p, Cases(m)[kWaistCut].death, c, &r);
    const int top = r.broken.pieces[0].middle.y > 4.5f ? r.broken.pieces[0].body : r.broken.pieces[1].body;
    int legs = -1;
    for (const Piece& q : r.broken.pieces)
        if (q.middle.y < 3.5f && q.share > 0.05f && q.body != top) legs = q.body;
    Check(legs >= 0, "waist: legs of their own");
    const V3 top0 = BodyAt(r, top), legs0 = BodyAt(r, legs);
    auto run = [&](float to) {
        while (r.motion.Age() < static_cast<double>(to) - 1e-6) r.motion.Step(0.3f / 72);  // in slow motion
    };
    run(c.beat - 0.005f);
    Check(Len(BodyAt(r, top) - top0) < 1e-4f, "waist: a beat in which nothing moves");
    run(0.4f);
    const V3 a = BodyAt(r, top) - top0;
    Check(a.x > 0.35f && a.x < 1.5f && a.y > -0.35f, "waist: 0.4 s on the top has slid " + Num(a.x) + " m the way of the blade, and sunk " + Num(-a.y));
    Check(Len(BodyAt(r, legs) - legs0) < 0.02f, "waist: the legs still stand");
    run(2.2f);
    const V3 b = BodyAt(r, top) - top0;
    Check(b.y < -2.0f && b.x > 1.2f, "waist: 2.2 s on it lies beside them: " + Num(b.x) + ", " + Num(b.y));
    run(5);
    Check(BodyAt(r, legs).y < legs0.y * 0.75f, "waist: the legs have buckled: " + Num(BodyAt(r, legs).y) + " of " + Num(legs0.y));

    // Cut at some other heights and ways: the legs never go on squatting on their two flat feet.
    float least = 180;
    for (int k = 0; k < 8; ++k) {
        Run q;
        const float way = 0.785f * static_cast<float>(k);
        Go(m, p, Kill(m, By::Sword, {0, 4.35f + 0.05f * static_cast<float>(k), 0.4f}, {std::cos(way), 0, std::sin(way)}, {0.02f, 1, 0.03f}), c, &q);
        for (int f = 0; f < 72 * 6; ++f) q.motion.Step(1.0f / 72);
        float tilt = 0;
        for (size_t i = 0; i < q.broken.pieces.size(); ++i)
            if (q.broken.pieces[i].middle.y < 1.7f) tilt = std::max(tilt, std::acos(std::clamp(Rotate(q.motion.Now()[i].turn, {0, 1, 0}).y, -1.0f, 1.0f)) * 57.3f);
        least = std::min(least, tilt);
    }
    Check(least > 30, "waist: the legs lie, however they were cut: a shin leans by " + Num(least) + " at least");
    std::printf("legs: a shin leans by %.0f degrees at least\n", least);

    // Without the faces to rest on the top would fall through the legs.
    Go(m, p, Cases(m)[kDiagonal].death, c, &r);
    const int upper = r.broken.pieces[0].middle.y > r.broken.pieces[1].middle.y ? r.broken.pieces[0].body : r.broken.pieces[1].body;
    V3 n = Cases(m)[kDiagonal].death.normal;
    const V3 u0 = BodyAt(r, upper);
    run(0.45f);
    const V3 d = BodyAt(r, upper) - u0;
    Check(Dot(d, n) > -0.06f && Len(d) > 0.4f && d.y < -0.1f, "diagonal: it slides along the cut, " + Num(Len(d)) + " m, " + Num(Dot(d, n)) + " through it");

    // Upright: both halves lean away from each other.
    Go(m, p, Cases(m)[kUpright].death, c, &r);
    float left = 0, right = 0;
    run(0.8f);
    for (size_t i = 0; i < r.broken.pieces.size(); ++i) {
        const Piece& q = r.broken.pieces[i];
        if (q.middle.y < 5) continue;
        const float x = Middle(r, i).x - q.middle.x;
        if (q.middle.x > 0.4f) right = std::max(right, x);
        if (q.middle.x < -0.4f) left = std::min(left, x);
    }
    Check(right > 0.3f && left < -0.3f, "upright: the halves peel apart: " + Num(left) + " and " + Num(right));
}

// A stabbed one does not end on its knees.
void TestStab(const Mech& m, const Prepared& p) {
    Run r;
    Go(m, p, Cases(m)[kStabbed].death, {}, &r);
    for (int f = 0; f < 72 * 7; ++f) r.motion.Step(1.0f / 72);
    size_t torso = 0;
    for (size_t i = 0; i < r.broken.pieces.size(); ++i)
        if (r.broken.pieces[i].middle.y > 5 && r.broken.pieces[i].share > r.broken.pieces[torso].share * (r.broken.pieces[torso].middle.y > 5 ? 1.0f : 0.0f)) torso = i;
    const float tilt = std::acos(std::clamp(Rotate(r.motion.Now()[torso].turn, {0, 1, 0}).y, -1.0f, 1.0f)) * 57.3f;
    Check(tilt > 45 && Middle(r, torso).y < 2.2f, "stab: its trunk lies: leaning " + Num(tilt) + ", " + Num(Middle(r, torso).y) + " m up");
}

// A weak shot, when the words ask for it: whole, and then it folds. And a stab that bursts is a burst.
void TestFold(const Mech& m, const Prepared& p) {
    PieceConfig c;
    c.fold = 0.5f;
    Run r;
    Go(m, p, Cases(m)[kRifle].death, c, &r);
    const float up = Middle(r, 0).y;
    Check(r.broken.fall == Fall::Fold && r.broken.caps.empty() && r.broken.pieces.back().body == 0, "`fold`: a weak shot leaves it whole");
    for (int f = 0; f < 72 * 5; ++f) r.motion.Step(1.0f / 72);
    Check(r.motion.Joined() > 5 && Middle(r, 0).y < 0.55f * up && Len(Middle(r, 0) - r.broken.pieces[0].middle) < 8, "and it falls where it stood: " + Num(Middle(r, 0).y) + " of " + Num(up));
    c.stab = StabDoes::Burst;
    Go(m, p, Cases(m)[kStabbed].death, c, &r);
    for (int f = 0; f < 72; ++f) r.motion.Step(1.0f / 72);
    float mean = 0;
    for (size_t i = 0; i < r.broken.pieces.size(); ++i) mean += Len(Middle(r, i) - r.broken.pieces[i].middle) / static_cast<float>(r.broken.pieces.size());
    Check(r.broken.fall == Fall::Burst && mean > 4, "`stab burst`: the pieces fly: " + Num(mean));
}

void TestGun(const Mech& m, const Prepared& p) {
    Run r;
    const Case k = Cases(m)[kBazooka];
    Go(m, p, k.death, {}, &r);
    const size_t n = r.broken.pieces.size();
    std::vector<float> landed(n, -1);
    for (int f = 0; f < 72 * 12; ++f) {
        r.motion.Step(1.0f / 72);
        for (size_t i = 0; i < n; ++i) {
            float low = 1e9f;
            for (V3 h : r.broken.pieces[i].hull) low = std::min(low, Apply(r.motion.Now()[i], h).y);
            if (landed[i] < 0 && low < 0.03f && f > 10) landed[i] = static_cast<float>(f + 1) / 72;
        }
    }
    int in30 = 0, late = 0;
    float along = 0, torso = 0, mean = 0, longest = 0;
    for (size_t i = 0; i < n; ++i) {
        const V3 go = Middle(r, i) - r.broken.pieces[i].middle;
        const float off = std::sqrt(go.x * go.x + go.z * go.z);
        in30 += off < 30;
        along += Dot(go, k.death.dir) / static_cast<float>(n);
        mean += off / static_cast<float>(n);
        if (!i) torso = off;
        late += landed[i] > 4.2f;
        longest = std::max(longest, landed[i]);
    }
    std::printf("bazooka: the pieces lie %.1f m off on average, the torso %.1f; %d of %zu within 30 m; the last lands after %.1f s\n", mean, torso, in30, n, longest);
    Check(in30 * 10 >= static_cast<int>(n) * 9, "most land within 30 m: " + Num(in30));
    Check(late == 0 && longest > 1.5f, "in 2 to 4 s: the last after " + Num(longest));
    Check(along > 2 && mean > 5, "away from the shot: " + Num(along) + " of " + Num(mean));
    Check(torso < 0.75f * mean, "the torso goes less far: " + Num(torso));
}

// The same death falls the same way, at 30 frames a second and at 144.
void TestFrames(const Mech& m, const Prepared& p) {
    for (const Case& k : Cases(m)) {
        std::vector<std::vector<V3>> end;
        for (const float fps : {30.0f, 72.0f, 144.0f, 72.0f}) {
            Run r;
            Go(m, p, k.death, {}, &r);
            for (int f = 0; f < static_cast<int>(3 * fps); ++f) r.motion.Step(1 / fps);
            std::vector<V3> at;
            for (size_t i = 0; i < r.broken.pieces.size(); ++i) at.push_back(Middle(r, i));
            end.push_back(at);
        }
        float worst = 0;
        for (size_t f = 1; f < end.size(); ++f)
            for (size_t i = 0; i < end[0].size(); ++i) worst = std::max(worst, Len(end[f][i] - end[0][i]));
        Check(worst < 0.1f, std::string(k.name) + ": at another frame rate a piece lies " + Num(worst) + " m elsewhere");  // one step of a fast one
        Check(std::memcmp(end[1].data(), end[3].data(), end[1].size() * sizeof(V3)) == 0, std::string(k.name) + ": the same twice, to the bit");
    }
}

// Two boxes by hand, a small one dropped on a large one: it comes to rest up there and sleeps, though it never saw the ground.
void TestOnTop() {
    Broken b;
    b.fall = Fall::Burst;
    auto box = [&](V3 at, V3 h, float share) {
        Piece p;
        p.middle = at;
        p.half = h;
        p.share = share;
        p.body = static_cast<int>(b.pieces.size());
        for (int k = 0; k < 8; ++k) p.hull.push_back(at + V3{k & 1 ? h.x : -h.x, k & 2 ? h.y : -h.y, k & 4 ? h.z : -h.z});
        b.pieces.push_back(p);
    };
    box({0, 0.51f, 0}, {2, 0.5f, 2}, 0.95f);
    box({0, 2.5f, 0}, {0.4f, 0.4f, 0.4f}, 0.05f);
    PieceConfig c;
    c.burst = 0;
    PieceMotion m;
    Check(m.Begin(b, Death{}, {}, c), "two boxes");
    int asleep = -1;
    for (int f = 0; f < 72 * 6 && asleep < 0; ++f) {
        m.Step(1.0f / 72);
        if (m.Asleep()) asleep = f;
    }
    const float y = b.pieces[1].middle.y + m.Now()[1].move.y;
    Check(asleep > 0 && asleep < 72 * 4 && y > 1.2f && y < 1.6f, "a small box lies still on a large one: " + Num(y) + " m up, after " + Num(asleep / 72.0) + " s");
}

// Ground that is not flat, that is not known, an enemy killed in the air and one on its way.
void TestGround(const Mech& m, const Prepared& p) {
    // A slope of 14 degrees; `user`: with a step in it.
    static const GroundFn slope = [](void* user, V3 at, float* h, V3* n) {
        *h = -0.25f * at.x - (user && at.z < -6 ? 1.5f : 0.0f);
        *n = Unit(V3{0.25f, 1, 0});
        return true;
    };
    int step = 1;
    for (const int go : {0, 1, 2, 3}) {
        const int i = go & 1 ? kBazooka : kWaistCut;
        void* user = go > 1 ? &step : nullptr;
        Run r;
        Go(m, p, Cases(m)[static_cast<size_t>(i)].death, {}, &r, slope, user);
        for (int f = 0; f < 72 * 12; ++f) r.motion.Step(1.0f / 72);
        float under = 0;
        for (size_t q = 0; q < r.broken.pieces.size(); ++q)
            for (V3 h : r.broken.pieces[q].hull) {
                const V3 at = Apply(r.motion.Now()[q], h);
                float y = 0;
                V3 up;
                slope(user, at, &y, &up);
                under = std::max(under, y - at.y);
            }
        // Under a piece the ground is taken to be a plane: a step's edge is seen only as the piece's middle passes it.
        Check(under < (user ? 1.6f : 0.06f) && r.motion.Deepest() < 0.05f && r.motion.Asleep(), user ? "on a slope with a step: " + Num(under) : "on a slope: " + Num(under));
    }
    static const GroundFn unknown = [](void*, V3, float* h, V3* n) {
        *h = NAN;
        *n = {NAN, 0, 0};
        return false;
    };
    Run r, flat;
    Go(m, p, Cases(m)[kWaistCut].death, {}, &r, unknown);
    Go(m, p, Cases(m)[kWaistCut].death, {}, &flat);
    for (int f = 0; f < 200; ++f) r.motion.Step(1.0f / 72), flat.motion.Step(1.0f / 72);
    Check(Len(Middle(r, 0) - Middle(flat, 0)) < 1e-6f, "ground that is not known: the enemy's own feet");

    // In the air, 30 m up: nothing stands there, all of it falls, the legs too.
    static const GroundFn deep = [](void*, V3, float* h, V3* n) {
        *h = -30;
        *n = {0, 1, 0};
        return true;
    };
    Go(m, p, Cases(m)[kWaistCut].death, {}, &r, deep);
    for (int f = 0; f < 72; ++f) r.motion.Step(1.0f / 72);
    float slowest = -1e9f;
    for (size_t i = 0; i < r.broken.pieces.size(); ++i) slowest = std::max(slowest, Middle(r, i).y - r.broken.pieces[i].middle.y);
    Check(slowest < -2.0f, "killed in the air, all of it falls: the slowest by " + Num(slowest));
    for (int f = 0; f < 72 * 9; ++f) r.motion.Step(1.0f / 72);
    Check(r.motion.Deepest() < 0.05f && Middle(r, 0).y < -25, "and lands 30 m below");

    // In the air over ground nobody knows: it falls, and does not land on a floor at its feet.
    Death up = Cases(m)[kBazooka].death;
    up.flying = true;
    Go(m, p, up, {}, &r);
    for (int f = 0; f < 72 * 4; ++f) r.motion.Step(1.0f / 72);
    float highest = -1e9f;
    for (size_t i = 0; i < r.broken.pieces.size(); ++i) highest = std::max(highest, Middle(r, i).y);
    Check(highest < -10, "flying, the ground not known: all of it falls on: " + Num(highest));

    // Boosting at 80 m/s: its pieces go on with it.
    Death fast = Cases(m)[kWaistCut].death;
    fast.speed = {0, 0, 80};
    Go(m, p, fast, {}, &r);
    r.motion.Step(0.05f);
    Check(Middle(r, 0).z - r.broken.pieces[0].middle.z > 2, "the beat does not stop it in its flight: " + Num(Middle(r, 0).z));
    for (int f = 0; f < 36; ++f) r.motion.Step(1.0f / 72);
    Check(Middle(r, 0).z > 15, "killed at 80 m/s it goes on: " + Num(Middle(r, 0).z));
    for (int f = 0; f < 72 * 12; ++f) r.motion.Step(1.0f / 72);
    Check(r.motion.Asleep() && r.motion.Deepest() < 0.05f && Middle(r, 0).z < 200, "and comes to rest: " + Num(Middle(r, 0).z));
}

void TestEdges(const Mech& m, const Prepared& p) {
    PieceMotion none;
    Check(!none.Begin(Broken{}, Death{}, {}, {}) && none.Now().empty(), "nothing broken, nothing moves");
    none.Step(0.01f);
    Run r;
    PieceConfig c;
    c.life = 3;
    c.sink = 1;
    Go(m, p, Cases(m)[kRifle].death, c, &r);
    r.motion.Step(NAN);
    r.motion.Step(-1);
    r.motion.Step(0);
    Check(r.motion.Age() == 0, "steps that are none");
    r.motion.Step(5);
    Check(r.motion.Age() < 0.11, "a hitch is cut short");
    for (int f = 0; f < 72 * 3; ++f) r.motion.Step(1.0f / 72);
    Check(!r.motion.Over(), "it lies for a while");
    for (int f = 0; f < 80; ++f) r.motion.Step(1.0f / 72);
    Check(r.motion.Over() && Middle(r, 0).y < 0, "then it is gone into the ground");
    // A death that makes no sense still moves like one.
    Death bad = Cases(m)[kRifle].death;
    bad.dir = {NAN, 0, 0};
    bad.speed = {INFINITY, 0, 0};
    bad.strength = NAN;
    bad.place = {NAN, NAN, NAN};
    Go(m, p, bad, {}, &r);
    for (int f = 0; f < 200; ++f) r.motion.Step(1.0f / 72);
    for (size_t i = 0; i < r.broken.pieces.size(); ++i) Check(Finite(Middle(r, i)), "a death with numbers that are none");
}

void TestWords() {
    const PieceParse none = ParsePieces("");
    Check(none.errors.empty() && none.config.burst == PieceConfig{}.burst, "no words: the defaults");
    const PieceParse p = ParsePieces("\xEF\xBB\xBFsparks on\nBeat 0.2  # a longer one\r\nstab tear\nslip=3\nburst 900\nlife\nstab maybe\nplates 5 6\nlimbs 8,\n");
    Check(p.config.beat == 0.2f && p.config.slip == 3 && p.config.stab == StabDoes::Tear && p.config.limbs == 8, "words are read");
    Check(p.config.burst == PieceConfig{}.burst && p.config.life == PieceConfig{}.life && p.config.plates == PieceConfig{}.plates, "wrong ones change nothing");
    Check(p.errors.find("line 5") != std::string::npos && p.errors.find("line 6") != std::string::npos && p.errors.find("line 7") != std::string::npos &&
              p.errors.find("line 8") != std::string::npos && p.errors.find("line 1:") == std::string::npos,
          "and are named, but for the other parts' words: " + p.errors);
    for (const PieceWord& w : kPieceWords) {
        const float d = PieceConfig{}.*w.to;
        Check(d >= w.lo && d <= w.hi, std::string("the default of ") + w.word + " is in its bounds");
        Check(ParsePieces(std::string(w.word) + " " + Num((w.lo + w.hi) / 2)).errors.empty(), std::string("a number for ") + w.word);
    }
    Check(p.notes.find("breaks in two") != std::string::npos, "said in the log: " + p.notes);
}

void Pictures(const std::string& folder, const char* only) {
    const Mech m = MakeMech(1);
    Prepared p;
    Prepare(m.body, &p);
    const float moments[] = {0, 0.15f, 0.3f, 0.45f, 0.7f, 1.0f, 1.4f, 1.9f, 2.5f, 4.0f};
    for (const Case& k : Cases(m)) {
        if (only && std::strcmp(only, k.name)) continue;
        Run r;
        Go(m, p, k.death, {}, &r);
        std::vector<Picture> sheet;
        const bool gun = k.death.by == By::Gun;
        for (const float t : moments) {
            while (r.motion.Age() < static_cast<double>(t) - 1e-6) r.motion.Step(1.0f / 144);
            Picture q(480, 400);
            q.Begin(gun ? View{{17, 6, 15}, {-1, 2.8f, -4}, 50} : View{{8.5f, 4.2f, 13}, {0.4f, 3.1f, 0}, 42});
            PaintBroken(&q, m.body, m.look, r.broken, r.motion.Now(), 1 - std::min(1.0f, t / 3), false);
            sheet.push_back(std::move(q));
        }
        const std::string path = folder + "/death_" + k.name + ".png";
        std::printf("%s %s\n", SaveSheet(path, sheet, 5) ? "wrote" : "could NOT write", path.c_str());
    }
}

void Times(const Mech& m, const Prepared& p) {
    using Clock = std::chrono::steady_clock;
    for (const Case& k : Cases(m)) {
        Run r;
        Go(m, p, k.death, {}, &r);
        double all = 0, worst = 0;
        std::vector<double> each;
        for (int f = 0; f < 72 * 5; ++f) {
            const auto a = Clock::now();
            r.motion.Step(1.0f / 72);
            const double us = std::chrono::duration<double, std::micro>(Clock::now() - a).count();
            all += us;
            each.push_back(us);
        }
        std::sort(each.begin(), each.end());
        worst = each[each.size() * 99 / 100];
        std::printf("%-9s %zu pieces: %.1f us a frame over 5 s, 99 of 100 under %.1f us\n", k.name, r.broken.pieces.size(), all / static_cast<double>(each.size()), worst);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder;
    const char* only = nullptr;
    bool time = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--png") && i + 1 < argc) folder = argv[++i];
        else if (!std::strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
        else if (!std::strcmp(argv[i], "--time")) time = true;
    }
    const Mech m = MakeMech(0.6f);
    Prepared p;
    Check(Prepare(m.body, &p), "the mech is prepared");
    TestWords();
    TestEach(m, p);
    TestSword(m, p);
    TestStab(m, p);
    TestFold(m, p);
    TestGun(m, p);
    TestFrames(m, p);
    TestOnTop();
    TestGround(m, p);
    TestEdges(m, p);
    if (time) Times(m, p);
    if (!folder.empty()) Pictures(folder, only);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
