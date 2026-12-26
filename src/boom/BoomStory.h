#pragma once
// The life of an explosion (docs/BOOM.md "What happens when"): what blew up in, the fires, rings, splinters and lights of one picture out.
//
// A fire is some ten balls that fly apart, slow down, rise and cool, and one field of smoke is spread over all of them (BoomShaders.h walks
// through it for each pixel). Everything is a formula of a blast and its age, so both eyes, and every picture of a moment, show the same.
//
// Two clocks. Fire, smoke, dust and splinters go by the world's, which a sword's kill slows down (blade/KillSlow.h). The flash goes by the
// headset's, or slow motion would hold it up before the pilot's eyes.
//
// One pace. A thing twice as high takes 1.4 times as long to do the same (the root of its size, as everything that falls and rises
// does): `u` is an age by that measure, 1 for a 10 m AC's own second. That is what tells a large explosion from a small one.
//
// Not thread-safe: the Present thread alone has it (Boom.cpp). No allocation. Pure: boom_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "boom/BoomConfig.h"
#include "boom/BoomTypes.h"
#include "sparks/SparkContact.h"
#include "sparks/SparkMath.h"

namespace rv::boom {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using sparks::Finite;
using sparks::Spark;
using sparks::UnitOr;

inline constexpr int kFires = 6;             // at once; the oldest gives way
inline constexpr int kLobes = 12;            // balls of one fire
inline constexpr int kMostSplinters = 1500;  // alive at once
inline constexpr int kMostTrails = 48;       // of those the ones that smoke
inline constexpr float kLife = 3.5f;         // `u`: then nothing is left of the smoke
inline constexpr int kLightsShown = 3;

// One fire in one picture. Places are metres from `origin`, but `origin` itself.
struct Ball {
    V3 origin, middle;                  // the blast's place in the world; the middle of what the smoke can reach
    float bound = 0;                    // metres round it: beyond there is nothing
    int lobes = 0;
    V3 lobe[kLobes];
    float radius[kLobes] = {}, heat[kLobes] = {};
    float dense = 0;                    // 1/m
    float soft = 1, swell = 0, worn = 0, join = 1;  // metres, metres, metres, 1/m (BoomShaders.h Field)
    float bright = 1, mottle = 0, bounce = 0;
    float veil = 1;                     // the most it may hide of what is behind it
    float open = 0, whole = 0;          // metres before the eyes: nothing of it nearer than `open`, all of it from `whole` on
    V3 grain;                           // where the noise's cube is there
    float tiles = 0.1f;                 // and how many of it to a metre
};
struct Ring {
    V3 at;                              // on the ground, in the world
    float radius = 0, width = 0, height = 0;
    float much = 0, warm = 0;
    V3 grain;
};
struct Glow {
    V3 at;
    float reach = 0, ground = 0, air = 0;  // on what is around it; in the air itself
};
struct Shown {
    float clock = 0;
    int balls = 0;                      // the far ones first
    Ball ball[kFires];
    int steps = 0;                      // the most a pixel may take through each of them
    bool halved = false;                // they fill much of the view: painted for every second pixel (BoomShaders.h BallHalfPS)
    int rings = 0;
    Ring ring[kFires];
    int lights = 0;
    Glow light[kLightsShown];
    int trails = 0;                     // the first so many of `splinter`
    int splinters = 0;
    Spark splinter[kMostSplinters];
};

// For the log.
struct Told {
    bool burst = false, flash = false, ring = false;
    Kind kind = Kind::Gun;
    float size = 0, away = 0;
    int splinters = 0, alive = 0;
};

struct StepIn {
    double now = 0;       // s, the headset's time
    float speed = 1;      // how fast the world runs
    V3 eye, ahead{0, 0, 1};
    float floor = kNoFloor;  // under the pilot, for `test`
};

namespace detail {
inline float Ease(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
// Out at once, then ever slower.
inline float Out(float t, float quick) { return t > 0 ? 1.0f - std::exp(-t / quick) : 0.0f; }
}  // namespace detail

class Story {
public:
    // Once a picture, before Show. True: something burns or is about to.
    bool Step(const StepIn& in, const Config& c) {
        if (!c.on) {
            Reset();
            return false;
        }
        if (last_ > 0 && (in.now - last_ > 1.0 || Len(in.eye - eye_) > 60.0f)) Drop();  // the pilot is somewhere else at once
        const float dt = last_ > 0 ? static_cast<float>(std::clamp(in.now - last_, 0.0, 0.1)) : 0.0f;
        if (!Busy() && clock_ > 30.0f) clock_ = 0;  // nothing burns: small numbers stay exact
        clock_ += dt * std::clamp(in.speed, 0.0f, 2.0f);
        last_ = in.now;
        eye_ = in.eye;
        news_ = 0;
        for (Fire& f : fire_) {
            if (!f.on) continue;
            if (f.waits && clock_ >= f.born && (!Big(f.b.kind) || Beat())) Light(&f, c);
            if (!f.waits && U(f) > kLife) f.on = false;
        }
        int n = 0;
        for (int i = 0; i < count_; ++i)
            if (clock_ - splinter_[i].born < splinter_[i].life + (splinter_[i].gold > 0 ? kSmokes : 0.0f)) splinter_[n++] = splinter_[i];
        count_ = n;
        if (c.test != Test::No) Try(in, c);
        return Busy();
    }

    // Something blew up. After Step, on the same thread.
    void Go(const Blast& b, const Config& c) {
        if (!c.on || !(last_ > 0) || !Finite(b.at) || !Finite(b.way) || !Finite(b.speed) || !std::isfinite(b.width) || !std::isfinite(b.height) || !std::isfinite(b.strength)) return;
        // A free place, or that of the oldest; one that only waits goes last.
        Fire* f = &fire_[0];
        for (Fire& o : fire_) {
            if (!o.on) {
                f = &o;
                break;
            }
            if (o.born < f->born) f = &o;
        }
        *f = Fire{};
        f->on = f->waits = true;
        f->b = b;
        f->b.way = UnitOr(b.way, {0, 0, 1});
        f->b.strength = std::clamp(b.strength, 0.0f, 1.0f);
        const float speed = Len(b.speed);
        if (speed > 60.0f) f->b.speed = b.speed * (60.0f / speed);
        f->born = clock_ + std::clamp(b.after, 0.0f, 10.0f);
        if (clock_ >= f->born && (!Big(b.kind) || Beat())) Light(f, c);
    }

    // All of one picture for both eyes; `eye` is the middle between them. False: nothing to draw.
    bool Show(V3 eye, const Config& c, Shown* out) {
        using detail::Ease;
        using detail::Out;
        out->clock = clock_;
        out->balls = out->rings = out->lights = out->trails = out->splinters = 0;
        if (!c.on || !(last_ > 0)) return false;
        struct Far {
            const Fire* f;
            float away;
        } row[kFires];
        int n = 0;
        for (const Fire& f : fire_)
            if (f.on && !f.waits) row[n++] = {&f, Len(f.b.at - eye)};
        std::sort(row, row + n, [](const Far& a, const Far& b) { return a.away > b.away; });
        float covered = 0;  // of the view, roughly
        for (int i = 0; i < n; ++i) {
            const Fire& f = *row[i].f;
            const float u = U(f);
            if (u < 0 || u >= kLife) continue;
            // The nearer to the eyes the less light: a fire over the whole view must not blind.
            const float mild = 1.0f - 0.80f * Ease(0.30f, 1.0f, std::atan2(1.05f * f.size, std::max(row[i].away, 0.1f)));
            Ball* ball = &out->ball[out->balls++];
            MakeBall(f, u, row[i].away, mild, c, ball);
            const float half = std::asin(std::min(ball->bound / std::max(row[i].away, 0.1f), 1.0f)) / 0.85f;
            covered += std::min(half * half, 1.0f);
            const bool big = Big(f.b.kind);
            if (big && c.ring > 0 && f.b.floor > kNoFloor && f.b.at.y - f.b.floor < 1.3f * f.size && f.b.at.y > f.b.floor - 1.0f) {
                Ring r;
                r.at = {f.b.at.x, f.b.floor, f.b.at.z};
                r.radius = f.size * (0.20f + 2.0f * Out(u, 0.40f));
                r.width = f.size * (0.12f + 0.26f * Ease(0, 1.4f, u));
                r.height = f.size * (0.07f + 0.13f * Ease(0, 1.0f, u));
                r.much = 1.25f * std::min(c.ring, 2.0f) * Out(u, 0.05f) * std::exp(-u / 0.65f) * (1.0f - Ease(1.2f, 2.0f, u)) * (0.6f + 0.4f * f.b.strength);
                r.warm = std::exp(-u / 0.22f) * mild;
                r.grain = f.grain;
                if (r.much > 0.01f) out->ring[out->rings++] = r;
            }
            const float real = static_cast<float>(last_ - f.real);
            const float flash = f.flash * std::exp(-real / 0.10f), fire = Out(u, 0.04f) * std::exp(-std::pow(u / 0.50f, 1.4f));
            Glow g;
            g.at = f.b.at + V3{0, Rise(u) * 0.5f * f.size, 0};
            g.reach = f.size * (big ? 3.6f : 3.0f);
            const float power = (big ? 1.0f - 0.60f * f.calm : 0.55f) * mild * c.light * std::sqrt(c.bright);
            g.ground = (0.95f * fire + 0.70f * flash) * power;
            g.air = (0.34f * fire + 0.46f * flash) * power;
            if (g.ground + g.air > 0.012f) {
                // The three strongest.
                if (out->lights < kLightsShown) {
                    out->light[out->lights++] = g;
                } else {
                    Glow* least = std::min_element(out->light, out->light + kLightsShown, [](const Glow& a, const Glow& b) { return a.ground < b.ground; });
                    if (least->ground < g.ground) *least = g;
                }
            }
        }
        // What fills the view costs the card most: that is painted more coarsely, and in fewer steps, the same in both eyes. The frame rate goes before
        // the last fold of the smoke. (The two numbers: it does not change to and fro at one distance.)
        halved_ = covered > (halved_ ? 0.24f : 0.32f);
        out->halved = halved_;
        out->steps = static_cast<int>(std::clamp(44.0f - 12.0f * std::max(covered - 0.8f, 0.0f), 22.0f, 44.0f));
        // The splinters that smoke first: their trails are drawn from the same row.
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < count_; ++i) {
                const Spark& s = splinter_[i];
                if ((s.gold > 0) != (pass == 0) || clock_ < s.born) continue;
                if (pass == 0 && out->trails >= kMostTrails) break;
                out->splinter[out->splinters++] = s;
                out->trails += pass == 0;
            }
        }
        return out->balls > 0 || out->splinters > 0;
    }

    bool Busy() const { return count_ > 0 || Alive() > 0; }
    int Alive() const {
        int n = 0;
        for (const Fire& f : fire_) n += f.on;
        return n;
    }
    // What has gone off since the last step began.
    int News() const { return std::min(news_, kFires); }
    Told New(int i) const { return i >= 0 && i < News() ? told_[i] : Told{}; }
    Told Last() const { return New(News() - 1); }
    uint32_t Full() const { return full_; }     // so often there was no room for all splinters

    void Drop() {
        for (Fire& f : fire_) f.on = false;
        count_ = 0;
    }
    void Reset() {
        Drop();
        last_ = 0;
        clock_ = 0;
        tried_ = beat_ = -10;
    }

    static constexpr float kSmokes = 1.3f;      // s: so long a splinter's trail stays after it

private:
    struct Lobe {
        V3 dir;
        float out = 0, big = 0;       // shares of the size: how far it flies out, its radius
        float late = 0;               // u: it comes a little after the first
        float hot = 1, rise = 0;
    };
    struct Fire {
        bool on = false, waits = false;
        Blast b;
        float born = 0;               // the world's clock
        double real = 0;
        float size = 0, pace = 1, flash = 0;
        float calm = 0;               // 0..1: another has just gone off beside it: orange, not white
        int lobes = 0;
        Lobe lobe[kLobes];
        V3 grain;
    };
    static bool Big(Kind k) { return k == Kind::Gun || k == Kind::GivesWay; }
    // The big ones go off on a beat of 0.4 s of the headset's time: a ball of fire that lights up is a flash, too, and more than three a second are too many
    // for some eyes (WCAG 2.3.1). Those that come within a twentieth of a second go off together, as one; one in between waits for the next beat, 0.35 s at the most.
    bool Beat() {
        if (last_ - beat_ >= sparks::FlashGate::kApart) beat_ = last_;
        return last_ - beat_ <= 0.05;
    }
    float U(const Fire& f) const { return (clock_ - f.born) / f.pace; }
    // How far hot smoke has risen, in sizes.
    static float Rise(float u) { return 0.62f * (u - 0.45f * detail::Out(u, 0.45f)); }

    void Light(Fire* f, const Config& c) {
        const Blast& b = f->b;
        const bool big = Big(b.kind);
        f->waits = false;
        f->born = std::max(f->born, clock_ - 0.02f);
        f->real = last_;
        const float body = std::clamp(0.8f * b.height + 0.33f * b.width, 2.5f, 24.0f);
        f->size = body * (big ? 0.80f + 0.20f * b.strength : b.kind == Kind::Stab ? 0.36f + 0.08f * b.strength : 0.28f + 0.07f * b.strength) * c.size;
        // The small ones are gone sooner still: what the blade has done is to be seen, in slow motion too.
        f->pace = std::sqrt(f->size / 10.0f) * (big ? 1.0f : 0.8f);
        f->flash = big && c.flash ? 1.0f : 0.0f;  // at the sword's kill its own sparks have one
        // One after the other at one place: each would light the smoke of the last one up again, and that is a flash, too.
        for (const Fire& o : fire_)
            if (&o != f && o.on && !o.waits && last_ - o.real > 0.05 && Len(o.b.at - b.at) < 3.0f * f->size) f->calm = std::max(f->calm, 1.0f - detail::Ease(0.8f, 1.6f, static_cast<float>(last_ - o.real)));
        const uint32_t seed = ++blasts_ * 0x9E3779B9u;
        sparks::Dice d(seed, 0);
        f->grain = {d.Next(), d.Next(), d.Next()};
        const V3 up{0, 1, 0};
        // Fewer balls to each when several burn: together they fill the view.
        f->lobes = big ? (Alive() <= 2 ? kLobes : 9) : 8;
        for (int i = 0; i < f->lobes; ++i) {
            Lobe& l = f->lobe[i];
            const float x = (static_cast<float>(i) + 0.5f) / static_cast<float>(f->lobes);
            l.late = i ? d.From(0.0f, 0.10f) : 0.0f;
            l.hot = d.From(0.90f, 1.08f);
            if (big) {
                if (i == 0) {
                    l.dir = up;
                    l.out = 0.05f;
                    l.big = 0.40f;
                    l.rise = 0.9f;
                    continue;
                }
                // Evenly around (a spiral from pole to pole), more of it upward, and away from the shot.
                const float y = 1.0f - 2.0f * x, a = 2.39996f * static_cast<float>(i) + 6.2831853f * f->grain.x, r = std::sqrt(std::max(1.0f - y * y, 0.0f));
                l.dir = UnitOr(V3{r * std::cos(a), y * 0.9f + 0.22f, r * std::sin(a)} + b.way * (b.kind == Kind::Gun ? 0.45f * b.strength : 0.0f), up);
                l.out = d.From(0.34f, 0.62f);
                l.big = d.From(0.23f, 0.37f);
                l.rise = 0.55f + 0.75f * std::clamp(l.dir.y, -0.4f, 1.0f) + d.From(-0.15f, 0.15f);
            } else if (b.kind == Kind::Stab) {
                // A jet out where the blade came through, a shorter one back out of the wound.
                const bool back = i % 3 == 2;
                const float along = back ? 0.45f * x : x;
                l.dir = UnitOr(b.way * (back ? -1.0f : 1.0f) + d.Cone(up, 0, 3.14f) * 0.20f, b.way);
                l.out = 0.06f + 1.15f * along;
                l.big = 0.17f + 0.19f * along + d.From(-0.02f, 0.03f);
                l.late = 0.10f * along;
                l.rise = 0.5f;
            } else {
                // Flat along the cut, both ways, most of it the way the blade went.
                const float y = x * 1.6f - 0.6f;  // one beside the other, or it is a string of balls
                l.dir = UnitOr(b.way * (y < 0 ? -1.0f : 1.0f) + d.Cone(up, 0, 3.14f) * 0.20f, b.way);
                l.out = 0.95f * std::fabs(y) + d.From(-0.04f, 0.04f);
                l.big = 0.27f - 0.08f * std::fabs(y) + d.From(-0.03f, 0.03f);
                l.late = 0.09f * std::fabs(y);
                l.rise = 0.6f;
            }
        }
        const int before = count_;
        ThrowSplinters(*f, seed, c);
        told_[std::min(news_++, kFires - 1)] = {true, f->flash > 0, big && b.floor > kNoFloor, b.kind, f->size, Len(b.at - eye_), count_ - before, Alive()};
    }

    struct Make {
        int many;
        sparks::Kind kind;
        float slow, fast, few, dragLo, dragHi, lifeLo, lifeHi, sizeLo, sizeHi, bright, wide;
    };
    // The heavy ones glow longest, fly in long arcs and jump once off the ground; the first of them trail smoke. The fine ones are the crack
    // of it. Real gravity: from 10 m up it takes 1.4 s, and that slowness is what a big thing looks like (docs/SPARKS.md).
    void ThrowSplinters(const Fire& f, uint32_t seed, const Config& c) {
        static constexpr Make kBig[] = {{9, sparks::Kind::Drop, 13, 31, 1.0f, 0.10f, 0.28f, 1.5f, 2.5f, 0.060f, 0.115f, 0.95f, 1},
                                        {38, sparks::Kind::Drop, 7, 40, 1.4f, 0.25f, 0.80f, 0.9f, 2.2f, 0.026f, 0.060f, 0.9f, 0},
                                        {110, sparks::Kind::Spark, 16, 95, 1.6f, 1.3f, 3.8f, 0.35f, 1.15f, 0.013f, 0.028f, 1.0f, 0},
                                        {55, sparks::Kind::Ember, 4, 26, 1.4f, 1.2f, 2.6f, 1.2f, 3.0f, 0.012f, 0.024f, 0.62f, 0}};
        static constexpr Make kSmall[] = {{3, sparks::Kind::Drop, 10, 24, 1.0f, 0.15f, 0.35f, 0.9f, 1.6f, 0.040f, 0.075f, 0.9f, 0.6f},
                                          {12, sparks::Kind::Drop, 6, 26, 1.3f, 0.30f, 0.90f, 0.7f, 1.6f, 0.020f, 0.045f, 0.9f, 0},
                                          {28, sparks::Kind::Ember, 4, 22, 1.4f, 1.4f, 2.8f, 0.9f, 2.4f, 0.010f, 0.020f, 0.62f, 0}};
        const Blast& b = f.b;
        const bool big = Big(b.kind);
        const Make* kinds = big ? kBig : kSmall;
        const int most = big ? 4 : 3;
        const V3 up{0, 1, 0};
        int number = 100;
        for (int k = 0; k < most; ++k) {
            const Make& m = kinds[k];
            const int n = static_cast<int>(std::lround(static_cast<float>(m.many) * std::clamp(c.splinters, 0.0f, 2.0f) * (0.6f + 0.4f * b.strength)));
            for (int i = 0; i < n; ++i) {
                if (count_ >= kMostSplinters) {
                    ++full_;
                    return;
                }
                sparks::Dice d(seed, number++);
                V3 dir;
                if (big) {
                    // Most out to the sides and up: what flies down hits the ground at once.
                    dir = d.Cone(up, k == 0 ? 0.25f : 0.0f, k == 0 ? 1.45f : 2.0f);
                    dir = UnitOr(dir + b.way * ((b.kind == Kind::Gun ? 0.55f : 0.10f) * b.strength), up);
                } else if (b.kind == Kind::Stab) {
                    dir = d.Cone(b.way * (d.Next() < 0.72f ? 1.0f : -1.0f), 0.12f, 0.65f);
                } else {
                    dir = UnitOr(d.Cone(b.way, 0, 0.75f) + up * 0.25f, b.way);
                }
                Spark s;
                sparks::Put(s.at, b.at + dir * (f.size * d.From(0.03f, 0.16f)));
                sparks::Put(s.way, dir * (d.Few(m.slow, m.fast, m.few) * f.pace) + b.speed * 0.35f);
                s.born = f.born + 0.05f * d.Next() * d.Next();
                s.life = d.From(m.lifeLo, m.lifeHi) * (0.5f + 0.5f * f.pace);
                s.drag = d.From(m.dragLo, m.dragHi);
                s.size = d.Few(m.sizeLo, m.sizeHi);
                s.bright = m.bright * d.From(0.75f, 1.0f);
                s.kind = static_cast<float>(m.kind);
                s.seed = d.Next();
                s.gold = m.wide > 0 ? m.wide * f.size * d.From(0.022f, 0.040f) : 0.0f;  // how thick its trail begins
                if (b.floor > kNoFloor) sparks::Land(&s, b.floor, 0.0f);
                splinter_[count_++] = s;
            }
        }
    }

    // Where its balls are at `u`, how hot, how thick the smoke.
    static void MakeBall(const Fire& f, float u, float away, float mild, const Config& c, Ball* o) {
        using detail::Ease;
        using detail::Out;
        const float H = f.size, real = u * f.pace;
        *o = Ball{};
        o->origin = f.b.at;
        o->lobes = f.lobes;
        // It goes on a little with the enemy's own way, and leans away from the shot.
        const V3 gone = f.b.speed * (0.35f * 0.6f * Out(real, 0.6f)) + f.b.way * (f.b.kind == Kind::Gun ? 0.10f * H * f.b.strength * Out(u, 0.3f) : 0.0f);
        const float rise = Rise(u) * H;
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (int i = 0; i < f.lobes; ++i) {
            const Lobe& l = f.lobe[i];
            const float t = u - l.late;
            const float grow = Out(t, 0.10f) + 0.45f * Out(t, 1.5f);  // out at once, then it goes on swelling as it thins
            V3 p = gone + l.dir * (l.out * H * (Out(t, 0.15f) + 0.35f * Out(t, 1.4f))) + V3{0, rise * l.rise, 0};
            const float r = std::max(l.big * H * grow, 0.001f);
            // Smoke does not go into the ground: it spreads on it.
            if (f.b.floor > kNoFloor) p.y = std::max(p.y, f.b.floor - f.b.at.y + 0.45f * r);
            o->lobe[i] = p;
            o->radius[i] = r;
            o->heat[i] = t > 0 ? 1.16f * l.hot * (1.0f - 0.32f * f.calm) * std::exp(-std::pow(t / 0.78f, 1.15f)) : 0.0f;
            lo = {std::min(lo.x, p.x - r), std::min(lo.y, p.y - r), std::min(lo.z, p.z - r)};
            hi = {std::max(hi.x, p.x + r), std::max(hi.y, p.y + r), std::max(hi.z, p.z + r)};
        }
        o->swell = H * (0.030f + 0.060f * Ease(0.0f, 0.30f, u) + 0.055f * Ease(1.4f, 3.0f, u));
        o->soft = H * (0.026f + 0.13f * Ease(0.4f, 2.4f, u));
        o->worn = H * 0.12f * Ease(1.2f, 3.1f, u);
        o->join = 22.0f / H;
        o->middle = (lo + hi) * 0.5f;
        for (int i = 0; i < f.lobes; ++i) o->bound = std::max(o->bound, Len(o->lobe[i] - o->middle) + o->radius[i] + o->swell + 0.06f * H);
        // How much of it a ray meets that goes right through: at first no light comes through, at last next to nothing is left.
        const float thick = 19.0f * std::exp(-std::max(u - 0.60f, 0.0f) / 0.85f) * (1.0f - Ease(2.1f, kLife, u)) * Out(u + 0.02f, 0.03f);
        o->dense = thick / (0.5f * H) * (0.35f + 0.65f * std::min(c.smoke, 1.0f) + 0.5f * std::max(c.smoke - 1.0f, 0.0f));
        if (c.smoke < 1.0f) o->dense *= 1.0f - (1.0f - c.smoke) * Ease(0.5f, 1.0f, u);
        o->bright = c.bright * mild;
        o->mottle = 0.20f + 0.75f * Ease(0.10f, 0.9f, u);
        o->bounce = 0.55f * std::exp(-u / 0.45f) * mild;
        const float inside = 1.0f - Ease(0.7f, 1.7f, away / std::max(o->bound, 0.1f));
        // Around the pilot it is thin: they are to see the next enemy through it.
        o->veil = 1.0f - 0.50f * inside;
        o->open = 1.5f;
        o->whole = 3.0f + 0.7f * H;
        o->tiles = 1.0f / (H * (0.55f + 0.65f * Out(u, 0.12f) + 0.35f * Out(u, 1.6f)));
        // The cube goes along with the middle of the fire, and rolls slowly against it.
        const V3 with = gone + V3{0, rise * 0.75f, 0};
        o->grain = f.grain - with * o->tiles + V3{0.02f, -0.10f, 0.015f} * u;
    }

    // `test`: one 30 m ahead, where the pilot looked as it went off.
    void Try(const StepIn& in, const Config& c) {
        if (in.now - tried_ < 5.0) return;
        tried_ = in.now;
        const V3 ahead = UnitOr({in.ahead.x, 0, in.ahead.z}, {0, 0, 1}), side = Cross(V3{0, 1, 0}, ahead);
        Blast b;
        b.floor = in.floor;
        b.at = {in.eye.x + ahead.x * 30.0f, (in.floor > kNoFloor ? in.floor : in.eye.y - 9.0f) + 5.5f, in.eye.z + ahead.z * 30.0f};
        b.kind = c.test == Test::Cut ? Kind::Cut : c.test == Test::Stab ? Kind::Stab : c.test == Test::End ? Kind::GivesWay : Kind::Gun;
        b.way = b.kind == Kind::Cut ? UnitOr(side * 0.9f - V3{0, 0.35f, 0}, side) : ahead;
        Go(b, c);
    }

    Fire fire_[kFires];
    Spark splinter_[kMostSplinters];
    int count_ = 0;
    bool halved_ = false;
    double beat_ = -10;
    Told told_[kFires];
    int news_ = 0;
    V3 eye_;
    double last_ = 0, tried_ = -10;
    float clock_ = 0;
    uint32_t blasts_ = 0, full_ = 0;
};

}  // namespace rv::boom
