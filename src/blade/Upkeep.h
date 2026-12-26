#pragma once
// What being out costs the sword by `rules contact` (docs/GAME-SWORD.md "The numbers"): a share of the AC's own energy each second,
// more while the blade burns in an enemy. The owner, 2026-12-26: "Perhaps this calls for a DOT effect and `up time` drain."
//
// How it is taken, once a game frame and never more than is left, is BladeEnergy.h's. What follows from the game's own rules: a frame
// with a cost gets no recharge, and the 0.71 s before it recharges begin again [live, run66]. So the energy only falls while the sword
// is out; from full it is empty after 12.5 s, or sooner with every boost. Put away, it is full again 0.71 s + 1.5 s later at the most
// (2140 units a second of 3140). Run dry, the game waits 1.54 s, and the AC cannot boost so long: that is the price of forgetting it.
//
// Pure: blade_contact_selftest.

#include <cstddef>
#include <cstdio>

#include "blade/BladeTypes.h"

namespace rv::blade::sword {

struct UpkeepIn {
    float dt = 0;        // s since the last step
    float world = 1;     // how fast the world runs (KillSlow.h): its recharge comes slower, and so does this
    bool on = false;     // the sword is out, or is to come out now
    bool out = false;    // ... it was out before this step
    bool burns = false;  // in an enemy
};

// `part(dt, on, &share)`: BladeEnergy.h TakeEnergy. `cost(share a second, share once)`: what that takes from here on. True: the energy
// carries it, or is not read. False, with `why`: it goes in, or does not come out.
template <class Part, class Cost>
bool Upkeep(const UpkeepIn& in, const Tuning& t, float enough, Part&& part, Cost&& cost, float* share, char* why, size_t room) {
    float dt = in.dt * (in.world > 0 && in.world < 1 ? in.world : 1.0f);
    if (in.on && !in.out) {
        // A sword that comes out for the last drops is gone before it cuts, and leaves an empty generator.
        part(dt, false, share);
        if (*share >= 0 && *share < enough) {
            std::snprintf(why, room, "%.0f %% of the energy is left, and it takes %.0f to draw it", static_cast<double>(*share * 100), static_cast<double>(enough * 100));
            return false;
        }
        dt = 0;
    }
    cost(t.drainShare + (in.burns ? t.burnDrain : 0.0f), t.igniteShare);
    if (part(dt, in.on, share)) return true;
    std::snprintf(why, room, "no energy is left");
    return false;
}

}  // namespace rv::blade::sword
