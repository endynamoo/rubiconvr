#pragma once
// The view that closes (docs/COMFORT.md "The view"): what happens when. How far the edges are closed (Motion::amount), the fixed narrower view
// and when the part outside it need not be drawn, the short dark, the slow colour. Once a picture for both eyes. Pure: comfort_view_selftest.
#include <algorithm>
#include <cmath>

#include "comfort/ComfortTypes.h"
#include "comfort/VignetteShape.h"

namespace rv::comfort::view {

// ---- The short dark (`blink`) ----------------------------------------------------------------------------------------------------------------
// Dark within 40 ms, for 60, and clear again 100 later: over a snap turn's jump, or a quick boost's first push. Flashing light can harm:
// "no more than three a second" is the web's limit (WCAG 2.3.1); ours is two, whatever is asked. Boosts one after another do not flicker: from
// the second on it stays half dark, readable, until none has come for a while.
struct BlinkTimes {
    float in = 0.040f, hold = 0.060f, out = 0.100f;  // seconds
};
inline constexpr float kAtSnap = 1.0f, kAtBoost = 0.85f;  // what to ask for: a boost never takes the whole view

class Blinker {
public:
    static constexpr double kSame = 0.12;   // asked twice within this: one and the same thing
    static constexpr double kChain = 0.60;  // ... within this: one after another
    static constexpr double kWait = 0.60;   // how long it stays after the last of a chain: no gap in it
    static constexpr float kChained = 0.6f;  // of what was asked for, in a chain

    void Ask(double now, float strength, const BlinkTimes& t = {}) {
        if (!(strength > 0.02f)) return;
        strength = std::min(strength, 1.0f);
        const double since = now - asked_;
        asked_ = now;
        const bool same = since < kSame, chain = !same && since < kChain;
        if (dark_) {  // held, not begun again
            chain_ = chain_ || chain;
            peak_ = std::max(peak_, strength);
        } else {
            if (now - begun_[0] < 1.0) return;  // two in this second already
            begun_[0] = begun_[1];
            begun_[1] = now;
            dark_ = true;
            chain_ = chain;
            peak_ = strength;
        }
        until_ = std::max(until_, now + (chain_ ? kWait : static_cast<double>(t.in + t.hold)));
    }
    // How dark now. `dt`: seconds since the last call.
    float Step(double now, float dt, const BlinkTimes& t = {}) {
        if (!dark_) return 0;
        const float to = now >= until_ ? 0.0f : chain_ ? peak_ * kChained : peak_;
        // The way takes its time whatever the pictures' rate; a chain lets go more softly.
        if (level_ < to) level_ = std::min(to, level_ + peak_ * dt / std::max(t.in, 0.005f));
        else level_ = std::max(to, level_ - peak_ * dt / std::max(chain_ ? 2.5f * t.out : t.out, 0.005f));
        if (now >= until_ && level_ <= 0) dark_ = false;
        return level_;
    }
    void Stop() {
        dark_ = false;
        level_ = 0;
        until_ = -1e9;
    }
    bool Dark() const { return dark_; }

private:
    bool dark_ = false, chain_ = false;
    float level_ = 0, peak_ = 0;
    double until_ = -1e9, asked_ = -1e9, begun_[2] = {-1e9, -1e9};
};

// ---- The fixed narrower view (`narrow`) ------------------------------------------------------------------------------------------------------
// Black from (the headset's own edge - the degrees asked for) outwards, soft over the 7 degrees before that. The middle 40 degrees stay free: on
// a headset of 54 degrees to a side, 30 is as 28.
// What lies a degree past that need not be drawn (Limit). It is only given up once the dark stands there, and it is wanted back a while before the
// dark goes: pictures are on their way to the headset for some frames.
struct Narrowed {
    float clear = 0, closed = 0;  // degrees; closed 0: none
    float Limit() const { return closed + 1; }
};
inline Narrowed NarrowAt(float closed) { return {std::max(20.0f, closed - 7), closed}; }

class Narrower {
public:
    static constexpr float kSpeed = 40;    // degrees a second
    static constexpr double kFirst = 0.3;  // seconds between wanting more of the picture back and opening
    static constexpr float kOutside = 12;  // degrees past the headset's own edge: where it comes in from, and is gone
    static float Target(float narrow, float half) { return std::max(half - narrow, 26.0f); }

    // `narrow`: degrees a side (0: none); `half`: the headset's own edge, degrees.
    void Step(double now, float dt, float narrow, float half) {
        const float rest = half + kOutside, to = narrow > 0.05f ? Target(narrow, half) : rest;
        if (closed_ <= 0) {
            if (to >= rest) return;
            closed_ = rest;
        }
        if (to > closed_ + 0.01f) {  // opening: the picture first
            const float limit = to >= rest ? 0 : NarrowAt(to).Limit();
            if (limit_ > 0 && (limit <= 0 || limit > limit_)) limit_ = limit, back_ = now;  // also on the way to a place less far
            if (now - back_ >= kFirst) closed_ = std::min(to, closed_ + kSpeed * dt);
            if (closed_ >= rest) closed_ = 0;
            stood_ = -1;
            return;
        }
        if (closed_ > to + 0.01f) {
            closed_ = std::max(to, closed_ - kSpeed * dt);
            stood_ = -1;
            return;
        }
        if (stood_ < 0) stood_ = now;
        if (now - stood_ >= 0.1) limit_ = NarrowAt(to).Limit();
    }
    Narrowed Now() const { return closed_ > 0 ? NarrowAt(closed_) : Narrowed{}; }
    // Degrees to a side past which nothing need be drawn; 0: everything.
    float Limit() const { return limit_; }

private:
    float closed_ = 0, limit_ = 0;
    double back_ = -1e9, stood_ = -1;  // when more of the picture was wanted back; since when it stands
};

// ---- All of it --------------------------------------------------------------------------------------------------------------------------------

struct In {
    double now = 0;               // seconds
    bool play = false;            // the head camera is at the AC's eyes; false: a menu, the garage, a scene
    const Motion* motion = nullptr;  // null: nobody measures (or too old)
    float half = 54;              // the headset's own edge to the outside, degrees
    const float* world = nullptr;  // the picture's camera: rows right, up, ahead
    float asked = 0;              // a blink asked for since the last picture
    bool haveMean = false;        // the picture's mean colour is known
    Rgb mean;
    Tint tint = Tint::Picture;
    BlinkTimes blink;
};

class Story {
public:
    // How fast the edges may go at most, whatever the measure says, seconds from open to closed and back. At 72 pictures a second no place gets
    // darker by more than two fifths from one to the next. (Wu's restrictors took 0.25 both ways.)
    static constexpr float kIn = 0.16f, kOut = 0.35f;
    static constexpr float kColour = 4;  // seconds the edge's colour takes to follow the picture's

    Look Step(const Config& c, const In& in) {
        const float dt = static_cast<float>(std::clamp(in.now - last_, 0.0, 0.1));
        last_ = in.now;
        // The ring. Another strength or shape: the old one opens first.
        const int want = c.on ? std::clamp(c.vignette, 0, 3) : 0;
        const bool swap = want != strength_ || c.shape != shape_;
        float to = in.play && in.motion && in.motion->play && std::isfinite(in.motion->amount) ? std::clamp(in.motion->amount, 0.0f, 1.0f) : 0.0f;
        if (swap) to = 0;
        if (swap && amount_ <= 0) strength_ = want, shape_ = c.shape;
        amount_ = to > amount_ ? std::min(to, amount_ + dt / kIn) : std::max(to, amount_ - dt / (in.play ? kOut : 0.35f * kOut));

        Look k;
        k.shape = shape_;
        if (strength_ && amount_ > 0) {
            // It comes in from outside and out of nothing at once: no headset, however wide, sees it jump.
            const Ring& r = kRings[strength_];
            const float off = kTravel * (1 - amount_);
            k.ringClear = TanDeg(r.clear + off);
            k.ringClosed = TanDeg(r.closed + off);
            k.ringMost = r.most * Ease(amount_ / 0.5f);
        }
        narrow_.Step(in.now, dt, c.on ? c.narrow : 0.0f, in.half);
        if (const Narrowed n = narrow_.Now(); n.closed > 0) {
            k.sideClear = TanDeg(n.clear);
            k.sideClosed = TanDeg(n.closed);
        }
        if (!c.on || !c.blink || !in.play) blink_.Stop();
        else if (in.asked > 0) blink_.Ask(in.now, in.asked, in.blink);
        k.blink = blink_.Step(in.now, dt, in.blink);

        const Rgb tone = EdgeOf(in.mean, in.tint == Tint::Picture && !in.haveMean ? Tint::Grey : in.tint);
        const bool seen = k.Any() && seen_;
        const float f = seen ? 1 - std::exp(-dt / kColour) : 1;  // unseen: at once
        tone_ = {tone_.r + (tone.r - tone_.r) * f, tone_.g + (tone.g - tone_.g) * f, tone_.b + (tone.b - tone_.b) * f};
        seen_ = k.Any();
        k.edge[0] = tone_.r, k.edge[1] = tone_.g, k.edge[2] = tone_.b;
        if (in.world) SetGround(in.world, &k);
        return k;
    }
    // Something is still on its way out.
    bool Busy() const { return seen_; }
    float Limit() const { return narrow_.Limit(); }
    float Amount() const { return amount_; }
    Narrowed Narrow() const { return narrow_.Now(); }

private:
    double last_ = 0;
    float amount_ = 0;
    int strength_ = 0;
    Shape shape_ = Shape::Round;
    Narrower narrow_;
    Blinker blink_;
    Rgb tone_;
    bool seen_ = false;
};

}  // namespace rv::comfort::view
