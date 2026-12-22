#pragma once

// The body lock's auto-turn (body/BodyLock.h, docs/BODY-LOCK.md), handed to the input hooks: one value
// for the right stick's X, -1..1, that the hooks add to what the game reads (input/InputHooks.cpp: Steam
// Input's GetAnalogActionData for 'right_analog_controls', and XInputGetState's sThumbRX). So the game turns
// the AC itself; nothing is written into its memory.
//
// One writer (the AC eyes' anchor thread), many readers (the game's input calls, any thread): one atomic
// word, the value's bits and the time it was set. A value older than kMaxAgeMs reads as 0: when the writer
// stops for any reason, the stick lets go on its own.
//
// Pure (no Windows code): body_lock_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace rv::turninject {

inline constexpr uint32_t kMaxAgeMs = 150;   // the writer ticks at least every 50 ms
inline constexpr float kPlayerWins = 0.1f;   // a stick already past this is the player's: nothing is added

inline std::atomic<uint64_t> g_value{0};     // high half: the tick (ms, low 32 bits); low half: the float's bits
inline std::atomic<uint32_t> g_changes{0};   // how many times the value changed (XInput's packet number)
inline std::atomic<uint32_t> g_served{0};    // how many of the game's reads got a changed stick

inline void Publish(float x, uint32_t nowMs) {
    if (!std::isfinite(x)) x = 0.0f;
    x = x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x);
    uint32_t bits = 0;
    std::memcpy(&bits, &x, 4);
    const uint64_t next = (static_cast<uint64_t>(nowMs) << 32) | bits;
    const uint64_t before = g_value.exchange(next, std::memory_order_acq_rel);
    if (static_cast<uint32_t>(before) != bits) g_changes.fetch_add(1, std::memory_order_relaxed);
}

// The value to add now: 0 when none was set or the newest is over kMaxAgeMs old.
inline float Current(uint32_t nowMs) {
    const uint64_t v = g_value.load(std::memory_order_acquire);
    const uint32_t bits = static_cast<uint32_t>(v);
    if (!bits) return 0.0f;
    if (nowMs - static_cast<uint32_t>(v >> 32) > kMaxAgeMs) return 0.0f;  // unsigned: right across the wrap
    float x = 0.0f;
    std::memcpy(&x, &bits, 4);
    return std::isfinite(x) ? x : 0.0f;
}

// The stick's X the game reads: the player's own when it is off centre (the player wins), else the
// auto-turn's, clamped.
inline float Add(float x, float inject) {
    if (inject == 0.0f || !std::isfinite(x) || std::fabs(x) > kPlayerWins) return x;
    const float sum = x + inject;
    return sum < -1.0f ? -1.0f : (sum > 1.0f ? 1.0f : sum);
}

// The same for XInput's sThumbRX.
inline int16_t AddShort(int16_t rx, float inject) {
    const float x = Add(rx / 32767.0f, inject) * 32767.0f;
    return static_cast<int16_t>(x >= 0 ? x + 0.5f : x - 0.5f);
}

inline void NoteServed() { g_served.fetch_add(1, std::memory_order_relaxed); }
inline uint32_t Served() { return g_served.load(std::memory_order_relaxed); }
inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }

}  // namespace rv::turninject
