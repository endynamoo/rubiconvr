#pragma once
// Which slashes hang in the air, and where (docs/SWORD-SLASH.md "Its life"). This is the PLACE of a slash and nothing of its
// picture: ours (slash/SlashPass.h) and the game's own effect, once it is caught, go by the same `Place`.
//
// A slash is born at the touch, or, in a swing that meets nothing, as the blade passes straight ahead. For the first moment it goes with the cockpit,
// then it stays in the world, as the game's own does. A swing that touches something after its slash was born gets it anew there.
//
// Not thread-safe (slash/SwordSlash.cpp has the lock). Pure: sword_slash_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "slash/SlashConfig.h"
#include "slash/SlashPlane.h"

namespace rv::slash {

inline constexpr int kMostSlashes = 3;    // both swings of an attack, and one still fading
inline constexpr float kSettles = 0.10f;  // seconds: until then its angle still follows the stroke's plane
inline constexpr float kDying = 0.6f;     // of its greatest speed: a swing that never gets past straight ahead is over
inline constexpr double kFrames = 0.35;   // seconds without a frame of the arms: nothing is shown

// One slash in the picture of one game frame, in the world.
struct Place {
    V3 centre;           // the touch, or where the blade passed
    Axes axes;           // along the line the way the tip went, the cut's normal, away from the pilot along the blade
    float half = 15;     // metres to either end
    float size = 1;      // times everything
    float age = 0, life = 0.9f;  // seconds
    bool touched = false;
    bool stab = false;    // `axes.line` is the way the blade went in
    uint32_t number = 0;  // one more with each slash that is born, from 1
};

// ---- For the game's own slash in place of our picture ---------------------------------------------------------------------

// Takes what is around the game's slash to where ours is: turned from its axes to ours about its middle, and moved.
struct Carry {
    V3 row[3];  // where x, y and z go, times the scale
    V3 from, to;
    V3 Dir(V3 d) const { return row[0] * d.x + row[1] * d.y + row[2] * d.z; }
    V3 Point(V3 p) const { return to + Dir(p - from); }
    // The same as the game writes a matrix: rows X, Y, Z, place; p' = p * M.
    void Matrix(float m[16]) const {
        const V3 r[4] = {row[0], row[1], row[2], to - Dir(from)};
        for (int i = 0; i < 4; ++i) {
            m[i * 4] = r[i].x;
            m[i * 4 + 1] = r[i].y;
            m[i * 4 + 2] = r[i].z;
            m[i * 4 + 3] = i == 3 ? 1.0f : 0.0f;
        }
    }
};
// `game`: where the caught one was, in the world (GameSlash below makes it from the cockpit it was caught in).
inline Carry CarryTo(const Place& game, const Place& to) {
    Carry c;
    const float k = game.size > 0 ? to.size / game.size : 1.0f;
    const Axes &a = game.axes, &b = to.axes;
    auto row = [&](float V3::*e) { return (b.line * (a.line.*e) + b.normal * (a.normal.*e) + b.away * (a.away.*e)) * k; };
    c.row[0] = row(&V3::x);
    c.row[1] = row(&V3::y);
    c.row[2] = row(&V3::z);
    c.from = game.centre;
    c.to = to.centre;
    return c;
}
// The game's slash as it stands before the cockpit [live for the angle; the middle is a guess from the picture].
inline Place GameSlash(const Seat& seat) {
    Place p;
    const Axes a = GameAxes();
    p.axes = {seat.DirOut(a.line), seat.DirOut(a.normal), seat.DirOut(a.away)};
    p.centre = seat.Out({0.6f, 8.5f, 9.0f});
    return p;
}

// ---- The words on a cut ----------------------------------------------------------------------------------------------------

// Turned about an axis. For the pilot, who looks along z with x to the right: about z, x goes up (against the clock).
inline V3 About(V3 v, V3 axis, float degrees) {
    const float a = degrees * 0.017453293f, c = std::cos(a), s = std::sin(a);
    return v * c + Cross(axis, v) * s + axis * (Dot(axis, v) * (1 - c));
}
inline Axes Turned(Axes a, const Config& w) {
    if (w.hold) a = GameAxes();
    auto turn = [&](V3 v) {
        v = About(v, {0, 0, 1}, -w.turn[0]);
        v = About(v, {1, 0, 0}, -w.turn[1]);
        return About(v, {0, 1, 0}, w.turn[2]);
    };
    return {turn(a.line), turn(a.normal), turn(a.away)};
}

// ---- The slashes -----------------------------------------------------------------------------------------------------------

struct FrameIn {
    uint64_t frame = 0;   // the present count at the camera write
    double at = 0;        // seconds, the clock the pictures are asked with
    bool placed = false;  // the player's AC is there and its place is known
    Swings::In swing;     // the blade, the seat, the touch
};
// What happened in a step, for the log.
struct Told {
    bool born = false, again = false, nothing = false;  // nothing: a swing ended without a cut
    bool touched = false;
    uint32_t number = 0;
    Cut cut;    // before the words
    Axes seen;  // after them, for the pilot
    float peak = 0;
};

class Slashes {
public:
    Told Step(const FrameIn& in, const Config& c) {
        Told t;
        if (!c.on || !in.placed) {
            Reset();
            return t;
        }
        // The AC is somewhere else at once (a new sortie): what hangs in the world is not near it.
        if (last_ > 0 && (in.at - last_ > 1.0 || Len(in.swing.seat.at - seat_.at) > 60.0f)) Drop();
        seat_ = in.swing.seat;
        last_ = in.at;
        seats_[in.frame % kSeats] = {in.frame, seat_};
        const Swings::Out o = swings_.Step(in.swing);
        // A stroke cut short by the next one before its slash was born.
        if (o.before && born_ != o.number - 1 && o.last.kind != Kind::None) Born(o.last, o.number - 1, false, in.at, c, &t);
        for (One& s : all_) {
            if (!s.on) continue;
            if (s.stroke == o.stroke && s.swing && o.cutting && o.cut.kind == Kind::Cut && in.at - s.born < kSettles) s.raw = Nearer(s.raw, o.cut.axes, 0.4f);
            if (!s.left && in.at - s.born >= static_cast<double>(c.follow)) {
                s.left = true;
                s.seat = seat_;
            }
        }
        const bool some = o.cut.kind != Kind::None;
        // Another stroke of the same swing: drawn back, then cut, and the cut is what the swing was for; or cut, and the arm
        // comes back. The faster one is the swing; one that has hit stays where it hit.
        const bool lesser = o.first > 0 && (touched_ == o.number || o.peak < kFaster * o.first);
        if (some && (o.cutting || o.ended) && (!lesser || (o.touched && touched_ != o.number))) {
            const bool middle = o.past || o.speed < kDying * o.peak || o.ended;
            if (born_ != o.number || (stroke_ != o.stroke && !lesser)) {
                if (o.touched || middle) Born(o.cut, o.number, o.touched, in.at, c, &t, o.stroke);
            } else if (o.touched && touched_ != o.number) {
                Born(o.cut, o.number, true, in.at, c, &t, o.stroke);
                t.again = true;
            }
        }
        if (o.ended && !some && born_ != o.number) t.nothing = true;
        if (c.test && in.at - tested_ >= 1.5) {
            tested_ = in.at;
            Cut cut;
            cut.kind = Kind::Cut;
            cut.axes = GameAxes();
            cut.centre = {0.6f, 8.5f, 9.0f};
            cut.across = 12;
            Born(cut, 0, false, in.at, c, &t);
        }
        t.peak = o.peak;
        return t;
    }

    // The slashes of the picture of game frame `frame`, at `now`; the newest first.
    int Places(uint64_t frame, double now, const Config& c, Place out[kMostSlashes]) const {
        if (!c.on || !(last_ > 0) || now - last_ > kFrames) return 0;
        const Kept& k = seats_[frame % kSeats];
        const Seat& seat = k.frame == frame ? k.seat : seat_;
        int n = 0;
        for (const One& s : all_) {
            const double age = now - s.born;
            if (!s.on || age >= static_cast<double>(c.last)) continue;
            const Seat& at = s.left ? s.seat : seat;
            const Axes a = Turned(s.raw, c);
            Place& o = out[n++];
            o = Place{};
            o.centre = at.Out(s.centre + V3{c.move[0], c.move[1], c.move[2]});
            o.axes = {at.DirOut(a.line), at.DirOut(a.normal), at.DirOut(a.away)};
            o.half = 0.5f * c.length * c.size * s.share;
            o.size = c.size;
            o.age = static_cast<float>(std::max(age, 0.0));
            o.life = c.last;
            o.touched = s.touched;
            o.stab = s.stab;
            o.number = s.number;
        }
        std::sort(out, out + n, [](const Place& a, const Place& b) { return a.number > b.number; });
        return n;
    }

    void Drop() {
        for (One& s : all_) s.on = false;
    }
    void Reset() {
        Drop();
        swings_.Reset();
        born_ = touched_ = stroke_ = 0;
        last_ = 0;
        tested_ = -10;
    }

private:
    static constexpr int kSeats = 16;
    static constexpr float kFaster = 1.15f;  // so much faster is a later stroke of a swing the one that counts
    struct One {
        bool on = false, left = false, touched = false, stab = false;
        double born = 0;
        uint32_t number = 0, swing = 0, stroke = 0;
        Axes raw;         // in the seat's space, before the words
        V3 centre;
        float share = 1;  // of the length
        Seat seat;        // where the cockpit was when it was left behind
    };
    struct Kept {
        uint64_t frame = ~0ull;
        Seat seat;
    };

    static Axes Nearer(const Axes& a, const Axes& b, float k) {
        Axes o;
        return MakeAxes(a.line + (b.line - a.line) * k, a.away + (b.away - a.away) * k, &o) ? o : a;
    }

    void Born(const Cut& cut, uint32_t swing, bool touched, double at, const Config& c, Told* t, uint32_t stroke = 0) {
        // In its own place again, else in a free one, else in the oldest.
        One* to = nullptr;
        for (One& s : all_)
            if (swing && s.on && s.swing == swing) to = &s;
        for (One& s : all_)
            if (!to && (!s.on || at - s.born >= static_cast<double>(c.last))) to = &s;
        if (!to) {
            to = &all_[0];
            for (One& s : all_)
                if (s.born < to->born) to = &s;
        }
        One s;
        s.on = true;
        s.touched = touched;
        s.born = at;
        s.number = ++count_;
        s.swing = swing;
        s.stroke = stroke;
        s.raw = cut.axes;
        s.centre = cut.centre;
        s.stab = cut.kind == Kind::Stab;
        s.share = s.stab ? 0.4f : 0.7f + 0.3f * std::clamp(cut.across / 10.0f, 0.0f, 1.0f);
        *to = s;
        if (swing) born_ = swing, stroke_ = stroke;
        if (swing && touched) touched_ = swing;
        t->born = true;
        t->number = s.number;
        t->touched = touched;
        t->cut = cut;
        t->seen = Turned(cut.axes, c);
    }

    Swings swings_;
    One all_[kMostSlashes];
    Kept seats_[kSeats];
    Seat seat_;
    double last_ = 0, tested_ = -10;
    uint32_t born_ = 0, touched_ = 0, stroke_ = 0, count_ = 0;
};

// For the log: how far the line falls to the right for the pilot, degrees, -90..90 (either way along it is the same line).
inline float Falls(const Axes& a) {
    float x = a.line.x, y = a.line.y;
    if (x < 0) {
        x = -x;
        y = -y;
    }
    return x * x + y * y > 1e-8f ? std::atan2(-y, x) * 57.29578f : 0;
}

}  // namespace rv::slash
