// The sword's sparks (docs/SPARKS.md): how one flies, what a hit, a stab and a touch throw, where the blade is in the scene, what
// happens when, the words, and the picture on the software device.
//   sparks_selftest                  everything
//   sparks_selftest --png <folder>   and pictures: a hit, a kill, a stab, a touch, over grey, over black and before an armoured core
//   sparks_selftest --gpu            only its cost on the PC's own card
#include <memory>
#include <random>

#include "blade/BladeFeel.h"
#include "blade/BladeSweep.h"
#include "draw_rig.h"
#include "slash/SlashPass.h"
#include "sparks/SparkPass.h"

using namespace rv::sparks;
namespace blade = rv::blade;
namespace slash = rv::slash;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
double Degrees(V3 a, V3 b) { return std::acos(std::clamp(static_cast<double>(Dot(a, b) / (Len(a) * Len(b))), -1.0, 1.0)) * 57.29578; }
blade::P3 P(V3 v) { return {v.x, v.y, v.z}; }
V3 V(blade::P3 p) { return {p.x, p.y, p.z}; }

// ---- How one flies -----------------------------------------------------------------------------------------------------------------

// The same by small steps: the air's drag, the fall, one jump off the ground, the slide on it.
V3 ByHand(const Spark& s, float age) {
    double p[3] = {s.at[0], s.at[1], s.at[2]}, v[3] = {s.way[0], s.way[1], s.way[2]};
    const double dt = 1e-4;
    bool jumped = false;
    for (double t = 0; t < age; t += dt) {
        const double h = std::min(dt, age - t);
        for (int k = 0; k < 3; ++k) {
            const double a = -static_cast<double>(s.drag) * v[k] - (k == 1 ? 9.81 : 0.0);
            p[k] += v[k] * h + 0.5 * a * h * h;
            v[k] += a * h;
        }
        if (s.lands < kNever && p[1] <= s.floor && v[1] < 0) {
            if (!jumped) {
                v[0] *= 0.55;
                v[2] *= 0.55;
                v[1] *= -0.36;
                jumped = true;
            } else {
                p[1] = s.floor;
            }
        }
    }
    return {static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])};
}

std::vector<Spark> All(const Burst& b, const Amounts& a = {}, float clock = 0) {
    std::vector<Spark> s(kMost);
    Row row{s.data(), kMost};
    Throw(b, a, clock, &row);
    s.resize(static_cast<size_t>(row.count));
    return s;
}

void Flight() {
    Burst b;
    b.at = {100, 12, -40};
    b.killed = true;
    b.seed = 7;
    double worst = 0, worstLanded = 0;
    int landed = 0, looked = 0;
    for (Spark s : All(b)) {
        if (s.kind == static_cast<float>(Kind::Ember)) continue;  // they drift besides
        if (++looked % 12) continue;
        const float age = 0.8f * s.life;
        worst = std::max(worst, static_cast<double>(Len(PlaceOf(s, age) - ByHand(s, age))));
        Land(&s, 10.5f, 0.02f);
        if (s.lands < kNever) {
            ++landed;
            worstLanded = std::max(worstLanded, static_cast<double>(Len(PlaceOf(s, s.life) - ByHand(s, s.life))));
        }
    }
    std::printf("      %d followed by small steps: at most %.3f m off; %d that jump off the ground: %.3f m\n", looked / 12, worst, landed, worstLanded);
    Check(looked > 240 && worst < 0.01 && landed > 5 && worstLanded < 0.12, "a spark is where drag and the world's own fall take it, also after it has jumped");
    Spark up;
    Put(up.at, {0, 5, 0});
    Put(up.way, {0, 3, 0});
    up.drag = 0.2f;
    up.life = 5;
    Spark early = up, under = up, high = up;
    Land(&early, 0, 0);
    Land(&under, 6, 0);
    Land(&high, -400, 0);
    Check(early.lands > 1.2f && early.lands < 1.6f && std::fabs(PlaceOf(early, early.lands).y) < 0.05f && under.lands == kNever && high.lands == kNever, "the ground: met after 1.4 s; one that is under it, or never gets there, goes on");
    bool above = true, still = true;
    for (float t = 0; t < 5; t += 0.01f) {
        above = above && PlaceOf(early, t).y >= -0.01f;
        still = still && Len(PlaceOf(early, t + 0.01f) - PlaceOf(early, t)) < 0.2f;
    }
    Check(above && still, "it never goes through the ground, and never leaps");
    // The seconds it takes, seen by a person an eighth as tall: that is what looks big.
    Spark drop;
    Put(drop.at, {0, 10, 0});
    drop.drag = 0.15f;
    drop.life = 5;
    Land(&drop, 0, 0);
    std::printf("      a drop of metal takes %.2f s from the head to the feet of an AC\n", static_cast<double>(drop.lands));
    Check(drop.lands > 1.35f && drop.lands < 1.6f, "a drop falls the 10 m of an AC as slowly as a real one");
}

void Thrown() {
    Burst b;
    b.at = {10, 8, 20};
    b.line = {0.8f, -0.6f, 0};
    b.out = {0, 0, -1};
    b.seed = 5;
    b.power = 0.2f;
    const size_t weak = All(b).size();
    b.power = 1;
    const std::vector<Spark> cut = All(b), again = All(b);
    b.killed = true;
    const std::vector<Spark> kill = All(b);
    b.killed = false;
    std::printf("      a graze %zu, a full hit %zu, a kill %zu sparks\n", weak, cut.size(), kill.size());
    Check(weak >= 60 && cut.size() > weak + 60 && kill.size() > 2 * cut.size() && kill.size() < kMost / 3, "more with the hit's share, most at a kill, and room for three kills at once");
    Check(cut.size() == again.size() && !std::memcmp(cut.data(), again.data(), cut.size() * sizeof(Spark)), "the same burst is the same sparks");
    V3 mean;
    int forward = 0, back = 0, toward = 0, drops = 0, embers = 0, forks = 0;
    float fastest = 0, longest = 0;
    for (const Spark& s : cut) {
        const V3 w = Of(s.way), d = w * (1 / std::max(Len(w), 1e-3f));
        mean = mean + d;
        forward += Dot(d, b.line) > 0.5f;
        back += Dot(d, b.line) < -0.3f;
        toward += Dot(d, b.out) > 0;
        drops += s.kind == static_cast<float>(Kind::Drop);
        embers += s.kind == static_cast<float>(Kind::Ember);
        forks += s.born > 0.10f;
        fastest = std::max(fastest, Len(w));
        longest = std::max(longest, s.life);
    }
    const int n = static_cast<int>(cut.size());
    std::printf("      of %d: %d along the cut, %d kicked back, %d toward the pilot, all together %.0f degrees off the cut; %d drops, %d embers, %d out of one that burst; up to %.0f m/s and %.1f s\n", n, forward, back, toward,
                Degrees(mean, b.line), drops, embers, forks, static_cast<double>(fastest), static_cast<double>(longest));
    Check(forward > n / 3 && back > n / 20 && forward > 2 * back && toward > n * 6 / 10 && Degrees(mean, b.line) < 45, "most fly the way the blade went, some are kicked back, and more come out than go in");
    Check(drops > 3 && drops < n / 8 && embers > n / 10 && forks > 5 && fastest < 95 && longest < 4, "a few heavy drops, some embers, some that fork");
    bool none = true;
    for (const Spark& s : All(b, {1, false})) none = none && s.kind != static_cast<float>(Kind::Ember);
    Check(none && All(b, {0, true}).empty() && All(b, {2, true}).size() > cut.size() * 17 / 10, "`embers off`: none; `amount 0`: nothing; `amount 2`: twice as many");
    Burst bad = b;
    bad.at.x = std::nanf("");
    Check(All(bad).empty(), "a place that is no number throws nothing");

    // A stab: back out along the blade, around it.
    Burst s = b;
    s.stab = true;
    s.line = {0, -0.2f, 0.98f};
    s.out = s.line * -1.0f;
    int hollow = 0, cone = 0, all = 0;
    for (const Spark& k : All(s)) {
        if (k.born > 0.11f) continue;  // out of one that burst
        const double a = Degrees(Of(k.way), s.out);
        ++all;
        hollow += a < 11;
        cone += a < 40;
    }
    std::printf("      a stab: %d of %d within 40 degrees of the way back along the blade, %d right along it\n", cone, all, hollow);
    Check(hollow == 0 && cone > all * 6 / 10 && all > 100, "a stab sprays back along the blade in a hollow cone: the blade stays seen, and few fly at the eyes");
}

void Scrapes() {
    Scrape c;
    c.from = c.to = {0, 5, 10};
    c.seconds = 1.0f / 72;
    c.out = {0, 0, -1};
    Scrape fast = c;
    fast.to = {1.0f, 5, 10};
    fast.way = {72, 0, 0};
    Scrape boost = fast;
    boost.to = {12, 5, 10};
    std::printf("      a frame: at rest %.2f, a metre %.1f, 12 metres %.1f\n", static_cast<double>(HowMany(c, {})), static_cast<double>(HowMany(fast, {})), static_cast<double>(HowMany(boost, {})));
    Check(HowMany(c, {}) * 72 > 80 && HowMany(c, {}) * 72 < 140 && HowMany(fast, {}) > 12 && HowMany(boost, {}) <= 30, "a trickle at rest, more for each metre, and never a flood");
    std::vector<Spark> s(200);
    Row row{s.data(), 200};
    Throw(fast, 100, {}, &row);
    int along = 0, off = 0, between = 0, all = 0;
    float first = 9, last = -9;
    for (int i = 0; i < row.count; ++i) {
        if (s[static_cast<size_t>(i)].born > fast.seconds) continue;  // out of one that burst
        ++all;
        const V3 w = Of(s[static_cast<size_t>(i)].way), at = Of(s[static_cast<size_t>(i)].at);
        along += w.x > 0.3f * Len(w);
        off += Dot(w, fast.out) > -0.15f * Len(w);
        between += at.x > -0.01f && at.x < 1.01f;
        first = std::min(first, at.x);
        last = std::max(last, at.x);
    }
    Check(all == 100 && along > 85 && off > 85 && between == 100 && last - first > 0.9f, "they fly the way the blade scrapes, off the surface, from all of its way since the last frame");

    // The stream, look by look.
    Stream stream;
    Stream::Touch t;
    t.enemy = true;
    t.on = true;
    t.at = {0, 5, 10};
    t.out = {0, 0, -1};
    Scrape what;
    int n = 0, total = 0;
    t.real = 1;
    t.clock = 1;
    stream.Step(t, {}, &what, &n);
    const int fresh = n;
    for (int i = 1; i <= 72; ++i) {
        t.real = 1 + i / 72.0;
        t.clock = static_cast<float>(t.real);
        stream.Step(t, {}, &what, &n);
        total += n;
    }
    Check(fresh >= 18 && fresh <= 25 && total >= 138 && total <= 148 && stream.Touches() == 1, "a touch: some at once, then its trickle, whatever the frames are");
    t.real -= 0.02;
    t.at.x = 3;
    Check(!stream.Step(t, {}, &what, &n) && n == 0, "an older answer that comes late is nothing");
    t.at.x = 0;
    t.real = 2.05;
    t.on = false;
    stream.Step(t, {}, &what, &n);
    t.real = 2.07;
    t.on = true;
    t.at.x = 0.5f;
    stream.Step(t, {}, &what, &n);
    Check(stream.Touches() == 1 && std::fabs(what.from.x) < 1e-3f, "one frame without it: the same touch goes on, and nothing is missing between");
    t.real = 2.5;
    stream.Step(t, {}, &what, &n);
    t.real = 2.52;
    t.at.x = 40;
    stream.Step(t, {}, &what, &n);
    Check(stream.Touches() == 3 && what.from.x == what.to.x, "after a while, or 14 m further: a new one, and no line of sparks between the two");
}

void Gate() {
    FlashGate g;
    std::vector<double> at;
    for (double t = 10; t < 20; t += 0.05)
        if (g.Allow(t)) at.push_back(t);
    size_t most = 0;
    for (size_t i = 0; i < at.size(); ++i) {
        size_t n = 0;
        for (double t : at) n += t >= at[i] && t <= at[i] + 1.0;
        most = std::max(most, n);
    }
    std::printf("      a hit every 0.05 s: %zu flashes in 10 s, at most %zu in any second\n", at.size(), most);
    Check(most <= 3 && at.size() >= 20, "never more than three flashes in any second");
}

// ---- Where the blade is in what is seen ------------------------------------------------------------------------------------------------

rig::Eye EyeOf(V3 at, V3 f, float shift, float p00 = 0.95f, float p11 = 1.0f) {
    f = f * (1 / Len(f));
    V3 r = Cross(V3{0, 1, 0}, f);
    r = r * (1 / Len(r));
    const V3 u = Cross(f, r);
    const float m[16] = {r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, at.x, at.y, at.z, 1};
    return rv::reload::MakeEye(m, shift, p00, p11);
}

struct Box {
    V3 lo, hi, colour;
};
// Boxes before a floor and a wall: the nearest thing along a ray whose forward part is 1, so `t` is its distance as the depth has it.
struct World {
    std::vector<Box> boxes;
    float floorY = 0, wallZ = 60;
    V3 sun = UnitOr({-0.4f, 0.8f, -0.45f}, {0, 1, 0});
    float bright = 1;
    bool Hit(V3 from, V3 ray, float* t, V3* n, V3* colour) const {
        *t = 1e9f;
        if (ray.y < -1e-5f) {
            *t = (floorY - from.y) / ray.y;
            *n = {0, 1, 0};
            const V3 p = from + ray * *t;
            auto line = [&](float v) { return std::fabs(v / 5 - std::round(v / 5)) * 5 < 0.06f + 0.001f * *t; };
            *colour = line(p.x) || line(p.z) ? V3{0.10f, 0.11f, 0.12f} : V3{0.20f, 0.20f, 0.21f};
        }
        const float w = (wallZ - from.z) / ray.z;
        if (ray.z > 1e-5f && w > 0 && w < *t) {
            *t = w;
            *n = {0, 0, -1};
            const V3 p = from + ray * w;
            *colour = std::fmod(std::fabs(p.x) + 300, 7.0f) < 1.0f || std::fmod(p.y + 300, 9.0f) < 0.8f ? V3{0.09f, 0.095f, 0.10f} : V3{0.16f, 0.165f, 0.17f};
        }
        for (const Box& b : boxes) {
            float in = 0, out = 1e9f;
            V3 face;
            const float o[3] = {from.x, from.y, from.z}, d[3] = {ray.x, ray.y, ray.z}, lo[3] = {b.lo.x, b.lo.y, b.lo.z}, hi[3] = {b.hi.x, b.hi.y, b.hi.z};
            for (int k = 0; k < 3; ++k) {
                if (std::fabs(d[k]) < 1e-6f) {
                    if (o[k] < lo[k] || o[k] > hi[k]) out = -1;
                    continue;
                }
                float a = (lo[k] - o[k]) / d[k], c = (hi[k] - o[k]) / d[k];
                if (a > c) std::swap(a, c);
                if (a > in) {
                    in = a;
                    const float s = d[k] > 0 ? -1.0f : 1.0f;
                    face = {k == 0 ? s : 0, k == 1 ? s : 0, k == 2 ? s : 0};
                }
                out = std::min(out, c);
            }
            if (in > 0 && in < out && in < *t) {
                *t = in;
                *n = face;
                const V3 p = from + ray * in;
                const float seams = std::fmod(std::fabs(p.x * 1.7f + p.y) + 100, 1.3f) < 0.07f || std::fmod(p.y * 1.1f + 100, 1.1f) < 0.06f ? 0.55f : 1.0f;
                *colour = b.colour * seams;
            }
        }
        return *t < 9e8f;
    }
    rig::Scene Of(const rig::Gpu& g, const rig::Eye& e) const {
        return rig::Make(g, e, [&](V3 ray, V3 from, float rgb[3], float* metres) {
            float t;
            V3 n, c;
            if (!Hit(from, ray, &t, &n, &c)) return;
            const float light = (0.35f + 0.65f * std::max(Dot(n, sun), 0.0f)) * bright;
            const V3 lit = c * light;
            auto display = [](float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; };
            rgb[0] = display(lit.x);
            rgb[1] = display(lit.y);
            rgb[2] = display(lit.z);
            *metres = t;
        });
    }
};
// What the card would answer, by the same rays.
Answer AnswerOf(const World& w, const rig::Eye& e, const Ask& ask, float width = 960, float height = 900) {
    Answer r;
    r.ask = ask;
    r.eye = e;
    r.depth = {width, height};
    for (int l = 0; l < ask.lines; ++l) {
        for (int i = 0; i < kSamples; ++i) {
            const V3 p = rv::reload::ToView(e, ask.a[l] + (ask.b[l] - ask.a[l]) * (static_cast<float>(i) / (kSamples - 1)));
            if (p.z < 0.3f) continue;
            const float x = std::floor((p.x * e.p00 / p.z * 0.5f + 0.5f) * width), y = std::floor((0.5f - p.y * e.p11 / p.z * 0.5f) * height);
            if (x < 1 || y < 3 || x > width - 4 || y > height - 2) continue;
            const float off[3][2] = {{0, 0}, {2, 0}, {0, -2}};
            for (int k = 0; k < 3; ++k) {
                const V3 ray = e.right * (((x + off[k][0] + 0.5f) / width * 2 - 1) / e.p00) + e.up * ((1 - (y + off[k][1] + 0.5f) / height * 2) / e.p11) + e.forward;
                float t;
                V3 n, c;
                r.z[l][i][k] = w.Hit(e.pos, ray, &t, &n, &c) ? t : 9000.0f;
            }
            r.z[l][i][3] = 1;
        }
    }
    return r;
}
Ask One(V3 a, V3 b, uint64_t frame = 1) {
    Ask q;
    q.lines = 1;
    q.a[0] = a;
    q.b[0] = b;
    q.frame = frame;
    return q;
}

void Entries() {
    World w;
    w.boxes = {{{2, 0, 9}, {5, 10, 12}, {0.3f, 0.2f, 0.1f}}};
    const rig::Eye e = EyeOf({0, 9, 0}, {0, -0.2f, 1}, 0);
    auto enter = [&](V3 a, V3 b) { return EnterAt(AnswerOf(w, e, One(a, b)), 0); };
    const Entry ground = enter({-1, 6, 3}, {-3, -1.5f, 8});
    const float g = 6 / 7.5f;
    std::printf("      the ground: %.2f m off, its normal %.0f degrees\n", static_cast<double>(Len(ground.at - (V3{-1, 6, 3} + V3{-2, -7.5f, 5} * g))), Degrees(ground.normal, {0, 1, 0}));
    Check(ground.on && Len(ground.at - (V3{-1, 6, 3} + V3{-2, -7.5f, 5} * g)) < 0.08f && Degrees(ground.normal, {0, 1, 0}) < 8, "into the ground: the place, and which way it faces");
    const Entry front = enter({1, 6, 4}, {4, 6, 11});
    Check(front.on && std::fabs(front.at.z - 9) < 0.08f && Degrees(front.normal, {0, 0, -1}) < 8, "into an enemy's front");
    const Entry stab = enter({3, 7, 3}, {3.4f, 6.2f, 11});
    Check(stab.on && std::fabs(stab.at.z - 9) < 0.08f, "a stab, along the way one looks");
    Check(!enter({-3, 7, 3}, {-3, 7, 11}).on && !enter({0, 6, 3}, {1.9f, 6, 8.5f}).on, "in the air, and short of it: nothing");
    Check(!enter({0, 6, 14}, {8, 6, 14}).on && !enter({6, 6, 14}, {-1, 6, 14.5f}).on, "behind the enemy: it hides the blade, but the blade is not in it");
    World pole;
    pole.boxes = {{{1.4f, 0, 6.0f}, {1.8f, 20, 6.4f}, {0.3f, 0.3f, 0.3f}}};
    int wrong = 0;
    for (float z = 6.9f; z < 14; z += 0.13f) wrong += EnterAt(AnswerOf(pole, e, One({-2, 7, z}, {6, 7, z + 0.4f})), 0).on;
    Check(wrong == 0, "behind a pole at any distance: nothing");
    // From many places, against the truth.
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> u(0, 1);
    int in = 0, found = 0, ghosts = 0;
    double off = 0;
    for (int i = 0; i < 4000; ++i) {
        const V3 a{-4 + 8 * u(rng), 4 + 5 * u(rng), 2 + 5 * u(rng)}, d = UnitOr({u(rng) * 2 - 1, u(rng) * 1.4f - 1, u(rng) * 1.6f - 0.4f}, {0, 0, 1}), b = a + d * 8.0f;
        float t = 0;
        V3 n, c;
        const bool really = w.Hit(a, d * 8.0f, &t, &n, &c) && t > 0.03f && t < 0.97f;  // the ray's own length is the line's here
        const V3 at = a + d * (8.0f * t);
        float seen = 0;
        V3 n2, c2;
        const V3 to = rv::reload::ToView(e, at);
        const bool visible = really && to.z > 0.5f && w.Hit(e.pos, (at - e.pos) * (1 / to.z), &seen, &n2, &c2) && std::fabs(seen - to.z) < 0.02f && std::fabs(to.x * e.p00 / to.z) < 0.97f &&
                             std::fabs(to.y * e.p11 / to.z) < 0.97f && Dot(UnitOr(e.pos - at, {}), n) > 0.12f;
        const Entry r = EnterAt(AnswerOf(w, e, One(a, b)), 0);
        if (visible) {
            ++in;
            if (r.on && Len(r.at - at) < 0.35f) {
                ++found;
                off = std::max(off, static_cast<double>(Len(r.at - at)));
            }
        }
        if (r.on) {
            // Whatever it says must be on some surface.
            float gap = std::fabs(r.at.y);
            for (const Box& k : w.boxes) {
                const V3 q{std::clamp(r.at.x, k.lo.x, k.hi.x), std::clamp(r.at.y, k.lo.y, k.hi.y), std::clamp(r.at.z, k.lo.z, k.hi.z)};
                gap = std::min(gap, Len(r.at - q) > 0 ? Len(r.at - q) : std::min(r.at.z - k.lo.z, std::min(r.at.x - k.lo.x, k.hi.x - r.at.x)));
            }
            ghosts += gap > 0.35f;
        }
    }
    std::printf("      4000 blades: %d go into something that is seen, %d of them found, at most %.2f m off; %d touches of nothing\n", in, found, off, ghosts);
    Check(in > 400 && found > in * 9 / 10 && ghosts * 200 < in, "at random: nine in ten and more are found, and next to none where there is nothing");
}

// ---- What happens when ---------------------------------------------------------------------------------------------------------------------

struct Sim {
    Story story;  // big: always on the heap
    Config c;
    FrameIn in;
    std::vector<Told> told;
    V3 travel;
    float hz = 72;
    Shown shown;
    Sim() {
        c.on = true;
        in.placed = true;
        in.at = 50;
        in.frame = 100;
        in.seat = {{1400, 80, -900}, 0.6f};
        Blade({-2, 7, 2}, {0, -0.1f, 1});
    }
    void Blade(V3 root, V3 dir, float len = 8) {  // in the seat's space
        const V3 r = in.seat.Out(root), t = in.seat.Out(root + UnitOr(dir, {0, 0, 1}) * len);
        in.b.there = in.b.on = true;
        in.b.lit = 1;
        in.b.root = P(r);
        in.b.tip = P(t);
    }
    Told Step() {
        ++in.frame;
        in.at += 1 / static_cast<double>(hz);
        const V3 way = travel * (1 / hz);
        in.seat.at = in.seat.at + way;
        in.b.root = P(V(in.b.root) + way);  // the sword goes with the AC
        in.b.tip = P(V(in.b.tip) + way);
        const Told t = story.Step(in, c);
        in.hit = in.killed = false;
        if (t.burst) told.push_back(t);
        return t;
    }
    // The sword turned level from one side to the other, about the shoulder, in 0.2 s.
    void Swing(float falls = 0, int until = 14) {
        for (int i = 0; i <= until; ++i) {
            const float a = (-60 + 120 * static_cast<float>(i) / 14) * 0.0174533f, f = falls * 0.0174533f;
            Blade({-2, 7, 2}, V3{std::sin(a) * std::cos(f), -std::sin(a) * std::sin(f), std::cos(a)});
            Step();
        }
    }
    void Struck(V3 at, float share = 1, bool killed = false) {
        in.hit = true;
        in.killed = killed;
        in.share = share;
        in.hitAt = in.hitIn = in.seat.Out(at);
    }
    bool Show(uint64_t frame) { return story.Show(frame, in.at, in.seat.at + V3{0, 9, 0}, c, &shown); }
    bool Now() { return Show(in.frame); }
};

void Happens() {
    {
        auto s = std::make_unique<Sim>();
        s->Swing(30, 8);
        s->Struck({1, 8, 9});
        const Told t = s->Step();
        const uint64_t first = s->in.frame;
        Check(t.burst && !t.stab && !t.killed && t.flash && t.sparks > 150 && s->Now() && s->shown.count >= 30 && s->shown.lights == 1, "a hit: its sparks, its flash, its light, in the picture of that very frame");
        // The way: along the cut that was swung.
        for (int i = 0; i < 5; ++i) s->Step();
        s->Now();
        V3 mean;
        for (int i = 0; i < s->shown.count; ++i)
            if (s->shown.spark[i].kind != 3) mean = mean + UnitOr(Of(s->shown.spark[i].way), {});
        const V3 seen = s->in.seat.DirIn(mean);
        std::printf("      a swing that falls 30 degrees to the right: they go %.0f degrees\n", std::atan2(-seen.y, seen.x) * 57.3);
        Check(seen.x > 0 && std::fabs(std::atan2(-seen.y, seen.x) * 57.3 - 30) < 35, "they fly the way the blade cut");
        Check(!s->Show(first - 1) || s->shown.count == 0, "nothing of it is in the picture before");
        int longest = 0;
        for (int i = 0; i < 72 * 8 && (s->Step(), s->Now(), s->shown.count || s->shown.lights); ++i) longest = i;
        std::printf("      gone after %.1f s\n", longest / 72.0);
        for (int i = 0; i < 20; ++i) s->Step();
        Check(longest > 72 && longest < 72 * 5 && s->story.Alive() == 0, "all of it ends by itself");
    }
    {
        // `rules contact`: the arm is still, and the AC's own way takes the blade through an enemy, from the right to the left.
        for (const bool pierced : {false, true}) {
            auto s = std::make_unique<Sim>();
            s->in.b.stab = !pierced;  // the last swing's, long ago
            for (int i = 0; i < 40; ++i) s->Step();
            const V3 way = pierced ? s->in.seat.Ahead() * 90 : s->in.seat.Right() * -90;
            s->in.contact = true;
            s->in.pierced = pierced;
            s->in.hitWay = way;
            s->Struck({1, 8, 9});
            const Told t = s->Step();
            for (int i = 0; i < 5; ++i) s->Step();
            s->Now();
            V3 mean;
            for (int i = 0; i < s->shown.count; ++i)
                if (s->shown.spark[i].kind != 3) mean = mean + UnitOr(Of(s->shown.spark[i].way), {});
            const V3 seen = s->in.seat.DirIn(mean);
            std::printf("      a contact%s: they go %.2f right, %.2f up, %.2f ahead\n", pierced ? " with the point" : "", seen.x, seen.y, seen.z);
            Check(t.burst && t.stab == pierced && t.speed > 85 && t.speed < 95 && (pierced ? seen.z < 0 && std::fabs(seen.x) < -seen.z : seen.x < 0 && -seen.x > std::fabs(seen.z)),
                  pierced ? "a contact with the point first: out along the blade" : "a contact with a still arm: along the way through the enemy");
        }
    }
    {
        // Boosting past at 200 m/s, with a frame missed.
        auto s = std::make_unique<Sim>();
        s->travel = {120, 0, 160};
        s->Swing();
        s->Struck({1, 8, 9});
        const V3 where = s->in.hitAt;
        s->Step();
        s->in.frame += 1;  // the arms had no answer for one
        for (int i = 0; i < 20; ++i) s->Step();
        s->Now();
        double away = 0;
        for (int i = 0; i < s->shown.count; ++i) away = std::max(away, static_cast<double>(Len(PlaceOf(s->shown.spark[i], s->shown.clock - s->shown.spark[i].born) - where)));
        Check(s->shown.count > 80 && away < 28 && Len(s->in.seat.at - where) > 40, "at 200 m/s they stay where the enemy was hit, 40 m behind the pilot");
        std::printf("      %zu told, the blade at %.0f m/s\n", s->told.size(), static_cast<double>(s->told.empty() ? 0 : s->told[0].speed));
        Check(s->told.size() == 1 && s->told[0].speed > 40 && s->told[0].speed < 90, "the AC's own way does not count as the blade's");
        Check(s->Show(s->in.frame + 1) && s->shown.count > 0 && !s->Show(s->in.frame + 9), "a picture one frame ahead of the arms has them; one that no frame belongs to has none");
    }
    {
        // A kill, and the world slows: the sparks hang, the flash goes by.
        auto fast = std::make_unique<Sim>(), slow = std::make_unique<Sim>();
        for (Sim* s : {fast.get(), slow.get()}) {
            s->Swing();
            s->Struck({1, 8, 9}, 0.7f, true);
            Check(s->Step().killed, "a kill is one");
            s->in.speed = s == slow.get() ? 0.3f : 1.0f;
            for (int i = 0; i < 36; ++i) s->Step();
            s->Now();
        }
        auto flown = [](const Sim& s) {
            double sum = 0;
            for (int i = 0; i < 300; ++i) sum += static_cast<double>(Len(PlaceOf(s.shown.spark[i], s.shown.clock - s.shown.spark[i].born) - Of(s.shown.spark[i].at)));
            return sum / 300;
        };
        int flares = 0;
        for (int i = 0; i < slow->shown.count; ++i) flares += slow->shown.spark[i].kind == 3;
        std::printf("      half a second after it: %.1f m flown, in slow motion %.1f; %d and %d still fly\n", flown(*fast), flown(*slow), fast->shown.count, slow->shown.count);
        Check(flown(*slow) < 0.6 * flown(*fast) && flares == 0, "in slow motion they hang in the air, and the flash is over in its own time");
    }
    {
        // Hit again and again.
        auto s = std::make_unique<Sim>();
        int flashes = 0, hits = 0, most = 0;
        for (int i = 0; i < 72 * 4; ++i) {
            if (i % 9 == 0) s->Struck({1, 8, 9}, 1, i % 27 == 0), ++hits;
            flashes += s->Step().flash;
            s->Now();
            most = std::max(most, s->shown.count);
        }
        std::printf("      %d hits in 4 s: %d flashes; %d sparks at once, room for %d; no room %u times\n", hits, flashes, most, kMost, s->story.Full());
        Check(hits == 32 && flashes <= 10 && flashes >= 8 && most <= kMost + kFlares, "eight hits a second: two and a half flashes, and never more sparks than there is room for");
    }
    {
        // Out of play, out of the world, another place.
        auto s = std::make_unique<Sim>();
        s->Struck({1, 8, 9});
        s->Step();
        s->in.placed = false;
        s->Step();
        Check(!s->Now() && s->story.Alive() == 0, "a menu, a scene, the end of a sortie: gone in the same frame");
        s->in.placed = true;
        s->Struck({1, 8, 9});
        s->Step();
        s->in.seat.at.x += 3000;
        s->Step();
        Check(s->story.Alive() == 0, "the AC somewhere else at once: gone");
        s->Struck({1, 8, 9});
        s->Step();
        Check(s->Now() && !s->story.Show(s->in.frame, s->in.at + 0.5, {}, s->c, &s->shown), "the arms' thread silent for half a second: nothing is drawn");
        s->c.on = false;
        s->Step();
        Check(!s->Now(), "off: nothing");
        s->c.on = true;
        s->in.b.root.x = std::nanf("");
        s->Struck({std::nanf(""), 8, 9});
        s->Step();
        s->Now();
        bool good = true;
        for (int i = 0; i < s->shown.count; ++i) good = good && Finite(Of(s->shown.spark[i].at));
        Check(good, "no numbers in: none out");
    }
    {
        // A stab, by the hand's word.
        auto s = std::make_unique<Sim>();
        for (int i = 0; i < 12; ++i) {
            s->Blade({-1, 7, 0.4f * static_cast<float>(i)}, {0.05f, 0, 1});
            s->Step();
        }
        s->in.b.stab = true;
        s->Struck({0, 7, 12}, 0.8f);
        const Told t = s->Step();
        for (int i = 0; i < 9; ++i) s->Step();
        s->Now();
        int back = 0, all = 0;
        for (int i = 0; i < s->shown.count; ++i) {
            if (s->shown.spark[i].kind == 3) continue;
            ++all;
            back += s->in.seat.DirIn(Of(s->shown.spark[i].way)).z < 0;
        }
        Check(t.stab && all > 100 && back > all * 9 / 10, "a stab: they come back out of the wound");
    }
    {
        // In the ground, by the scene's depth, two frames late.
        auto s = std::make_unique<Sim>();
        World w;
        w.floorY = s->in.seat.at.y;
        w.wallZ = 1e6f;
        const rig::Eye e = EyeOf(s->in.seat.at + V3{0, 9, 0}, s->in.seat.Ahead() + V3{0, -0.5f, 0}, 0);
        std::vector<Ask> asked;
        bool enemy = true;
        double worst = 0;
        int alive = 0;
        for (int i = 0; i < 90; ++i) {
            const float x = -2 + 5 * static_cast<float>(i) / 90;
            s->Blade({x, 5.5f, 3}, {0.1f, -0.85f, 0.5f});
            s->Step();
            if (!s->Show(s->in.frame)) continue;
            asked.push_back(s->shown.ask);
            if (asked.size() >= 3) s->story.Take(AnswerOf(w, e, asked[asked.size() - 3]), s->c);
        }
        s->Now();
        for (int i = 0; i < s->shown.count; ++i) {
            if (s->shown.spark[i].kind == 3) continue;
            ++alive;
            const double off = std::fabs(static_cast<double>(s->shown.spark[i].at[1] - s->in.seat.at.y));
            if (s->shown.spark[i].life > 0.31f) worst = std::max(worst, off);  // the others came out of one that burst
        }
        const float grind = s->story.Grind(s->in.at, &enemy);
        std::printf("      1.25 s through the ground: %u thrown, %d fly, born at most %.2f m off it; grinds %.2f\n", s->story.Thrown(), alive, worst, static_cast<double>(grind));
        Check(alive > 15 && worst < 1.5 && grind > 0.3f && !enemy && s->story.Touches() == 1 && s->shown.lights == 1, "drawn through the ground it leaves one long stream, and the hand feels it");
        int jump = 0;
        for (int i = 0; i < s->shown.count; ++i) jump += s->shown.spark[i].lands < kNever;
        Check(jump > alive / 3, "they jump off the ground they came from");
        s->c.world = false;
        const uint32_t before = s->story.Thrown();
        for (int i = 0; i < 20; ++i) {
            s->Step();
            s->Now();
            s->story.Take(AnswerOf(w, e, s->shown.ask), s->c);
        }
        Check(s->story.Thrown() == before && s->story.Grind(s->in.at, &enemy) < 0, "`world off`: nothing of the ground");
        // Swung away from there: what glowed stays behind and goes out, nothing glows on the blade in the air.
        s->c.world = true;
        for (int i = 0; i < 6; ++i) {
            s->Step();
            s->Now();
            s->story.Take(AnswerOf(w, e, s->shown.ask), s->c);
        }
        int glows = 0, gone = 0;
        for (int i = 0; i < s->shown.count; ++i) glows += s->shown.spark[i].kind == 3;
        s->Blade({3, 8, 3}, {0.6f, 0.2f, 0.7f});
        s->Step();
        s->Now();
        for (int i = 0; i < s->shown.count; ++i) gone += s->shown.spark[i].kind == 3;
        Check(glows == 1 && gone == 0, "a blade that has swung on does not take the glow along");
        s->Blade({3, 5.5f, 3}, {0.1f, -0.85f, 0.5f});
        // The same place, but an enemy's capsule is there: it is the enemy.
        s->in.touching = true;
        s->in.touchIn = s->in.seat.Out({3, 0, 6});
        for (int i = 0; i < 20; ++i) {
            s->Step();
            s->Now();
            s->story.Take(AnswerOf(w, e, s->shown.ask), s->c);
        }
        Check(s->story.Thrown() > before && s->story.Grind(s->in.at, &enemy) > 0.5f && enemy, "in an enemy's capsule the same surface is the enemy's");
        // On the AC itself.
        s->in.touching = false;
        s->c.world = true;
        for (int i = 0; i < 40; ++i) s->Step();
        const uint32_t quiet = s->story.Thrown();
        s->in.owns = 1;
        s->in.own[0] = {s->in.seat.Out({2, 0, 5}), s->in.seat.Out({5, 0, 8}), 2.5f};
        for (int i = 0; i < 20; ++i) {
            s->Step();
            s->Now();
            s->story.Take(AnswerOf(w, e, s->shown.ask), s->c);
        }
        Check(s->story.Thrown() == quiet, "the AC's own arm and gun are no touch");
    }
    {
        // Without the scene's depth: the hits' capsule.
        auto s = std::make_unique<Sim>();
        s->in.touching = true;
        s->in.touchIn = s->in.seat.Out({0, 7, 8});
        for (int i = 0; i < 30; ++i) s->Step();
        Check(s->story.Thrown() == 0, "with a depth only what is seen counts, not a capsule around it");
        for (int i = 0; i < 30; ++i) {
            s->story.NoDepth(s->in.at);
            s->Step();
        }
        Check(s->story.Thrown() > 10, "without one the hits' capsule says where");
    }
    {
        // A kill over ground that is found by a plumb line.
        auto s = std::make_unique<Sim>();
        World w;
        w.floorY = s->in.seat.at.y;
        w.wallZ = 1e6f;
        const rig::Eye e = EyeOf(s->in.seat.at + V3{0, 9, 0}, s->in.seat.Ahead() + V3{0, -0.4f, 0}, 0);
        s->Swing();
        s->Struck({1, 8, 11}, 1, true);
        s->Step();
        for (int i = 0; i < 6; ++i) {
            s->Now();
            s->story.Take(AnswerOf(w, e, s->shown.ask), s->c);
            s->Step();
        }
        for (int i = 0; i < 60; ++i) s->Step();
        s->Now();
        int lie = 0, under = 0, will = 0;
        for (int i = 0; i < s->shown.count; ++i) {
            const Spark& k = s->shown.spark[i];
            const float y = PlaceOf(k, s->shown.clock - k.born).y - s->in.seat.at.y;
            lie += k.lands < s->shown.clock - k.born && y > -0.01f && y < 2;
            under += k.kind == 2 && y < -0.3f;
            will += k.lands < kNever;
        }
        std::printf("      0.9 s after a kill at 8 m: %d fly, %d will come to the ground, %d have, %d are under it\n", s->shown.count, will, lie, under);
        Check(will > 40 && lie > 5 && under == 0, "the ground under a kill is found, and they fall on it");
    }
    {
        // The tests in the file: without a sword and without an enemy.
        for (const Test t : {Test::Hit, Test::Kill, Test::Stab, Test::Contact}) {
            auto s = std::make_unique<Sim>();
            s->in.b = {};
            s->c.test = t;
            int bursts = 0, stabs = 0, flares = 0;
            for (int i = 0; i < 72 * 6 + 10; ++i) {
                const Told told = s->Step();
                bursts += told.burst;
                stabs += told.stab;
                s->Now();
                for (int n = 0; n < s->shown.count; ++n) flares += s->shown.spark[n].kind == 3;
            }
            Check(t == Test::Contact ? bursts == 0 && flares > 400 && s->shown.count > 60 : bursts == (t == Test::Kill ? 3 : 4) && (t != Test::Stab || stabs == 4), "`test`: one again and again ahead of the seat, or a touch that never ends");
        }
    }
    {
        // An hour in, the numbers are still small.
        auto s = std::make_unique<Sim>();
        for (int i = 0; i < 72 * 40; ++i) s->Step();
        s->Struck({1, 8, 9});
        s->Step();
        s->Now();
        Check(s->shown.clock < 31 && s->shown.count >= 10, "the world's clock begins anew when nothing flies");
    }
}

void Words() {
    const ConfigParse p = ParseConfig("\xEF\xBB\xBFglow 2\nBright=0.5 # dim\nflash off\nembers\ncontact on\nworld off\namount 1.5\nlight 0.4\ntest kill\n\nsize 9\nsparkle 3\nflash maybe\n");
    Check(p.config.on && p.config.glow == 2 && p.config.bright == 0.5f && !p.config.flash && p.config.embers && !p.config.world && p.config.amount == 1.5f && p.config.light == 0.4f && p.config.test == Test::Kill && p.config.size == 1,
          "the words of the file");
    Check(p.errors.find("line 11: size takes 0.25 to 4") != std::string::npos && p.errors.find("line 12: no word of this file: sparkle") != std::string::npos && p.errors.find("line 13: flash takes on or off") != std::string::npos,
          "what is not understood is named, with its line");
    Check(ParseConfig("").config.on && !ParseConfig("off").config.on && ParseConfig("off").notes == "off" && !Config{}.on, "an empty file is on, no file and `off` are off");
    std::printf("      %s\n", ParseConfig("test contact").notes.c_str());
}

void OtherParts() {
    using namespace blade::hits;
    // Where the beam goes into the enemy: on its capsule, toward the root.
    Body b;
    b.before = b.now = {0, 0, 10};
    b.radius = 3;
    b.height = 10;
    Stroke k;
    k.root = {0, 6, 2};
    k.tip = {0, 6, 10};
    const Contact straight = Cut(k, b);
    k.rootBefore = {0, 6, 2};
    k.tipBefore = {7, 6, 4};
    k.swept = true;
    b.before = {-3, 0, 10};
    const Contact swept = Cut(k, b);
    auto from = [&](blade::P3 p, float x) { return std::hypot(p.x - x, p.z - 10); };
    Check(straight.hit && std::fabs(straight.in.z - 6.8f) < 0.02f && straight.at.z > 9.9f && swept.hit && from(swept.in, 0) < 6.5f, "the hits say where the beam goes in: on the enemy's hull, before the deepest place");
    k = Stroke{};
    k.root = {0, 6, 9};
    k.tip = {0, 6, 17};
    Check(std::fabs(Cut(k, b).in.z - 9) < 0.01f, "... and at its root, when that is in the enemy already");
    // The grind for the hand and the ears.
    blade::ride::Grind(0.5f, 1000);
    Check(std::fabs(blade::ride::Latest(1050).grind - 0.5f) < 0.01f && blade::ride::Latest(1200).grind == 0 && blade::ride::Latest(1050).pull < 0, "the grind is told, and over a tenth of a second after the last word");
    float lo = 9, hi = 0;
    for (uint64_t t = 0; t < 1000; t += 30) {
        const float f = blade::GrindFeel(1, t);
        lo = std::min(lo, f);
        hi = std::max(hi, f);
    }
    Check(lo > 0.2f && hi < 0.70f && hi > 1.8f * lo && blade::GrindFeel(0, 5) == 0, "it saws: up and down, never out, and under a hit's thump");
}

// ---- The picture ----------------------------------------------------------------------------------------------------------------------------

std::vector<uint8_t> Draw(rig::Gpu& g, SparkPass& pass, const rig::Scene& scene, const rig::Eye& eye, const Shown& s, const Config& c = {}, bool depth = true, Answer* answer = nullptr) {
    rig::Show(g, scene);
    blade::EyePicture e;
    e.image = g.image.Get();
    e.eye = eye;
    e.lens = rig::kLens;
    e.depth = depth ? g.depth.Get() : nullptr;
    e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    e.timed = true;
    if (!pass.Draw(g.queue.Get(), e, s, c, answer != nullptr)) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    if (answer && !pass.Take(answer)) std::printf("      no answer\n");
    return rig::Read(g);
}
double Linear(uint8_t v) {
    const double c = v / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double Luminance(const uint8_t* p) { return 0.2126 * Linear(p[0]) + 0.7152 * Linear(p[1]) + 0.0722 * Linear(p[2]); }
double Mean(const std::vector<uint8_t>& p) {
    double sum = 0;
    for (size_t i = 0; i < p.size(); i += 4) sum += Luminance(&p[i]);
    return sum / static_cast<double>(p.size() / 4);
}
// The middle of what is lit.
bool Middle(const rig::Gpu& g, const std::vector<uint8_t>& p, rig::Px* at, int least = 40) {
    double sum = 0, x = 0, y = 0;
    for (UINT j = 0; j < g.h; ++j)
        for (UINT i = 0; i < g.w; ++i) {
            const int r = p[(static_cast<size_t>(j) * g.w + i) * 4];
            if (r < least) continue;
            sum += r;
            x += r * (i + 0.5);
            y += r * (j + 0.5);
        }
    if (sum <= 0) return false;
    *at = {x / sum, y / sum};
    return true;
}

// An armoured core of boxes, 10 m tall, its middle at x, z.
void Core(World* w, float x, float z, V3 paint = {0.30f, 0.20f, 0.13f}) {
    auto add = [&](float x0, float y0, float z0, float x1, float y1, float z1, float dark = 1) { w->boxes.push_back({{x + x0, y0, z + z0}, {x + x1, y1, z + z1}, paint * dark}); };
    add(-1.5f, 5.2f, -1.3f, 1.5f, 8.0f, 1.2f);          // its chest
    add(-0.8f, 5.6f, -1.9f, 0.8f, 7.2f, -1.3f, 0.8f);
    add(-0.5f, 8.0f, -0.7f, 0.5f, 9.1f, 0.5f, 0.9f);    // its head
    add(-3.4f, 6.4f, -0.9f, -1.6f, 8.2f, 0.9f, 0.9f);   // its shoulders
    add(1.6f, 6.4f, -0.9f, 3.4f, 8.2f, 0.9f, 0.9f);
    add(-3.2f, 3.6f, -0.7f, -2.0f, 6.4f, 0.6f, 0.7f);   // its arms
    add(2.0f, 3.6f, -3.6f, 3.0f, 4.7f, 0.6f, 0.7f);
    add(-1.1f, 4.2f, -0.8f, 1.1f, 5.2f, 0.8f, 0.6f);    // its hips
    add(-1.8f, 0.0f, -0.9f, -0.5f, 4.6f, 0.9f, 0.85f);  // its legs
    add(0.5f, 0.0f, -0.9f, 1.8f, 4.6f, 0.9f, 0.85f);
    add(-2.0f, 0.0f, -2.0f, -0.4f, 0.7f, 1.2f, 0.7f);
    add(0.4f, 0.0f, -2.0f, 2.0f, 0.7f, 1.2f, 0.7f);
}

void Picture() {
    const bool debug = rig::Debug();
    rig::Gpu g;
    if (!rig::Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    SparkPass pass;
    const bool made = pass.Make(g.device.Get(), rig::kFormat, g.w, g.h);
    Check(made && pass.Fits(rig::kFormat, g.w, g.h) && !pass.Fits(rig::kFormat, g.w + 1, g.h) && pass.Room(SparkPass::kSlots) && !pass.Lost(), "the shaders compile and everything is made, once");
    if (!made) return;
    const slash::Seat seat{{1403, 81, -912}, 0.6f};
    const V3 head = seat.Out({0, 9, 0});
    const rig::Eye eyes[2] = {EyeOf(head, seat.Ahead(), 0), EyeOf(head, seat.Ahead(), 0.53f)};
    const rig::Scene black = rig::Flat(g, 0, 0, 0), grey = rig::Flat(g, 0.5f, 0.5f, 0.5f);
    auto s = std::make_unique<Shown>();
    Config bare;
    bare.on = true;
    bare.glow = 0;
    {
        // The card's PlaceOf is this one's: each kind, before and after the ground, in both eyes.
        double worst = 0, parallax = 99, wrongParallax = 0;
        int seen = 0;
        for (int kind = 0; kind < 3; ++kind)
            for (int when = 0; when < 3; ++when) {
                Spark k;
                Put(k.at, seat.Out({-2.0f + static_cast<float>(when), 9.5f, 9.0f + static_cast<float>(kind)}));
                Put(k.way, seat.DirOut({6, 4, 2}));
                k.kind = static_cast<float>(kind);
                k.born = 2;
                k.life = 3;
                k.drag = 1.4f;
                k.size = 0.05f;
                k.seed = 0.37f;
                Land(&k, seat.at.y + 6.0f, 0);
                const float age = when == 0 ? 0.3f : when == 1 ? 0.9f : 1.7f;
                *s = Shown{};
                s->clock = 2 + age;
                s->spark[0] = k;
                s->count = 1;
                rig::Px at[2], want[2];
                for (int e = 0; e < 2; ++e) {
                    if (!Middle(g, Draw(g, pass, black, eyes[e], *s, bare), &at[e])) continue;
                    ++seen;
                    // Its middle is a little behind its head: between the two places the strip lies between.
                    const V3 a = PlaceOf(k, age - (kind == 1 ? 0.014f : kind == 2 ? 0.016f : 0.030f)), b = PlaceOf(k, age);
                    const rig::Px p = rig::Where(g, eyes[e], a), q = rig::Where(g, eyes[e], b);
                    want[e] = q;
                    const double dx = q.x - p.x, dy = q.y - p.y, t = std::clamp(((at[e].x - p.x) * dx + (at[e].y - p.y) * dy) / std::max(dx * dx + dy * dy, 1e-6), 0.0, 1.0);
                    const double off = std::hypot(at[e].x - p.x - dx * t, at[e].y - p.y - dy * t);
                    if (off > 0.8) std::printf("      kind %d, %.1f s old, eye %d: %.2f px off, a strip of %.1f px\n", kind, static_cast<double>(age), e, off, std::hypot(dx, dy));
                    worst = std::max(worst, off);
                }
                parallax = std::min(parallax, at[0].x - at[1].x);
                wrongParallax = std::max(wrongParallax, std::fabs((at[0].x - at[1].x) - (want[0].x - want[1].x)));
            }
        std::printf("      nine sparks in two eyes: at most %.2f px off the maths; the eyes at least %.0f px apart, at most %.2f px off what they should be\n", worst, parallax, wrongParallax);
        Check(seen == 18 && worst < 0.8 && parallax > 15 && wrongParallax < 0.5, "each spark is where the maths says, for each eye, before and after it has met the ground");
    }
    auto burst = [&](V3 at, bool killed, bool stab, float age, Config c = {}) {
        auto sim = std::make_unique<Sim>();
        c.on = true;
        sim->c = c;
        sim->in.seat = seat;
        sim->hz = 200;
        sim->Swing(25);
        if (stab) {
            for (int i = 0; i < 90; ++i) sim->Blade({-2, 7, 2}, {0.1f, 0, 1}), sim->Step();
            for (int i = 0; i < 9; ++i) sim->Blade({-2, 7, 2 + 0.2f * static_cast<float>(i)}, {0.1f, 0, 1}), sim->Step();
        }
        sim->in.b.stab = stab;
        sim->Struck(at, 0.8f, killed);
        sim->Step();
        for (int i = 0; i < static_cast<int>(age * 200); ++i) sim->Step();
        sim->story.Show(sim->in.frame, sim->in.at, head, c, s.get());
    };
    {
        burst({0, 8.5f, 10}, false, false, 0.10f);
        const std::vector<uint8_t> a = Draw(g, pass, black, eyes[0], *s), again = Draw(g, pass, black, eyes[0], *s), right = Draw(g, pass, black, eyes[1], *s);
        int lit = 0, white = 0, warm = 0, cold = 0;
        for (size_t i = 0; i < a.size(); i += 4) {
            lit += a[i] > 60;
            white += a[i] > 240 && a[i + 1] > 215 && a[i + 2] > 140;
            warm += a[i] > 60 && a[i] > a[i + 2] + 25;
            cold += a[i + 2] > a[i] + 2;
        }
        std::printf("      0.1 s after a hit at 10 m: %d pixels lit, %d white, %d warm, %d cold\n", lit, white, warm, cold);
        Check(lit > 3000 && white > 60 && warm > lit / 2 && cold == 0 && a == again && a != right, "a hit lights the picture, white in the middle and warm around it, the same each time");
        std::vector<uint8_t> none = black.rgba;
        *s = Shown{};
        Check(Draw(g, pass, black, eyes[0], *s) == none, "nothing flies: the picture is as it was");
    }
    {
        burst({0, 8.5f, 10}, true, false, 0.25f);
        const std::vector<uint8_t> open = Draw(g, pass, grey, eyes[0], *s);
        int darker = 0;
        for (size_t i = 0; i < open.size(); ++i) darker += open[i] < grey.rgba[i];
        rig::Scene wall = grey;
        wall.metres.assign(wall.metres.size(), 1.5f);
        s->lights = 0;
        const std::vector<uint8_t> hidden = Draw(g, pass, wall, eyes[0], *s), blind = Draw(g, pass, wall, eyes[0], *s, {}, false);
        std::printf("      a kill over grey: %.4f more light; behind a wall %.4f; without a depth %.4f\n", Mean(open) - Mean(grey.rgba), Mean(hidden) - Mean(grey.rgba), Mean(blind) - Mean(grey.rgba));
        Check(darker == 0 && Mean(hidden) - Mean(grey.rgba) < 0.08 * (Mean(open) - Mean(grey.rgba)) && Mean(blind) > Mean(hidden) + 0.001, "nothing gets darker; what stands before them hides them, where the depth is known");
    }
    {
        // The light: on what faces it, by its distance, only with a depth.
        World w;
        w.floorY = seat.at.y;
        w.wallZ = 1e6f;
        const V3 up{0, 1, 0};
        *s = Shown{};
        s->lights = 1;
        s->light[0] = {seat.Out({0, 3, 12}), 9, 1};
        const rig::Eye down = EyeOf(head, seat.Ahead() + V3{0, -0.55f, 0}, 0);
        const rig::Scene floor = w.Of(g, down);
        const std::vector<uint8_t> lit = Draw(g, pass, floor, down, *s), blind = Draw(g, pass, floor, down, *s, {}, false);
        auto gain = [&](V3 p) {
            const rig::Px q = rig::Where(g, down, p);
            double sum = 0;
            for (int y = -2; y <= 2; ++y)
                for (int x = -2; x <= 2; ++x) {
                    const size_t i = (static_cast<size_t>(q.y + y) * g.w + static_cast<size_t>(q.x + x)) * 4;
                    sum += Luminance(&lit[i]) - Luminance(&floor.rgba[i]);
                }
            return sum / 25;
        };
        const double under = gain(seat.Out({0, 0, 12})), three = gain(seat.Out({3, 0, 12})), eleven = gain(seat.Out({-9.5f, 0, 12}));
        std::printf("      a light 3 m over the ground: %.4f right under it, %.4f 3 m beside it, %.4f 9.5 m beside it\n", under, three, eleven);
        Check(under > 0.02 && under > 1.5 * three && three > 0.003 && std::fabs(eleven) < 0.0005 && blind == floor.rgba, "it lights the ground under it, less further out, nothing without a depth");
        s->light[0].at = seat.Out({0, -3, 12});
        Check(Mean(Draw(g, pass, floor, down, *s)) - Mean(floor.rgba) < 0.15 * (Mean(lit) - Mean(floor.rgba)), "a surface that faces away from it stays dark");
    }
    {
        // Photosensitivity: how much of the view gets how much brighter, at the worst moment, over a dark hall.
        World w;
        w.bright = 0.5f;
        w.wallZ = 30;
        Core(&w, 0, 11);
        const rig::Eye e = EyeOf({0, 9, 0}, {0, -0.12f, 1}, 0);
        const rig::Scene hall = w.Of(g, e);
        for (float z : {9.0f, 4.0f}) {
            auto sim = std::make_unique<Sim>();
            sim->in.seat = {{0, 0, 0}, 0};
            sim->Swing(25);
            sim->Struck({0.4f, 7, z}, 1, true);
            sim->Step();
            sim->story.Show(sim->in.frame, sim->in.at, {0, 9, 0}, sim->c, s.get());
            const std::vector<uint8_t> flash = Draw(g, pass, hall, e, *s);
            size_t much = 0;
            for (size_t i = 0; i < flash.size(); i += 4) much += Luminance(&flash[i]) - Luminance(&hall.rgba[i]) > 0.1;
            const double share = static_cast<double>(much) * 4 / static_cast<double>(flash.size());
            std::printf("      a kill %.0f m away, its first picture: %.1f %% of the view gets a tenth of white brighter; its mean light goes from %.3f to %.3f\n", static_cast<double>(z), share * 100, Mean(hall.rgba), Mean(flash));
            Check(share < 0.14 && Mean(flash) - Mean(hall.rgba) < 0.07, "a flash stays a small thing in the view");
        }
        // A touch burns steadily.
        auto sim = std::make_unique<Sim>();
        sim->in.seat = {{0, 0, 0}, 0};
        
        std::vector<double> light;
        for (int i = 0; i < 100; ++i) {
            sim->Blade({-2, 7, 2}, {0.25f, 0, 1});
            sim->Step();
            sim->Now();
            if (sim->shown.ask.lines) sim->story.Take(AnswerOf(w, e, sim->shown.ask), sim->c);
            if (i >= 20 && i % 2 == 0) {
                *s = sim->shown;
                light.push_back(Mean(Draw(g, pass, hall, e, *s)));
            }
        }
        double jump = 0, lo = 9, hi = 0;
        for (size_t i = 1; i < light.size(); ++i) jump = std::max(jump, std::fabs(light[i] - light[i - 1]));
        for (double l : light) lo = std::min(lo, l), hi = std::max(hi, l);
        std::printf("      a blade held in the enemy for a second: %u thrown; the view's light %.4f to %.4f (without it %.4f), at most %.4f from one look to the next\n", sim->story.Thrown(), lo, hi, Mean(hall.rgba), jump);
        Check(sim->story.Thrown() > 40 && lo > Mean(hall.rgba) && jump < 0.004 && hi - lo < 0.012, "a touch burns without a flicker");
    }
    {
        // The card's answers against the rays.
        World w;
        Core(&w, 0.5f, 10);
        const rig::Eye e = EyeOf({0, 9, 0}, {0, -0.2f, 1}, 0);
        const rig::Scene scene = w.Of(g, e);
        std::mt19937 rng(9);
        std::uniform_real_distribution<float> u(0, 1);
        int same = 0, both = 0, outside = 0, wrong = 0;
        double off = 0;
        for (int i = 0; i < 40; ++i) {
            *s = Shown{};
            Ask& q = s->ask;
            q.lines = kLines;
            q.frame = 77;
            for (int k = 0; k < kLines; ++k) {
                q.a[k] = {-3 + 6 * u(rng), 4 + 4 * u(rng), 1.5f + 2 * u(rng)};
                q.b[k] = q.a[k] + UnitOr({u(rng) * 3 - 1.5f, u(rng) * 1.2f - 0.9f, 0.4f + u(rng)}, {}) * 8.0f;
            }
            Answer card;
            const std::vector<uint8_t> after = Draw(g, pass, scene, e, *s, {}, true, &card);
            if (after != scene.rgba || card.ask.frame != 77) break;
            const Answer rays = AnswerOf(w, e, q, static_cast<float>(g.w), static_cast<float>(g.h));
            for (int k = 0; k < kLines; ++k) {
                for (int n = 0; n < kSamples; ++n) outside += rays.z[k][n][3] < 0.5f, wrong += (rays.z[k][n][3] > 0.5f) != (card.z[k][n][3] > 0.5f);
                const Entry a = EnterAt(card, k), b = EnterAt(rays, k);
                same += a.on == b.on;
                if (a.on && b.on) {
                    ++both;
                    off = std::max(off, static_cast<double>(Len(a.at - b.at)));
                }
            }
        }
        std::printf("      160 blades asked of the card: %d judged as by the rays, %d of them in something, at most %.3f m apart\n", same, both, off);
        std::printf("      %d of the 15360 places are out of the picture; %d taken for the other\n", outside, wrong);
        Check(same >= 158 && both > 20 && off < 0.05 && outside > 1000 && wrong < 30, "the card reads the scene along the blade, and leaves the picture alone");
    }
    {
        // Around the pilot, behind them, nonsense: no storm of light, no error.
        struct Hard {
            const char* name;
            V3 at;
            double most;
        };
        for (const Hard& h : {Hard{"a kill right before the eyes", {0, 9, 1.0f}, 0.10}, Hard{"through the pilot's head", {0, 9, 0}, 0.10}, Hard{"far behind", {0, 9, -60}, 0.0005}}) {
            burst(h.at, true, false, 0.02f);
            const double light = Mean(Draw(g, pass, black, eyes[0], *s));
            std::printf("      %s: light %.4f\n", h.name, light);
            Check(light <= h.most, h.name);
        }
        *s = Shown{};
        s->count = 2;
        s->lights = 1;
        s->spark[0].at[0] = std::nanf("");
        s->spark[0].life = 1;
        s->spark[1].kind = 3;
        s->spark[1].at[1] = std::nanf("");
        s->light[0].at.x = std::nanf("");
        Check(Mean(Draw(g, pass, black, eyes[0], *s)) < 0.0005, "no numbers");
    }
    Check(pass.GpuMs() > 0, "the timers work");
    {
        // The GPU behind: nobody waits.
        rig::ComPtr<ID3D12Fence> gate;
        g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
        rig::Show(g, black);
        g.queue->Wait(gate.Get(), 1);
        burst({0, 8.5f, 10}, false, false, 0.05f);
        blade::EyePicture e;
        e.image = g.image.Get();
        e.eye = eyes[0];
        int drawn = 0;
        for (int i = 0; i < SparkPass::kSlots + 2; ++i) drawn += pass.Draw(g.queue.Get(), e, *s, {}, false);
        const bool room = pass.Room(2), idle = pass.WaitIdle(10);
        gate->Signal(1);
        Check(drawn == SparkPass::kSlots && !room && !idle && pass.WaitIdle(60000) && pass.Room(2), "the GPU behind: refused, never waited for");
    }
    pass.Release();
    Check(!pass.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()) && pass.Make(g.device.Get(), rig::kFormat, 640, 480), "let go of cleanly, and made again");
    pass.Release();
    Check(rig::Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer on this PC: nothing reported");
}

// ---- To look at ----------------------------------------------------------------------------------------------------------------------------

// A moment of the whole: the sword, its slash along the cut, the sparks.
struct Shot {
    std::unique_ptr<Sim> sim = std::make_unique<Sim>();
    float slashAge = -1;
    slash::Place slash;
};
Shot Moment(const char* what, float after, const World& w, const rig::Eye& e, const Config& words, bool slow = false) {
    Shot r;
    Sim& s = *r.sim;
    s.c = words;
    s.c.on = true;
    s.in.seat = {{0, 0, 0}, 0};
    s.hz = 144;
    const std::string kind = what;
    std::vector<Ask> asked;
    auto step = [&] {
        s.Step();
        if (s.Now() && s.shown.ask.lines) asked.push_back(s.shown.ask);
        if (asked.size() >= 4) s.story.Take(AnswerOf(w, e, asked[asked.size() - 4]), s.c);
    };
    const int n = static_cast<int>(after * s.hz);
    if (kind == "hit" || kind == "kill") {
        const V3 shoulder{-2.2f, 7.4f, 1.5f};
        auto pose = [&](float deg) {
            const float a = deg * 0.0174533f, f = 24 * 0.0174533f;
            s.Blade(shoulder + UnitOr({std::sin(a), 0, std::cos(a)}, {}) * 2.6f, V3{std::sin(a) * std::cos(f), -std::sin(a) * std::sin(f) - 0.02f, std::cos(a)});
        };
        for (int i = 0; i < 20; ++i) pose(-55 + 3.7f * static_cast<float>(i)), step();
        s.Struck({0.7f, 6.9f, 8.6f}, kind == "kill" ? 1.0f : 0.75f, kind == "kill");
        s.in.speed = 1;
        for (int i = 0; i <= n; ++i) {
            if (slow && kind == "kill") s.in.speed = 0.3f;
            pose(std::min(19 + 3.7f * static_cast<float>(i), 62.0f));
            step();
        }
        r.slashAge = after;
        slash::Axes a;
        slash::MakeAxes({std::cos(0.42f), -std::sin(0.42f), 0}, {0, 0, 1}, &a);
        r.slash.axes = a;
        r.slash.centre = {0.7f, 6.9f, 8.6f};
        r.slash.age = after;
        r.slash.touched = true;
        r.slash.number = 4;
    } else if (kind == "stab") {
        for (int i = 0; i < 14; ++i) s.Blade({-1.6f, 7.2f, -0.6f + 0.13f * static_cast<float>(i)}, {0.24f, -0.09f, 1}), step();
        s.in.b.stab = true;
        s.Struck({0.4f, 6.5f, 8.75f}, 0.85f);
        r.slashAge = after;
        slash::MakeAxes({0.24f, -0.09f, 1}, {0, 1, 0}, &r.slash.axes);
        r.slash.centre = {0.4f, 6.5f, 8.75f};
        r.slash.age = after;
        r.slash.half = 6;
        r.slash.touched = r.slash.stab = true;
        r.slash.number = 4;
        for (int i = 0; i <= n; ++i) s.Blade({-1.6f, 7.2f, 1.25f}, {0.24f, -0.09f, 1}), step();
    } else {  // a touch: "contact" in the enemy, "ground" along the ground
        const bool ground = kind == "ground";
        for (int i = 0; i <= n; ++i) {
            const float t = static_cast<float>(i) / s.hz;
            if (ground) s.Blade({-1.5f, 5.5f, 3.0f}, {-0.45f + 0.75f * t, -0.95f, 0.75f});
            else s.Blade({-1.7f, 6.9f, 2.6f}, {0.20f + 0.10f * std::sin(5 * t), -0.05f + 0.06f * std::sin(3 * t), 1});
            s.in.touching = !ground;
            step();
        }
    }
    s.Now();
    return r;
}

struct Painter {
    rig::Gpu g;
    SparkPass sparks;
    slash::SlashPass slashes;
    blade::Pass blades;
    bool Open(UINT w, UINT h) {
        g.w = w;
        g.h = h;
        return rig::Open(g, true) && sparks.Make(g.device.Get(), rig::kFormat, w, h) && slashes.Make(g.device.Get(), rig::kFormat, w, h) && blades.Make(g.device.Get(), rig::kFormat, w, h);
    }
    std::vector<uint8_t> Paint(const rig::Scene& scene, const rig::Eye& eye, const Shot& s, bool all = true) {
        rig::Show(g, scene);
        blade::EyePicture e;
        e.image = g.image.Get();
        e.eye = eye;
        e.lens = rig::kLens;
        e.depth = g.depth.Get();
        e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        if (all) {
            blade::BeamShot beam[blade::kArms];
            beam[0].on = true;
            beam[0].root = V(s.sim->in.b.root);
            beam[0].tip = V(s.sim->in.b.tip);
            blade::DrawConfig dc;
            dc.rgb = 0x3CDCA0;
            dc.flame = true;
            dc.width = 1.1f;
            blade::FromTheEyes(&beam[0], eye.pos, eye.right, 0.53f);
            blades.Draw(g.queue.Get(), e, beam, blade::LookOf(dc), nullptr, 0);
            if (s.slashAge >= 0) slashes.Draw(g.queue.Get(), e, &s.slash, 1, {});
        }
        sparks.Draw(g.queue.Get(), e, s.sim->shown, s.sim->c, false);
        blades.WaitIdle(60000);
        slashes.WaitIdle(60000);
        sparks.WaitIdle(60000);
        return rig::Read(g);
    }
};

// The middle of an eye's picture, pixel by pixel as the headset gets it (2944 wide, a lens of 0.78).
void Close(const std::string& folder) {
    Painter p;
    if (!p.Open(1300, 1000)) return;
    const rig::Eye e = EyeOf({0, 9, 0}, {0.06f, -0.17f, 1}, 0, 0.78f * 2944 / 1300, 0.78f * 2944 / 1000);
    World dark, empty;
    dark.wallZ = empty.wallZ = 34;
    dark.bright = 0.45f;
    Core(&dark, 0.8f, 10.5f);
    const rig::Scene night = dark.Of(p.g, e), floor = empty.Of(p.g, e);
    for (const char* what : {"hit", "kill", "stab", "contact"})
        for (float age : {0.04f, 0.12f, 0.35f}) rig::Write(folder + "/close_" + what + "_" + std::to_string(static_cast<int>(age * 100)) + ".png", p.g.w, p.g.h, p.Paint(night, e, Moment(what, age, dark, e, {}, true)));
}

void Pictures(const std::string& folder) {
    Close(folder);
    Painter p;
    if (!p.Open(900, 760)) {
        std::printf("no pictures: the software device does not open\n");
        return;
    }
    const rig::Eye e = EyeOf({0, 9, 0}, {0.03f, -0.13f, 1}, 0, 0.78f, 0.78f * 900 / 760);
    World hall, dark, empty;
    for (World* w : {&hall, &dark}) {
        w->wallZ = 34;
        Core(w, 0.8f, 10.5f);
    }
    dark.bright = 0.16f;
    empty.wallZ = 34;
    const rig::Scene grey = rig::Flat(p.g, 0.5f, 0.5f, 0.5f), black = rig::Flat(p.g, 0.02f, 0.02f, 0.025f), lit = hall.Of(p.g, e), night = dark.Of(p.g, e);
    const Config words;
    struct Series {
        const char* what;
        std::vector<float> ages;
        bool slow;
    };
    for (const Series& s : {Series{"hit", {0.0f, 0.03f, 0.08f, 0.2f, 0.5f, 1.0f}, false}, Series{"kill", {0.0f, 0.03f, 0.1f, 0.3f, 0.8f, 1.6f}, true}, Series{"stab", {0.0f, 0.03f, 0.08f, 0.2f, 0.5f, 1.0f}, false},
                            Series{"contact", {0.05f, 0.3f, 1.2f}, false}, Series{"ground", {0.1f, 0.5f, 1.3f}, false}}) {
        const bool ground = std::string(s.what) == "ground";
        struct Over {
            const char* name;
            const rig::Scene* scene;
            const World* world;
            bool all;
        };
        const rig::Scene floor = empty.Of(p.g, e);
        for (const Over& o : {Over{"grey", &grey, &hall, false}, Over{"dark", &black, &hall, false}, Over{"core", ground ? &floor : &lit, ground ? &empty : &hall, true}, Over{"night", ground ? &floor : &night, ground ? &empty : &dark, true}}) {
            if (ground && std::string(o.name) != "core") continue;
            std::vector<std::vector<uint8_t>> row;
            int part = 0;
            for (float age : s.ages) {
                Shot shot = Moment(s.what, age, *o.world, e, words, s.slow);
                if (!o.all) {  // over a plain picture nothing is near enough to hide them
                    shot.sim->shown.lights = 0;
                }
                row.push_back(p.Paint(*o.scene, e, shot, o.all));
                if (row.size() == 3) {
                    rig::WriteRow(folder + "/" + s.what + "_" + o.name + "_" + std::to_string(++part) + ".png", p.g, row);
                    row.clear();
                }
            }
        }
    }
}

// The time on the PC's own card at the eyes' largest size.
void Cost() {
    rig::Gpu g;
    g.w = 2944;
    g.h = 3216;
    SparkPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) {
        std::printf("no graphics card to time it on\n");
        return;
    }
    const rig::Eye e = EyeOf({0, 9, 0}, {0.03f, -0.13f, 1}, 0, 0.8f, 0.75f);
    World w;
    w.wallZ = 34;
    Core(&w, 0.8f, 10.5f);
    rig::Show(g, w.Of(g, e));
    auto time = [&](const Shown& s, const Config& c, bool ask, double* us) {
        blade::EyePicture to;
        to.image = g.image.Get();
        to.eye = e;
        to.lens = rig::kLens;
        to.depth = g.depth.Get();
        to.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        to.timed = true;
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        double spent = 0;
        int n = 0;
        for (int i = 0; i < 700;) {  // without a pause, or the card slows its clock down
            if (!pass.Room(1)) {
                YieldProcessor();
                continue;
            }
            pass.GpuMs();
            QueryPerformanceCounter(&a);
            pass.Draw(g.queue.Get(), to, s, c, ask);
            QueryPerformanceCounter(&b);
            if (i >= 200) spent += static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart), ++n;
            ++i;
        }
        pass.WaitIdle(5000);
        *us = spent / n * 1e6;
        return pass.GpuMs();
    };
    Config c;
    c.on = true;
    for (const char* what : {"hit", "kill", "stab", "contact"})
        for (float age : {0.01f, 0.1f, 0.3f, 1.0f}) {
            const Shot s = Moment(what, age, w, e, c);
            double us = 0, usAsk = 0;
            const double plain = time(s.sim->shown, c, false, &us), ask = time(s.sim->shown, c, true, &usAsk);
            std::printf("%-8s %.2f s old, %4d sparks, %d lights, %ux%u an eye: GPU ms for both eyes %.3f; Present's thread %.0f us an eye\n", what, static_cast<double>(age), s.sim->shown.count, s.sim->shown.lights, g.w, g.h,
                        plain + ask, us);
        }
    for (float age : {0.01f, 0.1f}) {  // what costs what
        const Shot s = Moment("kill", age, w, e, c);
        Shown light = s.sim->shown, fly = light, flare = light;
        light.count = 0;
        fly.lights = flare.lights = 0;
        fly.count = flare.count = 0;
        for (int i = 0; i < s.sim->shown.count; ++i) {
            Shown& to = s.sim->shown.spark[i].kind > 2.5f ? flare : fly;
            to.spark[to.count++] = s.sim->shown.spark[i];
        }
        double us = 0;
        const double a = 2 * time(light, c, false, &us), b = 2 * time(flare, c, false, &us), d = 2 * time(fly, c, false, &us);
        std::printf("a kill %.2f s old, both eyes: its light on the scene %.3f, its flash %.3f, %d sparks %.3f ms\n", static_cast<double>(age), a, b, fly.count, d);
    }
    Shown none;
    none.ask = One({-2, 7, 2}, {0, 6, 10});
    double us = 0;
    const double only = time(none, c, true, &us);
    std::printf("only the question where the blade is: GPU ms %.4f, once a frame; Present's thread %.0f us\n", only, us);
    // The arms' thread: a frame of the story with a kill's sparks in the air.
    Shot s = Moment("kill", 0.1f, w, e, c);
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < 2000; ++i) {
        s.sim->in.speed = 0;
        s.sim->Step();
        s.sim->Now();
    }
    QueryPerformanceCounter(&b);
    std::printf("the story with %d sparks, a step and a picture: %.1f us\n", s.sim->shown.count, static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart) / 2000 * 1e6);
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--png" && i + 1 < argc) folder = argv[i + 1];
        if (std::string(argv[i]) == "--gpu") {
            Cost();
            return 0;
        }
    }
    if (!folder.empty()) {
        Pictures(folder);
        return 0;
    }
    Flight();
    Thrown();
    Scrapes();
    Gate();
    Entries();
    Happens();
    Words();
    OtherParts();
    Picture();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
