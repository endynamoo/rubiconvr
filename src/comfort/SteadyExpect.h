#pragma once
// What the pilot's own button says before the AC moves (docs/COMFORT.md, "A push that is coming"). A quick boost is at its full speed within one frame:
// the measure sees it when it is over, and a view that closes from there comes too late. The button is known before.
//
//   quick boost    the push comes some frames after the button; how many is not known yet: PushClock measures it, the log says it
//   assault boost  it winds up: 0.39 to 0.51 s from the click to the kick (ten of them, runs 71 to 95)
//   the sword's lunge  ours (push/SwordPush.cpp): a soft one says so as it begins, and is fast some 0.1 s later
//
// A press that brings nothing (no energy, a menu that nobody told us of) closes the view for half a second, once. Nothing here says where the AC is or
// how fast: `push` and `velocity` stay as measured. Pure but for the atomic word: comfort_steady_selftest.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "comfort/ComfortTypes.h"
#include "input/PadMap.h"

namespace rv::comfort {

inline constexpr uint32_t kQuickIn = 0, kAssaultIn = 300;  // ms from the button until the view should begin to close
inline constexpr float kExpectUp = 0.06f, kExpectHold = 0.20f, kExpectDown = 0.20f;  // seconds: closing, waiting for the measure, giving up
inline constexpr float kExpectAmount = 0.9f;               // Motion::amount at its height: what the measure comes to in a quick boost

struct Expected {
    bool any = false;
    uint32_t saidMs = 0;  // GetTickCount64's low half
    uint32_t inMs = 0;    // so long after that
    V3 direction;         // seat axes, of length 1; all 0: which way is not known
};

namespace detail {
// The tick above; then the ms until it is due; then 1 + the direction in 1/100 degrees (0: nothing was ever said, 0xFFFF: which way is not known).
inline std::atomic<uint64_t> g_expected{0};
}  // namespace detail

// The pilot has asked for a push that way (seat axes, over the ground). Any thread.
inline void Expect(V3 direction, uint32_t nowMs, uint32_t inMs = 0) {
    uint64_t way = 0xFFFF;
    if (std::hypot(direction.x, direction.z) > 0.1f) {
        const float deg = std::atan2(direction.x, direction.z) * 57.29578f;
        way = 1 + static_cast<uint64_t>(std::lround((deg < 0 ? deg + 360.0f : deg) * 100.0f)) % 36000;
    }
    detail::g_expected.store(static_cast<uint64_t>(nowMs) << 32 | static_cast<uint64_t>(std::min(inMs, 60000u)) << 16 | way, std::memory_order_release);
}
inline Expected LatestExpected() {
    const uint64_t w = detail::g_expected.load(std::memory_order_acquire);
    const uint32_t way = static_cast<uint32_t>(w & 0xFFFF);
    Expected e;
    e.any = way != 0;
    e.saidMs = static_cast<uint32_t>(w >> 32);
    e.inMs = static_cast<uint32_t>(w >> 16) & 0xFFFF;
    if (way && way != 0xFFFF) {
        const float r = static_cast<float>(way - 1) * 0.01f / 57.29578f;
        e.direction = {std::sin(r), 0, std::cos(r)};
    }
    return e;
}

// 0..1: how much of it is expected now.
inline float ExpectShare(const Expected& e, uint32_t nowMs) {
    if (!e.any) return 0;
    const uint32_t age = nowMs - e.saidMs;  // right across the tick's wrap
    if (age > 60000 || age < e.inMs) return 0;
    const float t = static_cast<float>(age - e.inMs) * 0.001f;
    const auto smooth = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3 - 2 * x); };
    return smooth(t / kExpectUp) * (1 - smooth((t - kExpectUp - kExpectHold) / kExpectDown));
}

// The measure with it (comfort/MotionLive.cpp LatestMotion): the level is up when the push comes, and the measure's own takes over from there.
inline Motion WithExpected(Motion m, const Expected& e, uint32_t nowMs) {
    const float s = m.play ? ExpectShare(e, nowMs) : 0.0f;
    m.pushing = std::max(m.pushing, s);
    m.amount = std::max(m.amount, s * kExpectAmount);
    return m;
}

// ---- The buttons -------------------------------------------------------------------------------------------------------------------------------

// The pad as the game gets it, a hand's or a real one (xr/XrInput.cpp Publish): the buttons of a quick boost and of the assault boost going down in play.
class BoostButtons {
public:
    enum class Asks : uint8_t { Nothing, Quick, Assault };
    // `headDeg`: how far the head looks to the right of the seat: the game moves the AC by the stick from there (input/StickFrame.h).
    Asks Step(const padmap::XPad& pad, bool play, float headDeg, V3* direction) {
        const uint16_t down = play ? static_cast<uint16_t>(pad.buttons & ~was_) : uint16_t{0};
        was_ = pad.buttons;  // held through a menu it is no press
        float x = static_cast<float>(pad.lx) / 32767.0f, y = static_cast<float>(pad.ly) / 32767.0f;
        if (down & padmap::kLeftThumb) x = 0, y = 1;  // the assault boost goes ahead
        else if (!(down & padmap::kX)) return Asks::Nothing;
        const float r = std::isfinite(headDeg) ? headDeg / 57.29578f : 0.0f, length = std::hypot(x, y);
        *direction = {};
        if (length > 0.1f) *direction = {(x * std::cos(r) + y * std::sin(r)) / length, 0, (y * std::cos(r) - x * std::sin(r)) / length};
        return down & padmap::kLeftThumb ? Asks::Assault : Asks::Quick;
    }

private:
    uint16_t was_ = 0xFFFF;
};

// From the button to the push: the first frame in which the AC goes 20 m/s faster, or another way, than a moment before.
class PushClock {
public:
    static constexpr float kPushed = 20.0f;    // m/s, against ...
    static constexpr float kBefore = 0.05f;    // ... the speed evened over so many seconds: circling as tightly as it goes makes 9
    static constexpr double kGiveUp = 1.0;     // seconds
    // Once a camera write. `saidMs`: of the newest button, `nowMs` the same clock. The delay in ms in the one frame that shows it, else under 0.
    float Step(double now, uint32_t nowMs, V3 ac, const Expected& e) {
        const double gap = now - at_;
        if (have_ && gap >= 0 && gap < 0.002) return -1;
        const float dt = static_cast<float>(gap);
        V3 v;
        const bool goesOn = have_ && gap > 0 && gap < 0.25;
        if (goesOn) {
            beat_ = beat_ > 0 ? beat_ + (std::clamp(dt, beat_ * 0.5f, beat_ * 2.0f) - beat_) / 16.0f : dt;
            const float over = dt > beat_ * 1.6f ? dt : beat_;
            v = {(ac.x - ac_.x) / over, 0, (ac.z - ac_.z) / over};
        }
        have_ = true;
        at_ = now;
        ac_ = ac;
        if (e.any && e.saidMs != said_) {
            said_ = e.saidMs;
            waits_ = nowMs - e.saidMs < 200;
            asked_ = now - static_cast<double>(nowMs - e.saidMs) * 0.001;
        }
        if (!goesOn || fresh_) {
            slow_ = v;
            fresh_ = !goesOn;
            return -1;
        }
        const float k = 1.0f - std::exp(-dt / kBefore);
        slow_ = {slow_.x + (v.x - slow_.x) * k, 0, slow_.z + (v.z - slow_.z) * k};
        if (!waits_) return -1;
        if (now - asked_ > kGiveUp) waits_ = false;
        if (std::hypot(v.x - slow_.x, v.z - slow_.z) < kPushed || !waits_) return -1;
        waits_ = false;
        return static_cast<float>((now - asked_) * 1000.0);
    }

private:
    bool have_ = false, waits_ = false, fresh_ = true;
    double at_ = 0, asked_ = 0;
    float beat_ = 0;
    V3 ac_, slow_;
    uint32_t said_ = 0;
};

}  // namespace rv::comfort
