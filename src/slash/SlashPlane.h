#pragma once
// The cut of a real swing (docs/SWORD-SLASH.md "The cut"): from the blade's places, frame by frame, the plane it cut, the
// line the slash lies along and where. Everything here is in the seat's space: metres from the AC's own place, x right,
// y up, z the way the cockpit faces. In the world a boosting AC goes 2 m a frame, and its way would count as the swing's.
//
// The plane. Between two frames the blade sweeps a thin quad; blade x tip's step is its normal, as long as the step is
// wide. The sum of them over the stroke is the plane's normal: a hand that jerks out of the plane and back adds nothing,
// and a slow frame counts for little. Two samples alone would give the angle of the last jerk.
//
// A swing that turns. When the last kWindow metres of the tip's way go kTurned or more off the stroke's plane so far
// (another way, or back again), the stroke begins anew with them: the slash is the last cut's, not the mean of two.
//
// The line lies in the plane, across the blade, at the point of contact, or where the blade pointed most straight ahead:
// there the cut lies across the pilot's view. (Early in a wide swing it runs away from them, to the side.)
//
// A stab sweeps no plane: its line keeps the angle of the game's own slash, short, at the blade's point.
//
// Pure (no Windows or game code): sword_slash_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeTypes.h"
#include "camwrite/CamMath.h"

namespace rv::slash {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using camwrite::V3;

inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
// False, and `v` as it was: too short to have a direction.
inline bool Unit(V3* v, float least = 1e-5f) {
    const float n = Len(*v);
    if (!(n > least) || !std::isfinite(n)) return false;
    *v = *v * (1.0f / n);
    return true;
}
inline V3 Of(blade::P3 p) { return {p.x, p.y, p.z}; }

// Where the cockpit is and which way it faces, in the world. Upright: the horizon stays level in the cockpit.
struct Seat {
    V3 at;
    float yaw = 0;  // radians, the game's: atan2(x, z) of the way it faces

    V3 Right() const { return {std::cos(yaw), 0, -std::sin(yaw)}; }
    V3 Ahead() const { return {std::sin(yaw), 0, std::cos(yaw)}; }
    V3 DirIn(V3 d) const { return {Dot(d, Right()), d.y, Dot(d, Ahead())}; }
    V3 DirOut(V3 d) const { return Right() * d.x + V3{0, d.y, 0} + Ahead() * d.z; }
    V3 In(V3 p) const { return DirIn(p - at); }
    V3 Out(V3 p) const { return at + DirOut(p); }
};

// Three axes of a slash: along its line (the way the tip went), its plane's normal, and away along the blade. normal = away x line.
struct Axes {
    V3 line{1, 0, 0}, normal{0, 1, 0}, away{0, 0, 1};
};
// False: `away` runs along the line.
inline bool MakeAxes(V3 line, V3 away, Axes* out) {
    if (!Unit(&line)) return false;
    away = away - line * Dot(away, line);
    if (!Unit(&away, 1e-3f)) return false;
    *out = {line, Cross(away, line), away};
    return true;
}

// The game's own slash as the pilot sees it: a line falling to the right by this much, square to the way they look
// [live, run65: 31.0 and 29.6 degrees in two pictures of one attack].
inline constexpr float kGameFalls = 30.0f;
inline Axes GameAxes(float falls = kGameFalls) {
    const float a = falls * 0.017453293f;
    Axes x;
    MakeAxes({std::cos(a), -std::sin(a), 0}, {0, 0, 1}, &x);
    return x;
}

enum class Kind : uint8_t { None, Cut, Stab };
inline const char* KindText(Kind k) { return k == Kind::Cut ? "a cut" : k == Kind::Stab ? "a stab" : "none"; }

struct Cut {
    Kind kind = Kind::None;
    Axes axes;
    V3 centre;
    float across = 0;  // metres the tip went along the line, end to end
    float way = 0;     // the tip's way across the blade, metres
    float whole = 0;   // 0..1: how much of that way stayed in one plane, one way round
    int samples = 0;
};

inline constexpr int kMostSamples = 48;     // half a second at 90 frames a second
inline constexpr float kWindow = 3.0f;      // metres of the tip's way that decide a turn
inline constexpr float kTurned = 0.62f;     // cosine: about 52 degrees
inline constexpr float kReach = 0.72f;      // how far out along the blade the line lies
inline constexpr float kLeastWay = 2.5f;    // metres: less is no cut yet

// One stroke of the blade, grown a frame at a time.
class Stroke {
public:
    void Begin() {
        n_ = 0;
        way_ = along_ = 0;
        sum_ = {};
    }
    bool Any() const { return n_ > 1; }

    // A frame's blade. False: not a blade, and not taken.
    bool Add(V3 root, V3 tip) {
        if (!Finite(root) || !Finite(tip) || Len(tip - root) < 0.3f) return false;
        if (n_ == kMostSamples) Drop(kMostSamples / 4);  // a very long one: its newest part
        root_[n_] = root;
        tip_[n_] = tip;
        ++n_;
        if (n_ > 1) Take(n_ - 2);
        Turn();
        return true;
    }

    // The cut so far. `contact`: a point the blade met something at, or null. `falls`: the game's slash, for a stab.
    Cut Now(const V3* contact = nullptr, float falls = kGameFalls) const {
        Cut c;
        c.samples = n_;
        c.way = way_;
        if (n_ < 2) return c;
        const float sum = Len(sum_);
        c.whole = way_ > 1e-3f ? sum / way_ : 0;
        // Along the blade and hardly across it: a stab.
        if (along_ > kLeastWay && sum < 0.4f * along_) return Stabbed(c, contact, falls);
        if (sum < kLeastWay) return c;
        const int at = Middle(contact);
        V3 blade = tip_[at] - root_[at];
        const V3 whole = blade;
        V3 normal = sum_;
        // The plane is the whole stroke's; the blade at that moment may lean out of it a little.
        if (!Unit(&normal) || !Unit(&blade)) return c;
        V3 away = blade - normal * Dot(blade, normal);
        if (!Unit(&away, 0.2f)) return c;
        c.axes = {Cross(normal, away), normal, away};
        c.centre = contact ? *contact : root_[at] + whole * kReach;
        c.across = std::fabs(Dot(tip_[n_ - 1] - tip_[0], c.axes.line));
        c.kind = Kind::Cut;
        return c;
    }

    // The blade has gone past the place where it pointed most straight ahead.
    bool Past() const { return n_ > 1 && Front(n_ - 1) < Front(Foremost()) - 0.01f; }

    int Samples() const { return n_; }
    V3 Root(int i) const { return root_[i]; }
    V3 Tip(int i) const { return tip_[i]; }

private:
    // The quad between sample i and i + 1: its normal, as long as the tip went across the blade.
    V3 Quad(int i, float* across, float* along) const {
        V3 b = (tip_[i] - root_[i]) + (tip_[i + 1] - root_[i + 1]);
        if (!Unit(&b)) return {};
        const V3 step = tip_[i + 1] - tip_[i];
        const V3 q = Cross(b, step);
        *across = Len(q);
        *along = Dot(b, step);
        return q;
    }
    void Take(int i) {
        float across = 0, along = 0;
        sum_ = sum_ + Quad(i, &across, &along);
        way_ += across;
        along_ += along;
    }
    void Drop(int k) {
        for (int i = k; i < n_; ++i) {
            root_[i - k] = root_[i];
            tip_[i - k] = tip_[i];
        }
        n_ -= k;
        way_ = along_ = 0;
        sum_ = {};
        for (int i = 0; i + 1 < n_; ++i) Take(i);
    }
    // The stroke's end against the rest of it.
    void Turn() {
        V3 late;
        float way = 0;
        int from = n_ - 1;
        while (from > 0 && way < kWindow) {
            float across = 0, along = 0;
            late = late + Quad(--from, &across, &along);
            way += across;
        }
        const V3 early = sum_ - late;
        const float a = Len(early), b = Len(late);
        // Both ends must be going somewhere: the trembling of a hand at rest turns nothing.
        if (from < 1 || way < kWindow || b < 0.6f * way || a < 1.0f) return;
        if (Dot(early, late) < kTurned * a * b) Drop(from);
    }
    float Front(int i) const {
        V3 b = tip_[i] - root_[i];
        return Unit(&b) ? b.z : -1;
    }
    int Foremost() const {
        int best = 0;
        for (int i = 1; i < n_; ++i)
            if (Front(i) > Front(best)) best = i;
        return best;
    }
    // The sample the line is taken at: the one whose blade passes nearest to the contact, or the foremost.
    int Middle(const V3* contact) const {
        int best = 0;
        if (contact) {
            float least = 1e9f;
            for (int i = 0; i < n_; ++i) {
                const V3 b = tip_[i] - root_[i], d = *contact - root_[i];
                const float t = std::clamp(Dot(d, b) / std::max(Dot(b, b), 1e-6f), 0.0f, 1.0f), gap = Len(d - b * t);
                if (gap < least) {
                    least = gap;
                    best = i;
                }
            }
            return best;
        }
        return Foremost();
    }
    Cut Stabbed(Cut c, const V3* contact, float falls) const {
        const V3 blade = tip_[n_ - 1] - root_[n_ - 1];
        // The game's line, turned as little as it takes to stand across this blade.
        const Axes g = GameAxes(falls);
        V3 b = blade, line = g.line;
        if (!Unit(&b)) return c;
        line = line - b * Dot(line, b);
        if (!Unit(&line, 0.2f)) line = Cross(g.normal, b);
        if (!MakeAxes(line, b, &c.axes)) return c;
        c.centre = contact ? *contact : tip_[n_ - 1];
        c.kind = Kind::Stab;
        return c;
    }

    V3 root_[kMostSamples], tip_[kMostSamples];
    int n_ = 0;
    V3 sum_;
    float way_ = 0, along_ = 0;
};

// The strokes of one blade, and the cut each makes. A stroke begins when the hand's part counts it (Blade::swings,
// blade/BladeFlow.h), some frames after the arm began it: the frames before are kept, and belong to it. It ends when
// Blade::swing is back at 0, when the blade goes out, or when frames are missing.
class Swings {
public:
    struct In {
        blade::Blade b;
        Seat seat;
        bool contact = false;  // the hits' part: something was met since the frame before
        V3 at;                 // there, in the world
    };
    struct Out {
        uint32_t number = 0;    // of the newest swing, from 1
        uint32_t stroke = 0;    // ... and of its strokes: the blade may go another way within one swing (BladeConfig.h `swing_rest`)
        float first = 0;        // m/s: the fastest of that swing's strokes before this one; 0: this is its first
        bool cutting = false;   // it goes on
        bool touched = false;   // it met something in this frame
        bool ended = false;     // it ended with this frame
        bool past = false;      // the blade has gone past straight ahead
        float peak = 0, speed = 0;  // the tip's, m/s against the AC's body
        Cut cut;                // so far, in the seat's space
        bool before = false;    // another stroke was cut short by this one: `last` is its cut
        Cut last;
    };

    static constexpr float kLongest = 0.7f;  // seconds: longer is a blade that is only carried around
    static constexpr int kBefore = 8;        // frames
    static constexpr float kFastest = 400.0f;  // m/s: no arm moves the tip faster

    Out Step(const In& in) {
        Out o;
        const blade::Blade& b = in.b;
        const bool blade = b.there && b.on && b.lit > 0.3f;
        // Frames are missing, it is in the other hand now, or the tracking found the hand elsewhere: nothing joins this frame and
        // the last.
        const V3 root = in.seat.In(Of(b.root)), tip = in.seat.In(Of(b.tip));
        const bool jump = before_ > 0 && !(Len(tip - tip_[before_ - 1]) <= kFastest * std::max(b.dt, 0.0f) + 0.5f);
        const bool late = seen_ && (b.dt > 0.12f || b.tickMs > tick_ + 150 || b.arm != arm_ || jump);
        const bool counted = seen_ && blade && !late && b.swings != swings_;
        const bool goesOn = seen_ && blade && !late && !counted && !cutting_ && number_ && b.swing > 0 && !swinging_;
        seen_ = true;
        tick_ = b.tickMs;
        arm_ = b.arm;
        swings_ = b.swings;
        swinging_ = b.swing > 0;
        if (!blade || late) before_ = 0;
        if (cutting_ && counted) {
            o.before = true;
            o.last = kept_;
            cutting_ = false;
        }
        if (cutting_ && (!blade || late || !(b.swing > 0) || time_ > kLongest)) {
            cutting_ = false;
            o.ended = true;
        }
        if (counted || goesOn) {
            cutting_ = true;
            contact_ = false;
            first_ = counted ? 0.0f : std::max(first_, peak_);
            time_ = peak_ = 0;
            kept_ = {};
            number_ += counted ? 1 : 0;
            ++strokes_;
            stroke_.Begin();
            for (int i = 0; i < before_; ++i) stroke_.Add(root_[i], tip_[i]);
        }
        if (cutting_) {
            time_ += std::clamp(b.dt, 0.0f, 0.1f);
            peak_ = std::max(peak_, b.tipSpeed);
            stroke_.Add(root, tip);
            if (in.contact && Finite(in.at)) {
                o.touched = contact_ = true;
                at_ = in.seat.In(in.at);
            }
            const Cut c = stroke_.Now(contact_ ? &at_ : nullptr);
            if (c.kind != Kind::None) kept_ = c;
        }
        if (blade) Keep(root, tip);
        o.number = number_;
        o.stroke = strokes_;
        o.first = first_;
        o.cutting = cutting_;
        o.past = stroke_.Past();
        o.peak = peak_;
        o.speed = b.tipSpeed;
        o.cut = kept_;
        return o;
    }
    void Reset() { *this = Swings{}; }

private:
    void Keep(V3 root, V3 tip) {
        if (before_ == kBefore) {
            for (int i = 1; i < kBefore; ++i) {
                root_[i - 1] = root_[i];
                tip_[i - 1] = tip_[i];
            }
            --before_;
        }
        root_[before_] = root;
        tip_[before_++] = tip;
    }

    Stroke stroke_;
    V3 root_[kBefore], tip_[kBefore];  // the last frames, each in the seat's space of its own time
    int before_ = 0;
    Cut kept_;
    bool seen_ = false, cutting_ = false, contact_ = false, swinging_ = false;
    V3 at_;
    float time_ = 0, peak_ = 0, first_ = 0;
    uint32_t number_ = 0, strokes_ = 0, swings_ = 0;
    uint64_t tick_ = 0;
    uint8_t arm_ = 0;
};

}  // namespace rv::slash
