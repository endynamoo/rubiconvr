#pragma once

// Manual reloads (docs/RELOAD.md), handed to the input hooks (input/InputHooks.cpp) like StickFrame.h's sticks: an
// empty weapon's trigger is withheld from the game, so it does not reload by itself, and the walk may go on while the
// left thumb takes a magazine (`keep_walk`). The grip that has hold of a weapon's part (reload/PartWork.h, a bolt) is not
// the shoulder weapon's either.
//
// One writer (reload/Reload.cpp, once per camera write), many readers (the game's input calls, any thread). Over
// stickframe::kMaxAgeMs old a value is none: when the writer stops, the triggers are the player's own again. Only the VR
// pad is held back; a real pad's triggers are not.
//
// Pure (no Windows code): reload_flow_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>

#include "input/HolsterHold.h"
#include "input/PadMap.h"
#include "input/StickFrame.h"

namespace rv::triggerhold {

inline stickframe::TimedFloat g_hold[2];     // left, right: 1 while withheld; NaN: not
inline stickframe::TimedFloat g_grip[2];     // left, right: 1 while a part has it; NaN: not
inline stickframe::TimedFloat g_walk[2];     // the left stick's x and y while the walk is kept; NaN: not
inline std::atomic<uint32_t> g_changes{0};   // for XInput's packet number
inline std::atomic<uint32_t> g_withheld{0};  // how many of the game's reads had a pulled trigger taken off

inline void Set(stickframe::TimedFloat& to, bool on, float v, uint32_t nowMs) {
    if (to.Set(on ? v : std::nanf(""), nowMs)) g_changes.fetch_add(1, std::memory_order_relaxed);
}
inline void Publish(bool left, bool right, uint32_t nowMs) {
    Set(g_hold[0], left, 1.0f, nowMs);
    Set(g_hold[1], right, 1.0f, nowMs);
}
inline void PublishGrips(bool left, bool right, uint32_t nowMs) {
    Set(g_grip[0], left, 1.0f, nowMs);
    Set(g_grip[1], right, 1.0f, nowMs);
}
inline void PublishWalk(bool keep, float x, float y, uint32_t nowMs) {
    Set(g_walk[0], keep, x, nowMs);
    Set(g_walk[1], keep, y, nowMs);
}

// The VR pad on its way to the game: the buttons, for a call that reads nothing else.
inline void Buttons(padmap::XPad* vr, uint32_t nowMs) {
    float v = 0;
    for (int i = 0; i < 2; ++i)
        if ((vr->buttons & holsterhold::kGripButton[i]) && g_grip[i].Get(nowMs, &v))
            vr->buttons = static_cast<uint16_t>(vr->buttons & ~holsterhold::kGripButton[i]);
}
// ... and all of it.
inline void Apply(padmap::XPad* vr, uint32_t nowMs) {
    float v = 0, w = 0;
    bool took = false;
    Buttons(vr, nowMs);
    if (g_hold[0].Get(nowMs, &v)) {
        took = vr->leftTrigger > 0;
        vr->leftTrigger = 0;
    }
    if (g_hold[1].Get(nowMs, &v)) {
        took = took || vr->rightTrigger > 0;
        vr->rightTrigger = 0;
    }
    if (took) g_withheld.fetch_add(1, std::memory_order_relaxed);
    if (vr->lx == 0 && vr->ly == 0 && g_walk[0].Get(nowMs, &v) && g_walk[1].Get(nowMs, &w)) {
        vr->lx = padmap::ToShort(v);
        vr->ly = padmap::ToShort(w);
    }
}

inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }
inline uint32_t Withheld() { return g_withheld.load(std::memory_order_relaxed); }

}  // namespace rv::triggerhold
