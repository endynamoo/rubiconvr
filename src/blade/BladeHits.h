#pragma once

// The energy blade's hits (docs/BLADE.md "The hits"): a swing of the lit blade through an enemy takes its AP. Behind
// rubiconvr_blade.txt next to the game's exe (blade/HitsConfig.h lists our words), re-read live; no file: nothing but the
// look for it.
//   hits log   says what it would have hit and for how much; writes nothing (the file without a word of ours, too)
//   hits on    takes the AP and leaves the last point
//   hits kill  and kills
//   enemies    read-only: every near enemy's AP once a second and at each change
//
// One thread of ours, woken by each blade the hand gives. Every access goes through the game bridge. Nothing is held
// between two hits, so there is nothing to put back when it goes off.

#include <cstdint>

#include "blade/BladeTypes.h"

namespace rv::blade::hits {

// From the loader's thread after bridge::Start and camwrite::Start.
void Start();

// The hand's (blade/Blade.cpp): the blade in that arm, once per camera write, lit or not. One thread at a time; never
// waits. Returns how many hits both arms have made so far (the ones of the blades given before this one).
uint32_t Give(int arm, const Blade& b);

// The sword's push (push/SwordPush.cpp): a swing has carried the AC to an enemy, and lands there now, unless the blade's own
// sweep has hit that enemy in that swing already. One thread at a time; never waits. False: the hits are off, or too many at
// once. What came of it is in the log ("on arrival").
struct Arrival {
    int arm = 0;
    uint32_t swing = 0;   // Blade::swings
    float level = 0;      // the best Blade::swing it has had
    uint64_t handle = 0;  // the enemy's
    P3 at;                // on its hull, toward the AC
    float way = 0, seconds = 0;  // how far the AC came for it, and how long that took
    uint64_t tickMs = 0;
};
bool Land(const Arrival& a);

// The newest hit, for the sound, the picture and the controller's buzz. `count` goes up by one with each new cut (not with
// a deepening one or a burn): Blade::hits.
struct Seen {
    uint64_t tickMs = 0;
    uint32_t count = 0;
    float share = 0;      // 0..1 of a full hit
    P3 at;                // on the beam, in the world
    bool killed = false;
    bool taken = false;   // AP was taken; false: `hits log`, or it was refused
    P3 in;                // where the beam goes into the enemy, toward its root
};
bool Latest(int arm, Seen* out);

// The last enemies the blade has killed, the newest first: `Latest` keeps one hit an arm, and a swing can go through two enemies at once.
// For wreck/DeathWatch.cpp. Any thread, never waits. How many.
struct Killed {
    uint64_t tickMs = 0;
    uint64_t handle = 0;
    P3 at;                // on the beam, in the world
    float level = 0;      // Blade::swing at the hit
    int arm = 0;
};
inline constexpr int kMostKilled = 4;
int LastKilled(Killed out[kMostKilled]);

// The lit blade is in an enemy's capsule now, whether that takes AP or not: the newest such look, for the sparks (sparks/Sparks.cpp).
struct Touch {
    uint64_t tickMs = 0;
    P3 at, in;            // as in Seen
    float depth = 0;      // 0 grazed .. 1 through the middle
};
bool Touching(int arm, Touch* out);

}  // namespace rv::blade::hits
