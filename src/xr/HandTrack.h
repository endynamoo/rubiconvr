#pragma once

// A controller the headset's cameras do not see (docs/HAND-TRACKING.md). OpenXR keeps calling its position valid then, but it
// is only guessed from the motion sensors: it slides away, and jumps back the moment a camera sees the controller again. In
// run68 a gun slid off to the left and back like that while its aim stayed (15:20:36). The turn stays good without cameras.
//
// So: seen, a hand is where the runtime has it. Out of sight it goes on as guessed for `grace` (a quick swing leaves the
// picture for a moment and the sensors are good for that long), then stays where it was, going along with the head; its turn
// is the runtime's all the time. Seen again, it is eased to its place within `back`, without a jump.
//
// A runtime that never says "tracked" is left alone. Pure: tests/hand_track_selftest.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

#include "xr/StereoMath.h"

namespace rv::stereo {

inline constexpr const wchar_t* kHandsFile = L"rubiconvr_hands.txt";

struct HandTrackConfig {
    bool hold = true;
    bool trace = false;   // both hands, every headset frame, into rubiconvr_hand_trace.csv
    float grace = 0.12f;  // s
    float back = 0.15f;   // s
};

// `hold on|off`, `trace`, `grace <s>`, `back <s>`, a word a line, # begins a remark.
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
        const bool number = n == 2 && rest != a.c_str() && *rest == 0 && v >= 0 && v <= 5;
        if (k == "hold" && (n == 1 || a == "on" || a == "off")) c.hold = a != "off";
        else if (k == "trace" && (n == 1 || a == "on" || a == "off")) c.trace = a != "off";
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
        float seconds = 0;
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
            return lost;
        }
        dt = std::clamp(dt, 0.0f, 0.1f);
        const Vec3 raw = grip->p;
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
                lost.told = holding_;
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
    Vec3 shift_{}, off_{};
    float for_ = 0, most_ = 0, sure_ = 0;
    bool have_ = false, out_ = false, holding_ = false;
};

}  // namespace rv::stereo
