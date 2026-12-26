#pragma once
// The life of the sword's sparks (docs/SPARKS.md "What happens when"): the blade, its hits and its touches in, frame by frame; the
// sparks, the flash and the lights of one picture out.
//
// Two clocks. The sparks go by the world's, which a kill slows down (blade/KillSlow.h): they hang in the air with everything else. The
// flash goes by the headset's, or slow motion would hold it up before the pilot's eyes. Both are kept with each game frame, and a
// picture gets those of the frame it was drawn from: what the blade does in it and what flies from it belong together, in both eyes.
//
// Not thread-safe (sparks/Sparks.cpp has the lock). No allocation. Pure: sparks_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeTypes.h"
#include "slash/SlashPlane.h"
#include "sparks/SparkConfig.h"
#include "sparks/SparkContact.h"
#include "sparks/SparkMath.h"

namespace rv::sparks {

using slash::Seat;

// A part of the AC itself, as a rounded stick: what the blade touches there is no touch.
struct Own {
    V3 a, b;
    float radius = 0;
};
inline constexpr int kMostOwn = 6;

struct FrameIn {
    uint64_t frame = 0;    // the present count at the camera write
    double at = 0;         // s, the headset's time
    float speed = 1;       // how fast the world runs
    bool placed = false;   // the AC is there, in play, and its place is known
    Seat seat;
    blade::Blade b;        // `there` false: none
    // The hits' part, what is new in it since the frame before.
    bool hit = false, killed = false;
    float share = 0;       // 0..1 of a full hit
    V3 hitAt, hitIn;       // the deepest place on the beam; where the beam goes into the enemy
    bool contact = false;  // no swing made this hit (blade/BladeHits.h Seen::contact): the next two are its
    bool pierced = false;  // the blade went in along itself
    V3 hitWay;             // m/s: how the blade went through the enemy
    bool touching = false; // the beam is in an enemy's capsule now
    V3 touchIn;            // where it goes in
    int owns = 0;
    Own own[kMostOwn];
};
// For the log.
struct Told {
    bool burst = false, killed = false, stab = false, flash = false;
    int sparks = 0;
    float power = 0, speed = 0;
    V3 at;                  // in the seat's space
};

// One light on the scene (SparkShaders.h LightPS).
struct Light {
    V3 at;                  // in the world
    float reach = 8;        // metres: there it is nothing
    float power = 0;
};
inline constexpr int kLights = 3;
inline constexpr int kFlares = 6;

// All of one picture, for both eyes.
struct Shown {
    int count = 0;          // of `spark`: the sparks, then the flares
    float clock = 0;
    Spark spark[kMost + kFlares];
    int lights = 0;
    Light light[kLights];
    Ask ask;                // lines: 0 nothing to ask
};

class Story {
public:
    Told Step(const FrameIn& in, const Config& c) {
        Told told;
        if (!c.on || !in.placed) {
            Reset();
            return told;
        }
        if (last_ > 0 && (in.at - last_ > 1.0 || Len(in.seat.at - seat_.at) > 60.0f)) Drop();  // the AC is somewhere else at once
        const float dt = last_ > 0 ? static_cast<float>(std::clamp(in.at - last_, 0.0, 0.1)) : 0.0f;
        if (!count_ && clock_ > 30.0f) Begin();  // nothing flies: small numbers stay exact
        clock_ += dt * std::clamp(in.speed, 0.0f, 2.0f);
        last_ = in.at;
        seat_ = in.seat;

        Kept& k = kept_[in.frame % kFrames];
        const Kept* before = At(in.frame - 1);
        k = Kept{};
        k.frame = in.frame;
        k.real = in.at;
        k.clock = clock_;
        k.seat = in.seat;
        k.lit = in.b.there && in.b.on && in.b.lit > 0.3f && Good(in.b);
        k.root = Point(in.b.root);
        k.tip = Point(in.b.tip);
        k.owns = std::clamp(in.owns, 0, kMostOwn);
        std::copy(in.own, in.own + k.owns, k.own);
        if (in.touching) enemyAt_ = in.at;
        // The blade's way, against the cockpit: at 200 m/s the AC's own travel would count as the cut's.
        if (k.lit && before && before->lit && in.at > before->real && in.at - before->real < 0.12) {
            const float s = 1.0f / static_cast<float>(in.at - before->real);
            const V3 a = before->seat.In(Mid(*before)), b = in.seat.In(Mid(k));
            const V3 v = (b - a) * s;
            // The newest way that is no mere rest of the swing: a hit is told a frame or two after it, an arrival when the arm is through.
            if (Len(v) < 400.0f && (Len(v) >= 0.6f * fast_.speed || in.at - fast_.at > 0.35)) fast_ = {v, Len(v), in.at};
        }
        Age(in.at);
        if (in.hit || in.killed) Hit(in, c, k, &told);
        if (c.test != Test::No) Try(in, c, &told);
        // Without the scene's depth nothing can be asked; then the hits' capsule says where the blade is in an enemy.
        if (in.at - blindAt_ < 0.5 && c.test != Test::Contact) Feed(in.touching && k.lit, true, in.touchIn, Outward(k, in.touchIn), k, before, c);
        return told;
    }

    // The scene along the lines that Show asked for.
    void Take(const Answer& r, const Config& c) {
        const Kept* k = At(r.ask.frame);
        if (!c.on || !k || !(last_ > 0)) return;
        if (r.ask.lines > 0 && k->lit) {
            const V3 way = k->tip - k->root;
            // Not where it comes out of the weapon.
            const Entry e = EnterAt(r, 0, kFromRoot / std::max(Len(way), 0.5f));
            const bool on = e.on && !Mine(*k, e.at);
            Feed(on, enemyAt_ > 0 && std::fabs(k->real - enemyAt_) < 0.15, e.at, e.normal, *k, At(r.ask.frame - 1), c);
        }
        for (int i = 1; i < r.ask.lines; ++i) {  // the plumb lines
            const Entry e = EnterAt(r, i);
            if (e.on && e.normal.y > 0.75f && r.ask.burst >= 0 && r.ask.burst < kFlashes) Ground(&flash_[r.ask.burst], e.at.y);
        }
    }

    // The picture of game frame `frame`, seen from `eye` (the middle between the two). False: nothing to draw and nothing to ask.
    bool Show(uint64_t frame, double now, V3 eye, const Config& c, Shown* out) {
        out->count = out->lights = 0;
        out->ask = Ask{};
        if (!c.on || !(last_ > 0) || now - last_ > 0.35) return false;
        const Kept* k = At(frame);
        for (int back = 1; back <= 4 && !k && frame > static_cast<uint64_t>(back); ++back) k = At(frame - static_cast<uint64_t>(back));
        if (!k) return false;
        out->clock = k->clock;
        for (int i = 0; i < count_; ++i) {
            const float age = k->clock - spark_[i].born;
            if (age >= 0 && age < spark_[i].life) out->spark[out->count++] = spark_[i];
        }
        auto gently = [&](V3 at) { return std::clamp((Len(at - eye) - 1.0f) / 7.0f, 0.15f, 1.0f); };  // close to the eyes: less, or the view is full of it
        for (int i = 0; i < kFlashes; ++i) {
            const Flash& f = flash_[i];
            const float t = static_cast<float>(k->real - f.real), w = k->clock - f.clock;
            if (!f.on || t < 0) continue;
            const float mild = gently(f.at);
            float light = f.lit * std::exp(-t / 0.11f) * End(t, 0.55f) + 0.30f * (1.0f - std::exp(-w / 0.10f)) * std::exp(-w / 0.55f) * End(w, 2.0f);
            light *= f.power * mild * c.light;
            // Less far as it gets weaker: its edge is not seen then, and each square metre of it costs the card.
            if (light > 0.02f && out->lights < kLights) out->light[out->lights++] = {f.at, (f.killed ? 5.6f : 4.8f) * std::clamp(0.45f + 1.1f * light, 0.0f, 1.0f), light};
            if (f.lit > 0 && t < 0.40f) {
                Spark s;
                Put(s.at, f.at);
                s.kind = static_cast<float>(Kind::Flare);
                s.life = (f.killed ? 4.2f : 3.2f) * (0.6f + 0.4f * f.power) * c.size;
                s.bright = f.lit * mild * std::exp(-t / 0.035f);  // the pop: three frames
                s.gold = f.lit * mild * std::exp(-t / 0.13f) * End(t, 0.40f);
                s.seed = 1;  // with its star
                Flare(s, k->clock, out);
            }
        }
        // Where the blade is in something: on the blade of this very picture.
        const V3 u = UnitOr(k->tip - k->root, {0, 0, 1}), at = touch_.alone ? touch_.at : k->root + u * std::min(touch_.along, Len(k->tip - k->root));
        const float old = static_cast<float>(k->real - touch_.real), glow = std::clamp(touch_.level * std::exp(-std::max(old - 0.10f, 0.0f) / 0.10f) * (1.5f - 0.7f * Len(at - touch_.at)), 0.0f, 1.0f);
        if (glow > 0.02f && (k->lit || touch_.alone)) {  // a blade that has swung on glows no more: it was there two frames ago
            const float mild = gently(at), alive = 1.0f + 0.05f * std::sin(static_cast<float>(std::fmod(k->real, 100.0)) * 9.0f);  // hardly: nothing here may flicker
            Spark s;
            Put(s.at, at + touch_.out * 0.10f);
            s.kind = static_cast<float>(Kind::Flare);
            s.life = (0.90f + 0.50f * touch_.level) * c.size;
            s.bright = 0.55f * glow * mild * alive;
            s.gold = 0.75f * glow * mild * alive;
            s.seed = 0;
            if (c.flash) Flare(s, k->clock, out);
            float burns = 0.30f * glow * mild * alive * c.light;
            for (int i = 0; i < out->lights; ++i)
                if (Len(out->light[i].at - at) < 3.0f) burns -= out->light[i].power;  // the hit's own flash lights the same place: what is left to the touch
            if (burns > 0.02f && out->lights < kLights) out->light[out->lights++] = {at + touch_.out * 0.5f, 3.6f, burns};
        }
        // What this picture is asked.
        if (k->lit && (c.contact || c.world)) {
            out->ask.a[0] = k->root;
            out->ask.b[0] = k->tip;
            out->ask.lines = 1;
        } else {
            out->ask.a[0] = out->ask.b[0] = k->seat.at;  // the first line is the blade's, always
        }
        for (int i = 0; i < kFlashes; ++i) {
            const Flash& f = flash_[i];
            if (!f.on || f.ground || k->real < f.real || k->real - f.real > 0.6) continue;
            // Three plumb lines before the wound, as the pilot sees it: the enemy itself hides the ground right under it.
            const V3 to = UnitOr({eye.x - f.at.x, 0, eye.z - f.at.z}, {0, 0, 1}), side = Cross({0, 1, 0}, to);
            const float turn = static_cast<float>((frame % 3) + 1);  // other places in the next pictures
            const V3 from[3] = {f.at + to * (1.2f * turn), f.at + side * (2.0f + 1.4f * turn) + to, f.at - side * (2.0f + 1.4f * turn) + to};
            for (int n = 0; n < 3; ++n) {
                out->ask.a[1 + n] = from[n];
                out->ask.b[1 + n] = from[n] - V3{0, 22.0f, 0};
            }
            out->ask.lines = kLines;
            out->ask.burst = i;
            break;
        }
        out->ask.frame = k->frame;
        return out->count > 0 || out->lights > 0 || out->ask.lines > 0;
    }

    // How hard the blade grinds in something now, 0..1, for the hand and the ears. Under 0: it does not.
    float Grind(double now, bool* enemy) const {
        *enemy = touch_.enemy;
        return now - touch_.real < 0.12 ? touch_.level : -1.0f;
    }
    int Alive() const { return count_; }
    uint32_t Full() const { return full_; }          // so often there was no room for all
    uint32_t Touches() const { return stream_.Touches(); }
    uint32_t Thrown() const { return thrown_; }      // sparks so far
    void NoDepth(double now) { blindAt_ = now; }     // a picture without the scene's depth

    void Drop() {
        count_ = 0;
        for (Flash& f : flash_) f.on = false;
        touch_ = {};
        stream_.Reset();
        fast_ = {};
        enemyAt_ = 0;
    }
    void Reset() {
        Drop();
        last_ = 0;
        clock_ = 0;
                tried_ = -10;
        for (Kept& k : kept_) k = Kept{};
    }

private:
    static constexpr int kFrames = 32, kFlashes = 4;
    static constexpr float kFromRoot = 1.4f;   // metres of the blade that touch nothing: the weapon is there
    static constexpr float kOwnBody = 2.4f;    // metres around the AC's own middle
    struct Kept {
        uint64_t frame = ~0ull;
        double real = 0;
        float clock = 0;
        Seat seat;
        bool lit = false;
        V3 root, tip;
        int owns = 0;
        Own own[kMostOwn];
    };
    struct Flash {
        bool on = false, killed = false, ground = false;
        V3 at;
        double real = 0;
        float clock = 0, power = 0;
        float lit = 0;            // 0: the gate did not let its flash through
    };
    struct Fast {
        V3 way;                   // m/s in the seat's space
        float speed = 0;
        double at = -10;
    };
    struct Glow {
        double real = -10;
        float level = 0, along = 0;
        V3 out, at;
        bool enemy = false;
        bool alone = false;       // `test contact`: no blade is there
    };

    static V3 Point(blade::P3 p) { return {p.x, p.y, p.z}; }
    static bool Good(const blade::Blade& b) { return Finite(Point(b.root)) && Finite(Point(b.tip)) && Len(Point(b.tip) - Point(b.root)) > 0.3f; }
    static V3 Mid(const Kept& k) { return k.root + (k.tip - k.root) * 0.72f; }
    static float End(float t, float at) { return std::clamp((at - t) / (0.3f * at), 0.0f, 1.0f); }  // to nothing in the last third
    const Kept* At(uint64_t frame) const {
        const Kept& k = kept_[frame % kFrames];
        return k.frame == frame ? &k : nullptr;
    }
    // The world's clock from 0 again, and everything that knows it.
    void Begin() {
        for (Kept& k : kept_) k.clock -= clock_;
        for (Flash& f : flash_) f.clock -= clock_;
        stream_.Earlier(clock_);
        clock_ = 0;
    }
    static void Flare(Spark s, float clock, Shown* out) {
        if (out->count >= kMost + kFlares || !(s.bright + s.gold > 0.003f)) return;
        s.born = clock;
        out->spark[out->count++] = s;
    }
    // Out of what the blade is in: to the pilot, and back along the blade.
    static V3 Outward(const Kept& k, V3 at) {
        const V3 eye = k.seat.at + V3{0, 8.5f, 0}, u = UnitOr(k.tip - k.root, {0, 0, 1});
        return UnitOr(UnitOr(eye - at, u * -1.0f) * 0.7f - u * 0.3f, u * -1.0f);
    }
    // On the AC itself: its arms, the other weapon, its body.
    static bool Mine(const Kept& k, V3 p) {
        const V3 d = p - k.seat.at;
        if (std::hypot(d.x, d.z) < kOwnBody && d.y > 0.6f && d.y < 10.0f) return true;
        for (int i = 0; i < k.owns; ++i) {
            const V3 e = k.own[i].b - k.own[i].a, q = p - k.own[i].a;
            const float t = std::clamp(Dot(q, e) / std::max(Dot(e, e), 1e-6f), 0.0f, 1.0f);
            if (Len(q - e * t) < k.own[i].radius) return true;
        }
        return false;
    }

    // The ones that are out make room.
    void Age(double now) {
        int n = 0;
        for (int i = 0; i < count_; ++i)
            if (clock_ - spark_[i].born < spark_[i].life + 0.2f) spark_[n++] = spark_[i];  // a picture may be some frames behind
        count_ = n;
        for (Flash& f : flash_)
            if (f.on && now - f.real > 1.0 && clock_ - f.clock > 2.0f) f.on = false;
    }
    Row Room() { return {spark_ + count_, kMost - count_}; }
    void Threw(const Row& row) {
        count_ += row.count;
        thrown_ += static_cast<uint32_t>(row.count);
        if (row.full) ++full_;
    }

    void Hit(const FrameIn& in, const Config& c, const Kept& k, Told* told) {
        Burst b;
        const V3 u = UnitOr(k.tip - k.root, in.seat.Ahead());
        const bool fresh = in.at - fast_.at < 0.5 && fast_.speed > 1.0f;
        const V3 way = in.contact ? in.hitWay : fresh ? in.seat.DirOut(fast_.way) : in.seat.Right();
        const V3 line = UnitOr(way, in.seat.Right());
        b.stab = in.contact ? in.pierced : in.b.stab;  // the hand's part knows (blade/BladeFlow.h "THE STAB")
        b.killed = in.killed;
        b.power = std::clamp(in.share, 0.15f, 1.0f);
        // Where the blade goes in, a little deeper: the enemy's shape is thinner than what it is hit by.
        b.at = in.hitIn + (in.hitAt - in.hitIn) * 0.35f;
        b.out = b.stab ? u * -1.0f : Outward(k, b.at);
        b.line = b.stab ? u : line;
        b.seed = ++bursts_ * 0x9E3779B9u;
        Go(b, in.at, c, told);
        told->speed = in.contact ? Len(in.hitWay) : fast_.speed;
    }
    void Go(const Burst& b, double now, const Config& c, Told* told) {
        if (!Finite(b.at)) return;
        Row row = Room();
        Throw(b, {c.amount, c.embers}, clock_, &row);
        Threw(row);
        Flash* f = &flash_[0];
        for (Flash& o : flash_)
            if (!o.on) f = &o;
            else if (f->on && o.real < f->real) f = &o;
        *f = Flash{};
        f->on = true;
        f->killed = b.killed;
        f->at = b.at + b.out * 0.35f;
        f->real = now;
        f->clock = clock_;
        f->power = b.killed ? 1.0f : 0.45f + 0.45f * b.power;
        f->lit = c.flash && gate_.Allow(now) ? 1.0f : 0.0f;
        told->burst = true;
        told->killed = b.killed;
        told->stab = b.stab;
        told->flash = f->lit > 0;
        told->sparks = row.count;
        told->power = b.power;
        told->at = seat_.In(b.at);
    }

    // One look at whether the blade is in something, by the card's answer or by the hits' capsule.
    void Feed(bool on, bool enemy, V3 at, V3 out, const Kept& k, const Kept* before, const Config& c) {
        Stream::Touch t;
        t.on = on && (enemy ? c.contact : c.world) && Finite(at) && Finite(out);
        t.enemy = enemy;
        t.at = at;
        t.out = out;
        t.real = k.real;
        t.clock = k.clock;
        t.along = Len(at - k.root);
        if (before && before->lit && k.real > before->real && k.real - before->real < 0.12) {
            const V3 u0 = UnitOr(before->tip - before->root, {0, 0, 1});
            t.way = (at - (before->root + u0 * t.along)) * (1.0f / static_cast<float>(k.real - before->real));
            const float n = Len(t.way);
            if (n > 60.0f) t.way = t.way * (60.0f / n);
        }
        Scrape s;
        int count = 0;
        if (stream_.Step(t, {c.amount, c.embers}, &s, &count)) {
            Row row = Room();
            Throw(s, count, {c.amount, c.embers}, &row);
            Threw(row);
        }
        if (!t.on || t.real <= touch_.real) return;
        const V3 slide = t.way - t.out * Dot(t.way, t.out);
        const float want = (enemy ? 0.55f : 0.35f) + 0.45f * std::clamp(Len(slide) / 25.0f, 0.0f, 1.0f);
        // It comes up in about a tenth of a second and never jumps.
        const float was = t.real - touch_.real < 0.3 ? touch_.level : 0.0f, dt = static_cast<float>(std::clamp(t.real - touch_.real, 0.0, 0.05));
        touch_ = {t.real, was + (want - was) * (1.0f - std::exp(-std::max(dt, 0.014f) / 0.07f)), t.along, t.out, t.at, enemy};
    }

    void Ground(Flash* f, float y) {
        if (!f->on || f->ground || y > f->at.y + 0.5f) return;
        f->ground = true;
        // Whatever flies near it falls on it.
        for (int i = 0; i < count_; ++i)
            if (Len(Of(spark_[i].at) - f->at) < 12.0f) Land(&spark_[i], y, clock_ - spark_[i].born);
    }

    // `test`: one ahead of the seat every two seconds, without an enemy.
    void Try(const FrameIn& in, const Config& c, Told* told) {
        const V3 right = in.seat.Right(), ahead = in.seat.Ahead();
        if (c.test == Test::Contact) {
            const float t = static_cast<float>(std::fmod(in.at, 1000.0));
            Stream::Touch k;
            k.on = k.enemy = true;
            k.at = in.seat.Out({2.6f * std::sin(1.7f * t), 7.6f + 0.7f * std::sin(2.9f * t), 9.0f});
            k.way = right * (2.6f * 1.7f * std::cos(1.7f * t)) + V3{0, 0.7f * 2.9f * std::cos(2.9f * t), 0};
            k.out = ahead * -1.0f;
            k.real = in.at;
            k.clock = clock_;
            Scrape s;
            int count = 0;
            if (stream_.Step(k, {c.amount, c.embers}, &s, &count)) {
                Row row = Room();
                Throw(s, count, {c.amount, c.embers}, &row);
                Threw(row);
            }
            touch_ = {in.at, 0.7f, 0, k.out, k.at, true, true};
            return;
        }
        if (in.at - tried_ < (c.test == Test::Kill ? 3.0 : 2.0)) return;
        tried_ = in.at;
        Burst b;
        b.stab = c.test == Test::Stab;
        b.killed = c.test == Test::Kill;
        b.at = in.seat.Out({0.6f, 7.8f, 9.0f});
        b.line = b.stab ? ahead : UnitOr(right * 0.86f - V3{0, 0.5f, 0}, right);
        b.out = ahead * -1.0f;
        b.power = 0.8f;
        b.seed = ++bursts_ * 0x9E3779B9u;
        Go(b, in.at, c, told);
    }

    Spark spark_[kMost];
    int count_ = 0;
    Kept kept_[kFrames];
    Flash flash_[kFlashes];
    Glow touch_;
    Fast fast_;
    Stream stream_;
    FlashGate gate_;
    Seat seat_;
    double last_ = 0, blindAt_ = -10, enemyAt_ = 0, tried_ = -10;
    float clock_ = 0;
    uint32_t bursts_ = 0, full_ = 0, thrown_ = 0;
};

}  // namespace rv::sparks
