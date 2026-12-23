#pragma once

// The arms for the facing the frame is drawn with (docs/VRIK-V1-BUILD.md 15). Pure (no Windows or game code): arm_grip_selftest.
//
// The answer is solved at the camera write and stands in the pose while the game makes its next frame: that frame's body is drawn
// with it. When the game has turned the body meanwhile, the whole upper body is turned with it in that picture. A step to the side does
// that by a quarter turn at once (run86, video 156.317 and 157.400 s), and strafing by 2.5 degrees in every frame, 180 a second, for
// as long as the body goes on turning: the gun then stood 2.9 degrees to one side before a hand held still, and as far to the other
// when the turn went the other way (run91, measured in the picture: 1.02 times what one frame's lateness makes, 0.7 px left over).
// The body's new rotation stands in its physics module before the game takes the pose for its picture, so the pose thread sees it come
// and has the same solve made again for it: the same hands, the same game pose, the same moment, another facing. That it comes in
// time is seen too: in run91's six recorded turns of 12 to 38 degrees a frame the gun was 0 to 6 px off, late it is 97 to 403.
//
// The view's base is the other half. A stick or the body lock turns it as well, alone or with the body: a solve for the new body and
// the old view is wrong by one frame of that. So the view goes on by what it last turned; its first frame is not known yet.

#include <algorithm>
#include <cmath>

#include "body/VrikFrame.h"

namespace rv::vrik {

// The yaw of the physics body's rotation: its +Z, the AC's back.
inline float BodyYaw(Quat body) {
    const V3 z = Rot(body, {0, 0, 1});
    return std::atan2(z.x, z.z);
}

struct Facing {
    Quat body;       // the physics body's rotation
    float view = 0;  // the view base's yaw in the world, radians
};

// The solve's view of the body: the base's yaw in the model, and what the rotation holds beside its yaw. `was`: the facing `in` was made
// for. The eyes: the AC's own head, `head` in the model, turns with the body; what they stand ahead of it, and the pilot's own movement,
// turn with the view (acEyes::EyeBase; run91's trace: 0.106 m with the body, 0.998 m with the view).
inline void Face(const Config& c, float frontYaw, V3 head, const Facing& was, const Facing& now, SolveInput* in) {
    const Quat body = now.body;
    const float viewYaw = now.view;
    if (in->haveEye) {
        const V3 ahead = Rot(was.body, in->eye - head);
        in->eye = head + Rot(QConj(body), Rot(AxisAngle({0, 1, 0}, WrapPi(now.view - was.view)), ahead));
    }
    const float yaw = BodyYaw(body);
    in->yawRad = WrapPi(c.yawOffsetDeg * kRad + (c.yawFromView ? viewYaw - yaw : frontYaw));
    if (c.yawFromView) in->lean = QNorm(QMul(QConj(body), AxisAngle({0, 1, 0}, yaw)));
}

class FacingWatch {
public:
    // The arms this far from where they belong: solved again. (Until run91 4 degrees, over what a stick turns the view by in one frame. The
    // 2.5 of strafing are under that.)
    static constexpr float kAgainDeg = 0.01f;
    static constexpr float kMostStepDeg = 6.0f;  // the view's own turning in one frame, as far as it is carried on: more was a jump
    static constexpr float kStillDeg = 0.005f;  // the body has not turned

    void Reset() { *this = FacingWatch{}; }
    // The frame's solve was made for this facing.
    void Solved(const Facing& f) {
        const Quat body = f.body;
        const float viewYaw = f.view;
        const float step = have_ ? WrapPi(viewYaw - view_) : 0.0f;
        step_ = std::fabs(step) <= kMostStepDeg * kRad ? step : 0.0f;
        view_ = viewYaw;
        body_ = body;
        used_ = WrapPi(viewYaw - BodyYaw(body));
        next_ = false;
        have_ = true;
    }
    Facing SolvedFor() const { return {body_, view_}; }
    // The body as it stands now, before the next solve. `next`: the game is at its next frame already (it is writing that one's pose). True:
    // solve again, for `to`; `offDeg`: so far the arms were off.
    bool Turned(Quat body, bool next, Facing* to, float* offDeg) {
        if (!have_) return false;
        next_ = next_ || next || QAngle(body_, body) > kStillDeg * kRad;  // (a body that has turned is the next frame's)
        if (!next_) return false;
        const float view = WrapPi(view_ + step_), now = WrapPi(view - BodyYaw(body)), off = std::fabs(WrapPi(now - used_)) / kRad;
        if (!(off > kAgainDeg)) return false;
        used_ = now;
        *to = {body, view};
        *offDeg = off;
        return true;
    }

private:
    bool have_ = false, next_ = false;
    float view_ = 0, step_ = 0, used_ = 0;
    Quat body_;
};

}  // namespace rv::vrik
