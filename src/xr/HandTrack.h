#pragma once

// The words of rubiconvr_hands.txt, and a controller the headset's cameras do not see (docs/HAND-TRACKING.md). OpenXR keeps
// calling its position valid then, but it is only guessed from the motion sensors, or stands still, and jumps to the real place
// the moment a camera sees the controller again.
//
// A hand is always where the runtime has it, seen or not: a guess that moves with the hand is better than a hand that stands
// still. Only the jump when it is seen again is eased away within `back`, on top of the hand's own movement.
// `hold on`: out of sight it goes on as guessed for `grace`, then stays where it was, going along with the head; its turn is the
// runtime's all the time.
//
// A runtime that never says "tracked" is left alone. Pure: tests/hand_track_selftest.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "xr/HandLead.h"
#include "xr/StereoMath.h"

namespace rv::stereo {

inline constexpr const wchar_t* kHandsFile = L"rubiconvr_hands.txt";

struct HandTrackConfig {
    LeadKind lead = LeadKind::Auto;  // the moment the hands are taken for (xr/HandLead.h)
    float leadMs = 0;                // `lead <ms>`
    float lateMs = -1;               // `late <ms>`; -1: auto, a frame while the arms are written `at pose`
    bool brake = true;               // a braking hand gets less of it
    bool hold = false;
    bool trace = false;   // both hands, every headset frame, into rubiconvr_hand_trace.csv
    bool stickDpad = true;  // the right stick up and down in play is the game's D-pad (input/StickDpad.h)
    float grace = 0.12f;  // s
    float back = 0.15f;   // s
};

// `lead auto|<ms>|off`, `late auto|<ms>|off`, `brake on|off`, `hold on|off`, `trace`, `grace <s>`, `back <s>`, `stick_dpad on|off`, a word a line, # begins a remark.
inline HandTrackConfig ParseHandTrack(std::string_view text, std::string* errors = nullptr) {
    HandTrackConfig c;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line(text.substr(at, end - at));
        at = end + 1;
        if (line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        if (const size_t h = line.find('#'); h != std::string::npos) line.erase(h);
        std::string word[2];
        int n = 0;
        for (size_t i = 0; i < line.size() && n < 2;) {
            const size_t from = line.find_first_not_of(" \t\r", i);
            if (from == std::string::npos) break;
            i = std::min(line.find_first_of(" \t\r", from), line.size());
            word[n++] = line.substr(from, i - from);
        }
        if (n < 1) continue;
        const std::string &k = word[0], &a = word[1];
        char* rest = nullptr;
        const float v = std::strtof(a.c_str(), &rest);
        const bool any = n == 2 && rest != a.c_str() && *rest == 0 && v >= 0;
        const bool number = any && v <= 5;
        if (k == "lead" && a == "auto") c.lead = LeadKind::Auto;
        else if (k == "lead" && a == "off") c.lead = LeadKind::Off;
        else if (k == "lead" && any && v <= kLeadMostMs) c.lead = LeadKind::Fixed, c.leadMs = v;
        else if (k == "late" && (a == "auto" || a == "off")) c.lateMs = a == "off" ? 0.0f : -1.0f;
        else if (k == "late" && any && v <= 30) c.lateMs = v;
        else if (k == "brake" && (n == 1 || a == "on" || a == "off")) c.brake = a != "off";
        else if (k == "hold" && (n == 1 || a == "on" || a == "off")) c.hold = a != "off";
        else if (k == "trace" && (n == 1 || a == "on" || a == "off")) c.trace = a != "off";
        else if (k == "stick_dpad" && (a == "on" || a == "off")) c.stickDpad = a == "on";
        else if (k == "grace" && number) c.grace = v;
        else if (k == "back" && number) c.back = v;
        else if (errors) *errors += (errors->empty() ? "" : "; ") + k;
    }
    return c;
}

class HandTrack {
public:
    struct Lost {        // a time out of sight that is over
        bool told = false;
        bool held = false;  // it was held meanwhile
        float seconds = 0;
        float jumpCm = 0;   // not held: how far from the guess the hand came back; eased
        float guessCm = 0;  // how far the runtime's guess had gone from where the hand was held, at most
        float realCm = 0;   // how far the real hand came back from there
    };

    // One headset frame. `grip` and `aim` are the runtime's and come back as they are to be used; `head`: the head's place.
    Lost Step(bool valid, bool tracked, Vec3 head, float dt, const HandTrackConfig& c, Pose* grip, Pose* aim) {
        Lost lost;
        if (!valid) {
            shift_ = {};
            out_ = false;
            have_ = false;
            gone_ = 0;
            return lost;
        }
        dt = std::clamp(dt, 0.0f, 0.1f);
        const Vec3 raw = grip->p;
        if (have_ && !c.hold && sure_ > kSure) {
            if (tracked && gone_ > 0) {
                const Vec3 jump = Sub(raw, Add(last_, step_));  // what its own movement does not explain
                shift_ = Sub(shift_, jump);
                lost.jumpCm = Length(jump) * 100;
                lost.seconds = gone_;
                lost.told = lost.jumpCm > 2 || gone_ > 0.3f;
            }
            gone_ = tracked ? 0 : gone_ + dt;
        } else {
            gone_ = 0;
        }
        step_ = have_ ? Sub(raw, last_) : Vec3{};
        last_ = raw;
        if (tracked) sure_ = std::min(sure_ + dt, 10.0f);
        const bool blind = !tracked && have_ && c.hold && sure_ > kSure;
        if (blind) {
            if (!out_) out_ = true, for_ = 0, most_ = 0, holding_ = false;
            for_ += dt;
            if (for_ <= c.grace) {
                Fade(dt, c.back);
            } else {
                if (!holding_) holding_ = true, off_ = Sub(Add(raw, shift_), head);
                shift_ = Sub(Add(head, off_), raw);
                most_ = std::max(most_, Length(shift_));
            }
        } else {
            if (out_ && tracked) {
                lost.told = lost.held = holding_;
                lost.seconds = for_;
                lost.guessCm = most_ * 100;
                lost.realCm = Length(Sub(raw, Add(head, off_))) * 100;
            }
            if (out_ && holding_ && tracked) shift_ = Sub(Add(head, off_), raw);  // from where it was held to where it is
            out_ = holding_ = false;
            Fade(dt, c.back);
        }
        have_ = true;
        grip->p = Add(raw, shift_);
        if (aim) aim->p = Add(aim->p, shift_);
        return lost;
    }
    bool Held() const { return holding_; }
    bool Sure() const { return sure_ > kSure; }

private:
    static constexpr float kSure = 0.5f;  // s it must have been seen: then the runtime does say so
    void Fade(float dt, float back) {
        const float k = back > 0.005f ? std::exp(-3.0f * dt / back) : 0.0f;  // 95 % within `back`
        shift_ = Scale(shift_, k);
        if (Length(shift_) < 1e-4f) shift_ = {};
    }
    Vec3 shift_{}, off_{}, last_{}, step_{};
    float gone_ = 0;  // s out of sight, not held
    float for_ = 0, most_ = 0, sure_ = 0;
    bool have_ = false, out_ = false, holding_ = false;
};

}  // namespace rv::stereo
