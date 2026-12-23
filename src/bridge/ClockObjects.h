#pragma once

// The game bridge's view of the game's clock, CSFlipper (docs/KILL-SLOWMO.md). Once a frame the game measures how long the last
// one took (+0x268), and its main step (+0x167DB50) hands that, times the world's speed (+0x274), times one more for this frame
// alone (+0x288), to everything that moves. The wait that limits the frame rate goes by the clock itself, before any of this, so
// a slower world has as many frames a second as before.
//
// The world's speed has a countdown beside it (+0x27C), in seconds of the real clock: while it runs, the speed stays; once it is
// over, the game puts the speed back to 1 by itself, each frame (+0x175FB8F to +0x175FBAB). Its missions' scripts slow the world
// in this way (+0x175FDF0: speed and seconds, called from the event instructions, +0xA73EF6), and it calls the same with 1 and 0
// where a mission begins and ends. The two writes below are that call's own two, in the safe order, and never over a value that is
// not 1 or ours. So whatever becomes of us, the world is as fast as ever a moment later.
//
// [static, 1.9.0.0]; the pointer, the clock's rate and the step's seconds were read in two crash dumps (run13, run23).
// Pure: kill_slowmo_selftest.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kClockFrame = 0x260;       // int: 0 to 31, one on with each frame
inline constexpr uint32_t kClockStep = 0x268;        // float: the frame's seconds, the mean of the last 16, a 20th at the most
inline constexpr uint32_t kClockSpeed = 0x274;       // float: the world's speed; 1: as ever
inline constexpr uint32_t kClockSpeedLeft = 0x27C;   // float: seconds until the game puts it back to 1
inline constexpr uint32_t kClockFrameSpeed = 0x288;  // float: one frame's own speed; 1 again once it is used
}  // namespace layout

inline constexpr float kFullSpeed = 1.0f;

struct ClockState {
    uint32_t frame = 0;
    float step = 0;
    float speed = 0;
    float left = 0;
    float frameSpeed = 0;
};

enum class SpeedNo : uint8_t { None, Gone, Value, Others, Refused };
inline const char* SpeedNoText(SpeedNo n) {
    switch (n) {
        case SpeedNo::None: return "ok";
        case SpeedNo::Gone: return "the game's clock is gone";
        case SpeedNo::Value: return "no speed for the world";
        case SpeedNo::Others: return "the game has set its own speed";
        case SpeedNo::Refused: return "the write was refused";
    }
    return "?";
}

class GameClock : public ObjectView {
public:
    using ObjectView::ObjectView;
    static constexpr float kSlowest = 0.1f;   // no slower than this
    static constexpr float kLongest = 1.0f;   // s: no countdown longer than this is ever left behind

    static GameClock Find(Memory& m, const AddressTable& t) {
        uint64_t p = 0;
        const uint64_t vt = t.Get(Addr::CSFlipperVtable);
        const uintptr_t at = t.Get(Addr::CSFlipper);
        if (!at || !vt || !m.Read(at, &p) || !m.HasVtable(p, vt)) return {};
        return GameClock(&m, p, vt);
    }

    // False: not there, or a number that makes no sense (then nothing is written).
    bool Read(ClockState* out) const {
        ClockState s;
        if (!Get(layout::kClockFrame, &s.frame) || !Get(layout::kClockStep, &s.step) || !Get(layout::kClockSpeed, &s.speed) ||
            !Get(layout::kClockSpeedLeft, &s.left) || !Get(layout::kClockFrameSpeed, &s.frameSpeed))
            return false;
        for (float x : {s.step, s.speed, s.left, s.frameSpeed})
            if (!std::isfinite(x)) return false;
        if (s.frame > 31 || !(s.step > 0) || s.step > 0.2f || s.speed < 0 || s.speed > 16 || s.left < -1 || s.left > 100000 || s.frameSpeed < 0 || s.frameSpeed > 16) return false;
        *out = s;
        return true;
    }

    // The world at `speed` for `seconds` from now, unless this is called again; `was`: the speed that must be there (1, or ours).
    // The countdown first: the other way round the game could find a speed without one, and put it back at once.
    SpeedNo Slow(float was, float speed, float seconds) const {
        if (!(speed >= kSlowest) || !(speed <= kFullSpeed) || !(seconds > 0) || !(seconds <= kLongest)) return SpeedNo::Value;
        float now = 0;
        if (!Get(layout::kClockSpeed, &now)) return SpeedNo::Gone;
        if (!Same(now, was)) return SpeedNo::Others;
        if (!Set(layout::kClockSpeedLeft, seconds)) return SpeedNo::Refused;
        return Change(was, speed);
    }
    // As it was: 1, and no countdown. `was`: ours; another's is left alone, with its countdown.
    SpeedNo Restore(float was) const {
        const SpeedNo no = Change(was, kFullSpeed);
        if (no != SpeedNo::None) return no;
        return Set(layout::kClockSpeedLeft, 0.0f) ? SpeedNo::None : SpeedNo::Refused;
    }

    static bool Same(float a, float b) { return Bits(a) == Bits(b); }

private:
    static uint32_t Bits(float f) {
        uint32_t u;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    }
    // Over `was` alone, in one step.
    SpeedNo Change(float was, float to) const {
        uint32_t seen = 0;
        if (!Valid()) return SpeedNo::Gone;
        if (!m_->Swap32(static_cast<uintptr_t>(obj_ + layout::kClockSpeed), Bits(was), Bits(to), &seen)) return SpeedNo::Refused;
        return seen == Bits(was) ? SpeedNo::None : SpeedNo::Others;
    }
};

}  // namespace rv::bridge
