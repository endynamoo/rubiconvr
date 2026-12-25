#pragma once
// Where the blade is in something (docs/SPARKS.md "The touch"). The game's collision is not known to us, but the scene's depth is:
// the left eye's picture says how far everything it shows is. The card reads it along the blade's line (SparkPass, 96 places, some
// pixels of work), the answer is back two or three frames later, and here it is judged: where the line goes INTO what is seen, that
// is a touch, of an enemy's armour as much as of the ground or a wall, and at the very surface, not at a capsule around it.
//
// Going into something is not the same as passing behind it. Where the blade runs behind a pole, the scene's depth jumps from far
// behind the blade to before it; where it goes into a wall, the two come together and cross. Only that counts.
//
// The stream is Genkō's (endynamoo/tsushimavr, MIT, same author; src/game/ContactSparks.h) with a pilot's armoured core for a
// hand: there one burst for each hit, here a stream that follows the place, because the blade burns what it is in.
//
// Pure: sparks_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeMesh.h"
#include "reload/MagMotion.h"
#include "sparks/SparkMath.h"

namespace rv::sparks {

using reload::Eye;

// ---- The line against the picture ------------------------------------------------------------------------------------------------

inline constexpr int kSamples = 96;  // along each line
inline constexpr int kLines = 4;     // the blade, and three plumb lines that look for the ground

// Lines in the world, asked of one picture.
struct Ask {
    int lines = 0;
    V3 a[kLines], b[kLines];
    uint64_t frame = 0;  // the game frame of the picture
    int burst = -1;      // whose ground the plumb lines look for (SparkStory.h)
};
// ... and what the picture is there: how far, metres along the eye's forward axis; at the pixel, 2 to its right, 2 above it; the
// fourth is over 0 when the line is in the picture there.
struct Answer {
    Ask ask;
    Eye eye;
    blade::Size depth;  // the depth's pixels
    float z[kLines][kSamples][4] = {};
};

struct Entry {
    bool on = false;
    float along = 0;   // 0..1 of the line
    V3 at, normal;     // in the world; the surface's way out, toward the eye
};

// How near to each other the line and the surface must be on both sides of a crossing. A step of the blade is 8 cm.
inline float Together(float step) { return 0.20f + 4.0f * step; }

// The first place from `from` on (0..1) where the line goes into what is seen.
inline Entry EnterAt(const Answer& r, int line, float from = 0) {
    Entry e;
    if (line < 0 || line >= r.ask.lines || !(r.depth.w > 4 && r.depth.h > 4)) return e;
    const V3 a = reload::ToView(r.eye, r.ask.a[line]), b = reload::ToView(r.eye, r.ask.b[line]);
    if (!Finite(a) || !Finite(b)) return e;
    const V3 way = b - a;
    const float step = Len(way) / static_cast<float>(kSamples - 1), close = Together(step);
    auto t = [](int i) { return static_cast<float>(i) / static_cast<float>(kSamples - 1); };
    auto gap = [&](int i) { return r.z[line][i][0] - (a.z + way.z * t(i)); };  // over 0: before the surface, seen
    auto seen = [&](int i) { return i >= 0 && i < kSamples && r.z[line][i][3] > 0.5f; };
    const int first = std::clamp(static_cast<int>(std::ceil(from * static_cast<float>(kSamples - 1))), 1, kSamples);
    for (int i = first; i + 1 < kSamples; ++i) {
        if (!seen(i - 1) || !seen(i) || !seen(i + 1)) continue;
        const float g0 = gap(i), g1 = gap(i + 1);
        if (!(g0 >= 0 && g1 < 0) || g0 > close || g1 < -close) continue;
        if (std::fabs(r.z[line][i + 1][0] - r.z[line][i][0]) > close) continue;  // two different things beside each other
        // One pixel of noise crosses nothing: before it, it was before the surface, and behind it, it stays behind.
        if (gap(i - 1) < 0 || (seen(i + 2) && gap(i + 2) >= 0)) continue;
        const float x = g0 / std::max(g0 - g1, 1e-6f);
        e.on = true;
        e.along = t(i) + (t(i + 1) - t(i)) * x;
        e.at = r.ask.a[line] + (r.ask.b[line] - r.ask.a[line]) * e.along;
        // The surface's normal, from the three depths at that pixel.
        const V3 p = a + way * t(i);
        const float z0 = r.z[line][i][0], zr = r.z[line][i][1], zu = r.z[line][i][2];
        const float px = std::floor((p.x * r.eye.p00 / p.z * 0.5f + 0.5f) * r.depth.w) + 0.5f, py = std::floor((0.5f - p.y * r.eye.p11 / p.z * 0.5f) * r.depth.h) + 0.5f;
        auto place = [&](float x2, float y2, float z) { return V3{(x2 / r.depth.w * 2 - 1) / r.eye.p00 * z, (1 - y2 / r.depth.h * 2) / r.eye.p11 * z, z}; };
        const V3 mid = place(px, py, z0), eyeward = UnitOr(mid * -1.0f, {0, 0, -1});
        V3 n = eyeward;
        if (std::fabs(zr - z0) < 0.08f * z0 && std::fabs(zu - z0) < 0.08f * z0) {  // no edge of something is between them
            n = UnitOr(Cross(place(px + 2, py, zr) - mid, place(px, py - 2, zu) - mid), eyeward);
            if (Dot(n, eyeward) < 0) n = n * -1.0f;
        }
        e.normal = r.eye.right * n.x + r.eye.up * n.y + r.eye.forward * n.z;
        return e;
    }
    return e;
}

// ---- The stream ------------------------------------------------------------------------------------------------------------------

class Stream {
public:
    static constexpr float kApart = 0.12f;       // s without a touch: the next one is new
    static constexpr float kElsewhere = 14.0f;   // m from the last place: a new touch too, nothing is drawn between the two
    static constexpr int kFresh = 16;            // the first touch throws so many at once

    struct Touch {
        bool on = false, enemy = false;
        V3 at, out, way;    // way: m/s of the blade there, against the world
        float along = 0;    // metres from the blade's root
        double real = 0;    // s, the headset's time; the frame it was in
        float clock = 0;    // s, the world's
    };
    // One look. True: throw `count` of `what`. In the order of the frames; an older one is nothing.
    bool Step(const Touch& t, const Amounts& a, Scrape* what, int* count) {
        *count = 0;
        if (t.real <= last_.real) return false;
        if (!t.on) {
            if (t.real - last_.real > kApart) touching_ = false;
            return false;
        }
        const bool fresh = !touching_ || t.real - last_.real > kApart || Len(t.at - last_.at) > kElsewhere;
        Scrape s;
        s.from = fresh ? t.at : last_.at;
        s.to = t.at;
        s.clock = fresh ? t.clock : last_.clock;
        s.seconds = fresh ? 0 : std::max(t.clock - last_.clock, 0.0f);
        s.way = t.way;
        s.out = t.out;
        s.power = t.enemy ? 1.3f : 0.8f;
        s.ground = !t.enemy && t.out.y > 0.7f;
        s.floor = t.at.y;
        s.seed = ++seed_ * 0x9E3779B9u;
        if (fresh) ++touches_;
        left_ = (fresh ? static_cast<float>(kFresh) * s.power * a.amount : left_) + HowMany(s, a);
        *count = static_cast<int>(left_);
        left_ -= static_cast<float>(*count);
        touching_ = true;
        last_ = t;
        *what = s;
        return *count > 0;
    }
    uint32_t Touches() const { return touches_; }  // new ones so far
    void Reset() {
        touching_ = false;
        last_ = {};
        left_ = 0;
    }
    void Earlier(float by) { last_.clock -= by; }  // the world's clock begins anew (SparkStory.h)

private:
    bool touching_ = false;
    Touch last_;
    float left_ = 0;
    uint32_t seed_ = 0, touches_ = 0;
};

// ---- The flash -------------------------------------------------------------------------------------------------------------------

// Photosensitivity: at most three flashes in any second is the rule for everybody's pictures (WCAG 2.3.1), whatever their size here.
// Ours are at least this far apart, so there are never more than three; a hit in between has its sparks without one.
class FlashGate {
public:
    static constexpr double kApart = 0.40;  // s, the headset's time: slow motion makes them no rarer
    bool Allow(double now) {
        if (now - last_ < kApart) return false;
        last_ = now;
        return true;
    }

private:
    double last_ = -1e9;
};

}  // namespace rv::sparks
