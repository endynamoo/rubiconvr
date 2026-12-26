#pragma once
// The whole right stick for the snap turns (comfort/Turning.h, docs/COMFORT.md): its up and down too, which the pad for the game no longer has in
// play (input/StickDpad.h). Whether a push is a turn or the repair kit can only be told from both.
//
// One writer (xr/XrInput.cpp, each headset frame), one reader (the AC eyes' anchor thread): one atomic word. Older than kMaxAgeMs it is none.
//
// Pure (no Windows code): turning_selftest.
#include <atomic>
#include <cstdint>

#include "input/PadMap.h"

namespace rv::comfort::turnstick {

inline constexpr uint32_t kMaxAgeMs = 250;  // as the pad itself (body/AcEyes.cpp)

struct Stick {
    float x = 0, y = 0;  // right, up; -1..1
    bool click = false;  // pressed in
    bool live = false;
};

inline std::atomic<uint64_t> g_word{0};  // the time (ms, 32 bits), x (16), y (15 and the click in the last bit)

inline void Publish(const padmap::XPad& pad, uint32_t nowMs) {
    const uint32_t y = (static_cast<uint16_t>(pad.ry) & 0xFFFEu) | ((pad.buttons & padmap::kRightThumb) ? 1u : 0u);
    g_word.store((static_cast<uint64_t>(nowMs) << 32) | (static_cast<uint32_t>(static_cast<uint16_t>(pad.rx)) << 16) | y, std::memory_order_release);
}

inline Stick Now(uint32_t nowMs) {
    const uint64_t w = g_word.load(std::memory_order_acquire);
    Stick s;
    if (!w || nowMs - static_cast<uint32_t>(w >> 32) > kMaxAgeMs) return s;  // unsigned: right across the wrap
    s.x = static_cast<float>(static_cast<int16_t>(static_cast<uint16_t>(w >> 16))) / 32767.0f;
    s.y = static_cast<float>(static_cast<int16_t>(static_cast<uint16_t>(w & 0xFFFEu))) / 32767.0f;
    s.click = (w & 1u) != 0;
    s.live = true;
    return s;
}

}  // namespace rv::comfort::turnstick
