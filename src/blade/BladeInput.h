#pragma once

// The energy blade and the trigger (docs/BLADE.md "The trigger"), handed to the input hooks (input/InputHooks.cpp) like
// StickFrame.h's sticks. The game answers the trigger of a melee weapon with its own slash: a dash at the target and a
// set animation. With the blade on, a short pull is a switch instead, and the game must not see it:
//
//   withheld   the VR trigger of that arm reads 0 for the game. A pull held past `slash_hold` is let through: the
//              game's own slash (held on, whatever the weapon does with a held trigger).
//   asked      AskSlash: any part of ours has the game slash, without the player's trigger: a full trigger for a
//              moment, then none for a moment, so the next one is a new pull for the game.
//
// One writer of the withholding (blade/Blade.cpp, once per camera write); AskSlash from any thread; many readers (the
// game's input calls). Over kHoldMs old it reads as nothing: when the writer stops, the trigger is the
// player's own. Only the VR pad is held back, never a real one. Its own words, apart from input/TriggerHold.h's (a
// reload's dry trigger, feat/reload-hands): each has one writer, and both may hold the same trigger.
//
// Pure (no Windows code): blade_flow_selftest.

#include <atomic>
#include <cmath>
#include <cstdint>

#include "blade/BladeTypes.h"
#include "input/PadMap.h"
#include "input/StickFrame.h"

namespace rv::blade::input {

inline constexpr uint32_t kSlashMs = 120;     // how long an asked slash pulls the trigger (some ten of the game's frames)
inline constexpr uint32_t kSlashGapMs = 80;   // ... and lets it go before the next may be asked
inline constexpr uint32_t kSlashMostMs = 5000;
inline constexpr uint32_t kHoldMs = 400;     // a withholding older than this is over (HolsterHold.h has the same): a long frame is no pull

inline stickframe::TimedFloat g_hold[kArms];        // 1 while withheld; NaN: not
inline std::atomic<uint64_t> g_ask[kArms] = {};     // the newest asked slash: its start and its length, ms; 0: none yet
inline std::atomic<uint32_t> g_given[kArms] = {};   // what the last read of the game got from us (0: the player's own)
inline std::atomic<uint32_t> g_changes{0};          // for XInput's packet number
inline std::atomic<uint32_t> g_withheld{0};         // the game's reads that had a pulled trigger taken off
inline std::atomic<uint32_t> g_asked{0};            // slashes asked for and taken

inline bool IsArm(int arm) { return arm >= 0 && arm < kArms; }

// The blade's own part only.
inline void Publish(int arm, bool withheld, uint32_t nowMs) {
    if (IsArm(arm)) g_hold[arm].Set(withheld ? 1.0f : std::nanf(""), nowMs);
}

// The blade has this arm's trigger now.
inline bool Withheld(int arm, uint32_t nowMs) {
    float v = 0;
    return IsArm(arm) && g_hold[arm].Get(nowMs, &v, kHoldMs);
}

// An asked slash is being given.
inline bool Slashing(int arm, uint32_t nowMs) {
    if (!IsArm(arm)) return false;
    const uint64_t w = g_ask[arm].load(std::memory_order_acquire);
    return w && nowMs - static_cast<uint32_t>(w >> 32) < static_cast<uint32_t>(w);  // unsigned: right across the wrap
}

// The game's own slash with this arm's weapon, as if its trigger were pulled for `ms`. False: refused, nothing happens;
// the blade does not have that trigger (off, a menu, no melee weapon, stowed, the player holds a slash), or the last one
// is not over.
inline bool AskSlash(int arm, uint32_t nowMs, uint32_t ms = kSlashMs) {
    if (!Withheld(arm, nowMs) || !ms || ms > kSlashMostMs) return false;
    uint64_t was = g_ask[arm].load(std::memory_order_acquire);
    if (was && nowMs - static_cast<uint32_t>(was >> 32) < static_cast<uint32_t>(was) + kSlashGapMs) return false;
    const uint64_t next = (static_cast<uint64_t>(nowMs) << 32) | ms;
    if (!g_ask[arm].compare_exchange_strong(was, next, std::memory_order_acq_rel)) return false;  // somebody else just did
    g_asked.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// The VR pad on its way to the game.
inline void Apply(padmap::XPad* vr, uint32_t nowMs) {
    uint8_t* const trigger[kArms] = {&vr->leftTrigger, &vr->rightTrigger};
    for (int arm = 0; arm < kArms; ++arm) {
        uint32_t given = 0;
        if (Withheld(arm, nowMs)) {
            // An asked slash only while the trigger is ours: it ends at once with a menu or a stowed weapon.
            const bool slash = Slashing(arm, nowMs);
            if (*trigger[arm] && !slash) g_withheld.fetch_add(1, std::memory_order_relaxed);
            *trigger[arm] = slash ? 255 : 0;
            given = slash ? 2 : 1;
        }
        if (g_given[arm].exchange(given, std::memory_order_acq_rel) != given) g_changes.fetch_add(1, std::memory_order_relaxed);
    }
}

inline uint32_t Changes() { return g_changes.load(std::memory_order_relaxed); }

}  // namespace rv::blade::input
