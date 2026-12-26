#pragma once

// How the pieces of a killed enemy move (docs/WRECK.md "The break and the motion"): Broken and Death in, a Rigid a piece and frame out.
//
//   PieceMotion m;  m.Begin(broken, death, body.origin, config, ground, user);
//   m.Step(worldDt);          // each frame, with the WORLD's step: in slow motion they fall slowly too
//   m.Now()[piece]            // where to draw it; m.Over(): nothing of it is left
//
//   Sword  a beat as if nothing had happened; the upper part slides along the cut, the way the blade went and downhill, tips over its
//          edge and falls; the legs stand a moment, then their joints give way. An upright cut: the halves peel apart.
//   Stab   it stands, then folds from the knees up.
//   Gun    the pieces fly away from the shot, the light ones far, the torso hardly.
//
// Rigid bodies by extended position based dynamics (M. Mueller et al., "Detailed Rigid Body Simulation with Extended Position Based
// Dynamics", Computer Graphics Forum 39(8), 2020), as in Genko: Fallen Tsushima's Ragdoll.h and BodyPieces.h (endynamoo/tsushimavr, MIT,
// same author, commit 172b4d2d); the code is new. A piece lands on its outermost points (Piece::hull), its inertia is its box's. Two
// halves of a clean cut rest on each other's faces and slide there; other pieces meet box against box, once they have been apart.
//
// Steps of 1/240 s of the world whatever the frame rate, so the same death falls the same way at 30 and at 144 frames; what is shown
// lies between the last two steps. Metres, real gravity: a mech of eight metres falls slowly to the eye, and should.
//
// Pure, one thread, no allocation after Begin: wreck_motion_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "wreck/PieceConfig.h"
#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

// The ground under a place, both from Body::origin: its height there and its normal (up). False: not known there; the enemy's own feet
// give the height then, unless it was flying. GroundTrail.h has one for the game.
using GroundFn = bool (*)(void* user, V3 at, float* height, V3* normal);

class PieceMotion {
public:
    static constexpr double kStep = 1.0 / 240;
    static constexpr int kPoints = 20;   // of a piece
    static constexpr float kLongest = 0.1f;  // s: a longer frame is a hitch, and is cut short

    bool Begin(const Broken& b, const Death& d, V3 origin, const PieceConfig& c, GroundFn ground = nullptr, void* user = nullptr) {
        *this = PieceMotion{};
        c_ = c;
        ground_ = ground;
        user_ = user;
        const size_t n = b.pieces.size();
        if (!n) return false;
        feet_ = Finite(d.place) ? d.place.y - origin.y : 0;
        if (!(std::fabs(feet_) < 1000)) feet_ = 0;
        // Killed in the air over ground nobody knows: it falls out of sight rather than onto a floor that is not there.
        if (d.flying) feet_ -= kNoGround;
        dice_ = Dice(d.handle ^ 0x5EED);
        Solids(b);
        Links(b);
        Faces(b);
        Start(b, d, origin);
        for (Solid& s : s_) s.shownX = s.x, s.shownQ = s.q;
        near_.assign(n * n, 0);
        // Pieces that lie in each other from the start pass through each other until they have been apart.
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j < n; ++j) near_[i * n + j] = kTogether;
        contacts_.reserve(n * kPoints + 256);
        Show(1);
        return true;
    }

    void Step(float worldDt) {
        if (s_.empty()) return;
        if (!(worldDt > 0)) worldDt = 0;
        time_ += std::min(worldDt, kLongest);
        while (static_cast<double>(steps_ + 1) * kStep <= time_ + 1e-7) {
            ++steps_;
            Inner();
        }
        Show(static_cast<float>((time_ - static_cast<double>(steps_) * kStep) / kStep));
    }

    const std::vector<Rigid>& Now() const { return out_; }
    double Age() const { return time_; }                                       // the world's seconds since the death
    bool Asleep() const { return awake_ == 0 && steps_ > 0; }                  // nothing moves
    bool Over() const { return c_.life > 0 && time_ > c_.life + c_.sink; }     // sunk away: let them go
    int Awake() const { return awake_; }
    int Contacts() const { return static_cast<int>(contacts_.size()); }
    V3 Speed(int piece) const { return s_[static_cast<size_t>(piece)].v; }
    // For the tests: how deep the deepest point lies under the ground, and how far the widest joint gapes.
    float Deepest() const {
        float d = 0;
        for (const Solid& s : s_)
            for (int k = 0; k < s.points; ++k) d = std::max(d, -Above(s, s.x + Rotate(s.q, s.p[k])));
        return d;
    }
    float Widest() const {
        float d = 0;
        for (const Link& l : l_)
            if (!l.off) {
                const Solid &a = s_[static_cast<size_t>(l.a)], &b = s_[static_cast<size_t>(l.b)];
                d = std::max(d, Len(a.x + Rotate(a.q, l.pa) - b.x - Rotate(b.q, l.pb)));
            }
        return d;
    }
    int Joined() const {
        int n = 0;
        for (const Link& l : l_) n += !l.off;
        return n;
    }

private:
    static constexpr float kH = static_cast<float>(kStep);
    static constexpr float kNoGround = 400;    // m under one that died in the air
    static constexpr float kPush = 1.2f;       // m/s: how fast what lies in each other is brought apart
    static constexpr uint8_t kTogether = 1;

    struct Solid {
        V3 x, xWas, v, w;       // its middle; the step's beginning; speed and spin
        Quat q, qWas;
        V3 home;                // the middle at the death
        float im = 0;           // 1 / mass
        V3 ii;                  // 1 / inertia about its box's axes, which are the world's at the death
        float iw[6] = {};       // ... and about the world's now: xx yy zz xy xz yz
        V3 boxMid, box;         // its hull's box about `boxMid`, in its own axes
        float bound = 0;
        int points = 0;
        V3 p[kPoints];
        V3 shownX;
        Quat shownQ;
        int body = 0;
        float wake = 0;         // s: until then it is held as it stands
        bool held = true, asleep = false, touched = false;
        V3 startV, startW;      // what it gets when it is let go
        V3 lean;                // m/s2: what keeps tipping one that stood, until it is down
        V3 drift;               // m/s: how it goes on through the beat, when it did not stand
        V3 groundAt, groundN{0, 1, 0};
        float still = 0, awakeFor = 0;
        int asked = -100;       // the step the ground was asked for last
        float thin = 0;         // air drag, 1/m
    };
    struct Link {
        int a = 0, b = 0;
        V3 pa, pb;              // the joint in each one's axes
        float limp = 0;         // s: from then on it gives way
        float most = 1.3f;      // radians it may bend
        bool off = false;
    };
    struct Face {               // a clean cut's face of piece b, against the points of piece a
        int a = 0, b = 0;
        V3 at, n, u, w;         // in b's axes, n out of b
        float far_[8];          // how far it reaches in eight ways of its plane
        V3 p[8];                // in a's axes
        int points = 0;
    };
    struct Contact {
        int a = 0, b = -1;      // b: -1 the ground
        V3 ra, rb, n;           // from the middles, world; n toward a
        float push = 0, before = 0, rub = 0, bounce = 0;
    };

    static V3 Way(int k) {
        const float a = 0.78539816f * static_cast<float>(k);
        return {std::cos(a), std::sin(a), 0};
    }

    // ---- The beginning ------------------------------------------------------------------------------------------------------

    void Solids(const Broken& b) {
        s_.resize(b.pieces.size());
        out_.resize(b.pieces.size());
        for (size_t i = 0; i < s_.size(); ++i) {
            const Piece& p = b.pieces[i];
            Solid& s = s_[i];
            s.home = s.x = s.xWas = Finite(p.middle) ? p.middle : V3{};
            s.body = p.body;
            V3 lo = -p.half, hi = p.half;
            if (!p.hull.empty()) {
                lo = {1e9f, 1e9f, 1e9f};
                hi = -lo;
                for (V3 h : p.hull) {
                    if (s.points < kPoints && Finite(h)) s.p[s.points++] = h - s.home;
                    lo = Least(lo, h - s.home);
                    hi = Most(hi, h - s.home);
                }
            } else {
                for (int k = 0; k < 8; ++k) s.p[s.points++] = {k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z};
            }
            s.boxMid = (lo + hi) * 0.5f;
            s.box = Most((hi - lo) * 0.5f, {0.02f, 0.02f, 0.02f});
            for (int k = 0; k < s.points; ++k) s.bound = std::max(s.bound, Len(s.p[k]));
            const float m = std::max(p.share, 2e-4f);
            s.im = 1 / m;
            // A long thin piece would spin about its length too freely for the steps: its box is never thinner than a quarter.
            const float most = std::max({s.box.x, s.box.y, s.box.z});
            const V3 e = Most(s.box, V3{1, 1, 1} * (most * 0.25f));
            const V3 e2{e.x * e.x, e.y * e.y, e.z * e.z};
            s.ii = {3 / (m * (e2.y + e2.z)), 3 / (m * (e2.x + e2.z)), 3 / (m * (e2.x + e2.y))};
            // Sheets and small parts feel the air: area over mass, as metal of a hand's thickness has it.
            s.thin = std::clamp(0.0006f / std::max(p.share, 1e-4f), 0.0f, 0.03f);
        }
    }

    void Links(const Broken& b) {
        for (const Joint& j : b.joints) {
            if (j.a < 0 || j.b < 0 || j.a == j.b || j.a >= static_cast<int>(s_.size()) || j.b >= static_cast<int>(s_.size())) continue;
            Link l;
            l.a = j.a;
            l.b = j.b;
            l.pa = j.at - s_[static_cast<size_t>(j.a)].home;
            l.pb = j.at - s_[static_cast<size_t>(j.b)].home;
            l.most = c_.bend * 0.017453293f;
            l_.push_back(l);
        }
    }

    // The two sides of a clean cut: each one's outline points against the other's face.
    void Faces(const Broken& b) {
        for (const Cap& down : b.caps)
            for (const Cap& up : b.caps) {
                if (&down == &up || down.cut != up.cut || down.wound || up.wound || down.piece == up.piece) continue;
                if (Dot(down.normal, up.normal) > -0.9f || down.at.empty() || up.at.empty()) continue;
                const Solid &sb = s_[static_cast<size_t>(down.piece)], &sa = s_[static_cast<size_t>(up.piece)];
                if (sa.body == sb.body) continue;
                Face f;
                f.a = up.piece;
                f.b = down.piece;
                f.n = down.normal;
                f.u = Aside(f.n);
                f.w = Cross(f.n, f.u);
                const V3 mid = down.at[0];
                float mine[8], most = 0;
                size_t who[8] = {};
                std::fill(f.far_, f.far_ + 8, -1e9f);
                std::fill(mine, mine + 8, -1e9f);
                for (int k = 0; k < 8; ++k) {
                    const V3 way = f.u * Way(k).x + f.w * Way(k).y;
                    for (V3 q : down.at) f.far_[k] = std::max(f.far_[k], Dot(q - mid, way));
                    for (size_t i = 0; i < up.at.size(); ++i) {
                        const float d = Dot(up.at[i] - mid, way);
                        if (d > mine[k]) mine[k] = d, who[k] = i;
                    }
                }
                bool meet = true;
                for (int k = 0; k < 4; ++k) {
                    meet = meet && mine[k] > -f.far_[k + 4] && f.far_[k] > -mine[k + 4];
                    most = std::max(most, f.far_[k] + f.far_[k + 4]);
                }
                // A rough tear is no table: its two sides would hang on each other.
                float off = 0;
                for (V3 q : down.at) off = std::max(off, std::fabs(Dot(q - mid, f.n)));
                if (!meet || off > 0.02f * most + 0.005f) continue;
                f.at = mid - sb.home;
                for (size_t i : who) {
                    const V3 q = up.at[i] - sa.home;
                    bool known = false;
                    for (int k = 0; k < f.points; ++k) known = known || Len2(f.p[k] - q) < 1e-4f;
                    if (!known) f.p[f.points++] = q;
                }
                f_.push_back(f);
            }
    }

    static V3 Flat(V3 v) { return {v.x, 0, v.z}; }

    void Start(const Broken& b, const Death& d, V3 origin) {
        const float power = std::clamp(std::isfinite(d.strength) ? d.strength : 1.0f, 0.0f, 1.0f);
        const V3 dir = Unit(Finite(d.dir) ? d.dir : V3{}, {0, 0, 1});
        V3 drift = Finite(d.speed) ? d.speed * c_.keep : V3{};
        if (Len(drift) > 60) drift = Unit(drift) * 60;
        int bodies = 0;
        for (const Solid& s : s_) bodies = std::max(bodies, s.body + 1);
        struct Lot {
            float mass = 0, low = 1e9f, high = -1e9f;
            V3 mid;
            int side = 0;       // of the sword's cut: 1 above it, -1 below
            bool stands = false;
        };
        std::vector<Lot> lot(static_cast<size_t>(bodies));
        float low = 1e9f, high = -1e9f;
        V3 all;
        float mass = 0;
        for (const Solid& s : s_) {
            Lot& l = lot[static_cast<size_t>(s.body)];
            const float m = 1 / s.im;
            l.mass += m;
            l.mid += s.home * m;
            all += s.home * m;
            mass += m;
            for (int k = 0; k < s.points; ++k) {
                l.low = std::min(l.low, s.home.y + s.p[k].y);
                l.high = std::max(l.high, s.home.y + s.p[k].y);
            }
            low = std::min(low, l.low);
            high = std::max(high, l.high);
        }
        all = all * (1 / mass);
        const float tall = std::max(high - low, 0.1f);
        V3 n{0, 1, 0};
        bool cut = false;
        for (const Cap& c : b.caps) {
            if (c.wound || b.fall != Fall::Cut) continue;
            if (!cut) n = c.normal.y >= 0 ? c.normal : -c.normal;
            cut = true;
            Lot& l = lot[static_cast<size_t>(s_[static_cast<size_t>(c.piece)].body)];
            if (!l.side) l.side = Dot(c.normal, n) < 0 ? 1 : -1;
        }
        // It stands when its feet are on the ground and it was not on its way.
        const bool grounded = low < Height({all.x, 0, all.z}) + 0.12f * tall && Len(drift) < 4;
        for (Lot& l : lot) {
            l.mid = l.mid * (1 / l.mass);
            l.stands = grounded && l.low < low + 0.06f * tall && l.high - l.low > 0.15f * tall && l.mass > 0.06f * mass;
        }
        const float slope = std::sqrt(std::max(0.0f, 1 - n.y * n.y));
        const bool upright = cut && n.y < 0.45f, burst = b.fall == Fall::Burst;
        const V3 along = Unit(dir - n * Dot(dir, n), Aside(n)), downhill = Unit(V3{0, -1, 0} + n * n.y, along);
        const float steep = std::clamp(slope / 0.35f, 0.0f, 1.0f);
        const V3 slide = Unit(along * (1 - 0.75f * steep) + downhill * (1.25f * steep), along);
        const V3 at = Finite(d.at) ? d.at - origin : all;
        // Each body's speed, its spin and the point it spins about; one that stands gets the speed at its top and none at its feet.
        std::vector<V3> v(lot.size()), w(lot.size()), about(lot.size());
        std::vector<float> wake(lot.size(), 0.0f);
        for (size_t i = 0; i < lot.size(); ++i) {
            const Lot& l = lot[i];
            const bool minor = l.mass < 0.05f * mass;
            about[i] = l.stands && !burst ? V3{l.mid.x, l.low, l.mid.z} : l.mid;
            if (burst) {
                Thrown(l.mid, l.mass / mass, i == 0, l.stands && l.mass > 0.12f * mass, at, all, dir, power, tall, &v[i], &w[i]);
            } else if (!cut) {
                // Whole: it stands as if nothing had happened, then it folds, the way the blade pushed.
                wake[i] = l.stands ? c_.beat + 0.45f * c_.stand : c_.beat;
                v[i] = Flat(dir) * (c_.nudge * 0.6f);
                w[i] = Cross({0, 1, 0}, Unit(Flat(dir), {0, 0, 1})) * (c_.nudge * 0.5f / tall);
            } else if (upright) {
                // Both halves lean out, about the foot each still has.
                const V3 out = Unit(Flat(n), {1, 0, 0}) * static_cast<float>(l.side ? l.side : 1);
                wake[i] = c_.beat;
                about[i] = {l.mid.x, low, l.mid.z};
                w[i] = Cross({0, 1, 0}, out) * (c_.apart * 8 / tall);
                v[i] = out * (0.3f * c_.apart);
            } else if (l.side >= 0) {
                wake[i] = c_.beat;
                v[i] = slide * (c_.slip * (1 - 0.35f * steep) * (minor ? 1.4f : 1.0f)) + n * (0.25f * c_.apart);
                // It begins to lean the way it slides.
                w[i] = Cross({0, 1, 0}, Unit(Flat(slide), {1, 0, 0})) * (minor ? 1.6f : 0.12f);
            } else {
                wake[i] = l.stands ? c_.beat + c_.stand : c_.beat;
                v[i] = slide * (l.stands ? -c_.nudge : -0.4f * c_.slip) - n * (l.stands ? 0.0f : c_.apart);
                w[i] = Cross({0, 1, 0}, Unit(Flat(slide), {1, 0, 0})) * (l.stands ? -c_.nudge / tall : -1.2f);
            }
            if (minor && !burst) w[i] += dice_.Way() * 0.8f;
        }
        for (Solid& s : s_) {
            const size_t i = static_cast<size_t>(s.body);
            const Lot& l = lot[i];
            s.wake = wake[i];
            s.held = s.wake > 0;
            const bool tipped = l.stands && !burst && !upright;
            const float share = tipped ? std::clamp((s.home.y - l.low) / std::max(l.high - l.low, 0.1f), 0.0f, 1.0f) : 1.0f;
            s.startV = v[i] * share + Cross(w[i], s.home - about[i]) + drift;
            s.startW = w[i];
            if (!l.stands) s.drift = drift;
            // Squatting on two flat feet is no way to lie dead: it goes on over.
            if (tipped) s.lean = Unit(Flat(v[i])) * (4.5f * c_.nudge);
            if (!s.held) s.v = s.startV, s.w = s.startW;
        }
        for (Link& l : l_) l.limp = s_[static_cast<size_t>(l.a)].wake;
    }

    // What a shot does to a piece `share` of the whole: outward from the hit, along the shot, up; the light ones faster.
    void Thrown(V3 mid, float share, bool heaviest, bool stands, V3 at, V3 all, V3 dir, float power, float tall, V3* v, V3* w) {
        const V3 out = Unit(mid - Mix(at, all, 0.6f), {0, 1, 0});
        const V3 way = Unit(Unit(Flat(out), {1, 0, 0}) * 0.8f + out * 0.4f + dir * c_.along + V3{0, c_.up, 0} + dice_.Way() * 0.3f, {0, 1, 0});
        const float size = std::clamp(std::pow(0.05f / std::max(share, 1e-4f), 0.3f), 0.45f, 1.7f);
        const float close = 1.15f - 0.5f * std::clamp(Len(mid - at) / tall, 0.0f, 1.0f);
        float speed = c_.burst * (0.35f + 0.65f * power) * size * close * dice_.Between(0.75f, 1.2f);
        if (heaviest) speed *= c_.torso;
        if (stands) speed *= 0.15f + 0.5f * power * power;
        *v = way * speed;
        const V3 roll = Cross({0, 1, 0}, way);
        *w = Unit(roll * 1.0f + dice_.Way() * 0.8f) * (c_.spin * dice_.Between(0.4f, 1.2f) * std::clamp(speed / std::max(c_.burst, 0.1f), 0.0f, 1.6f));
    }

    // ---- One step -----------------------------------------------------------------------------------------------------------

    float Height(V3 p) const {
        float h = feet_;
        V3 n;
        if (ground_ && ground_(user_, p, &h, &n) && std::isfinite(h)) return h;
        return feet_;
    }
    void Ask(Solid& s) {
        // Ten times a second, and in fast flight every two metres or so: a plane under the piece.
        if (steps_ - s.asked < 24 && Len2(Flat(s.x - s.groundAt)) < 1.0f && s.asked >= 0) return;
        s.asked = steps_;
        float h = feet_;
        V3 n{0, 1, 0};
        if (ground_ && (!ground_(user_, s.x, &h, &n) || !std::isfinite(h) || !Finite(n) || n.y < 0.2f)) {
            h = feet_;
            n = {0, 1, 0};
        }
        s.groundAt = {s.x.x, h, s.x.z};
        s.groundN = Unit(n, {0, 1, 0});
    }
    static float Above(const Solid& s, V3 p) { return Dot(p - s.groundAt, s.groundN); }

    // The inverse inertia in the world, once a step: a piece turns little in one.
    static void Weigh(Solid& s) {
        const V3 x = Rotate(s.q, {1, 0, 0}), y = Rotate(s.q, {0, 1, 0}), z = Rotate(s.q, {0, 0, 1});
        const V3 a = x * s.ii.x, b = y * s.ii.y, c = z * s.ii.z;
        s.iw[0] = a.x * x.x + b.x * y.x + c.x * z.x;
        s.iw[1] = a.y * x.y + b.y * y.y + c.y * z.y;
        s.iw[2] = a.z * x.z + b.z * y.z + c.z * z.z;
        s.iw[3] = a.x * x.y + b.x * y.y + c.x * z.y;
        s.iw[4] = a.x * x.z + b.x * y.z + c.x * z.z;
        s.iw[5] = a.y * x.z + b.y * y.z + c.y * z.z;
    }
    static V3 Inverse(const Solid& s, V3 v) {
        return {s.iw[0] * v.x + s.iw[3] * v.y + s.iw[4] * v.z, s.iw[3] * v.x + s.iw[1] * v.y + s.iw[5] * v.z, s.iw[4] * v.x + s.iw[5] * v.y + s.iw[2] * v.z};
    }
    static void Turn(Solid& s, V3 by) {
        const Quat d = Quat{by.x, by.y, by.z, 0} * s.q;
        s.q = Unit(Quat{s.q.x + 0.5f * d.x, s.q.y + 0.5f * d.y, s.q.z + 0.5f * d.z, s.q.w + 0.5f * d.w});
    }
    static bool Fixed(const Solid& s) { return s.held || s.asleep; }
    static float Ease(const Solid& s, V3 r, V3 n) {  // how readily that point goes along n
        if (Fixed(s)) return 0;
        const V3 c = Cross(r, n);
        return s.im + Dot(c, Inverse(s, c));
    }
    static void Shift(Solid& s, V3 r, V3 by) {  // an impulse of places
        if (Fixed(s)) return;
        s.x += by * s.im;
        Turn(s, Inverse(s, Cross(r, by)));
    }
    static void Kick(Solid& s, V3 r, V3 by) {  // an impulse of speeds
        if (Fixed(s)) return;
        s.v += by * s.im;
        s.w += Inverse(s, Cross(r, by));
    }
    static V3 SpeedAt(const Solid& s, V3 r) { return Fixed(s) ? V3{} : s.v + Cross(s.w, r); }

    void Wake(Solid& s) {
        if (!s.asleep) return;
        for (Solid& o : s_)
            if (o.body == s.body && !o.held) o.asleep = false, o.still = 0;
    }

    void Inner() {
        const float now = static_cast<float>(static_cast<double>(steps_) * kStep);
        awake_ = 0;
        for (Solid& s : s_) {
            s.shownX = s.x;
            s.shownQ = s.q;
            if (s.held && now >= s.wake) {
                s.held = false;
                s.v += s.startV;
                s.w += s.startW;
            }
            if (s.held) s.x += s.drift * kH;
            s.xWas = s.x;
            s.qWas = s.q;
            if (Fixed(s)) {
                awake_ += s.held;
                continue;
            }
            ++awake_;
            s.awakeFor += kH;
            Ask(s);
            s.v.y -= c_.gravity * kH;
            if (s.lean.x != 0 || s.lean.z != 0) {
                if (now > s.wake + 1.5f || Above(s, s.x) < 0.4f * (s.home.y - feet_)) s.lean = {};
                s.v += s.lean * kH;
            }
            s.v = s.v * (1 / (1 + s.thin * Len(s.v) * kH));
            // What has lain about for long is brought to rest.
            const float calm = s.touched ? std::clamp((s.awakeFor - 3.0f) * 0.8f, 0.0f, 4.0f) : 0.0f;
            s.w = s.w * (1 / (1 + (0.05f + calm) * kH));
            if (calm > 0) s.v = s.v * (1 / (1 + 0.5f * calm * kH));
            const float spin = Len(s.w);
            if (spin > 25) s.w = s.w * (25 / spin);
            s.x += s.v * kH;
            Turn(s, s.w * kH);
            Weigh(s);
        }
        if (!awake_) return;
        contacts_.clear();
        for (Link& l : l_) Hold(l, now);
        for (const Face& f : f_) OnFace(f);
        Meetings();
        // The joints twice, and the ground has the last word: a joint may gape by a hair, but nothing sinks in.
        for (Link& l : l_) Hold(l, now);
        for (size_t i = 0; i < s_.size(); ++i)
            if (!Fixed(s_[i])) OnGround(static_cast<int>(i));
        for (Solid& s : s_) {
            if (Fixed(s)) continue;
            s.v = (s.x - s.xWas) * (1 / kH);
            const Quat d = s.q * Back(s.qWas);
            s.w = V3{d.x, d.y, d.z} * ((d.w < 0 ? -2.0f : 2.0f) / kH);
        }
        for (const Contact& c : contacts_) Rub(c);
        for (const Link& l : l_) Brake(l, now);
        Rest();
    }

    // Two points kept together; and, until it gives way, the two pieces as they were to each other.
    void Hold(Link& l, float now) {
        if (l.off) return;
        Solid &a = s_[static_cast<size_t>(l.a)], &b = s_[static_cast<size_t>(l.b)];
        if (Fixed(a) && Fixed(b)) return;
        // The turn of b against a, as an angle about an axis.
        const Quat d = b.q * Back(a.q);
        const V3 t = V3{d.x, d.y, d.z} * (d.w < 0 ? -1.0f : 1.0f);
        const float s = Len(t), angle = 2 * std::atan2(s, std::fabs(d.w));
        if (s > 1e-6f) {
            const float gone = std::clamp((now - l.limp) / std::max(c_.give, 0.01f), 0.0f, 1.0f);
            // How much it still holds, as an angular push; then only its end stop.
            const float most = gone <= 0 ? 1e9f : 45 * (1 - gone) * (1 - gone) * kH * kH;
            float by = std::min(angle, gone < 1 ? most : 0.0f);
            if (angle > l.most) by = std::max(by, std::min(angle - l.most, 8 * kH));
            if (by > 0) {
                const V3 axis = t * (1 / s);
                const float ea = Fixed(a) ? 0 : Dot(axis, Inverse(a, axis)), eb = Fixed(b) ? 0 : Dot(axis, Inverse(b, axis));
                if (ea + eb > 0) {
                    const V3 k = axis * (by / (ea + eb));
                    if (ea > 0) Turn(a, Inverse(a, k));
                    if (eb > 0) Turn(b, -Inverse(b, k));
                }
            }
        }
        const V3 ra = Rotate(a.q, l.pa), rb = Rotate(b.q, l.pb), off = b.x + rb - a.x - ra;
        const float gap = Len(off);
        if (gap < 1e-6f) return;
        const V3 n = off * (1 / gap);
        const float e = Ease(a, ra, n) + Ease(b, rb, n);
        if (e <= 0) return;
        const V3 k = n * (gap / e);
        Shift(a, ra, k);
        Shift(b, rb, -k);
    }
    void Brake(const Link& l, float now) {
        if (l.off || now < l.limp) return;
        Solid &a = s_[static_cast<size_t>(l.a)], &b = s_[static_cast<size_t>(l.b)];
        const V3 rel = (Fixed(b) ? V3{} : b.w) - (Fixed(a) ? V3{} : a.w);
        const float s = Len(rel);
        if (s < 1e-5f) return;
        const V3 axis = rel * (1 / s);
        const float ea = Fixed(a) ? 0 : Dot(axis, Inverse(a, axis)), eb = Fixed(b) ? 0 : Dot(axis, Inverse(b, axis));
        if (ea + eb <= 0) return;
        const V3 k = axis * (s * std::min(1.0f, c_.stiff * kH) / (ea + eb));
        if (ea > 0) a.w += Inverse(a, k);
        if (eb > 0) b.w -= Inverse(b, k);
    }

    // `a` out of `b` (or the ground) along n by `deep`, of which `old` was there before this step. Then it sticks, if the push is
    // strong enough for the friction.
    void Meet(int ia, int ib, V3 ra, V3 rb, V3 n, float deep, float old, float rub, float bounce) {
        Solid& a = s_[static_cast<size_t>(ia)];
        Solid* b = ib >= 0 ? &s_[static_cast<size_t>(ib)] : nullptr;
        const float e = Ease(a, ra, n) + (b ? Ease(*b, rb, n) : 0);
        if (e <= 0) return;
        // What lies on something that lies on the ground lies too.
        if (b && (a.touched || b->touched)) a.touched = b->touched = true;
        const V3 before = SpeedAt(a, ra) - (b ? SpeedAt(*b, rb) : V3{});
        const float by = std::min(deep, std::max(deep - std::max(old, 0.0f), 0.0f) + kPush * kH) / e;
        Shift(a, ra, n * by);
        if (b) Shift(*b, rb, n * -by);
        contacts_.push_back({ia, ib, ra, rb, n, by, Dot(before, n), rub, bounce});
        // How far the two points went past each other in this step.
        const V3 wentA = a.x + ra - a.xWas - Rotate(a.qWas, Unrotate(a.q, ra));
        const V3 wentB = b && !Fixed(*b) ? b->x + rb - b->xWas - Rotate(b->qWas, Unrotate(b->q, rb)) : V3{};
        V3 past = wentA - wentB;
        past = past - n * Dot(past, n);
        const float far_ = Len(past);
        if (far_ < 1e-7f) return;
        const V3 t = past * (1 / far_);
        const float et = Ease(a, ra, t) + (b ? Ease(*b, rb, t) : 0);
        if (et <= 0 || far_ / et > rub * by) return;
        Shift(a, ra, t * (-far_ / et));
        if (b) Shift(*b, rb, t * (far_ / et));
    }

    void OnGround(int i) {
        Solid& s = s_[static_cast<size_t>(i)];
        if (Above(s, s.x) > s.bound + 0.05f) return;
        for (int k = 0; k < s.points; ++k) {
            const V3 r = Rotate(s.q, s.p[k]);
            const float d = Above(s, s.x + r);
            if (d >= 0) continue;
            const float was = Above(s, s.xWas + Rotate(s.qWas, s.p[k]));
            Meet(i, -1, r, {}, s.groundN, -d, -was, c_.friction, c_.bounce);
            s.touched = true;
        }
    }

    void OnFace(const Face& f) {
        Solid &a = s_[static_cast<size_t>(f.a)], &b = s_[static_cast<size_t>(f.b)];
        if (Fixed(a) && Fixed(b)) return;
        const V3 n = Rotate(b.q, f.n), o = b.x + Rotate(b.q, f.at);
        for (int k = 0; k < f.points; ++k) {
            const V3 ra = Rotate(a.q, f.p[k]), p = a.x + ra;
            const float d = Dot(p - o, n);
            if (d >= 0 || d < -0.4f) continue;
            const V3 q = Unrotate(b.q, p - o);
            const float x = Dot(q, f.u), y = Dot(q, f.w);
            bool in = true;
            for (int j = 0; j < 8 && in; ++j) in = x * Way8(j, 0) + y * Way8(j, 1) <= f.far_[j] + 0.02f;
            if (!in) continue;
            const V3 rb = p - b.x;
            const float was = -Dot(a.xWas + Rotate(a.qWas, f.p[k]) - b.xWas - Rotate(b.qWas, f.at), Rotate(b.qWas, f.n));
            Meet(f.a, f.b, ra, rb, n, -d, was, c_.hot, 0);
        }
    }
    static float Way8(int k, int lane) {
        static constexpr float x[8] = {1, 0.70710678f, 0, -0.70710678f, -1, -0.70710678f, 0, 0.70710678f};
        return lane ? x[(k + 6) % 8] : x[k];
    }

    // Piece against piece, box against box, once they have been apart.
    void Meetings() {
        const size_t n = s_.size();
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                Solid &a = s_[i], &b = s_[j];
                if (Fixed(a) && Fixed(b)) continue;
                const float r = a.bound + b.bound;
                uint8_t& state = near_[i * n + j];
                if (Len2(a.x - b.x) > r * r) {
                    state = 0;
                    continue;
                }
                bool in = false;
                InBox(static_cast<int>(i), static_cast<int>(j), state, &in);
                InBox(static_cast<int>(j), static_cast<int>(i), state, &in);
                if (!in && state == kTogether && !Joint_(static_cast<int>(i), static_cast<int>(j))) state = 0;
            }
        }
    }
    bool Joint_(int i, int j) const {
        for (const Link& l : l_)
            if (!l.off && ((l.a == i && l.b == j) || (l.a == j && l.b == i))) return true;
        return false;
    }
    void InBox(int ia, int ib, uint8_t state, bool* in) {
        Solid &a = s_[static_cast<size_t>(ia)], &b = s_[static_cast<size_t>(ib)];
        const V3 e = b.box * 0.86f, mid = b.x + Rotate(b.q, b.boxMid);
        const V3 rel = Unrotate(b.q, a.x - mid);
        const V3 out = Most(V3{std::fabs(rel.x), std::fabs(rel.y), std::fabs(rel.z)} - e, {});
        if (Len2(out) > a.bound * a.bound) return;
        const Quat to = Unit(Back(b.q) * a.q);
        for (int k = 0; k < a.points; ++k) {
            const V3 p = rel + Rotate(to, a.p[k]);
            const V3 d = e - V3{std::fabs(p.x), std::fabs(p.y), std::fabs(p.z)};
            if (d.x <= 0 || d.y <= 0 || d.z <= 0) continue;
            *in = true;
            if (state == kTogether) return;
            V3 l;
            float deep = d.x;
            l.x = p.x < 0 ? -1.0f : 1.0f;
            if (d.y < deep) deep = d.y, l = {0, p.y < 0 ? -1.0f : 1.0f, 0};
            if (d.z < deep) deep = d.z, l = {0, 0, p.z < 0 ? -1.0f : 1.0f};
            const V3 n = Rotate(b.q, l), ra = Rotate(a.q, a.p[k]), rb = a.x + ra - b.x;
            if ((a.asleep || b.asleep) && Len(a.v - b.v) > 0.6f) {
                Wake(a);
                Wake(b);
            }
            Meet(ia, ib, ra, rb, n, deep, deep, 0.4f, 0);  // softly: the boxes are only nearly the pieces
        }
    }

    // After the places: what still slides is slowed, what hit hard bounces, and a hard landing breaks a joint.
    void Rub(const Contact& c) {
        Solid& a = s_[static_cast<size_t>(c.a)];
        Solid* b = c.b >= 0 ? &s_[static_cast<size_t>(c.b)] : nullptr;
        const V3 v = SpeedAt(a, c.ra) - (b ? SpeedAt(*b, c.rb) : V3{});
        const float up = Dot(v, c.n);
        const V3 past = v - c.n * up;
        const float s = Len(past);
        if (s > 1e-5f) {
            const V3 t = past * (1 / s);
            const float e = Ease(a, c.ra, t) + (b ? Ease(*b, c.rb, t) : 0);
            if (e > 0) {
                const float k = std::min(c.rub * c.push / kH, s / e);
                Kick(a, c.ra, t * -k);
                if (b) Kick(*b, c.rb, t * k);
            }
        }
        const float want = c.before < -1.0f ? -c.before * c.bounce : 0;
        if (up < want && c.before < -1.0f) {
            const float e = Ease(a, c.ra, c.n) + (b ? Ease(*b, c.rb, c.n) : 0);
            if (e > 0) {
                const V3 k = c.n * ((want - up) / e);
                Kick(a, c.ra, k);
                if (b) Kick(*b, c.rb, -k);
            }
        }
        if (c.b < 0 && c_.snap > 0 && c.before < -c_.snap)
            for (Link& l : l_)
                if (!l.off && (l.a == c.a || l.b == c.a)) {
                    l.off = true;
                    // From here on the two go their own ways.
                    break;
                }
    }

    void Rest() {
        for (Solid& s : s_) {
            if (Fixed(s)) continue;
            const float go = Len(s.v) + Len(s.w) * s.bound;
            // The longer it has lain about, the sooner it counts as still.
            const float slow = 0.12f + 0.12f * std::clamp(s.awakeFor - 3.0f, 0.0f, 4.0f) + (s.awakeFor > 9 && s.touched ? 1.5f : 0.0f);
            s.still = go < slow ? s.still + kH : 0;
        }
        for (size_t i = 0; i < s_.size(); ++i) {
            Solid& s = s_[i];
            if (Fixed(s) || s.still < 0.35f) continue;
            // All that hangs together, and at least one of it on the ground.
            bool all = true, on = false;
            for (const Solid& o : s_)
                if (o.body == s.body) {
                    all = all && (Fixed(o) || o.still >= 0.35f);
                    on = on || o.touched;
                }
            if (!all || !on) continue;
            for (Solid& o : s_)
                if (o.body == s.body && !o.held) {
                    o.asleep = true;
                    o.v = o.w = {};
                }
        }
    }

    void Show(float part) {
        part = std::clamp(part, 0.0f, 1.0f);
        // Under the ground at the end, all of it.
        float down = 0;
        if (c_.life > 0 && time_ > c_.life) down = static_cast<float>((time_ - c_.life) / std::max(c_.sink, 0.01f));
        for (size_t i = 0; i < s_.size(); ++i) {
            const Solid& s = s_[i];
            Rigid& r = out_[i];
            const float turn = s.shownQ.x * s.q.x + s.shownQ.y * s.q.y + s.shownQ.z * s.q.z + s.shownQ.w * s.q.w < 0 ? -part : part;
            const float k = 1 - part;
            r.turn = Unit(Quat{s.shownQ.x * k + s.q.x * turn, s.shownQ.y * k + s.q.y * turn, s.shownQ.z * k + s.q.z * turn, s.shownQ.w * k + s.q.w * turn});
            r.about = s.home;
            r.move = Mix(s.shownX, s.x, part) - s.home;
            r.move.y -= down * 2 * s.bound;
        }
    }

    PieceConfig c_;
    GroundFn ground_ = nullptr;
    void* user_ = nullptr;
    float feet_ = 0;
    Dice dice_{0};
    std::vector<Solid> s_;
    std::vector<Link> l_;
    std::vector<Face> f_;
    std::vector<Contact> contacts_;
    std::vector<uint8_t> near_;
    std::vector<Rigid> out_;
    double time_ = 0;
    int steps_ = 0;
    int awake_ = 0;
};

}  // namespace rv::wreck
