// The slash along the player's real cut (docs/SWORD-SLASH.md): the plane of a swing, where its slash is and for how long, the
// words, and our picture of it on the software device.
//   sword_slash_selftest                  everything
//   sword_slash_selftest --png <folder>   and pictures of its life, to hold beside the game's own
//   sword_slash_selftest --gpu            only its cost on the PC's own card
#include <random>

#include "blade/BladeConfig.h"
#include "blade/BladeFlow.h"
#include "draw_rig.h"
#include "slash/SlashPass.h"

using namespace rv::slash;
namespace blade = rv::blade;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
double Degrees(V3 a, V3 b) { return std::acos(std::clamp(static_cast<double>(Dot(a, b) / (Len(a) * Len(b))), -1.0, 1.0)) * 57.29578; }
double Line(V3 a, V3 b) { return std::min(Degrees(a, b), 180 - Degrees(a, b)); }  // either way along it

constexpr float kDeg = 0.017453293f;

// How far a jerky hand leans out of the plane, degrees: it swings out and back eleven times a second, by up to `most`, and
// trembles from one frame to the next besides.
float Jerk(float seconds, float most, std::mt19937& rng) {
    return most * std::sin(seconds * 69 + 0.6f) + std::uniform_real_distribution<float>(-1.5f, 1.5f)(rng);
}

// A swing of an arm: the blade turns about the shoulder in one plane. `falls`: the way the tip goes, for the pilot, 0 to the
// right, 90 down, 180 to the left; from `a0` to `a1` degrees off straight ahead.
struct Arc {
    float falls = 30, a0 = -70, a1 = 70, seconds = 0.25f;
    V3 shoulder{-2, 7, 1};
    float root = 3.5f, tip = 11.5f;
    V3 Way() const { return {std::cos(falls * kDeg), -std::sin(falls * kDeg), 0}; }
    V3 Blade(float k) const {
        k = std::clamp(k, 0.0f, 1.0f);
        const float a = (a0 + (a1 - a0) * k * k * (3 - 2 * k)) * kDeg;
        return V3{0, 0, 1} * std::cos(a) + Way() * std::sin(a);
    }
    V3 Normal() const { return Cross({0, 0, 1}, Way()); }
};

// The AC, the hand's part's own rule for a swing with the sword's words, and the slashes: what the live part does.
struct Sim {
    blade::Config hand = blade::ParseConfig(blade::sword::kPreset).config;
    blade::Swing swing;
    Slashes story;
    Config words;
    FrameIn in;
    std::vector<Told> born;
    int nothing = 0;
    float hz = 90;
    V3 travel;            // m/s, in the world
    float turning = 0;    // degrees a second
    bool lit = true, placed = true;
    double at = 100;
    uint64_t frame = 5000;
    Sim() { words.on = true; }

    // One frame with the blade there, in the seat's space.
    Told Step(V3 root, V3 tip, const V3* touch = nullptr, float dt = 0) {
        if (dt <= 0) dt = 1 / hz;
        at += static_cast<double>(dt);
        ++frame;
        Seat& seat = in.swing.seat;
        seat.at = seat.at + travel * dt;
        seat.yaw += turning * kDeg * dt;
        blade::Blade& b = in.swing.b;
        swing.Step(tip, root, dt, dt, 400, hand);
        b.frame = frame;
        b.tickMs = static_cast<uint64_t>(at * 1000);
        b.there = true;
        b.on = lit;
        b.lit = lit ? 1.0f : 0.0f;
        const V3 r = seat.Out(root), t = seat.Out(tip);
        b.root = {r.x, r.y, r.z};
        b.tip = {t.x, t.y, t.z};
        b.dt = dt;
        b.tipSpeed = swing.Worth(hand);
        b.swing = swing.Counted();
        b.stab = swing.stab;
        b.swings = swing.count;
        in.swing.contact = touch != nullptr;
        if (touch) in.swing.at = seat.Out(*touch);
        in.frame = frame;
        in.at = at;
        in.placed = placed;
        const Told o = story.Step(in, words);
        if (o.born) born.push_back(o);
        if (o.nothing) ++nothing;
        return o;
    }
    // A whole swing, the blade held still before and after. `touchAt`: this share of it meets something at the blade's half.
    void Swing(const Arc& a, float touchAt = -1, float shake = 0, float hold = 0.15f) {
        std::mt19937 rng(7);
        const int still = static_cast<int>(hold * hz), n = static_cast<int>(a.seconds * hz);
        bool touched = false;
        for (int i = -still; i <= n + still; ++i) {
            const float k = static_cast<float>(i) / static_cast<float>(n);
            V3 d = a.Blade(k);
            if (shake > 0) d = d + a.Normal() * std::tan(kDeg * Jerk(static_cast<float>(i) / hz, k > 0 && k < 1 ? shake : 0, rng));
            d = d * (1 / Len(d));
            const V3 root = a.shoulder + d * a.root, tip = a.shoulder + d * a.tip, hit = root + (tip - root) * 0.5f;
            const bool now = touchAt >= 0 && k >= touchAt && !touched && in.swing.b.swing > 0;
            touched = touched || now;
            Step(root, tip, now ? &hit : nullptr);
        }
    }
    int Seen(Place out[kMostSlashes], double later = 0) const { return story.Places(frame, at + later, words, out); }
};

// ---- The cut ---------------------------------------------------------------------------------------------------------------

void Cuts() {
    {
        double worst = 0, worstLine = 0, worstAway = 0;
        int born = 0, runs = 0;
        for (float falls : {0.0f, 30.0f, 60.0f, 90.0f, 135.0f, 180.0f, -45.0f, -90.0f}) {
            for (float hz : {72.0f, 90.0f, 120.0f}) {
                Sim s;
                s.hz = hz;
                s.travel = {120, 3, 160};  // 200 m/s, 2 m and more a frame
                s.turning = 90;
                s.in.swing.seat = {{812, 40, -1500}, 2.1f};
                Arc a;
                a.falls = falls;
                s.Swing(a);
                ++runs;
                born += s.born.size() == 1;
                if (s.born.empty()) continue;
                const Axes& x = s.born[0].cut.axes;
                worst = std::max(worst, Line(x.normal, a.Normal()));
                worstLine = std::max(worstLine, Degrees(x.line, a.Way()));  // the way the tip went, not back
                worstAway = std::max(worstAway, Degrees(x.away, {0, 0, 1}));
            }
        }
        std::printf("      eight ways, boosting at 200 m/s and turning: the plane off by %.2f degrees at most, the line by %.1f, away by %.1f\n", worst, worstLine, worstAway);
        Check(born == runs && worst < 0.5 && worstLine < 12 && worstAway < 12, "one slash a swing, in its plane, along the way the tip went, across the pilot's view");
    }
    {
        Sim s;
        Arc a;
        s.Swing(a, -1, 7);
        // What the last two frames alone would say, at the same swing.
        std::mt19937 rng(7);
        double two = 0;
        V3 last;
        for (int i = 0; i <= 22; ++i) {
            V3 d = a.Blade(static_cast<float>(i) / 22) + a.Normal() * std::tan(kDeg * Jerk(static_cast<float>(i) / 90, 7, rng));
            if (i > 8 && i < 14) two = std::max(two, Line(Cross(last, d), a.Normal()));
            last = d;
        }
        Place done[kMostSlashes];
        const double early = s.born.empty() ? 999 : Line(s.born[0].cut.axes.normal, a.Normal());
        const double off = s.Seen(done) ? Line(done[0].axes.normal, a.Normal()) : 999;
        std::printf("      a hand that jerks 7 degrees out of the plane and back: the plane off by %.1f degrees at its birth, by %.1f a tenth of a second later; two frames alone: up to %.1f\n", early, off, two);
        Check(s.born.size() == 1 && early < 10 && off < 5 && two > 20, "a jerky hand: the plane is the whole swing's");
        // And once it is there it does not tremble with the hand.
        Place p[kMostSlashes];
        double moved = 0;
        Sim q;
        V3 was;
        int seen = 0;
        for (int i = 0; i < 60; ++i) {
            V3 d = a.Blade(static_cast<float>(i) / 22) + a.Normal() * std::tan(kDeg * Jerk(static_cast<float>(i) / 90, i < 22 ? 7.0f : 0.0f, rng));
            d = d * (1 / Len(d));
            q.Step(a.shoulder + d * a.root, a.shoulder + d * a.tip);
            if (!q.Seen(p)) continue;
            if (seen++) moved = std::max(moved, Degrees(was, p[0].axes.normal));
            was = p[0].axes.normal;
        }
        std::printf("      ... and in the pictures after, from one to the next by %.1f degrees at most, in %d of them\n", moved, seen);
        Check(seen > 25 && moved < 4, "... and its slash does not jump about");
    }
    {
        // Over the head first, then across, without a rest: the slash is the second cut's.
        Stroke k;
        Arc down, over;
        down.falls = 90;
        over.falls = 0;
        for (int i = 0; i <= 14; ++i) k.Add(down.shoulder + down.Blade(static_cast<float>(i) / 14) * down.root, down.shoulder + down.Blade(static_cast<float>(i) / 14) * down.tip);
        const double first = Line(k.Now().axes.normal, down.Normal());
        for (int i = 1; i <= 20; ++i) k.Add(over.shoulder + over.Blade(static_cast<float>(i) / 20) * over.root, over.shoulder + over.Blade(static_cast<float>(i) / 20) * over.tip);
        const double second = Line(k.Now().axes.normal, over.Normal());
        std::printf("      down, then across: off the first by %.1f degrees, then off the second by %.1f\n", first, second);
        Check(first < 1 && second < 12, "a swing that changes its way: the slash is the last cut's");
        // There and back in one plane: the line goes the last way.
        Stroke b;
        for (int i = 0; i <= 40; ++i) {
            const float t = i <= 20 ? static_cast<float>(i) / 20 : static_cast<float>(40 - i) / 20;
            b.Add(over.shoulder + over.Blade(t) * over.root, over.shoulder + over.Blade(t) * over.tip);
        }
        const Cut c = b.Now();
        Check(c.kind == Kind::Cut && Degrees(c.axes.line, over.Way() * -1) < 15 && c.whole > 0.95f, "there and back: the way of the last one");
    }
    {
        // Two swings counted 0.09 s apart, as in run66 [live]; here the first is the arm being drawn back.
        Sim s;
        Arc back, cut;
        back.falls = 180 + 20;  // up to the left
        back.a0 = 10;
        back.a1 = 60;
        back.seconds = 0.14f;
        cut.falls = 55;
        cut.a0 = -60;
        cut.a1 = 75;
        cut.seconds = 0.2f;
        const int n = static_cast<int>(back.seconds * s.hz), m = static_cast<int>(cut.seconds * s.hz);
        for (int i = -15; i <= n; ++i) {
            const V3 d = back.Blade(static_cast<float>(i) / static_cast<float>(n));
            s.Step(back.shoulder + d * back.root, back.shoulder + d * back.tip);
        }
        const V3 from = back.Blade(1), to = cut.Blade(0);
        for (int i = 1; i <= 3; ++i) {
            V3 d = from + (to - from) * (static_cast<float>(i) / 3);
            d = d * (1 / Len(d));
            s.Step(cut.shoulder + d * cut.root, cut.shoulder + d * cut.tip);
        }
        for (int i = 1; i <= m + 10; ++i) {
            const V3 d = cut.Blade(static_cast<float>(i) / static_cast<float>(m));
            s.Step(cut.shoulder + d * cut.root, cut.shoulder + d * cut.tip);
        }
        Place p[kMostSlashes];
        const int hang = s.Seen(p);
        const double off = hang ? Line(p[0].axes.normal, cut.Normal()) : 999;
        std::printf("      drawn back, then cut: %d slashes, the newest %.1f degrees off the cut's plane\n", hang, off);
        Check(hang >= 1 && off < 6, "a swing right after the arm was drawn back: its slash is the cut's own");
    }
    {
        // A stab: straight ahead, the blade nearly along its way.
        Sim s;
        for (int i = -20; i <= 40; ++i) {
            const float k = std::clamp(static_cast<float>(i) / 14, 0.0f, 1.0f), x = 3.3f * k * k * (3 - 2 * k);  // 40 cm of the player's arm
            const V3 d{0.05f, 0.1f, 0.99f}, root = V3{-2, 6, 1} + d * x;
            s.Step(root, root + d * 8);
        }
        Place p[kMostSlashes];
        const int n = s.Seen(p, -0.2);
        const bool stab = s.born.size() == 1 && s.born[0].cut.kind == Kind::Stab;
        std::printf("      a stab: %s, its line falls %.0f degrees, %.1f m long\n", stab ? "known for one" : "NOT KNOWN", stab ? Falls(s.born[0].cut.axes) : 0, n ? 2 * p[0].half : 0);
        Check(stab && s.born[0].cut.axes.line.z > 0.95f && n == 1 && p[0].stab && p[0].half < 7 && std::fabs(Dot(p[0].axes.line, p[0].axes.normal)) < 1e-3f,
              "a stab has no plane: its line is the way the blade went in, and it is short");
    }
    {
        // Held still, trembling, carried about, turned with the AC: none.
        Sim s;
        s.travel = {0, 0, 200};
        s.turning = 180;
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> any(-0.05f, 0.05f);
        for (int i = 0; i < 300; ++i) {
            const V3 r{-2 + std::sin(static_cast<float>(i) * 0.05f) + any(rng), 6 + any(rng), 5}, t = r + V3{any(rng), 3 + any(rng), 7};
            s.Step(r, t);
        }
        Check(s.born.empty() && s.nothing == 0, "a blade held out in a boost and a turn: no slash");
    }
    {
        // A frame missing in the middle: the two halves are not joined; the tracking gone: nothing of it.
        Sim s;
        Arc a, b;
        a.falls = 0;
        b.falls = 90;
        for (int i = -10; i <= 9; ++i) s.Step(a.shoulder + a.Blade(static_cast<float>(i) / 22) * a.root, a.shoulder + a.Blade(static_cast<float>(i) / 22) * a.tip);
        s.Step(b.shoulder + b.Blade(0.5f) * b.root, b.shoulder + b.Blade(0.5f) * b.tip, nullptr, 0.3f);
        for (int i = 0; i < 20; ++i) s.Step(b.shoulder + b.Blade(0.5f) * b.root, b.shoulder + b.Blade(0.5f) * b.tip);
        Check(s.born.size() <= 1 && (s.born.empty() || Line(s.born[0].cut.axes.normal, a.Normal()) < 3), "a third of a second without frames: nothing joins its two sides");
        Stroke k;
        const float nan = std::nanf("");
        Check(!k.Add({nan, 0, 0}, {0, 0, 8}) && !k.Add({1, 2, 3}, {1, 2, 3}) && !k.Any() && k.Now().kind == Kind::None, "a place that is none is not taken");
    }
    {
        // In the middle of a swing that still goes on: frames missing, or the hand found 9 m away. It ends there, with what was
        // cut until then, and nothing of the other place is in it.
        for (const bool jump : {false, true}) {
            Swings w;
            Swings::In in;
            Arc a;
            a.falls = 0;
            int ended = 0;
            Cut kept;
            for (int i = 0; i < 24; ++i) {
                const bool there = i < 14;
                const V3 d = a.Blade(static_cast<float>(i) / 22), off = there ? V3{} : V3{0, -9, 0};
                const V3 root = a.shoulder + d * a.root + off, tip = a.shoulder + d * a.tip + off;
                blade::Blade& b = in.b;
                b.there = b.on = true;
                b.lit = 1;
                b.dt = i == 14 && !jump ? 0.3f : 0.011f;
                b.tickMs = 1000 + static_cast<uint64_t>(i) * 11 + (i >= 14 && !jump ? 300 : 0);
                b.root = {root.x, root.y, root.z};
                b.tip = {tip.x, tip.y, tip.z};
                b.swings = i >= 5;
                b.swing = i >= 5 ? 0.8f : 0.0f;
                const Swings::Out o = w.Step(in);
                if (o.ended && i == 14) {
                    ++ended;
                    kept = o.cut;
                }
            }
            Check(ended == 1 && kept.kind == Kind::Cut && Line(kept.axes.normal, a.Normal()) < 1 && kept.centre.y > 6,
                  jump ? "the tracking finds the hand elsewhere in a swing: it ends there" : "frames missing in a swing: it ends there");
        }
    }
    {
        // From straight ahead to the side: known for a swing only some frames later, when the blade points away already.
        Sim s;
        Arc a;
        a.a0 = 0;
        a.a1 = 95;
        s.Swing(a);
        const double off = s.born.size() == 1 ? Degrees(s.born[0].cut.axes.away, {0, 0, 1}) : 999;
        std::printf("      from straight ahead to the side: the slash %.1f degrees off ahead\n", off);
        Check(off < 5, "the frames before a swing counts belong to it");
    }
    {
        // The other hand's blade: its first frame is not a swing from the one to the other.
        Swings w;
        Swings::In in;
        uint32_t cut = 0;
        for (int i = 0; i < 40; ++i) {
            blade::Blade& b = in.b;
            b.there = b.on = true;
            b.lit = 1;
            b.arm = i < 20 ? 0 : 1;
            b.tickMs = 1000 + static_cast<uint64_t>(i) * 11;
            b.dt = 0.011f;
            b.root = {i < 20 ? -3.0f : 3.0f, 6, 5};
            b.tip = {i < 20 ? -3.0f : 3.0f, 8, 12};
            b.swings = i < 20 ? 4u : 9u;  // each hand counts for itself
            b.swing = i == 20 ? 0.8f : 0.0f;
            cut += w.Step(in).cutting;
        }
        Check(cut == 0, "two hands: the change from one to the other is no swing");
    }
}

// ---- Its life --------------------------------------------------------------------------------------------------------------

void Life() {
    Place p[kMostSlashes];
    {
        // In the air: born as the blade passes ahead, not after the swing; then in the world, for 0.9 s.
        Sim s;
        s.travel = {0, 0, 60};
        Arc a;
        double bornAt = 0;
        const int n = static_cast<int>(a.seconds * s.hz);
        V3 at, atLate;
        int seen = 0;
        double first = 0, last = 0;
        for (int i = -20; i < 160; ++i) {
            const V3 d = a.Blade(static_cast<float>(i) / static_cast<float>(n));
            if (s.Step(a.shoulder + d * a.root, a.shoulder + d * a.tip).born) bornAt = static_cast<double>(i) / n;
            if (!s.Seen(p)) continue;
            if (!seen++) first = s.at;
            last = s.at;
            if (seen == 20) at = p[0].centre;
            if (seen == 60) atLate = p[0].centre;
        }
        std::printf("      in the air: born %.0f %% through the swing; seen for %.2f s\n", bornAt * 100, last - first);
        Check(s.born.size() == 1 && bornAt > 0.4 && bornAt < 0.75 && std::fabs(last - first - 0.9) < 0.03, "born as the blade passes straight ahead, gone after its time");
        Check(Len(at - atLate) < 1e-3f, "it hangs in the world while the AC flies on");
        const V3 c = s.born[0].cut.centre;
        Check(std::fabs(c.x + 2) < 2.5f && std::fabs(c.y - 7) < 2.5f && c.z > 8 && c.z < 13, "where the blade passed");
    }
    {
        // While it is young it goes with the cockpit OF THE PICTURE'S OWN FRAME.
        Sim s;
        s.travel = {0, 0, 200};
        s.words.follow = 0.3f;
        Arc a;
        const int n = static_cast<int>(a.seconds * s.hz);
        double worst = 0;
        int seen = 0;
        std::vector<Seat> seats;
        for (int i = -20; i < 22; ++i) {
            const V3 d = a.Blade(static_cast<float>(i) / static_cast<float>(n));
            s.Step(a.shoulder + d * a.root, a.shoulder + d * a.tip);
            seats.push_back(s.in.swing.seat);
            // A picture of the frame before the newest one.
            if (s.born.empty() || !s.story.Places(s.frame - 1, s.at, s.words, p)) continue;
            ++seen;
            worst = std::max(worst, static_cast<double>(Len(seats[seats.size() - 2].In(p[0].centre) - s.born[0].cut.centre)));
        }
        std::printf("      at 200 m/s, in the picture of the frame before: %.3f m off its place before the pilot, in %d pictures\n", worst, seen);
        Check(seen > 5 && worst < 0.01, "a young one stands before the pilot, by the picture's own game frame");
    }
    {
        Sim s;
        Arc a;
        const float when = 12.0f / 22;
        s.Swing(a, when);
        const Told* t = s.born.empty() ? nullptr : &s.born.back();
        const V3 d = a.Blade(when), hit = a.shoulder + d * (a.root + 0.5f * (a.tip - a.root));
        Check(t && t->touched && Len(t->cut.centre - hit) < 0.01f && Line(t->cut.axes.normal, a.Normal()) < 1, "a touch: at the touch, in the swing's plane");
        Check(t && std::fabs(Dot(t->cut.axes.away, t->cut.axes.line)) < 1e-4f && Degrees(t->cut.axes.away, d) < 1, "... across the blade as it was there");
        // Touching late: the one in the air is born anew at the touch, not a second one beside it.
        Sim late;
        late.Swing(a, 0.8f, 0, 0.02f);
        const int n = late.Seen(p);
        Check(late.born.size() == 2 && !late.born[0].touched && late.born[1].touched && late.born[1].again && n == 1 && p[0].touched, "a late touch: the same swing's slash, there");
    }
    {
        // The attack's two swings, and the sword gone with the second one's end (Off::Used).
        Sim s;
        Arc a, b;
        b.falls = 150;
        s.Swing(a, -1, 0, 0.03f);
        s.Swing(b, -1, 0, 0.03f);
        const int both = s.Seen(p);
        const double ang = both == 2 ? Line(p[0].axes.line, p[1].axes.line) : 0;
        const bool newest = both == 2 && p[0].number == s.born.back().number;
        s.lit = false;
        for (int i = 0; i < 20; ++i) s.Step({-2, 6, 5}, {-2, 8, 12});
        const int after = s.Seen(p);
        Check(s.born.size() == 2 && both == 2 && ang > 40 && newest && after >= 1, "two swings: two slashes, and the last stays when the sword goes");
        // The sword goes out in the very middle of one: what was cut until then.
        Sim q;
        for (int i = -10; i < 30; ++i) {
            const V3 d = a.Blade(static_cast<float>(i) / 22);
            if (i == 9) q.lit = false;
            q.Step(a.shoulder + d * a.root, a.shoulder + d * a.tip);
        }
        Check(q.born.size() == 1, "the sword goes out in a swing: its slash is still made, once");
        // Many, fast: never more than there is room for.
        Sim m;
        m.words.last = 5;
        for (int i = 0; i < 7; ++i) m.Swing(i % 2 ? b : a, -1, 0, 0.03f);
        Check(m.born.size() == 7 && m.Seen(p) == kMostSlashes && p[0].number == 7 && p[2].number == 5, "seven swings: the newest three");
    }
    // Letting go.
    auto fresh = [&](Sim* s) {
        Arc a;
        s->Swing(a, -1, 0, 0.03f);
        return s->Seen(p) == 1;
    };
    {
        Sim s;
        const bool was = fresh(&s);
        s.placed = false;
        s.Step({-2, 6, 5}, {-2, 8, 12});
        const int gone = s.Seen(p);
        s.placed = true;
        for (int i = 0; i < 5; ++i) s.Step({-2, 6, 5}, {-2, 8, 12});
        Check(was && gone == 0 && s.Seen(p) == 0, "death, a menu, the garage, a scene: gone at once, and it does not come back");
    }
    {
        Sim s;
        const bool was = fresh(&s);
        Check(was && s.Seen(p, 0.3) == 1 && s.Seen(p, 0.4) == 0, "no frame of the arms for a third of a second: nothing is shown");
    }
    {
        Sim s;
        const bool was = fresh(&s);
        s.in.swing.seat.at = {900, 0, 900};
        s.Step({-2, 6, 5}, {-2, 8, 12});
        Check(was && s.Seen(p) == 0, "the AC somewhere else at once: what hung in the old place is gone");
        Sim f;
        const bool is = fresh(&f);
        f.words.on = false;
        const int off = f.Seen(p);
        f.Step({-2, 6, 5}, {-2, 8, 12});
        f.words.on = true;
        Check(is && off == 0 && f.Seen(p) == 0, "the file says off: nothing, at once");
    }
    {
        // A sword already counted many swings when the file comes: that is no swing.
        Sim s;
        s.words.on = false;
        s.Swing({});
        s.words.on = true;
        for (int i = 0; i < 20; ++i) s.Step({-2, 6, 5}, {-2, 8, 12});
        Check(s.born.empty(), "switched on in play: the swings before are not made up for");
    }
}

// ---- The words -------------------------------------------------------------------------------------------------------------

void Words() {
    const ConfigParse none = ParseConfig("");
    Check(none.config.on && none.errors.empty() && none.config.picture && none.config.turn[0] == 0 && none.config.rgb == 0x3CDCA0, "an empty file: on, with the defaults");
    const ConfigParse all = ParseConfig("\xEF\xBB\xBFTurn 10 -5 3\r\nmove 1, 2, -3 # metres\nsize=2\nlength 30\nwidth 0.5\nlast 2\nlight 1.5\nsparks 0.25\nfollow 0\nhold\nlog off\ntest on\npicture off\ncolour FF8040\n");
    const Config& c = all.config;
    Check(all.errors.empty() && c.turn[0] == 10 && c.turn[1] == -5 && c.turn[2] == 3 && c.move[0] == 1 && c.move[1] == 2 && c.move[2] == -3 && c.size == 2 && c.length == 30 && c.width == 0.5f && c.last == 2 &&
              c.light == 1.5f && c.sparks == 0.25f && c.follow == 0 && c.hold && !c.log && c.test && !c.picture && c.rgb == 0xFF8040,
          "every word");
    const ConfigParse bad = ParseConfig("turn 400\nsize 0\nturn 1 2 3 4\nfoo\ncolour green\nmove a\nlast\n");
    std::printf("      %s\n", bad.errors.c_str());
    Check(bad.config.turn[0] == 0 && bad.config.size == 1 && bad.config.rgb == 0x3CDCA0 && bad.errors.find("line 1:") == 0 && bad.errors.find("line 4: no word") != std::string::npos && bad.errors.find("line 7:") != std::string::npos,
          "what is wrong changes nothing and is named with its line");
    Check(!ParseConfig("off\n").config.on && ParseConfig("off\non\n").config.on && ParseConfig("# off\n").config.on, "off and on");
    // What the turns do, for the pilot.
    Config w;
    w.turn[0] = 20;
    const Axes g = GameAxes(), a = Turned(g, w);
    w.turn[0] = 0;
    w.turn[1] = 20;
    const Axes b = Turned(g, w);
    w.turn[1] = 0;
    w.turn[2] = 20;
    const Axes d = Turned(g, w);
    Check(std::fabs(Falls(g) - 30) < 0.01f && std::fabs(Falls(a) - 50) < 0.01f, "turn, the first: clockwise as the pilot sees it");
    Check(b.away.y > 0.3f && std::fabs(b.away.x) < 1e-5f && d.away.x > 0.3f && std::fabs(d.away.y) < 1e-5f, "the second: its far side up; the third: to the right");
    w = Config{};
    w.hold = true;
    Axes other;
    MakeAxes({0, 1, 0}, {0, 0, 1}, &other);
    Check(std::fabs(Falls(Turned(other, w)) - 30) < 0.01f, "hold: the game's own angle");
    // In a slash: the place moves by the words at once, also of one that hangs there.
    Sim s;
    s.in.swing.seat.yaw = 1.2f;
    s.Swing({}, -1, 0, 0.03f);
    Place p[kMostSlashes], q[kMostSlashes];
    const int n = s.Seen(p);
    s.words.move[2] = 4;
    s.words.size = 2;
    const int m = s.Seen(q);
    Check(n == 1 && m == 1 && Len(q[0].centre - p[0].centre - s.in.swing.seat.Ahead() * 4) < 1e-3f && std::fabs(q[0].half - 2 * p[0].half) < 1e-3f, "move and size, read live");
}

// ---- The game's own slash carried to ours ------------------------------------------------------------------------------------

void Carried() {
    Sim s;
    s.in.swing.seat = {{300, 20, -40}, -0.8f};
    Arc a;
    a.falls = 110;
    s.Swing(a, -1, 0, 0.03f);
    Place p[kMostSlashes];
    if (!s.Seen(p)) return Check(false, "there is a slash to carry to");
    p[0].size = 1.5f;
    const Place game = GameSlash({{-70, 5, 900}, 2.4f});  // caught in another place, looking another way
    const Carry c = CarryTo(game, p[0]);
    const V3 end = c.Point(game.centre + game.axes.line * 6), deep = c.Point(game.centre + game.axes.away * 3);
    Check(Len(c.Point(game.centre) - p[0].centre) < 1e-3f && Len(end - (p[0].centre + p[0].axes.line * 9)) < 1e-3f && Len(deep - (p[0].centre + p[0].axes.away * 4.5f)) < 1e-3f,
          "what is on the game's line comes to lie on ours, the same way round and as large as it says");
    float m[16];
    c.Matrix(m);
    const V3 v{-61, 9, 911}, by{v.x * m[0] + v.y * m[4] + v.z * m[8] + m[12], v.x * m[1] + v.y * m[5] + v.z * m[9] + m[13], v.x * m[2] + v.y * m[6] + v.z * m[10] + m[14]};
    const float det = Dot(Cross(c.row[0], c.row[1]), c.row[2]);
    Check(Len(by - c.Point(v)) < 0.01f && std::fabs(det - 1.5f * 1.5f * 1.5f) < 1e-3f, "as a matrix of the game's kind: the same, and not a mirror image");
    float same[16];
    CarryTo(game, game).Matrix(same);
    bool unit = true;
    for (int i = 0; i < 16; ++i) unit = unit && std::fabs(same[i] - (i % 5 == 0 ? 1.0f : 0.0f)) < 1e-3f;
    Check(unit, "to where it is already: nothing moves");
}

// ---- The picture -----------------------------------------------------------------------------------------------------------

rig::Eye EyeOf(V3 at, V3 f, float shift, float p00 = 0.95f, float p11 = 1.0f) {
    f = f * (1 / Len(f));
    V3 r = Cross(V3{0, 1, 0}, f);
    r = r * (1 / Len(r));
    const V3 u = Cross(f, r);
    const float m[16] = {r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, at.x, at.y, at.z, 1};
    return rv::reload::MakeEye(m, shift, p00, p11);
}

std::vector<uint8_t> Draw(rig::Gpu& g, SlashPass& pass, const rig::Scene& scene, const rig::Eye& eye, const std::vector<Place>& places, const Config& c = {}, bool depth = true) {
    rig::Show(g, scene);
    blade::EyePicture e;
    e.image = g.image.Get();
    e.eye = eye;
    e.lens = rig::kLens;
    e.depth = depth ? g.depth.Get() : nullptr;
    e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    e.timed = true;
    if (!pass.Draw(g.queue.Get(), e, places.data(), static_cast<int>(places.size()), c)) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    return rig::Read(g);
}

// The line across the picture: its bright middle for places along it, against where the maths says it is.
struct Fit {
    double off = 0, wide = 0;  // px: the worst across it; the mean width that is brighter than half
    int places = 0;
};
Fit FitLine(const rig::Gpu& g, const std::vector<uint8_t>& p, const rig::Eye& e, const Place& s, double from, double to) {
    Fit f;
    const rig::Px a = rig::Where(g, e, s.centre - s.axes.line), b = rig::Where(g, e, s.centre + s.axes.line);
    const double dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy), nx = -dy / len, ny = dx / len;
    for (int i = 0; i <= 12; ++i) {
        const rig::Px c = rig::Where(g, e, s.centre + s.axes.line * static_cast<float>(from + (to - from) * i / 12));
        double sum = 0, at = 0, wide = 0;
        for (double k = -40; k <= 40; k += 0.25) {
            const int r = rig::Red(g, p, c.x + nx * k, c.y + ny * k);
            if (r > 127) wide += 0.25;
            if (r < 60) continue;
            sum += r;
            at += r * k;
        }
        if (sum <= 0) continue;
        ++f.places;
        f.wide += wide;
        f.off = std::max(f.off, std::fabs(at / sum));
    }
    if (f.places) f.wide /= f.places;
    return f;
}
double Light(const std::vector<uint8_t>& p) {
    double sum = 0;
    for (size_t i = 0; i < p.size(); i += 4) sum += p[i] + p[i + 1] + p[i + 2];
    return sum / static_cast<double>(p.size() / 4) / 3;
}

// A hall like the one of the recording: a dark ceiling, a floor with a blue grid, light at its end.
rig::Scene Hall(const rig::Gpu& g, const rig::Eye& e) {
    return rig::Make(g, e, [](V3 ray, V3 from, float rgb[3], float* metres) {
        const float t = ray.y < -1e-4f ? -from.y / ray.y : ray.y > 1e-4f ? (26 - from.y) / ray.y : 1e6f;
        if (t > 170) {
            rgb[0] = rgb[1] = 0.24f;
            rgb[2] = 0.27f;
            *metres = 170;
            return;
        }
        const V3 p = from + ray * t;
        const float fade = std::exp(-t / 80);
        if (ray.y > 0) {
            const bool beam = std::fmod(p.x + 600, 9.0f) < 1.6f;
            rgb[0] = rgb[1] = rgb[2] = beam ? 0.09f : 0.05f;
        } else {
            auto line = [&](float v) { return std::fabs(v / 6 - std::round(v / 6)) * 6 < 0.05f + 0.001f * t; };
            const bool on = line(p.x) || line(p.z);
            rgb[0] = 0.10f + (on ? 0.05f * fade : 0);
            rgb[1] = 0.11f + (on ? 0.25f * fade : 0);
            rgb[2] = 0.15f + (on ? 0.38f * fade : 0);
        }
        *metres = t;
    });
}

void Picture(const std::string& folder) {
    const bool debug = rig::Debug();
    rig::Gpu g;
    if (!rig::Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    SlashPass pass;
    const bool made = pass.Make(g.device.Get(), rig::kFormat, g.w, g.h);
    Check(made && pass.Fits(rig::kFormat, g.w, g.h) && !pass.Fits(rig::kFormat, g.w + 1, g.h) && pass.Room(SlashPass::kSlots) && !pass.Lost(), "the shaders compile and everything is made, once");
    if (!made) return;
    const Seat seat{{1403, 81, -912}, 0.6f};
    const V3 head = seat.Out({0, 9, 0});
    const rig::Eye eyes[2] = {EyeOf(head, seat.Ahead(), 0), EyeOf(head, seat.Ahead(), 0.53f)};
    const rig::Scene black = rig::Flat(g, 0, 0, 0);
    // The slash of a real swing, by the whole way it goes.
    auto cut = [&](float falls, float age) {
        Place p;
        Axes a;
        MakeAxes({std::cos(falls * kDeg), -std::sin(falls * kDeg), 0}, {0, 0, 1}, &a);
        p.axes = {seat.DirOut(a.line), seat.DirOut(a.normal), seat.DirOut(a.away)};
        p.centre = seat.Out({0.6f, 9, 9});
        p.age = age;
        p.number = 3;
        return p;
    };
    Config bare;
    bare.sparks = 0;
    {
        double worst = 0, eyesApart = 0;
        int least = 99;
        for (float falls : {0.0f, 30.0f, 75.0f, -50.0f}) {
            const Place p = cut(falls, 0.6f);  // the threads have gone
            double parallax[2] = {};
            for (int e = 0; e < 2; ++e) {
                const Fit f = FitLine(g, Draw(g, pass, black, eyes[e], {p}, bare), eyes[e], p, -4, 4);
                worst = std::max(worst, f.off);
                least = std::min(least, f.places);
                parallax[e] = rig::Where(g, eyes[e], p.centre).x;
            }
            eyesApart = std::max(eyesApart, parallax[0] - parallax[1]);
        }
        std::printf("      four angles, both eyes: the line is at most %.2f px off the maths; its middle is %.0f px apart between the eyes\n", worst, eyesApart);
        Check(least == 13 && worst < 1.0 && eyesApart > 15, "the line at the angle of the cut, in its place for each eye");
    }
    {
        // Thinner, then dimmer, then gone.
        double wide[4], light[5];
        int middle[5];
        const float ages[] = {0.03f, 0.12f, 0.35f, 0.7f, 0.89f};
        for (int i = 0; i < 5; ++i) {
            const Place p = cut(30, ages[i]);
            const std::vector<uint8_t> s = Draw(g, pass, black, eyes[0], {p}, bare);
            if (i < 4) wide[i] = FitLine(g, s, eyes[0], p, -5, 0).wide;
            light[i] = Light(s);
            const rig::Px c = rig::Where(g, eyes[0], p.centre);
            middle[i] = rig::Red(g, s, c.x, c.y);
        }
        std::printf("      %.0f px wide after 0.03 s, %.1f after 0.12, %.1f after 0.35; the picture's light %.2f %.2f %.2f %.2f %.3f\n", wide[0], wide[1], wide[2], light[0], light[1], light[2], light[3], light[4]);
        Check(wide[0] > 25 && wide[0] > 2 * wide[1] && wide[1] > wide[2] && wide[2] > 1 && light[0] > light[1] && light[1] > light[2] && light[2] > light[3] && light[3] > light[4] && light[4] < 0.05,
              "a broad sheet, then a line, then a hairline that goes out");
        std::printf("      its middle's red %d %d %d %d %d\n", middle[0], middle[1], middle[2], middle[3], middle[4]);
        Check(middle[0] > 240 && middle[1] > 240 && middle[2] > 150 && middle[3] < 0.7 * middle[2] && middle[3] > 25, "its middle is white at first and dims while it hangs");
        Place gone = cut(30, 0.9f);
        Check(Draw(g, pass, black, eyes[0], {gone}) == black.rgba && Draw(g, pass, black, eyes[0], {}) == black.rgba, "after its time, or with none: the picture is as it was");
        Place slow = cut(30, 1.0f);
        slow.life = 2.0f;
        Place same = cut(30, 0.45f);
        Check(Draw(g, pass, black, eyes[0], {slow}) == Draw(g, pass, black, eyes[0], {same}), "`last 2`: the same life, slower");
    }
    {
        // White in its middle, green beside it.
        const Place p = cut(30, 0.10f);
        const std::vector<uint8_t> s = Draw(g, pass, black, eyes[0], {p}, bare);
        const rig::Px c = rig::Where(g, eyes[0], p.centre), side = rig::Where(g, eyes[0], p.centre + p.axes.normal * 0.75f);
        auto at = [&](rig::Px q) { return &s[(static_cast<size_t>(q.y) * g.w + static_cast<size_t>(q.x)) * 4]; };
        const uint8_t *m = at(c), *n = at(side);
        std::printf("      after 0.1 s: its middle %d %d %d, 0.75 m beside it %d %d %d\n", m[0], m[1], m[2], n[0], n[1], n[2]);
        Check(m[0] > 240 && m[1] > 240 && m[2] > 240 && n[1] > n[0] + 15 && n[1] > n[2] && n[2] > n[0], "white, with a mint green glow");
    }
    {
        // The scene hides it; nothing gets darker.
        rig::Scene wall = rig::Flat(g, 0.3f, 0.3f, 0.3f);
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w / 2; ++x) wall.metres[static_cast<size_t>(y) * g.w + x] = 5;
        const Place p = cut(0, 0.2f);
        const std::vector<uint8_t> s = Draw(g, pass, wall, eyes[0], {p}), open = Draw(g, pass, wall, eyes[0], {p}, {}, false);
        const rig::Px l = rig::Where(g, eyes[0], p.centre - p.axes.line * 4), r = rig::Where(g, eyes[0], p.centre + p.axes.line * 3);
        int darker = 0;
        for (size_t i = 0; i < s.size(); ++i) darker += s[i] < wall.rgba[i];
        Check(rig::Red(g, s, l.x, l.y) < 90 && rig::Red(g, s, r.x, r.y) > 200 && rig::Red(g, open, l.x, l.y) > 200, "a wall before it hides it, where the scene's depth is known");
        Check(darker == 0, "no pixel is darker than it was");
    }
    {
        // The sparks: there, and the same ones in the same place of the world for both eyes.
        const Place p = cut(30, 0.2f);
        Config with;
        const std::vector<uint8_t> none = Draw(g, pass, black, eyes[0], {p}, bare), some = Draw(g, pass, black, eyes[0], {p}, with), again = Draw(g, pass, black, eyes[0], {p}, with);
        Place remote = p;  // so far away that both eyes see nearly the same
        remote.centre = seat.Out({0, 9, 300});
        remote.size = 30;
        remote.half = 300;
        const std::vector<uint8_t> left = Draw(g, pass, black, eyes[0], {remote}, with), right = Draw(g, pass, black, eyes[1], {remote}, with);
        double diff = 0, all = 0;
        for (size_t i = 0; i < left.size(); ++i) {
            diff += std::abs(left[i] - right[i]);
            all += left[i];
        }
        std::printf("      with sparks %.2f, without %.2f of light; far away the eyes differ by %.0f %%\n", Light(some), Light(none), diff / all * 100);
        Check(Light(some) > Light(none) * 1.15 && some == again && diff < 0.35 * all, "sparks, the same in both eyes and in each draw of a moment");
        Place touch = cut(30, 0.12f), air = touch;
        touch.touched = true;
        Check(Light(Draw(g, pass, black, eyes[0], {touch})) > Light(Draw(g, pass, black, eyes[0], {air})) * 1.02, "a touch flashes, and is still seen once the sheet has gone");
        Config dim;
        dim.light = 0;
        Check(Draw(g, pass, black, eyes[0], {touch}, dim) == black.rgba, "`light 0`: nothing");
    }
    {
        // Around the pilot, behind them, along the way they look, and nonsense: no holes, no storm of light, no error.
        const V3 r = seat.Right(), f = seat.Ahead(), u{0, 1, 0};
        struct Hard {
            const char* name;
            V3 centre, line, away;
            double most;
        };
        const Hard hard[] = {{"through the pilot's head", head, r, f, 60}, {"straight ahead from it", head + f * 5, f, u, 90}, {"far behind", head - f * 60, r, f, 0}, {"no number", {std::nanf(""), 0, 0}, r, f, 0}};
        for (const Hard& h : hard) {
            Place p = cut(0, 0.06f);
            p.centre = h.centre;
            MakeAxes(h.line, h.away, &p.axes);
            const double light = Light(Draw(g, pass, black, eyes[0], {p}));
            std::printf("      %s: light %.1f\n", h.name, light);
            Check(light <= h.most, h.name);
        }
        // Three at once.
        Place a = cut(30, 0.3f), b = cut(120, 0.2f), c = cut(0, 0.5f);
        b.number = 4;
        c.number = 5;
        const std::vector<uint8_t> three = Draw(g, pass, black, eyes[0], {a, b, c}, bare);
        Check(FitLine(g, three, eyes[0], a, -4, -2).places == 13 && FitLine(g, three, eyes[0], b, -4, -2).places == 13 && FitLine(g, three, eyes[0], c, -4, -2).places == 13, "three at once, each in its place");
    }
    Check(pass.GpuMs() > 0, "the timers work");
    {
        // The GPU behind: nobody waits.
        rig::ComPtr<ID3D12Fence> gate;
        g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
        rig::Show(g, black);
        g.queue->Wait(gate.Get(), 1);
        const Place p = cut(30, 0.2f);
        blade::EyePicture e;
        e.image = g.image.Get();
        e.eye = eyes[0];
        int drawn = 0;
        for (int i = 0; i < SlashPass::kSlots + 2; ++i) drawn += pass.Draw(g.queue.Get(), e, &p, 1, {});
        const bool room = pass.Room(2), idle = pass.WaitIdle(10);
        gate->Signal(1);
        Check(drawn == SlashPass::kSlots && !room && !idle && pass.WaitIdle(60000) && pass.Room(2), "the GPU behind: refused, never waited for");
    }
    if (!folder.empty()) {
        rig::Gpu b;
        b.w = 860;
        b.h = 484;  // the recording's panels
        SlashPass big;
        if (rig::Open(b, true) && big.Make(b.device.Get(), rig::kFormat, b.w, b.h)) {
            const rig::Eye e = EyeOf(head, seat.Ahead() + V3{0, -0.02f, 0}, 0, 0.75f, 0.75f * 860 / 484);
            const rig::Scene hall = Hall(b, e);
            std::vector<std::vector<uint8_t>> row;
            int n = 0;
            for (float age : {0.02f, 0.06f, 0.10f, 0.15f, 0.20f, 0.30f, 0.40f, 0.55f, 0.75f}) {
                row.push_back(Draw(b, big, hall, e, {cut(30, age)}));
                if (row.size() == 3) {
                    rig::WriteRow(folder + "/slash_" + std::to_string(++n) + ".png", b, row);
                    row.clear();
                }
            }
            Place touch = cut(-35, 0.12f);
            touch.touched = true;
            Place up = cut(90, 0.12f);
            row = {Draw(b, big, hall, e, {touch}), Draw(b, big, hall, e, {up}), Draw(b, big, hall, e, {cut(0, 0.12f)})};
            rig::WriteRow(folder + "/slash_4_other_angles.png", b, row);
            // A stab, a little to the left of where one looks and below the eyes: in the air, and into something.
            for (const bool hit : {false, true}) {
                row.clear();
                for (float age : {0.03f, 0.08f, 0.15f, 0.25f, 0.4f, 0.6f}) {
                    Place s = cut(0, age);
                    MakeAxes(seat.Ahead() + seat.Right() * 0.12f + V3{0, 0.05f, 0}, {0, 1, 0}, &s.axes);
                    s.centre = seat.Out({-0.6f, 7.9f, 10.5f});
                    s.half = 6;
                    s.stab = true;
                    s.touched = hit;
                    row.push_back(Draw(b, big, hall, e, {s}));
                    if (row.size() == 3) {
                        rig::WriteRow(folder + (hit ? "/slash_6_stab_hit_" : "/slash_5_stab_air_") + (age < 0.2f ? "1" : "2") + ".png", b, row);
                        row.clear();
                    }
                }
            }
        }
    }
    pass.Release();
    Check(!pass.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()) && pass.Make(g.device.Get(), rig::kFormat, 640, 480), "let go of cleanly, and made again");
    pass.Release();
    Check(rig::Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer on this PC: nothing reported");
}

// The time on the PC's own card at the eyes' largest size.
void Cost() {
    rig::Gpu g;
    g.w = 2944;
    g.h = 3216;
    SlashPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) {
        std::printf("no graphics card to time it on\n");
        return;
    }
    const rig::Eye e = EyeOf({0, 9, 0}, {0, 0, 1}, 0, 0.8f, 0.75f);
    rig::Show(g, rig::Flat(g, 0.2f, 0.2f, 0.2f, 60));
    for (float age : {0.02f, 0.06f, 0.12f, 0.3f, 0.6f}) {
        Place p[2];
        p[0].axes = GameAxes();
        p[0].centre = {0.6f, 8.5f, 9};
        p[0].age = age;
        p[0].number = 1;
        p[0].touched = true;
        p[1] = p[0];
        p[1].number = 2;
        p[1].axes = GameAxes(-40);
        double ms[2];
        for (int n = 1; n <= 2; ++n) {
            blade::EyePicture to;
            to.image = g.image.Get();
            to.eye = e;
            to.lens = rig::kLens;
            to.depth = g.depth.Get();
            to.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            to.timed = true;
            for (int i = 0; i < 1500;) {  // without a pause, or the card slows its clock down
                if (!pass.Room(1)) {
                    YieldProcessor();
                    continue;
                }
                pass.GpuMs();
                pass.Draw(g.queue.Get(), to, p, n, {});
                ++i;
            }
            pass.WaitIdle(5000);
            ms[n - 1] = 2 * pass.GpuMs();
        }
        std::printf("%.2f s old, %ux%u an eye: GPU ms for both eyes: one %.3f, two at once %.3f\n", static_cast<double>(age), g.w, g.h, ms[0], ms[1]);
    }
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
    Cuts();
    Life();
    Words();
    Carried();
    Picture(folder);
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
