#pragma once

// Whether the AC may walk after a step of yours now (docs/ROOM-SCALE.md 3): in play, the game going on, on the ground, in no
// boost or animation that moves it by itself. What cannot be read is a no. Pure: tests/room_scale_selftest.cpp.

#include <cmath>
#include <cstdint>

namespace rv::roomscale {

// What the AC eyes' thread read of the AC's movement (bridge/MoveObjects.h MoveFrame), once a game frame.
struct Ground {
    uint64_t tickMs = 0;
    float airTime = 0;     // s since it stood on something
    uint32_t read = 0;     // 0: could not be read
    uint32_t noFall = 0;   // the game holds it up: an assault boost, flight
    uint32_t set = 0;      // the game sets its speed itself: an animation, a kick, a stagger
};

enum class WalkNo : unsigned char { None, NotInPlay, Still, NotRead, Flying, Air, Animation };
inline const char* WalkNoText(WalkNo n) {
    switch (n) {
        case WalkNo::None: return "it may";
        case WalkNo::NotInPlay: return "not in play (garage, menu, scene, or the AC's eyes not found)";
        case WalkNo::Still: return "the game stands still";
        case WalkNo::NotRead: return "its movement is not read";
        case WalkNo::Flying: return "an assault boost or flight";
        case WalkNo::Air: return "in the air";
        case WalkNo::Animation: return "in an animation";
    }
    return "?";
}

inline constexpr uint64_t kGroundFresh = 250;   // ms
inline constexpr float kAirStart = 0.05f;       // s in the air: no walk begins (push/PushMath.h AirWatch's)
inline constexpr float kAirWalking = 0.12f;     // ...and one under way ends: a small bump does not end it, an edge does

// `gate` false (`roomscale_ground off`): the ground is not asked, for trying only.
inline WalkNo MayWalk(bool inPlay, bool still, bool gate, bool haveGround, const Ground& g, uint64_t nowMs, bool walking) {
    if (!inPlay) return WalkNo::NotInPlay;
    if (still) return WalkNo::Still;
    if (!gate) return WalkNo::None;
    if (!haveGround || !g.read || nowMs > g.tickMs + kGroundFresh || !std::isfinite(g.airTime)) return WalkNo::NotRead;
    if (g.noFall) return WalkNo::Flying;
    if (g.airTime > (walking ? kAirWalking : kAirStart)) return WalkNo::Air;
    if (g.set) return WalkNo::Animation;
    return WalkNo::None;
}

}  // namespace rv::roomscale
