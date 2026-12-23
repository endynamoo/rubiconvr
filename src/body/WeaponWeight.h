#pragma once

// Steady hands and the weight of a held weapon (docs/WEAPON-WEIGHT.md). The owner, 2026-12-23: "can we add smoothing to the controllers or
// add weight to all hand held weapons?" Pure (no Windows, OpenXR or game code): weapon_weight_selftest.
//
//   the REAL hand      what the headset says, led to the moment the picture lights up (xr/HandLead.h). Reloads, holsters and everything
//                      else that asks what the pilot DOES reads this one, never the one below
//   the WEAPON's hand  the same after Held::Step: the AC's hand, the gun in it, its line, its shots and what helps them (aim/)
//
// Steady: a One-Euro filter (Casiez, Roussel, Vogel, CHI 2012: strong on a still hand, open on a quick one) that is never further behind
// than a leash, so that it cannot be felt when a move begins. After the prediction, not before it: docs/WEAPON-WEIGHT.md 2.
//
// Weight: the grip stays in the hand and only the weapon's direction trails, as Genkō's blade does (its player: the hand and arm never
// lag). Two equal lags in a row, which is a critically damped spring: it starts softly, and it cannot pass the hand or wobble. The first
// degrees are given back (Shown), so a slow aim is the hand's own; and past `most` it does not fall behind any further.
//
// All of it in OpenXR's LOCAL space, where the hands are: the AC turning, boosting or being steered by the stick is no movement of the hand.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "body/VrikMath.h"

namespace rv::heft {

using stereo::Quat;
using vrik::V3;

inline constexpr const wchar_t* kFile = L"rubiconvr_weight.txt";

enum class Level : uint8_t { Off, Light, Heavy };

struct Config {
    Level level = Level::Off;
    int steady = -1;            // 1 on, 0 off, -1: on with a weight
    // The filter on the way the gun points: Hz for a still hand, Hz more for each deg/s over kStillDeg, and never further behind than this.
    float restHz = 1.0f, hzPerDeg = 1.5f, leashDeg = 0.4f;
    // What a weapon of heft 1 does with `heavy`.
    float lagMs = 70;           // behind a hand that turns evenly
    float mostDeg = 12;         // and no further than this
    float easeDeg = 2.5f;       // about so much of it is given back
    float placeCm = 0;          // how far the hand's place may trail, cm of the pilot's
    float sword = 0;            // the share of its weight a sword has: 0, or a swing would lose speed
    float mass = 0;             // every weapon counts as this heavy (0: as heavy as it is)

    bool Steady() const { return steady < 0 ? level != Level::Off : steady != 0; }
    bool Any() const { return level != Level::Off || Steady(); }
};
inline constexpr float kLight = 0.5f;  // `light` against `heavy`

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

// `off`, `light` or `heavy` (`on`: light), `steady on|off|auto`, `steady_aim <Hz> <Hz per deg/s> <deg>`, `lag <ms>`, `most <deg>`,
// `ease <deg>`, `place <cm>`, `sword <0..1>`, `mass <n>|off`. A word a line, the last one counts, # begins a remark.
inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        line = line.substr(0, line.find('#'));
        std::string w[5];
        int n = 0;
        bool in = false;
        for (const char ch : line) {
            const bool gap = ch == ' ' || ch == '\t' || ch == '\r' || ch == '=' || ch == ',';
            if (gap) {
                in = false;
                continue;
            }
            if (!in && n < 5) ++n;
            in = true;
            w[n - 1] += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
        if (!n) continue;
        const auto number = [&](int i, float least, float most, float* out) {
            char* rest = nullptr;
            const float v = std::strtof(w[i].c_str(), &rest);
            if (w[i].empty() || *rest || !(v >= least && v <= most)) return false;
            *out = v;
            return true;
        };
        const std::string& k = w[0];
        bool ok = true;
        if (n == 1 && k == "off") c.level = Level::Off;
        else if (n == 1 && (k == "light" || k == "on")) c.level = Level::Light;
        else if (n == 1 && k == "heavy") c.level = Level::Heavy;
        else if (k == "steady" && (n == 1 || (n == 2 && (w[1] == "on" || w[1] == "off" || w[1] == "auto")))) c.steady = n == 1 || w[1] == "on" ? 1 : w[1] == "off" ? 0 : -1;
        else if (k == "steady_aim") {
            float v[3];
            ok = n == 4 && number(1, 0.1f, 100, &v[0]) && number(2, 0, 100, &v[1]) && number(3, 0.02f, 5, &v[2]);
            if (ok) c.restHz = v[0], c.hzPerDeg = v[1], c.leashDeg = v[2];
        } else if (k == "lag") ok = n == 2 && number(1, 0, 300, &c.lagMs);
        else if (k == "most") ok = n == 2 && number(1, 0, 45, &c.mostDeg);
        else if (k == "ease") ok = n == 2 && number(1, 0, 20, &c.easeDeg);
        else if (k == "place") ok = n == 2 && number(1, 0, 10, &c.placeCm);
        else if (k == "sword") ok = n == 2 && number(1, 0, 1, &c.sword);
        else if (k == "mass" && n == 2 && w[1] == "off") c.mass = 0;
        else if (k == "mass") ok = n == 2 && number(1, 100, 100000, &c.mass);
        else ok = false;
        if (!ok) r.errors += (r.errors.empty() ? "" : "; ") + k;
    }
    char s[400];
    if (c.level == Level::Off) std::snprintf(s, sizeof(s), "no weight");
    else {
        std::snprintf(s, sizeof(s), "%s: a weapon as heavy as they come points %.0f ms behind a hand that turns, at most %.1f deg, the first %.1f given back; its place by %.1f cm; a sword's share %.2f",
                      c.level == Level::Light ? "light" : "heavy", c.lagMs * (c.level == Level::Light ? kLight : 1), c.mostDeg * (c.level == Level::Light ? kLight : 1), c.easeDeg, c.placeCm,
                      c.sword);
        if (c.mass > 0) std::snprintf(s + std::string_view(s).size(), sizeof(s) - std::string_view(s).size(), "; every weapon counts as %.0f heavy", c.mass);
    }
    r.notes = s;
    if (c.Steady()) std::snprintf(s, sizeof(s), "; steady hands: %.1f Hz at rest, %.1f more for each deg/s, never more than %.2f deg behind", c.restHz, c.hzPerDeg, c.leashDeg);
    else std::snprintf(s, sizeof(s), "; no steadying but the arms' own (aim_steady in rubiconvr_vrik.txt)");
    r.notes += s;
    return r;
}

// ---- How heavy -----------------------------------------------------------------------------------------------------------------------------

// What is known of the weapon in an arm.
struct Weapon {
    bool read = false, empty = true, melee = false;
    int id = 0, type = -1, magazine = 0;
    float mass = 0;  // the game's own number (bridge/AmmoObjects.h kRowWeight)
};

// The game's weight of a part [static: +0xB88950 takes it out of a part's row, +0x46CA70 adds it up over the whole AC], in the garage's
// unit [guess]: some 1,000 for a pistol to 10,000 for the largest gun. Anything else in that place is not believed.
inline constexpr float kLeastMass = 300, kMostMass = 60000;
inline constexpr float kLightMass = 1800, kMediumMass = 3500, kHeavyMass = 7000;  // the three classes, where it is not read

inline constexpr int kRifleType = 0x11;  // 10020100's [live]

// By what else we know: the rifle, then as the reloads tell (reload/ReloadFeel.h WeightOf): few and large rounds are a heavy gun's.
inline float MassByKind(const Weapon& w) {
    if (w.type == kRifleType || w.magazine <= 0) return kMediumMass;
    return w.magazine <= 6 ? kHeavyMass : w.magazine <= 24 ? kMediumMass : kLightMass;
}
inline bool MassRead(const Weapon& w) { return w.mass >= kLeastMass && w.mass <= kMostMass; }
inline float MassOf(const Weapon& w, const Config& c) { return c.mass > 0 ? c.mass : MassRead(w) ? w.mass : MassByKind(w); }
// 1 at kHeavyMass. Less than evenly: between a pistol and a bazooka is a factor of five, and both are to be felt and to be aimed with.
inline float HeftOf(float mass) { return std::clamp(std::pow(std::max(mass, 1.0f) / kHeavyMass, 0.6f), 0.2f, 1.2f); }

// 0: weighs nothing (an empty hand, a sword, not read, `off`).
inline float ShareOf(const Weapon& w, const Config& c) {
    if (c.level == Level::Off || !w.read || w.empty) return 0;
    return HeftOf(MassOf(w, c)) * (c.level == Level::Light ? kLight : 1.0f) * (w.melee ? c.sword : 1.0f);
}

inline std::string WeaponText(const Weapon& w, const Config& c) {
    if (!w.read) return "not read yet: weighs nothing";
    if (w.empty) return "empty: weighs nothing";
    char s[256];
    const float share = ShareOf(w, c);
    const char* how = c.mass > 0 ? "the file's `mass`" : MassRead(w) ? "the game's own weight" : "a GUESS by its kind";
    int n = std::snprintf(s, sizeof(s), "weapon %d (type 0x%02X), its row says %g: counts as %.0f (%s)", w.id, w.type, w.mass, MassOf(w, c), how);
    if (share > 0) std::snprintf(s + n, sizeof(s) - n, ", %.0f ms behind an even turn, at most %.1f deg", c.lagMs * share, c.mostDeg * std::min(share, 1.0f));
    else std::snprintf(s + n, sizeof(s) - n, "%s", w.melee ? "; a sword weighs nothing, its swing is the hand's" : "; weighs nothing");
    return s;
}

// ---- The maths -----------------------------------------------------------------------------------------------------------------------------

inline constexpr float kStillDeg = 3;        // deg/s: tremor alone turns a still hand this fast [the owner's hands, runs 69 to 77: 2 to 6]
inline constexpr float kRateHz = 1;          // the filter's own smoothing of the speed: a tremor goes to and fro, so slowly smoothed it is no speed at all
inline constexpr float kStillCm = 1, kHzPerCm = 1.0f, kLeashMm = 1.0f;  // the same for the hand's place (cm/s, Hz for each, mm)
inline constexpr float kEaseSeconds = 0.2f;  // a weight comes and goes in this
inline constexpr float kLostSeconds = 0.1f;  // a hand that was away longer is where it is now, not on its way there
inline constexpr float kSnapDeg = 45;        // further in one step: another reference, not a movement
inline constexpr float kSnapM = 0.4f;        // ... or place
inline constexpr float kStep = 0.001f;       // s: the frame rate does not matter

inline float LowPass(float hz, float dt) { return hz > 0 ? 1.0f / (1.0f + 1.0f / (2 * vrik::kPi * hz * dt)) : 0.0f; }

// What is shown of a trail of `t`: nearly nothing of a small one, and ever closer to `most`.
inline float Shown(float t, float ease, float most) {
    if (!(t > 0) || !(most > 0)) return 0;
    const float a = t * t / (t + ease), r = a / most;
    return a / std::cbrt(1 + r * r * r);
}
inline constexpr float kSlack = 1.5f;  // the trail behind it goes to so many times `most`

// `from` turned toward `to` until it is no further than `most` from it.
inline Quat Within(Quat from, Quat to, float most) {
    const float a = vrik::QAngle(from, to);
    return a > most ? vrik::Nlerp(to, from, a > 1e-6f ? std::max(most, 0.0f) / a : 0.0f) : from;
}
inline V3 Within(V3 from, V3 to, float most) {
    const float d = vrik::Len(from - to);
    return d > most ? to + (from - to) * (std::max(most, 0.0f) / d) : from;
}

// ---- One hand ------------------------------------------------------------------------------------------------------------------------------

// The weapon in it, this frame.
struct Load {
    float share = 0;   // ShareOf, or 0 while it must not weigh (a reload, on its way to or from a holster)
};

class Held {
public:
    void Reset() { *this = Held{}; }

    // One game frame: the real hand in, the weapon's out. `clock`: seconds, of the look at the hands (the same number: the same look, and
    // nothing moves on). `aiming`: the aim pose is there; its turn is what is steadied and weighed, and the grip's is taken along.
    void Step(const Config& c, Load load, double clock, bool aiming, stereo::Pose* grip, stereo::Pose* aim) {
        using namespace vrik;
        const Quat in = aiming ? aim->q : grip->q;
        const V3 at{grip->p.x, grip->p.y, grip->p.z};
        const double since = clock - clock_;
        if (!have_ || since > kLostSeconds || aiming != aiming_ || QAngle(in, goal_) > kSnapDeg * kRad || Len(at - place_) > kSnapM) {
            const float share = have_ && since <= kLostSeconds ? share_ : 0.0f;
            *this = Held{};
            have_ = true;
            aiming_ = aiming;
            clock_ = clock;
            share_ = share;
            goal_ = steady_ = first_ = second_ = in;
            place_ = still_ = near_ = far_ = at;
            return;
        }
        const float dt = static_cast<float>(std::max(since, 0.0));
        clock_ = std::max(clock_, clock);
        const Quat was = steady_;
        const V3 wasAt = still_;
        Still(c, in, at, dt);
        Weigh(c, load, was, wasAt, dt);

        Quat q = c.Steady() ? steady_ : in;
        V3 p = c.Steady() ? still_ : at;
        trail_ = 0;
        if (share_ > 0) {
            const float behind = QAngle(second_, steady_);
            trail_ = heft::Shown(behind, c.easeDeg * kRad, c.mostDeg * kRad * std::min(share_, 1.0f));
            if (trail_ > 1e-6f) q = Turned(steady_, second_, trail_ / behind, q);
            const float off = Len(far_ - still_);
            const float shown = heft::Shown(off, kEaseM, c.placeCm * 0.01f * std::min(share_, 1.0f));
            if (shown > 1e-6f) p = p + (far_ - still_) * (shown / off);
        }
        if (Same(q, in) && Same(p, at)) return;  // to the bit: nothing of this is on
        const Quat turn = QMul(q, QConj(in));
        const V3 arm{aim->p.x - grip->p.x, aim->p.y - grip->p.y, aim->p.z - grip->p.z};
        const V3 a = p + Rot(turn, arm);
        grip->q = QNorm(QMul(turn, grip->q));
        aim->q = QNorm(QMul(turn, aim->q));
        grip->p = {p.x, p.y, p.z};
        aim->p = {a.x, a.y, a.z};
    }

    float TrailDeg() const { return trail_ / vrik::kRad; }  // how far the gun points behind the hand
    float Share() const { return share_; }

private:
    static constexpr float kEaseM = 0.01f;  // the place's ease: `place`
    static bool Same(Quat a, Quat b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
    static bool Same(V3 a, V3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
    // `q` turned as `from` goes a share of the way to `to`.
    static Quat Turned(Quat from, Quat to, float share, Quat q) {
        return vrik::QNorm(vrik::QMul(vrik::QMul(vrik::Nlerp(from, to, share), vrik::QConj(from)), q));
    }

    void Still(const Config& c, Quat in, V3 at, float dt) {
        using namespace vrik;
        if (dt > 1e-5f) {
            Quat d = QMul(in, QConj(goal_));
            if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
            const V3 v{d.x, d.y, d.z};
            const float s = Len(v), k = LowPass(kRateHz, dt);
            turning_ = Lerp(turning_, s > 1e-7f ? v * (2.0f * std::atan2(s, d.w) / (s * dt)) : V3{}, k);
            moving_ = Lerp(moving_, (at - place_) * (1.0f / dt), k);
        }
        goal_ = in;
        place_ = at;
        if (!c.Steady()) {
            steady_ = in;
            still_ = at;
            return;
        }
        if (dt > 1e-5f) {
            steady_ = Nlerp(steady_, in, LowPass(c.restHz + c.hzPerDeg * std::max(Len(turning_) / kRad - kStillDeg, 0.0f), dt));
            still_ = Lerp(still_, at, LowPass(c.restHz + kHzPerCm * std::max(Len(moving_) * 100 - kStillCm, 0.0f), dt));
        }
        steady_ = Leashed(steady_, in, c.leashDeg * kRad);
        still_ = Leashed(still_, at, kLeashMm * 0.001f);
    }
    // Ever closer to `leash` behind and never further.
    static float Pull(float off, float leash) {
        const float r = off / leash;
        return 1.0f / std::sqrt(std::sqrt(1 + r * r * r * r));
    }
    static Quat Leashed(Quat q, Quat in, float leash) {
        const float off = vrik::QAngle(q, in);
        return off > 1e-6f ? vrik::Nlerp(in, q, Pull(off, leash)) : q;
    }
    static V3 Leashed(V3 p, V3 at, float leash) {
        const float off = vrik::Len(p - at);
        return off > 1e-7f ? at + (p - at) * Pull(off, leash) : p;
    }

    // From `was` to steady_ in `dt`, evenly: the hand did not jump there.
    void Weigh(const Config& c, Load load, Quat was, V3 wasAt, float dt) {
        using namespace vrik;
        const float asked = std::isfinite(load.share) ? std::clamp(load.share, 0.0f, 2.0f) : 0.0f;
        if (!(share_ > 0) && !(asked > 0)) {
            first_ = second_ = steady_;
            near_ = far_ = still_;
            return;
        }
        const int steps = static_cast<int>(std::ceil(dt / kStep));
        const float h = steps > 0 ? dt / static_cast<float>(steps) : 0.0f;
        for (int n = 1; n <= steps; ++n) {
            share_ += std::clamp(asked - share_, -h / kEaseSeconds, h / kEaseSeconds);
            // A critically damped spring is behind an even turn by twice its time constant.
            const float seconds = c.lagMs * 0.001f * share_ * 0.5f, k = seconds > 1e-5f ? 1 - std::exp(-h / seconds) : 1.0f;
            const float mostTurn = kSlack * c.mostDeg * kRad * std::min(share_, 1.0f), mostWay = kSlack * c.placeCm * 0.01f * std::min(share_, 1.0f);
            const float u = (static_cast<float>(n) - 0.5f) / static_cast<float>(steps);  // the middle of the step
            const Quat to = Nlerp(was, steady_, u);
            first_ = Within(Nlerp(first_, to, k), to, mostTurn * 0.5f);
            second_ = Within(Nlerp(second_, first_, k), to, mostTurn);
            const V3 way = Lerp(wasAt, still_, u);
            near_ = Within(Lerp(near_, way, k), way, mostWay * 0.5f);
            far_ = Within(Lerp(far_, near_, k), way, mostWay);
        }
    }

    bool have_ = false, aiming_ = false;
    double clock_ = 0;
    Quat goal_, steady_;           // the hand as it came; steadied
    V3 place_, still_;
    V3 turning_, moving_;          // its speeds, smoothed: rad/s, m/s
    Quat first_, second_;          // the spring: the second one is the weapon
    V3 near_, far_;
    float share_ = 0;              // of the full weight, eased
    float trail_ = 0;
};

}  // namespace rv::heft
