#pragma once
// Our picture of a slash for one eye: its numbers for the shader (slash/SlashShaders.h). Pure: sword_slash_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeDrawConfig.h"
#include "blade/BladeMesh.h"
#include "slash/SlashStory.h"

namespace rv::slash {

// What one draw makes, by the instance's number (slash/SlashShaders.h has the same numbers): the sheet, the line, the flash of a
// touch, then threads, sparks, balls and two bolts of lightning in pieces.
inline constexpr int kThreads = 26, kSparks = 110, kBalls = 70, kBolts = 2, kBoltParts = 24;
inline constexpr int kPieces = 3 + kThreads + kSparks + kBalls + kBolts * kBoltParts;
static_assert(kPieces == 257);

struct SlashConstants {  // cbuffer Slash
    float centre[4];  // in the eye's axes; w: half its length
    float line[4];    // w: how thick, 1 the game's
    float normal[4];  // w: its age as the game's slash would have it, seconds
    float away[4];    // w: how bright
    float colour[4];  // linear; w: the share of the sparks
    float down[4];    // the way things fall, in the eye's axes; w: 1 for one that touched something
    float seed[4];    // a whole number; times everything; 1: a stab
};
static_assert(sizeof(SlashConstants) == 112);

inline constexpr float kGameLife = 0.9f;  // seconds: the shader's times are the game's; `last` stretches them

// False: nothing of it can be seen.
inline bool MakeSlash(const Place& s, const Config& c, const blade::Eye& eye, SlashConstants* k) {
    if (!Finite(s.centre) || !Finite(s.axes.line) || !Finite(s.axes.away) || !(s.life > 0) || !(s.age >= 0) || s.age >= s.life || !(s.half > 0) || !(c.light > 0))
        return false;
    const V3 centre = reload::ToView(eye, s.centre), line = reload::DirToView(eye, s.axes.line);
    // Behind the eye with both ends, and further than any spark goes.
    if (centre.z + std::fabs(line.z) * s.half < -6.0f * s.size) return false;
    blade::Put(k->centre, centre, s.half);
    blade::Put(k->line, line, c.width * s.size);
    blade::Put(k->normal, reload::DirToView(eye, s.axes.normal), s.age * kGameLife / s.life);
    blade::Put(k->away, reload::DirToView(eye, s.axes.away), c.light);
    blade::Put(k->colour, blade::LinearOf(c.rgb), std::clamp(c.sparks, 0.0f, 1.0f));
    blade::Put(k->down, reload::DirToView(eye, {0, -1, 0}), s.touched ? 1.0f : 0.0f);
    k->seed[0] = static_cast<float>(s.number % 4096);
    k->seed[1] = s.size;
    k->seed[2] = s.stab ? 1.0f : 0.0f;
    k->seed[3] = 0;
    return true;
}

}  // namespace rv::slash
