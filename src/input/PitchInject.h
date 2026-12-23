#pragma once

// The boost steering's right stick, up and down (body/BoostSteer.h, docs/BOOST-STEER.md), handed to the input hooks
// (input/InputHooks.cpp) beside the auto-turn's left and right (input/TurnInject.h), in the same way: one value for the
// right stick's Y, -1..1, that the hooks add to what the game reads. The game turns its own camera; nothing is written into it.
//
// One writer (the AC eyes' anchor thread), many readers (the game's input calls, any thread): one atomic word, the value
// and the time it was set. Over kMaxAgeMs old it is none: when the writer stops for any reason, the stick lets go.
//
// Pure (no Windows code): boost_steer_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>

#include "input/StickFrame.h"

namespace rv::pitchinject {

inline constexpr uint32_t kMaxAgeMs = 150;  // the writer ticks at least every 50 ms
inline constexpr float kPlayerWins = 0.1f;  // a stick pushed this far up or down is the player's ...
inline constexpr float kSideways = 2.0f;    // ... unless it is pushed this much more to the side: that is a turn

inline stickframe::TimedFloat g_value;
inline std::atomic<uint32_t> g_changes{0};  // for XInput's packet number
inline std::atomic<uint32_t> g_served{0};   // how many of the game's reads got it

// Whether the player's own right stick (as it is held, before anything is added) tilts the camera.
inline bool PlayerTilts(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return true;
    return std::fabs(y) > kPlayerWins && std::fabs(x) <= kSideways * std::fabs(y);
}

inline void Publish(float y, uint32_t nowMs) {
    if (!std::isfinite(y)) y = 0;
    y = y < -1.0f ? -1.0f : (y > 1.0f ? 1.0f : y);
    if (g_value.Set(y, nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}
inline float Current(uint32_t nowMs) {
    float y = 0;
    return g_value.Get(nowMs, &y, kMaxAgeMs) ? y : 0.0f;
}

// The stick's Y the game reads; `x`, `y`: the player's own.
inline float Add(float x, float y, float inject) {
    if (inject == 0.0f || PlayerTilts(x, y)) return y;
    const float sum = y + inject;
    return sum < -1.0f ? -1.0f : (sum > 1.0f ? 1.0f : sum);
}

inline void NoteServed() { g_served.fetch_add(1, std::memory_order_relaxed); }
inline uint32_t Served() { return g_served.load(std::memory_order_relaxed); }
inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }

}  // namespace rv::pitchinject
