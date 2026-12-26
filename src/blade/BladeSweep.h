#pragma once

// What a swing of the blade cuts (docs/BLADE.md "The hits"): the beam's sweep since the last look against upright capsules,
// and the book of who was hit how much. Pure (no Windows or game code): blade_sweep_selftest. A namespace of its own:
// the other parts of the blade have vectors and helpers with the same names.
//
// The sweep is made in the body's own frame (the body's travel taken out of the blade's), so a target that boosts by at
// 200 m/s is met where it really was: at 45 looks a second it moves 4.4 m between two. The beam turns about its root
// (never the straight line between two tips, which would cut the corner of a fast swing). The first touch is found by
// stepping ahead by what is surely free: no point of the beam moves further than Reach() in the whole sweep, so a gap of
// g metres cannot close in less than g / Reach() of it. Nothing is stepped over, whatever the speed.
//
// Two rules (docs/GAME-SWORD.md). `rules swing`: a counted swing cuts, a blade held still at the most smoulders (HitBook::Step).
// `rules contact`: what cuts is how fast the blade meets the body, whoever makes the movement (Force, HitBook::Touch); once it has gone
// in with force it burns there until it comes out.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeTypes.h"

namespace rv::blade::hits {

inline P3 operator+(P3 a, P3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline P3 operator-(P3 a, P3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline P3 operator*(P3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Len(P3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(P3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// ---- The sweep ---------------------------------------------------------------------------------------------------------

// A body that can be cut: a capsule standing on `now` (its place, at the feet), and where that was at the blade's `before`.
struct Body {
    P3 before, now;
    float radius = 3.5f;
    float height = 10.0f;
};

// The beam then and now. `swept` false: only where it is now (it was not there before, or it jumped).
struct Stroke {
    P3 rootBefore, tipBefore, root, tip;
    float half = 0.2f;  // half its width
    bool swept = false;
};

struct Contact {
    bool hit = false;
    float when = 0;    // 0..1 of the sweep: the first touch
    float depth = 0;   // 0 grazed .. 1 through the middle
    P3 at;             // on the beam, in the world, at the deepest
    P3 in;             // ... and where the beam goes into the body, toward its root: the wound the pilot sees (sparks/)
    float along = 0;   // metres from the root: the beam's place that met the body first
    P3 inward;         // unit, from there to the body's middle line; nothing: it is on it
    float within = 0;  // ... and how deep it was there already: 0 on the hull .. 1 on the middle line
};

inline constexpr float kTouch = 0.02f;       // metres: nearer than this is a touch
inline constexpr int kMostSteps = 256;
inline constexpr float kMostTurn = 2.1f;     // radians between two looks (120 degrees): more is a jump, not a swing
inline constexpr float kMostSpeed = 500.0f;  // m/s of the root: more is a jump (the fastest boost seen is 229)
inline constexpr uint64_t kMostGapMs = 150;  // between two looks: longer and what was in between is not known

// The nearest points of the segments p0-p1 and q0-q1: their distance, and how far along each.
inline float SegmentGap(P3 p0, P3 p1, P3 q0, P3 q1, float* s, float* t) {
    const P3 u = p1 - p0, v = q1 - q0, w = p0 - q0;
    const float a = Dot(u, u), b = Dot(u, v), c = Dot(v, v), d = Dot(u, w), e = Dot(v, w);
    const float den = a * c - b * b;
    float ps = 0, qt = 0;
    if (a <= 1e-9f && c <= 1e-9f) {
        // Two points.
    } else if (a <= 1e-9f) {
        qt = std::clamp(e / c, 0.0f, 1.0f);
    } else if (c <= 1e-9f) {
        ps = std::clamp(-d / a, 0.0f, 1.0f);
    } else {
        ps = den > 1e-6f * a * c ? std::clamp((b * e - c * d) / den, 0.0f, 1.0f) : 0.0f;
        qt = (b * ps + e) / c;
        if (qt < 0) {
            qt = 0;
            ps = std::clamp(-d / a, 0.0f, 1.0f);
        } else if (qt > 1) {
            qt = 1;
            ps = std::clamp((b - d) / a, 0.0f, 1.0f);
        }
    }
    if (s) *s = ps;
    if (t) *t = qt;
    return Len((p0 + u * ps) - (q0 + v * qt));
}

namespace detail {
// The beam during its sweep, in the frame of a body: the root goes straight, the beam turns evenly about it.
class Path {
public:
    Path(const Stroke& k, const Body& b) {
        r1_ = k.root - b.now;
        const P3 d1 = k.tip - k.root;
        len1_ = Len(d1);
        dir1_ = len1_ > 1e-6f ? d1 * (1 / len1_) : P3{0, 0, 1};
        r0_ = r1_;
        dir0_ = dir1_;
        len0_ = len1_;
        if (k.swept) {
            r0_ = k.rootBefore - b.before;
            const P3 d0 = k.tipBefore - k.rootBefore;
            len0_ = Len(d0);
            if (len0_ > 1e-6f) dir0_ = d0 * (1 / len0_);
        }
        turn_ = std::acos(std::clamp(Dot(dir0_, dir1_), -1.0f, 1.0f));
        const P3 side = dir1_ - dir0_ * Dot(dir0_, dir1_);
        const float n = Len(side);
        if (n > 1e-5f) side_ = side * (1 / n);
        else turn_ = 0;
        reach_ = Len(r1_ - r0_) + std::max(len0_, len1_) * turn_ + std::fabs(len1_ - len0_);
    }
    float Reach() const { return reach_; }
    void At(float t, P3* root, P3* tip) const {
        *root = r0_ + (r1_ - r0_) * t;
        const float a = turn_ * t, len = len0_ + (len1_ - len0_) * t;
        const P3 dir = turn_ > 0 ? dir0_ * std::cos(a) + side_ * std::sin(a) : dir1_;
        *tip = *root + dir * len;
    }

private:
    P3 r0_, r1_, dir0_, dir1_, side_;
    float len0_ = 0, len1_ = 0, turn_ = 0, reach_ = 0;
};
}  // namespace detail

inline Contact Cut(const Stroke& k, const Body& b) {
    Contact c;
    if (!Finite(k.root) || !Finite(k.tip) || !Finite(b.now) || !(b.radius > 0) || !(b.height > 0)) return c;
    if (k.swept && (!Finite(k.rootBefore) || !Finite(k.tipBefore) || !Finite(b.before))) return c;
    const detail::Path path(k, b);
    // The capsule's axis; a body wider than it is high is a sphere at its middle.
    const float r = b.radius;
    const float low = std::min(r, b.height * 0.5f), high = std::max(b.height - r, b.height * 0.5f);
    const P3 q0{0, low, 0}, q1{0, high, 0};
    const float touch = r + std::max(k.half, 0.0f);
    auto gap = [&](float t, P3* on) {
        P3 root, tip;
        path.At(t, &root, &tip);
        float s = 0;
        const float g = SegmentGap(root, tip, q0, q1, &s, nullptr);
        if (on) *on = root + (tip - root) * s;
        return g;
    };
    const float reach = path.Reach();
    float t = 0;
    bool touched = false;
    for (int i = 0; i < kMostSteps; ++i) {
        const float g = gap(t, nullptr);
        if (g <= touch + kTouch) {
            touched = true;
            break;
        }
        if (t >= 1 || reach <= 1e-6f) break;
        t = std::min(1.0f, t + std::max(g - touch, kTouch) / reach);
    }
    if (!touched) return c;
    c.hit = true;
    c.when = t;
    {
        P3 root, tip;
        path.At(t, &root, &tip);
        float s = 0, q = 0;
        const float g = SegmentGap(root, tip, q0, q1, &s, &q);
        c.along = Len(tip - root) * s;
        if (g > 1e-3f) c.inward = ((q0 + (q1 - q0) * q) - (root + (tip - root) * s)) * (1 / g);
        c.within = std::clamp(1 - g / touch, 0.0f, 1.0f);
    }
    // How deep it went from there on: looks a quarter of the body apart.
    const int looks = std::clamp(static_cast<int>(std::ceil(reach * (1 - t) / (0.25f * r))), 1, 64);
    float least = 1e9f, at = t;
    P3 on;
    for (int i = 0; i <= looks; ++i) {
        const float x = t + (1 - t) * static_cast<float>(i) / static_cast<float>(looks);
        P3 p;
        const float g = gap(x, &p);
        if (g < least) {
            least = g;
            at = x;
            on = p;
        }
    }
    c.depth = std::clamp(1 - least / touch, 0.0f, 1.0f);
    const P3 place = k.swept ? b.before + (b.now - b.before) * at : b.now;
    c.at = on + place;
    // A line only goes further from a round body once it has come out of it: halve the way from the deepest place to the root.
    P3 inside = on, outside, tip;
    path.At(at, &outside, &tip);
    if (SegmentGap(outside, outside, q0, q1, nullptr, nullptr) <= touch) inside = outside;  // the root itself is in it
    for (int i = 0; i < 10; ++i) {
        const P3 m = (inside + outside) * 0.5f;
        (SegmentGap(m, m, q0, q1, nullptr, nullptr) <= touch ? inside : outside) = m;
    }
    c.in = inside + place;
    return c;
}

// ---- From one look to the next ---------------------------------------------------------------------------------------

// The stroke since the blade was last looked at. Our own last look counts, not the blade's word for the frame before: when
// a frame was missed, that frame's part of the swing is in here too. It starts again after a gap or a jump: the blade went
// out, the controller was lost and found, the AC was put elsewhere.
class StrokeTracker {
public:
    // False: there is no lit blade to cut with. `restarted`: nothing is swept this time, so bodies' old places are void.
    bool Next(const Blade& b, float half, Stroke* out, bool* restarted) {
        *restarted = true;
        if (!b.there || !b.on || b.lit < 0.5f || !Finite(b.root) || !Finite(b.tip)) {
            have_ = false;
            return false;
        }
        Stroke s;
        s.root = b.root;
        s.tip = b.tip;
        s.half = half;
        if (have_ && b.tickMs >= tick_ && b.tickMs - tick_ <= kMostGapMs) {
            const float dt = std::max(static_cast<float>(b.tickMs - tick_), 1.0f) / 1000;
            const P3 d0 = tip_ - root_, d1 = b.tip - b.root;
            const float n = Len(d0) * Len(d1);
            const bool turned = n > 1e-6f && std::acos(std::clamp(Dot(d0, d1) / n, -1.0f, 1.0f)) > kMostTurn;
            // The clock ticks in 16 ms steps: one more step's travel is no jump.
            if (!turned && Len(b.root - root_) <= kMostSpeed * (dt + 0.016f)) {
                s.rootBefore = root_;
                s.tipBefore = tip_;
                s.swept = true;
                *restarted = false;
            }
        }
        have_ = true;
        root_ = b.root;
        tip_ = b.tip;
        tick_ = b.tickMs;
        *out = s;
        return true;
    }
    void Reset() { have_ = false; }

private:
    bool have_ = false;
    P3 root_, tip_;
    uint64_t tick_ = 0;
};

// ---- The force of a touch ----------------------------------------------------------------------------------------------

// Where the blade and one body were at the looks of the last moments: how fast a place of the blade goes into that body.
//
// Not from one frame to the next. The game moves the AC by its own steps and the picture has its own beat: of 5088 frames of plain walking (15 to
// 36 m/s, the owner's flights) single ones measured up to 90 m/s, and over 60 ms none more than 48. A boost loses nothing by it: it has the whole
// way to the body behind it.
inline constexpr float kForceTime = 0.060f;   // s: the way of at least so long
inline constexpr float kForceLeast = 0.025f;  // s: so much must be known, right after the sword is out
inline constexpr float kForceMost = 0.25f;    // s: an older look says nothing

struct BeamAt {
    double at = -1;  // s, Blade::at
    P3 root, dir;    // `dir` unit
};
template <class T, int N>
struct Past {
    T last[N];
    uint32_t put = 0;
    void Add(const T& v) { last[put++ % N] = v; }
    void Clear() { put = 0; }
    int Count() const { return static_cast<int>(std::min<uint32_t>(put, N)); }
    const T& Back(int i) const { return last[(put - 1 - static_cast<uint32_t>(i)) % N]; }  // 0: the newest
};
inline constexpr int kPast = 24;  // looks: 0.2 s at 120 a second
struct BodyAt {
    double at = -1;
    P3 place;
};
using BeamPast = Past<BeamAt, kPast>;
using BodyPast = Past<BodyAt, kPast>;

struct Force {
    bool known = false;
    float into = 0;  // m/s of the way in: straight at the body's middle on its hull, and the deeper the blade is, the more every way counts
                     // that leads through the body, across the blade or ahead along it. Drawn straight back it cuts nothing
    P3 way;          // m/s, the blade through the body, as the world sees it when it runs at its own speed
};
// `world`: how fast the world runs. In slow motion its places move slower than they would, and the arm is as much faster against them.
inline Force ForceOf(const BeamPast& beam, const BodyPast& body, const Contact& c, float world) {
    Force f;
    if (!beam.Count() || !body.Count() || beam.Back(0).at != body.Back(0).at) return f;
    const BeamAt& now = beam.Back(0);
    // The youngest look both were in that is old enough; else the oldest there is.
    int a = -1, b = -1;
    for (int i = 1, j = 1; i < beam.Count(); ++i) {
        const double age = now.at - beam.Back(i).at;
        if (!(age > 0) || age > kForceMost) break;
        while (j < body.Count() && body.Back(j).at > beam.Back(i).at) ++j;
        if (j >= body.Count()) break;
        if (body.Back(j).at != beam.Back(i).at) continue;
        a = i;
        b = j;
        if (age >= kForceTime) break;
    }
    if (a < 0) return f;
    const float dt = static_cast<float>(now.at - beam.Back(a).at);
    if (dt < kForceLeast) return f;
    auto place = [&](const BeamAt& k, P3 where) { return k.root + k.dir * c.along - where; };
    const P3 v = (place(now, body.Back(0).place) - place(beam.Back(a), body.Back(b).place)) * (1 / dt);
    if (!Finite(v) || Len(v) > kMostSpeed) return f;  // one of the two was put elsewhere
    f.known = true;
    f.way = v * (1 / std::clamp(world, 0.1f, 1.0f));
    const float ahead = Dot(f.way, now.dir), on = std::max(ahead, 0.0f);
    const P3 across = f.way - now.dir * ahead;
    f.into = std::max(Dot(f.way, c.inward), c.within * std::sqrt(Dot(across, across) + on * on));
    return f;
}

// ---- Who was hit, and for how much -------------------------------------------------------------------------------------

struct HitRules {
    float full = 4000;        // AP: a full swing through the middle
    float least = 0.25f;      // of it: the lightest swing's graze
    float swingFrom = 0.02f;  // Blade::swing over this is a swing; under it the blade is held still
    uint32_t againMs = 300;   // a new swing hits the same body again after this
    float burn = 0.05f;       // of the full hit, a second: a still blade that touches
    // `rules contact` alone:
    float contact = 0.65f;    // of a full swing's: the hardest contact through the middle
    float from = 50, hard = 120;  // m/s into the body: the least that cuts, and what counts as a full swing
    uint32_t restMs = 500;    // out of a body for so long, and a contact cuts it anew
};

// A cut's share of the full hit: harder with the swing, and with how deep it goes.
inline float CutShare(const HitRules& r, float swing, float depth) {
    const float s = std::clamp(swing, 0.0f, 1.0f), d = std::clamp(depth, 0.0f, 1.0f);
    return r.least + (1 - r.least) * s * (0.5f + 0.5f * d);
}

// `rules contact`: of the burn's whole. Even a tip burns, but the middle more than twice as fast.
inline float BurnShare(float depth) { return 0.4f + 0.6f * std::clamp(depth, 0.0f, 1.0f); }

enum class HitKind : uint8_t { None, Cut, Deeper, Burn };
inline const char* KindText(HitKind k) {
    switch (k) {
        case HitKind::Cut: return "cut";
        case HitKind::Deeper: return "deeper";
        case HitKind::Burn: return "burn";
        case HitKind::None: break;
    }
    return "none";
}
struct HitPay {
    HitKind kind = HitKind::None;
    float share = 0;  // of the full hit, the swing's so far
    int ap = 0;       // to take now
    bool contact = false;  // `rules contact`: this blow is the contact's, not a swing's
    float level = 0;       // ... 0..1 how hard it is, as Blade::swing
    float seconds = 0;     // ... Burn: in there for so long
    int burnt = 0;         // ... and AP so far, with this
};
// `rules contact`: the blade has left a body. For the log.
struct Leaving {
    bool any = false;
    bool open = false;     // it was in with force, and burnt; else it only lay on it
    float seconds = 0;     // since it went in, or since it touched
    float most = -1;       // m/s: the fastest it went in meanwhile; under 0: that was never known
    int burnt = 0;         // AP
};

// One blade's book. A swing hits a body once; while the cut goes on and gets deeper or faster, the rest up to the better
// share is taken too, so a swing never takes more than one full hit, however many frames it lasts.
class HitBook {
public:
    static constexpr int kMost = 32;

    // One body, each look, touched or not. `id` is the body's handle, never 0.
    HitPay Step(const HitRules& r, const Blade& b, uint64_t id, const Contact& c, float dt, uint64_t nowMs) {
        HitPay p;
        if (!c.hit) return p;
        Line& l = Of(id, nowMs);
        l.seen = nowMs;
        if (b.swing > r.swingFrom) {
            const float share = CutShare(r, b.swing, c.depth);
            if (l.cut && l.swing == b.swings) {
                p.kind = HitKind::Deeper;
                p.share = std::max(share, l.paid);
            } else if (!l.cut || nowMs - l.at >= r.againMs) {
                const uint32_t was = l.cut ? l.swing : 0;
                l = Line{id, nowMs, nowMs, b.swings, true, 0, 0, 0};
                l.before = was;
                p.kind = HitKind::Cut;
                p.share = share;
            } else {
                return p;  // the same stroke, counted anew
            }
            l.paid = p.share;
            const int whole = static_cast<int>(std::lround(p.share * std::max(r.full, 0.0f)));
            p.ap = std::max(whole - l.took, 0);
            l.took = std::max(whole, l.took);
            if (!p.ap) p.kind = HitKind::None;
            return p;
        }
        // Held still in it: a little at a time, whole points only. A long look apart burns no more than a tenth of a second.
        l.burnt += std::max(r.full, 0.0f) * std::max(r.burn, 0.0f) * std::clamp(dt, 0.0f, 0.1f);
        const float whole = std::floor(l.burnt);
        if (whole >= 1) {
            l.burnt -= whole;
            p.kind = HitKind::Burn;
            p.ap = static_cast<int>(whole);
        }
        return p;
    }
    // A swing that carried the AC to the body lands as it gets there (push/SwordPush.cpp), wherever the blade is by then: a
    // cut through the middle at that swing's best (`level`, Blade::swing). False: the blade's own sweep had it in that swing
    // already. The same swing again, stronger by now, pays the difference; and a sweep of it after this does, too. So a
    // swing never takes more than one full hit from a body, however it hits.
    bool Land(const HitRules& r, uint32_t swing, float level, uint64_t id, uint64_t nowMs, HitPay* p) {
        *p = HitPay{};
        Line& l = Of(id, nowMs);
        l.seen = nowMs;
        const float share = CutShare(r, level, 1);
        const float full = std::max(r.full, 0.0f);
        if (l.cut && l.swing != swing && static_cast<int32_t>(l.swing - swing) > 0) {
            // A later swing has cut it since: that one's line stays.
            if (l.before == swing) return false;
            l.before = swing;
            p->kind = HitKind::Cut;
            p->share = share;
            p->ap = static_cast<int>(std::lround(share * full));
            return true;
        }
        const bool more = l.cut && l.swing == swing;
        if (more && !l.landed && !(l.contact && l.before != swing)) return false;  // (`rules contact`: on the way there it only touched)
        if (!more) {
            const uint32_t was = l.cut ? l.swing : 0;
            const Wound w = l.w;  // the blade is where it was
            const float burnt = w.open ? l.burnt : 0.0f;
            l = Line{id, nowMs, nowMs, swing, true, 0, 0, burnt};
            l.before = was;
            l.landed = true;
            l.w = w;
        }
        p->share = l.paid = std::max(share, l.paid);
        const int whole = static_cast<int>(std::lround(p->share * full));
        p->ap = std::max(whole - l.took, 0);
        l.took = std::max(whole, l.took);
        p->kind = !p->ap ? HitKind::None : more ? HitKind::Deeper : HitKind::Cut;
        return true;
    }
    // `rules contact`. One body the blade touches, each look. `force`: how it goes in now. `dt`: seconds the world has gone on since the last look.
    //
    // A blow is a counted swing's cut, or a contact over `from`: once for each time the blade goes in, the better share of what it gets to
    // while it is in there. A swing always cuts anew (after `again`). A contact only when the blade was out of the body for `restMs`: a hand
    // that shakes in and out saws nothing. A contact and a swing within kOneBlowMs are one blow, the greater of the two: a boost with a cut in
    // it, or a lunge that is there before the swing lands (Land).
    //
    // Under `from` nothing is taken, however deep a slow push gets; the moment it is fast enough it goes in, from wherever it is by then.
    // Once in, it burns, whatever it does, until it is out (Leave): by the depth, in steps of a tenth of a second. A pause between two looks
    // is none of its business: the game stood still, and the blade is where it was.
    static constexpr uint32_t kOneBlowMs = 400;
    static constexpr uint32_t kBurnMs = 100;
    HitPay Touch(const HitRules& r, const Blade& b, uint64_t id, const Contact& c, const Force& force, float dt, uint64_t nowMs) {
        HitPay p;
        if (!c.hit) return p;
        Line& l = Of(id, nowMs);
        l.seen = nowMs;
        if (!l.w.touches) {
            l.w.touches = true;
            l.w.touchedAt = nowMs;
            l.w.most = -1;
        }
        if (force.known) l.w.most = std::max({l.w.most, 0.0f, force.into});
        const bool swings = b.swing > r.swingFrom, forced = force.known && force.into >= r.from;
        const float level = forced ? std::clamp((force.into - r.from) / std::max(r.hard - r.from, 1.0f), 0.0f, 1.0f) : 0.0f;
        const float bySwing = swings ? CutShare(r, b.swing, c.depth) : 0.0f, byForce = forced ? r.contact * CutShare(r, level, c.depth) : 0.0f;
        const uint64_t since = l.cut ? nowMs - l.at : ~0ull;
        bool blow = false, more = false;
        if (swings) {
            if (l.cut && l.swing == b.swings) {
                more = true;
            } else if (l.cut && l.contact && l.w.open && since < kOneBlowMs) {  // the contact was this swing's beginning
                more = true;
                l.before = l.swing;
                l.swing = b.swings;
                l.contact = false;
            } else {
                blow = since >= r.againMs;
            }
        }
        if (forced && !blow && !more) {
            more = l.w.open && l.contact;
            blow = !l.w.open && since >= r.restMs && (!l.w.shutAt || nowMs - l.w.shutAt >= r.restMs);
        }
        if ((swings || forced) && !l.w.open) {
            l.w.open = true;
            l.w.openedAt = l.w.burnAt = nowMs;
            l.burnt = 0;
            l.w.burntAp = 0;
            l.w.way = force.way;
        } else if (l.w.open) {
            l.burnt += std::max(r.full, 0.0f) * std::max(r.burn, 0.0f) * BurnShare(c.depth) * std::clamp(dt, 0.0f, 0.1f);
        }
        if (blow) {
            const uint32_t was = l.cut ? l.swing : 0;
            l.at = nowMs;
            l.swing = b.swings;
            l.cut = true;
            l.contact = !swings;
            l.landed = false;
            l.before = was;
            l.paid = 0;
            l.took = 0;
        }
        p.contact = l.contact;
        if (blow || more) {
            p.share = l.paid = std::max({bySwing, byForce, l.paid});
            p.level = std::max(swings ? std::clamp(b.swing, 0.0f, 1.0f) : 0.0f, level);
            const int whole = static_cast<int>(std::lround(p.share * std::max(r.full, 0.0f)));
            p.ap = std::max(whole - l.took, 0);
            l.took = std::max(whole, l.took);
            if (p.ap) {
                p.kind = blow ? HitKind::Cut : HitKind::Deeper;
                return p;
            }
        }
        if (l.w.open && nowMs - l.w.burnAt >= kBurnMs && l.burnt >= 1) {
            p.kind = HitKind::Burn;
            p.share = BurnShare(c.depth);
            p.level = 0.5f;
            p.ap = static_cast<int>(l.burnt);
            l.burnt -= static_cast<float>(p.ap);
            l.w.burntAp += p.ap;
            l.w.burnAt = nowMs;
            p.seconds = static_cast<float>(nowMs - l.w.openedAt) / 1000;
            p.burnt = l.w.burntAp;
        }
        return p;
    }
    // It does not touch that body now: whatever was open is shut, and the burn over at once.
    Leaving Leave(uint64_t id, uint64_t nowMs) {
        Leaving g;
        for (Line& l : lines_) {
            if (l.id != id || !l.w.touches) continue;
            g.any = true;
            g.open = l.w.open;
            g.seconds = static_cast<float>(nowMs - (l.w.open ? l.w.openedAt : l.w.touchedAt)) / 1000;
            g.most = l.w.most;
            g.burnt = l.w.open ? l.w.burntAp : 0;
            Out(&l, nowMs);
        }
        return g;
    }
    // Whether it burns in that body, and the way it went in, m/s.
    bool Open(uint64_t id, P3* way = nullptr) const {
        for (const Line& l : lines_) {
            if (l.id != id || !l.w.open) continue;
            if (way) *way = l.w.way;
            return true;
        }
        return false;
    }
    void Reset() {
        for (Line& l : lines_) l = Line{};
    }

private:
    // `rules contact`: the blade in one body.
    struct Wound {
        bool touches = false;  // it is on it or in it
        bool open = false;     // ... and went in with force: it burns
        uint64_t touchedAt = 0, openedAt = 0, burnAt = 0, shutAt = 0;  // ms
        float most = -1;       // m/s: the fastest it went in, this time; under 0: not known
        int burntAp = 0;       // this time
        P3 way;                // m/s, as it went in
    };
    struct Line {
        uint64_t id = 0, seen = 0, at = 0;
        uint32_t swing = 0;
        bool cut = false;
        float paid = 0;
        int took = 0;
        float burnt = 0;
        uint32_t before = 0;   // the swing that cut it before this one
        bool landed = false;   // this one's cut was Land's
        bool contact = false;  // `rules contact`: the last blow was a contact's
        Wound w;
    };
    static void Out(Line* l, uint64_t ms) {
        if (l->w.open) l->w.shutAt = ms;
        l->w.touches = l->w.open = false;
        l->burnt = 0;
    }
    // The body's line, or the one longest unused.
    Line& Of(uint64_t id, uint64_t nowMs) {
        Line* old = &lines_[0];
        for (Line& l : lines_) {
            if (l.id == id) return l;
            if (l.seen < old->seen) old = &l;
        }
        *old = Line{id, nowMs, 0, 0, false, 0, 0, 0};
        return *old;
    }
    Line lines_[kMost];
};

}  // namespace rv::blade::hits
