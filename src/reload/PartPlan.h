#pragma once
// A weapon's plan, built from one watched reload of the game's own (docs/RELOAD-PARTS.md "The plan"). The owner, 2026-12-22:
// "make a system that automatically builds it based off that concept". No table made by hand: which bone is the magazine,
// which parts are pressed, pulled or turned, how far and in which order, all come from how the bones moved.
//
//   PartWatch fills a PartTrack; BuildPlan makes the WeaponPlan of it; PartPlanStore keeps it on the player's own PC.
//
// Pure (no Windows or game code): part_plan_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "reload/PartTypes.h"

namespace rv::reload {

// ---- One watched reload (PartWatch fills it) --------------------------------------------------------------------------

inline constexpr int kMostTrackBones = 64;  // the masks below; the weapon models seen so far have 4 to 18

struct TrackSample {
    // Seconds since the reload began over PartTrack::seconds: 0 as it begins, 1 where the game's count would end by itself.
    // Under 0 before it, over 1 after it.
    float at = 0;
    float count = -1;                 // the game's own count at that moment, as a share of its total (-1: none runs, or not read)
    uint32_t weapon = 0;              // the arm's weapon at that moment (Ammo::weapon)
    std::vector<body::Xf> bone;       // every bone, in the weapon bone's frame (the model's own space), scale left in
    uint64_t unread = 0;              // bit b: bone b could not be read in this sample; its Xf says nothing
    uint64_t hidden = 0;              // bit b: known NOT to be drawn now (a scale of about 0, a flag, a palette entry)
};

struct PartTrack {
    std::string model;                // WP_R_4610, "" when it is not known
    Arm arm = Arm::Right;             // the left arm's guns have their upper side at -y (aim/HandRay.h)
    uint32_t weapon = 0;              // Ammo::weapon as the reload began
    float seconds = 0;                // the game's own total for this reload
    std::vector<std::string> names;   // the bones', "" for one that could not be read
    std::vector<int16_t> parents;     // -1: a root. A parent comes before its children, as Havok has them
    std::vector<body::Xf> rest;       // the skeleton's reference pose in the same frame (empty: not read)
    std::vector<TrackSample> sample;  // rising `at`, one a game frame; missing ones are fine
    bool ours = false;                // PartHold wrote bones of this arm during it (Writing(arm)): our own doing, never a plan
};

// What a good track has: from a little before the reload (0.1 s is enough) until the gun has been still again for a tenth of
// the reload, at most to at = 2.5. One that breaks off earlier, or in which the weapon changes, is handed over all the same:
// BuildPlan says why it makes no plan of it. A reload that is held (`hold on`) is a good track too: `at` runs on, `count` stands.

}  // namespace rv::reload
