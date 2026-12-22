#pragma once
// Where a hand is for the zones at the hips. A hand that hangs there is often out of the headset's sight, and the runtime then
// guesses its place, which slides away by itself (37 cm/s in run68). The arms follow that guess (xr/HandTrack.h: a hand that
// moves a little wrong is better than one that stands still), but a guess must not carry a resting hand out of the hip's zone:
// here it stays where it was, going along with the body, until a camera sees it again. Pure: carry_flow_selftest.

#include "camwrite/CamMath.h"

namespace rv::reload::hands {

class HipPlace {
public:
    static constexpr float kGrace = 0.12f;  // s the guess is still good: a quick swing leaves the picture for a moment
    void Reset() { *this = {}; }
    // `body`: from the neck (BodyFrame::In). `seen`: a camera sees the controller; a runtime that never says so is left alone.
    camwrite::V3 Step(camwrite::V3 body, bool seen, float dt) {
        ever_ = ever_ || seen;
        lost_ = seen || !ever_ ? 0 : lost_ + dt;
        if (lost_ <= kGrace) at_ = body;
        return at_;
    }

private:
    camwrite::V3 at_;
    float lost_ = 0;
    bool ever_ = false;
};

}  // namespace rv::reload::hands
