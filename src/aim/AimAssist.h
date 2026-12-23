#pragma once

// `assist` in rubiconvr_aim.txt (docs/AIM-ASSIST.md): a shot of an arm's gun that leaves close by an enemy is bent onto it. Only the shot:
// the hand, the gun's picture and the aim's dot stay where the player holds them. The owner, run81: "we need more auto aim on the held
// weapons". The game's own help never runs for these guns: `aim slots` hands it a ready-made shot matrix (docs/SHOT-AIM.md 1).
//
// How far off the hand is, is measured to where the enemy is SEEN and to where a bullet would meet it, and to everything between the two:
// who leads a flying enemy by hand is not told off for it. A body has a size: a ray that goes into it is not off at all.
//
// Pure: aim_assist_selftest. No windows.h names (near, far).

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "aim/AimMath.h"

namespace rv::shots {

struct AssistSettings {
    bool on = false;
    float fullDeg = 5;    // off by no more: the shot goes to the enemy
    float noneDeg = 12;   // off by this: the hand alone. Between the two a share, falling smoothly
    bool lead = false;    // true: the shot goes where a bullet would meet it. false: no lead is given, and none of the player's own taken away
    float rangeM = 400;   // no enemy further away is helped with, but for the lock's own
};
inline constexpr float kAssistMostDeg = 45;     // the words take no more

// Degrees. The two together stay under what the help falls off over: neither keeps an enemy at the edge while the hand points at another.
inline constexpr float kLockIsNearer = 3;       // the slot's lock target counts as so much nearer to the ray ...
inline constexpr float kHeldIsNearer = 2.5f;    // ... the enemy this hand is already helped with, as so much (no hopping) ...
inline constexpr float kDegPerMetre = 0.005f;   // ... and of two in one line, the one in front
inline constexpr float kMostLeadS = 1.5f;       // a bullet that would fly longer: no lead
inline constexpr float kLeastAheadM = 2;        // an enemy whose middle is nearer to the muzzle than this gives no direction
inline constexpr float kMostSizeDeg = 30;       // a body counts as no wider than this to either side: one that brushes us is not everywhere
inline constexpr float kCoreShare = 0.25f;      // a ray that passes the middle by less than this share of the radius is left as it is ...
inline constexpr float kHullM = 4;              // ... and into a big one, by less than its radius less so much

// A body as the sword has it (blade/BladeSweep.h): a capsule standing on `at`; and, where it is known, how far over that place the game's own
// lock aims (LockPoints in AimTargets.h). An AC's or an MT's is 7.2 to 7.8 m up [live, runs 73 to 81], in its chest. The first mission's
// boss, a helicopter, was hit some 20 to 40 m over its place [calculated from run81's log, coarse]: its capsule says nothing.
struct AssistBody {
    V3 at;
    float radius = 3.5f, height = 10;
    bool known = false;
    float up = 0;
    bool Sound() const { return Finite(at) && radius > 0 && radius < 1000 && height > 0 && height < 2000 && (!known || std::isfinite(up)); }
};

namespace detail {
// The two ends of a capsule's axis; one wider than it is high is a sphere at its middle. It reaches up to the lock's point; one whose lock's point
// is not in the capsule at all is a sphere there.
inline void Axis(const AssistBody& b, V3* low, V3* high) {
    float from = std::min(b.radius, b.height * 0.5f), to = std::max(b.height - b.radius, b.height * 0.5f);
    if (b.known && b.up >= 0 && b.up <= b.height) from = std::min(from, b.up), to = std::max(to, b.up);
    else if (b.known) from = to = b.up;
    *low = b.at + V3{0, from, 0};
    *high = b.at + V3{0, to, 0};
}
// The place between two nearest to the ray from `m` along the unit `d` (which begins at `m`), and the ray's nearest to that.
inline V3 NearestBetween(V3 low, V3 high, V3 m, V3 d, V3* onRay) {
    const V3 u = high - low, w = low - m;
    const float a = Dot(u, u), c = Dot(u, d), e = Dot(u, w), f = Dot(d, w), den = a - c * c;
    float s = den > 1e-4f * std::max(a, 1e-6f) ? (c * f - e) / den : 0.5f;
    s = std::clamp(s, 0.0f, 1.0f);
    V3 q = low + u * s;
    const float t = std::max(Dot(q - m, d), 0.0f);
    *onRay = m + d * t;
    if (a > 1e-8f) q = low + u * std::clamp(Dot(*onRay - low, u) / a, 0.0f, 1.0f);  // (the ray's end may have moved it)
    return q;
}
inline V3 NearestOnAxis(const AssistBody& b, V3 m, V3 d, V3* onRay) {
    V3 low, high;
    Axis(b, &low, &high);
    return NearestBetween(low, high, m, d, onRay);
}
}  // namespace detail

// Seconds until a bullet of `speed` meets what is at `to` from the muzzle and flies at `v`; -1: it never does.
inline float MeetIn(V3 to, V3 v, float speed) {
    if (!Finite(to) || !Finite(v) || !(speed > 1)) return -1;
    const float a = Dot(v, v) - speed * speed, b = 2 * Dot(to, v), c = Dot(to, to);
    if (std::fabs(a) < 1e-3f * speed * speed) return b < 0 ? -c / b : -1;
    const float disc = b * b - 4 * a * c;
    if (!(disc >= 0)) return -1;
    const float r = std::sqrt(disc), t0 = (-b - r) / (2 * a), t1 = (-b + r) / (2 * a), least = std::min(t0, t1), most = std::max(t0, t1);
    return least >= 0 ? least : most >= 0 ? most : -1;
}

// Degrees from the unit `d` to the nearest direction between `a` and `b` (the short way round).
inline float ArcDeg(V3 d, V3 a, V3 b) {
    const float ends = std::min(AngleDeg(d, a), AngleDeg(d, b));
    V3 n;
    if (!Unit(Cross(a, b), &n)) return ends;
    const float up = Dot(d, n);
    const V3 p = d - n * up;
    if (Len(p) < 1e-4f || Dot(Cross(a, p), n) < 0 || Dot(Cross(p, b), n) < 0) return ends;
    return std::min(ends, std::asin(std::clamp(std::fabs(up), 0.0f, 1.0f)) * kDegPerRad);
}

inline float ShareOf(float offDeg, const AssistSettings& s) {
    if (!(offDeg < s.noneDeg)) return 0;
    if (offDeg <= s.fullDeg) return 1;
    const float u = (s.noneDeg - offDeg) / std::max(s.noneDeg - s.fullDeg, 1e-3f);
    return u * u * (3 - 2 * u);
}

// The unit `from` turned toward the unit `to` by a share of the way.
inline V3 TurnedBy(V3 from, V3 to, float share) {
    const float angle = AngleDeg(from, to) / kDegPerRad;
    V3 axis;
    if (!(share > 0) || !Unit(Cross(from, to), &axis)) return share >= 1 ? to : from;
    if (share >= 1) return to;
    const float a = angle * share;
    V3 out;
    return Unit(from * std::cos(a) + Cross(axis, from) * std::sin(a), &out) ? out : from;
}

struct Bend {
    bool help = false;    // `dir` is another than the hand's
    V3 dir;               // unit: where the shot goes
    V3 at;                // with a share: the place it goes to, at the enemy's distance
    float offDeg = 180;   // the hand, off the enemy; 180: it cannot be aimed at at all
    float share = 0;
    float byDeg = 0;      // the shot, off the hand
    float leadM = 0, leadDeg = 0, metres = 0;
    bool known = false;   // the body's lock point was
};

// One shot from `muzzle` along the hand's unit `ray`, and one enemy. `speed`: the bullet's, metres a second; 0: not known, no lead.
inline Bend BendOnto(V3 muzzle, V3 ray, const AssistBody& body, V3 velocity, float speed, const AssistSettings& s) {
    Bend b;
    b.dir = ray;
    if (!Finite(muzzle) || !Finite(ray) || std::fabs(Len(ray) - 1) > 0.05f || !body.Sound()) return b;
    V3 onRay;
    const V3 seen = detail::NearestOnAxis(body, muzzle, ray, &onRay) - muzzle;
    b.metres = Len(seen);
    if (b.metres < kLeastAheadM || !(Dot(seen, ray) > 0)) return b;  // behind, or on top of us
    V3 lead{};
    if (Finite(velocity)) {
        const float t = MeetIn(seen, velocity, speed);
        if (t > 0 && t <= kMostLeadS) lead = velocity * t;
    }
    // Anywhere between the enemy and the place a bullet would meet it, the hand is on it. Without `lead` the shot goes to the nearest of those
    // places: to the enemy for who points at it, and who leads it keeps the lead.
    const V3 met = seen + lead;
    if (!s.lead && Len(lead) > 1e-3f) lead = detail::NearestBetween(muzzle + seen, muzzle + met, muzzle, ray, &onRay) - muzzle - seen;
    AssistBody then = body;
    then.at = body.at + lead;
    const V3 axis = detail::NearestOnAxis(then, muzzle, ray, &onRay), to = axis - muzzle;
    if (Len(to) < kLeastAheadM) return b;
    b.known = body.known;
    b.leadM = Len(lead);
    b.leadDeg = AngleDeg(seen, to);
    const float size = std::min(std::asin(std::clamp(body.radius / b.metres, 0.0f, 1.0f)) * kDegPerRad, kMostSizeDeg);
    b.offDeg = std::max(ArcDeg(ray, seen, met) - size, 0.0f);
    b.share = ShareOf(b.offDeg, s);
    // The place aimed at: the ray's own when it passes the middle closely, else the nearest that does.
    const V3 aside = onRay - axis;
    const float core = std::max(body.radius * kCoreShare, body.radius - kHullM), wide = Len(aside);
    if (!(b.share > 0)) return b;
    b.at = onRay;
    if (wide <= core) return b;
    const V3 onto = axis + aside * (core / wide) - muzzle;
    V3 want;
    if (!Unit(onto, &want)) return b;
    // Never turned by more than the second angle, but for the lead.
    const float whole = AngleDeg(ray, want), most = s.noneDeg + b.leadDeg;
    const V3 dir = TurnedBy(ray, want, whole * b.share > most ? most / whole : b.share);
    if (!Finite(dir) || std::fabs(Len(dir) - 1) > 0.01f) return b;
    b.dir = dir;
    b.at = muzzle + dir * Len(onto);
    b.byDeg = AngleDeg(ray, dir);
    b.help = b.byDeg > 1e-3f;
    return b;
}

// ---- How fast an enemy flies ---------------------------------------------------------------------------------------------

// From its own places over the last tenth of a second. We look every 2 ms and the game moves it once a frame, so a place counts from the
// look that first saw it.
class Motion {
public:
    static constexpr double kOver = 0.1, kLeast = 0.03;  // seconds: looked back over, and the least that tells a speed
    static constexpr double kStands = 0.05;              // in one place so long: it stands
    static constexpr float kMostSpeed = 500;             // m/s: more is a jump (the fastest boost seen is 229)
    static constexpr int kKeep = 24;

    void Reset() { n_ = 0; }
    void See(V3 at, double now) {
        if (!Finite(at)) return Reset();
        if (n_) {
            const Seen& last = seen_[(n_ - 1) % kKeep];
            if (!(now >= last.t)) return Reset();
            if (now - looked_ > kStands) Reset();  // not looked at for a while
            else if (Len(at - last.at) < 1e-4f) {
                looked_ = now;
                return;
            } else if (now - last.t > kStands || Len(at - last.at) > kMostSpeed * static_cast<float>(now - last.t + 0.016)) {
                Reset();  // it stood until now, or was put elsewhere
            }
        }
        looked_ = now;
        seen_[n_++ % kKeep] = {at, now};
    }
    // Metres a second; none while nothing can be said.
    V3 Speed(double now) const {
        if (n_ < 2) return {};
        const Seen& last = seen_[(n_ - 1) % kKeep];
        if (now - last.t > kStands) return {};
        for (uint32_t back = std::min<uint32_t>(n_, kKeep) - 1; back; --back) {
            const Seen& s = seen_[(n_ - 1 - back) % kKeep];
            const double over = last.t - s.t;
            if (over > kOver) continue;
            return over < kLeast ? V3{} : (last.at - s.at) * static_cast<float>(1 / over);
        }
        return {};
    }

private:
    struct Seen {
        V3 at;
        double t = 0;
    };
    Seen seen_[kKeep];
    uint32_t n_ = 0;
    double looked_ = 0;
};

// ---- Which enemy ------------------------------------------------------------------------------------------------------------

struct AssistEnemy {
    uint64_t handle = 0;
    AssistBody body;
    V3 velocity;
};

// One hand's. Each shot's ray is judged anew: who is not worth a share is let go at once.
class AssistHand {
public:
    void Reset() { held_ = 0; }
    uint64_t Held() const { return held_; }
    // `lock`: the slot's lock target's handle, 0: none. The answer is the hand's own ray when there is nobody to help with.
    Bend Step(V3 muzzle, V3 ray, const AssistEnemy* enemies, int count, uint64_t lock, float speed, const AssistSettings& s) {
        Bend best;
        best.dir = ray;
        uint64_t who = 0;
        float least = 1e9f;
        for (int i = 0; s.on && i < count; ++i) {
            const AssistEnemy& e = enemies[i];
            const bool locked = lock && e.handle == lock;
            const Bend b = BendOnto(muzzle, ray, e.body, e.velocity, speed, s);
            if (!(b.share > 0) || (!locked && !(b.metres <= s.rangeM))) continue;
            const float score = b.offDeg + b.metres * kDegPerMetre - (locked ? kLockIsNearer : 0) - (e.handle == held_ ? kHeldIsNearer : 0);
            if (score >= least) continue;
            least = score;
            best = b;
            who = e.handle;
        }
        held_ = who;
        return best;
    }

private:
    uint64_t held_ = 0;
};

// ---- How fast the weapon's bullets fly ----------------------------------------------------------------------------------------

// The middle of the first three seen of one weapon (a charged shot may fly at another speed). Out of the bullet itself: 0x60 into it lies its
// way in a second, 500.00 m for rifle 10020100 [live, runs 63 to 78: 68 of 69 bullets].
inline constexpr uint32_t kBulletWay = 0x60;
inline float BulletSpeed(V3 way, V3 flown) {
    const float l = Len(way);
    return Finite(way) && Finite(flown) && l >= 20 && l <= 5000 && Len(flown) > 1 && AngleDeg(way, flown) < 8 ? l : 0;
}
class SpeedBook {
public:
    static constexpr int kMostMisses = 12;  // shots without a bullet we understand: a beam, a flame
    // The weapon in the hand now; 0: none, or not read.
    void Weapon(int id) {
        if (id == id_ || !id) return;
        *this = SpeedBook{};
        id_ = id;
    }
    // Three shots, and no more: to follow one, the game's pools of bullets are looked through (3 MB).
    bool Wants() const { return id_ && misses_ < kMostMisses && n_ < 3; }
    void Add(int id, float speed) {
        if (id != id_ || !id || n_ >= 3) return;
        if (!(speed > 0)) {
            ++misses_;
            return;
        }
        misses_ = 0;
        seen_[n_++] = speed;
    }
    float Speed() const {
        if (n_ < 3) return n_ ? seen_[n_ - 1] : 0;
        return std::max(std::min(seen_[0], seen_[1]), std::min(std::max(seen_[0], seen_[1]), seen_[2]));
    }
    int Id() const { return id_; }

private:
    int id_ = 0, misses_ = 0, n_ = 0;
    float seen_[3] = {};
};

}  // namespace rv::shots
