#pragma once

// Holsters at the hips (docs/HOLSTERS.md), handed to the input hooks (input/InputHooks.cpp) beside TriggerHold.h's
// triggers: a grip that belongs to a holster does not fire the shoulder weapon, and the trigger of a weapon that is not in
// the hand does not fire it. The reloads hold a trigger by TriggerHold.h, this one by its own values: either one holds.
//
// One writer (carry/Carry.cpp, once per camera write), many readers (the game's input calls, any thread). Over kMaxAgeMs
// old a value is none: when the writer stops, everything is the player's own again. That is longer than the sticks' 150 ms:
// after a frame that hung, the game reads the pad before it writes the camera, and a grip still squeezed at a hip would
// fire the shoulder weapon once. Only the VR pad is held back; a real pad's buttons and triggers are not.
//
// Pure (no Windows code): carry_flow_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>

#include "input/PadMap.h"
#include "input/StickFrame.h"

namespace rv::holsterhold {

inline constexpr uint32_t kMaxAgeMs = 400;

inline stickframe::TimedFloat g_grip[2];     // left, right: 1 while it is a holster's; NaN: not
inline stickframe::TimedFloat g_trigger[2];
inline std::atomic<uint32_t> g_changes{0};   // for XInput's packet number
inline std::atomic<uint32_t> g_grips{0};     // how many of the game's reads had a squeezed grip taken off
inline std::atomic<uint32_t> g_triggers{0};  // ... and a pulled trigger

// The pad button a grip presses in the layout.
inline constexpr uint16_t ButtonOf(padmap::Source grip) {
    for (const padmap::Row& r : padmap::kDefaultLayout)
        if (r.source == grip && r.target == padmap::Target::Button) return r.button;
    return 0;
}
inline constexpr uint16_t kGripButton[2] = {ButtonOf(padmap::Source::LeftGrip), ButtonOf(padmap::Source::RightGrip)};

inline void Publish(const bool grip[2], const bool trigger[2], uint32_t nowMs) {
    for (int i = 0; i < 2; ++i) {
        if (g_grip[i].Set(grip[i] ? 1.0f : std::nanf(""), nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
        if (g_trigger[i].Set(trigger[i] ? 1.0f : std::nanf(""), nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
    }
}

// The VR pad on its way to the game: the buttons, for a call that reads nothing else.
inline void Buttons(padmap::XPad* vr, uint32_t nowMs) {
    float v = 0;
    for (int i = 0; i < 2; ++i) {
        if (!(vr->buttons & kGripButton[i]) || !g_grip[i].Get(nowMs, &v, kMaxAgeMs)) continue;
        vr->buttons = static_cast<uint16_t>(vr->buttons & ~kGripButton[i]);
        g_grips.fetch_add(1, std::memory_order_relaxed);
    }
}
inline void Apply(padmap::XPad* vr, uint32_t nowMs) {
    Buttons(vr, nowMs);
    float v = 0;
    for (int i = 0; i < 2; ++i) {
        uint8_t& t = i == 0 ? vr->leftTrigger : vr->rightTrigger;
        if (!t || !g_trigger[i].Get(nowMs, &v, kMaxAgeMs)) continue;
        t = 0;
        g_triggers.fetch_add(1, std::memory_order_relaxed);
    }
}

inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }

}  // namespace rv::holsterhold
