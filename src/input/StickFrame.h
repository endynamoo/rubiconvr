#pragma once

// The sticks as the game reads them, turned into the player's frame (docs/LOCK-ON.md 3.3 and 3.4), handed to
// the input hooks (input/InputHooks.cpp) like the auto-turn (input/TurnInject.h):
// - the left stick is turned by (view yaw - the mech's front), so pushing forward walks where the player looks;
// - under the game's lock-on the VR right stick is withheld (it turns the view, body/BodyLock.h), but for a
//   flick, which is passed on.
//
// One writer (the AC eyes' anchor thread), many readers (the game's input calls, any thread): one atomic word
// each, the value's bits and the time it was set. Over kMaxAgeMs old they read as nothing: when the writer stops
// the sticks are the player's own again.
//
// Pure (no Windows code): lock_on_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "input/PadMap.h"

namespace rv::stickframe {

inline constexpr uint32_t kMaxAgeMs = 150;  // the writer ticks at least every 50 ms

// A value and the time it was set, in one atomic word. NaN is "none".
class TimedFloat {
public:
    // True when the value changed.
    bool Set(float v, uint32_t nowMs) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        const uint64_t before = word_.exchange((static_cast<uint64_t>(nowMs) << 32) | bits, std::memory_order_acq_rel);
        return static_cast<uint32_t>(before) != bits;
    }
    // False when it was never set, is none, or is older than `maxAgeMs`.
    bool Get(uint32_t nowMs, float* out, uint32_t maxAgeMs = kMaxAgeMs) const {
        const uint64_t w = word_.load(std::memory_order_acquire);
        if (nowMs - static_cast<uint32_t>(w >> 32) > maxAgeMs) return false;  // unsigned: right across the wrap
        const uint32_t bits = static_cast<uint32_t>(w);
        float v = 0;
        std::memcpy(&v, &bits, 4);
        if (!std::isfinite(v)) return false;
        *out = v;
        return true;
    }

private:
    std::atomic<uint64_t> word_{0x7FC00000u};  // NaN at time 0
};

inline TimedFloat g_move;                    // degrees the left stick is turned by; 0: none
inline TimedFloat g_hold;                    // the right stick X the game gets under lock; NaN: not withheld
inline std::atomic<uint32_t> g_changes{0};   // for XInput's packet number
inline std::atomic<uint32_t> g_turned{0};    // how many of the game's reads got a turned left stick

inline void PublishMove(float deg, uint32_t nowMs) {
    if (g_move.Set(std::isfinite(deg) ? deg : 0.0f, nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}
inline float MoveDeg(uint32_t nowMs) {
    float d = 0;
    return g_move.Get(nowMs, &d) ? d : 0.0f;
}

// `held`: the VR right stick does not reach the game, which reads `pass` for X (a flick) and 0 for Y.
inline void PublishHold(bool held, float pass, uint32_t nowMs) {
    const float v = held ? padmap::Clamp(std::isfinite(pass) ? pass : 0.0f, -1.0f, 1.0f) : std::nanf("");
    if (g_hold.Set(v, nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}

// A stick (x right, y forward) given in the player's frame, in one `deg` further back: what is pushed along the
// view comes out along the view for a game that adds it to its own heading. The length is kept.
inline void Turn(float* x, float* y, float deg) {
    if (deg == 0.0f || !std::isfinite(deg) || (*x == 0.0f && *y == 0.0f) || !std::isfinite(*x) || !std::isfinite(*y)) return;
    const float r = deg * 0.017453292f, c = std::cos(r), s = std::sin(r);
    float nx = *x * c + *y * s, ny = -*x * s + *y * c;
    // A real pad's corner can be over 1 long: scaled down as a whole, so the direction stays.
    const float over = std::fmax(std::fabs(nx), std::fabs(ny));
    if (over > 1.0f) {
        nx /= over;
        ny /= over;
    }
    *x = nx;
    *y = ny;
}

// The game's read of the left stick. True when it was turned.
inline bool TurnLeft(float* x, float* y, uint32_t nowMs) {
    const float deg = MoveDeg(nowMs);
    if (deg == 0.0f || (*x == 0.0f && *y == 0.0f)) return false;
    Turn(x, y, deg);
    g_turned.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// The VR pad before it meets the game's answer: its right stick withheld under lock. A real pad's is not.
inline void HoldRight(padmap::XPad* vr, uint32_t nowMs) {
    float pass = 0;
    if (!g_hold.Get(nowMs, &pass)) return;
    vr->rx = padmap::ToShort(pass);
    vr->ry = 0;
}

// --- Comfort (comfort/Turning.h): without motion controls a gamepad may reach the game by itself too, past the VR pad: it gets the same X. ---
inline TimedFloat g_real;  // NaN: its own
inline void PublishReal(bool held, float pass, uint32_t nowMs) {
    if (g_real.Set(held && std::isfinite(pass) ? pass : std::nanf(""), nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}
inline bool RealX(uint32_t nowMs, float* x) { return g_real.Get(nowMs, x); }  // false: its own, both ways of it

inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }
inline uint32_t Turned() { return g_turned.load(std::memory_order_relaxed); }

}  // namespace rv::stickframe
