#pragma once

// The arms for the facing the frame is drawn with (docs/VRIK-V1-BUILD.md 15). Pure (no Windows or game code): arm_grip_selftest.
//
// The answer is solved at the camera write and stands in the pose while the game makes its next frame: that frame's body is drawn
// with it. When the game has turned the body meanwhile, the whole upper body turns with it for one picture: by a quarter turn when a
// step to the side snaps the AC's facing (run86, video 156.317 and 157.400 s). The body's new rotation stands in its physics
// module about a millisecond before the next camera write, so the pose thread sees it come and has the same solve made again
// for it: the same hands, the same game pose, the same moment, another facing.
//
// The view's base is the other half. A stick or the body lock turns view and body together: then last frame's answer is right as it is,
// and a solve for the new body and the old view would be wrong by one frame's turning. So the view goes on by what it last turned.

#include <algorithm>
#include <cmath>

#include "body/VrikFrame.h"

namespace rv::vrik {

// The yaw of the physics body's rotation: its +Z, the AC's back.
inline float BodyYaw(Quat body) {
    const V3 z = Rot(body, {0, 0, 1});
    return std::atan2(z.x, z.z);
}

// The solve's view of the body: the base's yaw in the model, and what the rotation holds beside its yaw. `was`: the body `in` was made
// for. The eyes stay where they are in the world: they do not stand ahead of the body's own front (runs 86 and 88: with the body 76 to 106
// degrees off the view they stood 20 to 91 off it), so what throws the body aside for a moment leaves them.
inline void Face(const Config& c, float frontYaw, Quat was, Quat body, float viewYaw, SolveInput* in) {
    if (in->haveEye) in->eye = Rot(QConj(body), Rot(was, in->eye));
    const float yaw = BodyYaw(body);
    in->yawRad = WrapPi(c.yawOffsetDeg * kRad + (c.yawFromView ? viewYaw - yaw : frontYaw));
    if (c.yawFromView) in->lean = QNorm(QMul(QConj(body), AxisAngle({0, 1, 0}, yaw)));
}

class FacingWatch {
public:
    // The arms this far from where they belong: solved again. Over what a stick turns view and body by in one frame (200 deg/s at 72 Hz are
    // 2.8): in its first frame the view's own turn is not known yet.
    static constexpr float kAgainDeg = 4.0f;
    static constexpr float kMostStepDeg = 6.0f;  // the view's own turning in one frame, as far as it is carried on: more was a jump
    static constexpr float kStillDeg = 0.05f;  // the body has not turned

    void Reset() { *this = FacingWatch{}; }
    // The frame's solve was made for this body and this view (yaws in the world, radians).
    void Solved(Quat body, float viewYaw) {
        const float step = have_ ? WrapPi(viewYaw - view_) : 0.0f;
        step_ = std::fabs(step) <= kMostStepDeg * kRad ? step : 0.0f;
        view_ = viewYaw;
        body_ = body;
        used_ = WrapPi(viewYaw - BodyYaw(body));
        have_ = true;
    }
    Quat SolvedBody() const { return body_; }
    // The body as it stands now, before the next solve. True: solve again, for it and for `viewYaw`; `offDeg`: so far the arms were off.
    bool Turned(Quat body, float* viewYaw, float* offDeg) {
        if (!have_ || QAngle(body_, body) < kStillDeg * kRad) return false;
        const float view = WrapPi(view_ + step_), now = WrapPi(view - BodyYaw(body)), off = std::fabs(WrapPi(now - used_)) / kRad;
        if (!(off > kAgainDeg)) return false;
        used_ = now;
        *viewYaw = view;
        *offDeg = off;
        return true;
    }

private:
    bool have_ = false;
    float view_ = 0, step_ = 0, used_ = 0;
    Quat body_;
};

}  // namespace rv::vrik
