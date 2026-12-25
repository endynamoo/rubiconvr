#pragma once
// What carries the AC just now, for the hands (docs/BLADE.md "Sound and feel"): the pull of a swing (push/SwordPush.cpp) and the
// assault boost (body/BoostSteerLive.cpp) say so once a game frame, the sounds' thread asks. What was not said again within
// kStaleMs is over, so nobody has to take anything back. Pure but for the atomics: carry_sound_selftest.
// The same way: how hard the lit blade grinds in something, an enemy, the ground or a wall (sparks/Sparks.cpp).
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace rv::blade::ride {

inline constexpr uint32_t kStaleMs = 100;

struct Now {
    float pull = -1;     // 0..1 of the way to the enemy; under 0: no pull
    bool boost = false;  // the assault boost
    float grind = 0;     // 0..1 how hard the blade grinds in something; 0: it does not
};

namespace detail {
inline std::atomic<uint64_t> g_pull{0}, g_boost{0}, g_grind{0};  // the tick's low half above, 1 + the share in thousandths below; 0: never
inline uint64_t Pack(uint32_t tick, uint32_t v) { return static_cast<uint64_t>(tick) << 32 | v; }
inline bool Fresh(uint64_t w, uint32_t tick) { return static_cast<uint32_t>(w) != 0 && static_cast<int32_t>(tick - static_cast<uint32_t>(w >> 32)) <= static_cast<int32_t>(kStaleMs); }
}  // namespace detail

inline void Pull(float share, uint32_t tick) {
    const float s = share > 0 ? std::min(share, 1.0f) : 0.0f;  // NaN: 0
    detail::g_pull.store(detail::Pack(tick, 1 + static_cast<uint32_t>(s * 1000.0f)), std::memory_order_release);
}
inline void Grind(float share, uint32_t tick) {
    const float s = share > 0 ? std::min(share, 1.0f) : 0.0f;  // NaN: 0
    detail::g_grind.store(detail::Pack(tick, 1 + static_cast<uint32_t>(s * 1000.0f)), std::memory_order_release);
}
inline void Boost(bool on, uint32_t tick) { detail::g_boost.store(on ? detail::Pack(tick, 1) : 0, std::memory_order_release); }
inline Now Latest(uint32_t tick) {
    Now n;
    const uint64_t pull = detail::g_pull.load(std::memory_order_acquire), boost = detail::g_boost.load(std::memory_order_acquire), grind = detail::g_grind.load(std::memory_order_acquire);
    if (detail::Fresh(pull, tick)) n.pull = static_cast<float>(static_cast<uint32_t>(pull) - 1) / 1000.0f;
    n.boost = detail::Fresh(boost, tick);
    if (detail::Fresh(grind, tick)) n.grind = static_cast<float>(static_cast<uint32_t>(grind) - 1) / 1000.0f;
    return n;
}

}  // namespace rv::blade::ride
