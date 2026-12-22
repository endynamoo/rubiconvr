#pragma once

// `way boost` (docs/SWORD-PUSH.md): the game's own quick boost toward the enemy, through the VR pad on its way to the game
// (input/InputHooks.cpp), beside TriggerHold.h and HolsterHold.h: for a moment the left stick points at the enemy and the
// quick boost's button is down. A real pad is not touched.
//
// One writer (push/SwordPush.cpp), many readers (the game's input calls, any thread). Over kMaxAgeMs old a value is none:
// when the writer stops, the pad is the player's own again. Pure: sword_push_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>

#include "input/PadMap.h"
#include "input/StickFrame.h"

namespace rv::swordpush::pad {

inline constexpr uint32_t kMaxAgeMs = 60;
inline constexpr uint16_t kQuickBoost = padmap::kX;  // the game's default layout

inline stickframe::TimedFloat g_way;       // where the stick points: degrees right of where it is turned from; NaN: the player's own
inline std::atomic<uint32_t> g_changes{0};  // for XInput's packet number
inline std::atomic<uint32_t> g_served{0};   // how many of the game's reads got it

// `way`: the world yaw to go (degrees, 0 = +Z, toward +X); `mech`: the camera's (the left stick is read from it); `turned`: what
// stickframe turns the left stick by after us.
inline float StickFor(float way, float mech, float turned) { return std::remainder(way - mech - turned, 360.0f); }

inline void Publish(bool on, float deg, uint32_t nowMs) {
    if (g_way.Set(on && std::isfinite(deg) ? deg : std::nanf(""), nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}
inline void Buttons(padmap::XPad* vr, uint32_t nowMs) {
    float deg = 0;
    if (g_way.Get(nowMs, &deg, kMaxAgeMs)) vr->buttons = static_cast<uint16_t>(vr->buttons | kQuickBoost);
}
inline void Apply(padmap::XPad* vr, uint32_t nowMs) {
    float deg = 0;
    if (!g_way.Get(nowMs, &deg, kMaxAgeMs)) return;
    vr->lx = padmap::ToShort(std::sin(deg * 0.017453292f));
    vr->ly = padmap::ToShort(std::cos(deg * 0.017453292f));
    Buttons(vr, nowMs);
    g_served.fetch_add(1, std::memory_order_relaxed);
}
inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }
inline uint32_t Served() { return g_served.load(std::memory_order_relaxed); }

}  // namespace rv::swordpush::pad
