#pragma once
// `steady on` (docs/COMFORT.md, "The camera's own movement"): the eye's soft seat in the AC, up and down only.
//
// What the flights show (runs 71 to 95, 33 minutes): the camera is fixed to the AC's place, 9.92 m over its feet, whatever the AC's own head does. It does
// not bob, lean or shake, and level flight is even to 3 mm a frame. One thing in it is no way of the AC's but a blow: a fall that ends within one
// frame, at 43 m/s in the middle of 52 landings and up to 153. The start of a jump is the other end of the same.
//
// So the eye keeps its own speed up and down for a moment when the AC's changes at once, and is brought home by a critically damped spring: falling,
// it hangs a little over its place, at the touch-down it goes on down, brakes over all the room there is, and comes back in half a second. A steady
// climb or fall leaves it where it was: nothing lags. Over the ground nothing is ever changed.
//
// It goes by the AC's way each frame, not by the clock: the game moves the AC by its own evened time, and our looks are uneven.
// Metres of the AC (8.19 to one of the pilot's), seconds. Pure: comfort_steady_selftest, with landings from real flights.
#include <algorithm>
#include <cmath>

#include "comfort/ComfortTypes.h"

namespace rv::comfort {

class SteadyEye {
public:
    static constexpr float kLimit = 0.6f;         // the most the eye leaves its place: 7 cm of the pilot's. It stands 0.8 m over the AC's head
    static constexpr float kRate = 8.0f;          // 1/s: home from the limit to a tenth of it in 0.5 s, at 0.2 m/s of the pilot's
    static constexpr float kFar = 5.0f;           // metres up or down in one step: a load or a cut, no fall (153 m/s is 2.1 at 72 a second)
    static constexpr float kFarOver = 20.0f;      // ... and over the ground
    static constexpr double kSameFrame = 0.002;   // seconds: the game writes its cameras 37 us apart (body/LivePlace.h kOneFrame)
    static constexpr double kPause = 0.25;        // seconds: a menu; the eye waits where it is

    // At each camera write in play: how far the eye is over its place. `ac`: where the AC stands.
    float Step(double now, V3 ac) {
        if (!std::isfinite(ac.x) || !std::isfinite(ac.y) || !std::isfinite(ac.z)) return now_.off;
        const double gap = now - now_.at;
        if (now_.have && gap >= 0 && gap < kSameFrame) {
            if (ac.y == now_.ac.y) return now_.off;
            const double at = now_.at;  // the first of this frame's writes had the AC where it was a frame before: once more, from there
            now_ = before_;
            if (now_.have) Frame(at, ac);
            else Begin(at, ac);
            return now_.off;
        }
        before_ = now_;
        if (!now_.have || gap < 0) Begin(now, ac);
        else Frame(now, ac);
        return now_.off;
    }
    // Not in play, or the word is off: the next step begins at home.
    void Reset() { now_ = before_ = State{}; }

    float Off() const { return now_.off; }
    // m/s up as the AC goes now, and seconds a frame.
    float Climb() const { return now_.beat > 0 ? now_.step / now_.beat : 0.0f; }
    float Beat() const { return now_.beat; }

private:
    struct State {
        bool have = false;
        double at = 0;
        V3 ac;
        float beat = 0;   // seconds a frame, evened
        float step = 0;   // the AC's way up in the frame before
        float off = 0;    // the eye over its place ...
        float speed = 0;  // ... and how fast it goes from there
    };

    void Begin(double now, V3 ac) {
        now_ = State{};
        now_.have = true;
        now_.at = now;
        now_.ac = ac;
    }

    void Frame(double now, V3 ac) {
        State& s = now_;
        const double gap = now - s.at;
        const float up = ac.y - s.ac.y, over = std::hypot(ac.x - s.ac.x, ac.z - s.ac.z);
        s.at = now;
        s.ac = ac;
        if (gap > kPause) {  // the world stood still, or this is another place
            if (std::fabs(up) > kFar || over > kFarOver) Begin(now, ac);
            return;
        }
        const float dt = static_cast<float>(gap);
        const float usual = s.beat > 0 ? s.beat : dt;
        s.beat = usual + (std::clamp(dt, usual * 0.5f, usual * 2.0f) - usual) / 16.0f;
        // A long frame: the game takes one, two or three steps in it. As many as go on best from the step before.
        int steps = 1;
        for (int n = 2; n <= 4 && static_cast<float>(n) < dt / usual + 1.0f; ++n)
            if (std::fabs(up / static_cast<float>(n) - s.step) < std::fabs(up / static_cast<float>(steps) - s.step)) steps = n;
        const float step = up / static_cast<float>(steps);
        if (std::fabs(step) > kFar || over > kFarOver * static_cast<float>(steps)) {
            Begin(now, ac);
            return;
        }
        s.speed -= (step - s.step) / s.beat;  // the eye goes on as it did
        s.step = step;
        for (int i = 0; i < steps; ++i) Seat(s.beat);
        if (step == 0 && std::fabs(s.off) < 0.001f && std::fabs(s.speed) < 0.01f) s.off = s.speed = 0;  // home: to the bit
    }

    // The furthest the spring alone would let it get from here.
    static float Furthest(float off, float speed) {
        const float c = speed + kRate * off;
        if (c == 0) return 0;
        const float t = 1.0f / kRate - off / c;
        return t > 0 ? c / kRate * std::exp(-kRate * t) : 0.0f;
    }

    // The spring; and where it would pass the limit, an even braking over the room that is left.
    void Seat(float time) {
        constexpr int kParts = 8;
        const float h = time / kParts;
        float &x = now_.off, &v = now_.speed;
        for (int i = 0; i < kParts; ++i) {
            const float end = Furthest(x, v);
            const bool brake = (end < -kLimit && v < 0) || (end > kLimit && v > 0);
            float a = -kRate * kRate * x - 2.0f * kRate * v;
            const float way = v < 0 ? -1.0f : 1.0f;
            if (brake) a = -way * v * v / (2.0f * std::max(kLimit - way * x, 0.001f));
            float then = v + a * h;
            if (brake && then * v < 0) then = 0;
            x += 0.5f * (v + then) * h;
            v = then;
            if (std::fabs(x) >= kLimit) {
                x = x > 0 ? kLimit : -kLimit;
                if (x * v > 0) v = 0;
            }
        }
    }

    State now_, before_;
};

}  // namespace rv::comfort
