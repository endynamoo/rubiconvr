#pragma once
// The game's D-pad on the VR controllers (docs/BUTTONS.md): in play the right stick pushed up is its D-pad up, the repair kit, and
// pushed down its D-pad down, the scan. One push, one press. The head looks up and down in VR, so nothing else needs that way of the stick.
//
// There are three repair kits in a mission, and the same stick turns the AC. So a push counts only if it
//   begins in the middle (after a press, a turn or a menu the stick has to come back there first),
//   goes straight up or down and gets there briskly,
//   is held there for a moment,
//   comes well after the last turn and the last click of the stick.
// Down is a little easier than up: a scan costs nothing.
//
// In play the game gets none of the stick's up and down, not even while a push is still being judged: it would tilt a camera nobody sees,
// and the assault boost climbs with it. In a menu the stick is the menu's; one still pushed from play only once it was back in the middle.
//
// One thread (xr/XrInput.cpp). Pure: stick_dpad_selftest.
#include <cmath>
#include <cstdint>

#include "input/PadMap.h"

namespace rv::padmap {

inline constexpr uint16_t kStickUp = kDpadUp, kStickDown = kDpadDown;  // what the right stick's ways press in play

class StickDpad {
public:
    // How far (0..1) and how long (ms).
    static constexpr float kMiddle = 0.25f;                       // the stick rests
    static constexpr float kUpAt = 0.85f, kDownAt = 0.75f;        // pushed ...
    static constexpr float kStill = 0.15f;                        // ... and still so this much lower: a thumb shakes
    static constexpr float kUpSide = 0.35f, kDownSide = 0.42f;    // sideways it is a turn from here on
    static constexpr float kBrisk = 350;                          // from the middle to there
    static constexpr float kUpHold = 60, kDownHold = 45;
    static constexpr float kTurnGap = 200;                        // after a turn or a click
    static constexpr float kPress = 120;                          // how long the game sees the button
    static constexpr float kUpAgain = 1000, kDownAgain = 300;     // the same again: a second kit is never meant so soon
    static constexpr float kLost = 100;                           // no look at the stick for this long: begin again

    enum class Why : uint8_t { None, NotFromTheMiddle, Sideways, Slow, Turned, Clicked, TooSoon };
    struct Out {
        uint16_t buttons = 0;   // for the pad: the D-pad's bit while the press lasts
        bool holdY = false;     // the game is not to see the stick's up and down
        bool holdX = false;     // ... nor its sideways: a push is never quite straight, and what is left over would turn the view
        int pushed = 0;         // this very look: 1 up, -1 down counted
        Why refused = Why::None;  // this very look: a push that got there and does not count
    };

    // Every headset frame. `x`, `y`: the right stick as it is; `click`: it is pressed in; `play`: in play, not in a menu; `nowMs`: any clock.
    Out Step(float x, float y, bool click, bool play, double nowMs) {
        if (!std::isfinite(x) || !std::isfinite(y)) x = y = 1;  // no push, and not the middle
        const float side = std::fabs(x), way = std::fabs(y);
        const bool middle = x * x + y * y <= kMiddle * kMiddle;
        if (play != play_ || nowMs - last_ > kLost || nowMs < last_) push_ = Push::Spoilt, why_ = Why::NotFromTheMiddle;
        play_ = play;
        last_ = nowMs;

        Out out;
        if (!play) {
            pressed_ = 0;  // a press does not go on into a menu
            fromPlay_ = fromPlay_ && !middle;
            out.holdY = fromPlay_;
            return out;
        }
        fromPlay_ = true;
        out.holdY = true;
        if (side > kUpSide && side > way) turnedAt_ = nowMs;
        if (click) clickedAt_ = nowMs;

        if (middle) {
            push_ = Push::Ready;
        } else {
            if (push_ == Push::Ready) push_ = Push::Going, leftAt_ = nowMs, thereAt_ = -1;
            if (push_ == Push::Going) {
                // Sideways once, and it is a turn until the stick was in the middle again: also one that is rolled up along the rim.
                if (side > (y > 0 ? kUpSide : kDownSide)) Spoil(Why::Sideways);
                else if (click) Spoil(Why::Clicked);
            }
            const float at = y > 0 ? kUpAt : kDownAt;
            if (thereAt_ >= 0 && (way < at - kStill || (y > 0) != up_)) thereAt_ = -1;
            if (thereAt_ < 0 && way >= at) {
                thereAt_ = nowMs;
                up_ = y > 0;
                if (push_ == Push::Going && nowMs - leftAt_ > kBrisk) Spoil(Why::Slow);
            }
            if (thereAt_ >= 0 && nowMs - thereAt_ >= (up_ ? kUpHold : kDownHold)) {
                if (push_ == Push::Going) {
                    if (nowMs - turnedAt_ < kTurnGap) Spoil(Why::Turned);
                    else if (nowMs - clickedAt_ < kTurnGap) Spoil(Why::Clicked);
                    else if (nowMs - countedAt_[up_] < (up_ ? kUpAgain : kDownAgain)) Spoil(Why::TooSoon);
                }
                if (push_ == Push::Going) {
                    push_ = Push::Done;
                    pressed_ = up_ ? kStickUp : kStickDown;
                    pressedAt_ = countedAt_[up_] = nowMs;
                    out.pushed = up_ ? 1 : -1;
                } else if (push_ == Push::Spoilt && side <= kDownSide) {  // a plain turn is nothing to talk about
                    push_ = Push::Done;  // said once
                    out.refused = why_;
                }
            }
        }
        out.holdX = (push_ == Push::Going || push_ == Push::Done) && way > 2 * side;
        if (pressed_ && nowMs - pressedAt_ >= kPress) pressed_ = 0;
        out.buttons = pressed_;
        return out;
    }
    // The controls went away.
    void Reset() {
        push_ = Push::Spoilt;
        why_ = Why::NotFromTheMiddle;
        pressed_ = 0;
        fromPlay_ = false;
    }

private:
    enum class Push : uint8_t { Ready, Going, Spoilt, Done };
    void Spoil(Why why) { push_ = Push::Spoilt, why_ = why; }

    static constexpr double kLongAgo = -1e12;
    Push push_ = Push::Spoilt;
    Why why_ = Why::NotFromTheMiddle;
    bool play_ = false, fromPlay_ = false, up_ = false;
    uint16_t pressed_ = 0;
    double last_ = 0, leftAt_ = 0, thereAt_ = -1, pressedAt_ = 0;
    double turnedAt_ = kLongAgo, clickedAt_ = kLongAgo, countedAt_[2] = {kLongAgo, kLongAgo};  // down, up
};

inline const char* WhyText(StickDpad::Why w) {
    switch (w) {
        case StickDpad::Why::NotFromTheMiddle: return "it did not begin in the middle";
        case StickDpad::Why::Sideways: return "it went too far sideways";
        case StickDpad::Why::Slow: return "it took too long to get there";
        case StickDpad::Why::Turned: return "the stick had just turned the AC";
        case StickDpad::Why::Clicked: return "the stick was clicked";
        case StickDpad::Why::TooSoon: return "too soon after the last one";
        default: return "?";
    }
}

}  // namespace rv::padmap
