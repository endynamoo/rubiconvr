#pragma once
// The sparks of the sword (docs/SPARKS.md): where each one is at any time, and what a hit, a kill, a stab and a touch throw.
//
// Brought over from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author; src/render/SparkMath.h, origin/main of
// 2026-12-25): sparks as a formula of their burst and their age, so that both eyes and every picture of a moment show the same
// ones, a pop where the blade meets, streaks, embers. Its numbers are a person's: 2.5 to 9 m/s, 0.6 s. Eight times as large they would
// be a duel seen through a magnifying glass. What makes these look as big as an AC is (the numbers are at Kinds below):
//   - the fall is the world's own 9.81 m/s^2. From 10 m up it takes 1.4 s, and that slowness is what a big thing looks like;
//   - they are fine: a centimetre, hardly over a pixel at 10 m, and there are hundreds, where Genkō has 48 thick ones;
//   - they live longer, slow down in the air, and the light ones drift on it as embers;
//   - a few heavy drops of metal among them, which fly in long arcs, fall, and jump once off the ground.
// They go by the WORLD'S clock: in the slow motion of a kill they hang in the air.
//
// Pure (no Windows, D3D or game code): sparks_selftest. SparkShaders.h has PlaceOf once more, for the card.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::sparks {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline constexpr float kGravity = 9.81f;  // m/s^2
inline constexpr float kNever = 1e9f;     // Spark::lands: no ground under it is known
inline constexpr int kMost = 2048;        // alive at once
inline constexpr float kJump = 0.36f, kSlide = 0.55f;  // off the ground: what is left of the fall, and of the way along it

enum class Kind : uint8_t { Spark, Ember, Drop, Flare };

// One spark, as the card gets it (64 bytes). Everything it will ever do is in here.
struct Spark {
    float at[3] = {};   // where it was born, in the world
    float born = 0;     // seconds of the world's clock (SparkStory.h)
    float way[3] = {};  // m/s at first
    float life = 0;     // seconds; for a flare how wide it is, metres
    float drag = 1;     // 1/s
    float size = 0.01f; // metres: the radius of its white-hot middle
    float bright = 1;
    float kind = 0;     // Kind
    float floor = 0;    // the ground's height under it
    float lands = kNever;  // the age at which it gets there
    float seed = 0;     // 0..1
    float gold = 0;     // a flare's: how much of it is warm light around the white
};
static_assert(sizeof(Spark) == 64);

inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline V3 Of(const float v[3]) { return {v[0], v[1], v[2]}; }
inline void Put(float out[3], V3 v) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}
inline V3 UnitOr(V3 v, V3 other) {
    const float n = Len(v);
    return n > 1e-5f && std::isfinite(n) ? v * (1.0f / n) : other;
}

// ---- Where one is ------------------------------------------------------------------------------------------------------------

namespace detail {
// Slowed by the air: `v0` runs out into the fall's own steady speed, g / drag.
inline V3 Fly(V3 p, V3 v0, float drag, float t) {
    const float k = std::max(drag, 0.05f), steady = -kGravity / k, gone = (1.0f - std::exp(-k * t)) / k;
    return p + V3{v0.x * gone, steady * t + (v0.y - steady) * gone, v0.z * gone};
}
inline V3 Speed(V3 v0, float drag, float t) {
    const float k = std::max(drag, 0.05f), steady = -kGravity / k, left = std::exp(-k * t);
    return {v0.x * left, steady + (v0.y - steady) * left, v0.z * left};
}
}  // namespace detail

// `age` seconds after it was born, in the world.
inline V3 PlaceOf(const Spark& s, float age) {
    const V3 at = Of(s.at), way = Of(s.way);
    V3 p;
    if (age <= s.lands) {
        p = detail::Fly(at, way, s.drag, age);
    } else {
        const V3 v = detail::Speed(way, s.drag, s.lands);
        p = detail::Fly(detail::Fly(at, way, s.drag, s.lands), {v.x * kSlide, -v.y * kJump, v.z * kSlide}, s.drag, age - s.lands);
        p.y = std::max(p.y, s.floor);
    }
    if (s.kind == static_cast<float>(Kind::Ember)) {  // it drifts on the hot air
        const float wide = 0.30f * (1.0f - std::exp(-0.9f * age)), a = s.seed * 6.2831853f;
        p = p + V3{std::sin(2.3f * age + a) - std::sin(a), 0.6f * (std::sin(3.1f * age + 2 * a) - std::sin(2 * a)), std::cos(1.9f * age + 3 * a) - std::cos(3 * a)} * wide;
    }
    return p;
}

// The ground was found under it, `floor`: when does it get there? One that is already under it, or never comes down to it, goes on.
inline void Land(Spark* s, float floor, float ageNow) {
    if (s->lands < kNever || !(s->life > 0) || s->kind == static_cast<float>(Kind::Flare)) return;
    const V3 at = Of(s->at), way = Of(s->way);
    auto above = [&](float t) { return detail::Fly(at, way, s->drag, t).y - floor; };
    float a = std::max(ageNow, 0.0f), b = s->life;
    if (above(a) < 0.03f || above(b) > 0) return;
    for (int i = 0; i < 16; ++i) {
        const float m = 0.5f * (a + b);
        (above(m) > 0 ? a : b) = m;
    }
    s->floor = floor;
    s->lands = b;
}

// ---- Chance ---------------------------------------------------------------------------------------------------------------------

// The same number for the same three, from 0 up to 1 (Genkō's).
inline float Random(uint32_t seed, int spark, int use) {
    uint32_t x = seed * 2654435761u + static_cast<uint32_t>(spark) * 40503u + static_cast<uint32_t>(use) * 9176411u + 1u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return static_cast<float>(x >> 8) / 16777216.0f;
}
class Dice {
public:
    Dice(uint32_t seed, int spark) : seed_(seed), spark_(spark) {}
    float Next() { return Random(seed_, spark_, use_++); }
    float From(float lo, float hi) { return lo + (hi - lo) * Next(); }
    // Many near `lo`, few near `hi`.
    float Few(float lo, float hi, float how = 2.0f) { return lo + (hi - lo) * std::pow(Next(), how); }
    // A direction between two angles off `axis` (radians), as many everywhere between them.
    V3 Cone(V3 axis, float inner, float outer) {
        const float z = From(std::cos(outer), std::cos(inner)), a = 6.2831853f * Next(), r = std::sqrt(std::max(1.0f - z * z, 0.0f));
        const V3 side = UnitOr(std::fabs(axis.y) < 0.9f ? Cross(axis, {0, 1, 0}) : Cross(axis, {1, 0, 0}), {1, 0, 0});
        return axis * z + side * (r * std::cos(a)) + Cross(axis, side) * (r * std::sin(a));
    }

private:
    uint32_t seed_;
    int spark_, use_ = 0;
};

// ---- What is thrown --------------------------------------------------------------------------------------------------------------

// A hit: once, all of it.
struct Burst {
    V3 at;              // where the blade went in, in the world
    V3 line{1, 0, 0};   // unit: the way the blade went there; a stab: where the blade points
    V3 out{0, 0, -1};   // unit: out of the wound, toward the pilot
    float power = 1;    // 0..1 of a full hit
    bool killed = false, stab = false;
    uint32_t seed = 0;
};

struct Amounts {
    float amount = 1;    // times as many
    bool embers = true;
};

// Sparks into a row of room for `most`.
struct Row {
    Spark* to = nullptr;
    int most = 0, count = 0;
    bool full = false;
    bool Add(const Spark& s) {
        if (count >= most) {
            full = true;
            return false;
        }
        to[count++] = s;
        return true;
    }
};

namespace detail {
struct Make {  // each kind's numbers: the file's top says why
    float slow, fast, few;    // m/s at first; `few`: how rare the fast ones are
    float dragLo, dragHi;     // 1/s
    float lifeLo, lifeHi;     // s
    float sizeLo, sizeHi;     // m
    float bright;
};
inline constexpr Make kSpark{10, 72, 1.6f, 1.0f, 4.4f, 0.35f, 1.50f, 0.009f, 0.023f, 1.0f};
inline constexpr Make kEmber{4, 34, 1.5f, 1.8f, 3.4f, 1.1f, 2.7f, 0.010f, 0.020f, 0.62f};
inline constexpr Make kDrop{4, 17, 1.2f, 0.12f, 0.35f, 1.0f, 2.2f, 0.035f, 0.085f, 0.95f};
inline constexpr Make kGrind{7, 38, 1.5f, 2.4f, 4.4f, 0.22f, 0.85f, 0.009f, 0.020f, 0.95f};

inline Spark One(Kind kind, const Make& m, V3 at, V3 dir, float quick, float clock, Dice& d) {
    Spark s;
    Put(s.at, at);
    Put(s.way, dir * (d.Few(m.slow, m.fast, m.few) * quick));
    s.born = clock;
    s.life = d.From(m.lifeLo, m.lifeHi);
    s.drag = d.From(m.dragLo, m.dragHi);
    s.size = d.Few(m.sizeLo, m.sizeHi);
    s.bright = m.bright * d.From(0.7f, 1.0f);
    s.kind = static_cast<float>(kind);
    s.seed = d.Next();
    return s;
}
// Steel that burns up forks: at the end of its way it flies apart into three short ones.
inline void Fork(const Spark& s, Row* row, Dice& d) {
    const V3 at = PlaceOf(s, s.life), way = Speed(Of(s.way), s.drag, s.life);
    for (int i = 0; i < 3; ++i) {
        Spark c = s;
        Put(c.at, at);
        Put(c.way, way * 0.7f + d.Cone({0, 1, 0}, 0, 3.14159f) * d.From(3.0f, 8.0f));
        c.born = s.born + s.life;
        c.life = d.From(0.12f, 0.30f);
        c.drag = 4.0f;
        c.size = s.size * 0.75f;
        c.bright = s.bright * 1.1f;
        c.seed = d.Next();
        row->Add(c);
    }
}
}  // namespace detail

// All sparks of a hit. How many: 60 and up to 130 more with its power, 420 for a kill.
inline void Throw(const Burst& b, const Amounts& a, float clock, Row* row) {
    if (!Finite(b.at) || !Finite(b.line) || !Finite(b.out)) return;
    const float power = std::clamp(b.power, 0.0f, 1.0f);
    const V3 up{0, 1, 0}, line = UnitOr(b.line, {1, 0, 0}), out = UnitOr(b.out, {0, 0, -1}), normal = UnitOr(Cross(line, out), up);
    const float many = b.killed ? 420.0f : 60.0f + 130.0f * power, quick = b.killed ? 1.2f : 0.70f + 0.35f * power;
    const int n = static_cast<int>(std::lround(many * std::clamp(a.amount, 0.0f, 4.0f)));
    for (int i = 0; i < n; ++i) {
        Dice d(b.seed, i);
        const float which = d.Next(), where = d.Next();
        const Kind kind = which < 0.07f ? Kind::Drop : which < 0.30f && a.embers ? Kind::Ember : Kind::Spark;
        const detail::Make& m = kind == Kind::Drop ? detail::kDrop : kind == Kind::Ember ? detail::kEmber : detail::kSpark;
        V3 dir, at = b.at;
        float after = 0;
        if (b.stab) {
            // Back out along the blade, around it: hollow, so that the blade is seen in the middle and little flies at the eyes.
            const float wide = d.Next();
            dir = d.Cone(out, 0.20f, wide < 0.75f ? 0.62f : 1.15f);
            at = at + d.Cone(out, 1.2f, 1.6f) * d.From(0.05f, 0.30f);
            after = 0.10f * d.Next() * d.Next();  // it comes out for a moment longer
        } else {
            // Most along the cut, flat in its plane; some kicked back; the rest out of the wound.
            if (where < 0.62f) dir = d.Cone(UnitOr(line + out * 0.34f + up * 0.16f, line), 0, 0.55f);
            else if (where < 0.84f) dir = d.Cone(UnitOr(line * -0.7f + out * 0.8f + up * 0.25f, out), 0, 0.75f);
            else dir = d.Cone(out, 0, 1.5f);
            if (where < 0.84f) dir = UnitOr(dir - normal * (0.45f * Dot(dir, normal)), line);
            // Along the wound, as the blade went through.
            const float x = d.Next();
            at = at + line * ((x * 3.0f - 1.2f) * (0.45f + 0.55f * power));
            after = std::max(0.045f * x * d.Next() - 0.006f, 0.0f);
        }
        Spark s = detail::One(kind, m, at, dir, quick, clock + after, d);
        if (b.killed) s.life *= 1.25f;
        if (!row->Add(s)) return;
        if (kind == Kind::Spark && d.Next() < 0.14f) {
            Spark& kept = row->to[row->count - 1];
            kept.life *= 0.62f;  // it is still hot when it bursts
            detail::Fork(kept, row, d);
        }
    }
}

// What the blade throws while it is in something, or scrapes along it: from the place it was at to the place it is at.
struct Scrape {
    V3 from, to;
    float seconds = 0;    // between the two
    float clock = 0;      // the world's, at `from`
    V3 way;               // m/s: the blade's own there, against the world
    V3 out{0, 1, 0};      // unit: off the surface
    float power = 1;      // 1 an enemy's armour; less for the world's walls and ground
    float floor = 0;
    bool ground = false;  // it is the ground itself: they jump off it
    uint32_t seed = 0;
};
// How many: a trickle at rest, and so many for each metre that the blade scrapes; boosting along a wall at 200 m/s no more than the card
// and the room for them are good for.
inline constexpr float kRest = 110, kEachMetre = 16, kMostASecond = 1100;
inline float HowMany(const Scrape& c, const Amounts& a) {
    return std::min((kRest * c.seconds + kEachMetre * Len(c.to - c.from)) * c.power * a.amount, 14.0f + kMostASecond * c.seconds);
}
inline void Throw(const Scrape& c, int count, const Amounts& a, Row* row) {
    if (!Finite(c.from) || !Finite(c.to) || !Finite(c.way) || !Finite(c.out)) return;
    const V3 up{0, 1, 0}, out = UnitOr(c.out, up);
    const V3 slide = c.way - out * Dot(c.way, out);  // along the surface
    const float speed = Len(slide), drive = std::clamp(speed / 22.0f, 0.0f, 1.0f);
    const V3 along = UnitOr(slide, out);
    for (int i = 0; i < count; ++i) {
        Dice d(c.seed, i);
        const float x = d.Next(), which = d.Next();
        const Kind kind = which < 0.045f ? Kind::Drop : which < 0.20f && a.embers ? Kind::Ember : Kind::Spark;
        const detail::Make& m = kind == Kind::Drop ? detail::kDrop : kind == Kind::Ember ? detail::kEmber : detail::kGrind;
        // At rest a fountain off the surface; the faster the blade goes, the more they go its way.
        const V3 main = UnitOr(along * (1.5f * drive) + out * 0.75f + up * 0.25f, out);
        const V3 dir = d.Cone(main, 0, 0.95f - 0.45f * drive);
        const float quick = 0.60f + 0.60f * drive;
        Spark s = detail::One(kind, m, c.from + (c.to - c.from) * x + out * 0.08f, dir, quick, c.clock + c.seconds * x, d);
        if (!row->Add(s)) return;
        if (c.ground) Land(&row->to[row->count - 1], c.floor, 0.0f);
        if (kind == Kind::Spark && d.Next() < 0.08f) detail::Fork(row->to[row->count - 1], row, d);
    }
}

}  // namespace rv::sparks
