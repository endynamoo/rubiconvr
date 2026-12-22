#pragma once
// Manual reloads: the stand-ins of `sim` (docs/RELOAD.md), so the hands can be felt before the game's magazines and
// wells are written: a made-up magazine that empties while the trigger is held, and the walk kept while the left thumb is
// off its stick (`keep_walk`). Pure: reload_flow_selftest.
//
// The made-up rounds are for the hands alone. In run65 they went to the picture and the sound under a weapon id of our own
// (0xF0000002, 4026531842 in the log), and a sword got a magazine of 30: Practice gives them the game's own weapon and
// feed, and everybody else hears of the real ammunition (reload/Reload.cpp).

#include <algorithm>
#include <cmath>

#include "reload/ReloadConfig.h"
#include "reload/ReloadTypes.h"

namespace rv::reload::hands {

class SimWeapon {
public:
    void Reset(const Config& c, uint32_t weapon, Feed feed = Feed::Magazine) {
        a_ = {};
        a_.ok = true;
        a_.feed = feed;
        a_.weapon = weapon;
        a_.inMagazine = a_.magazineSize = feed == Feed::Single ? 1 : c.simRounds;
        a_.reserve = c.simReserve;
        part_ = 1;
    }
    // What the hands play with now: made-up rounds in the game's own weapon. One that takes no magazine gets none. Not
    // read for a moment: as it was.
    Ammo Practice(const Ammo& real, const Config& c) {
        if (real.ok && !ByHand(real.feed)) return real;
        if (real.ok && (real.weapon != a_.weapon || real.feed != a_.feed)) Reset(c, real.weapon, real.feed);
        return a_;
    }
    void Step(bool trigger, float dt, const Config& c) {
        if (!trigger || a_.inMagazine <= 0) {
            part_ = 1;  // the first round leaves with the pull
            return;
        }
        part_ += dt * c.simRate;
        const int shots = std::min(static_cast<int>(part_), a_.inMagazine);
        part_ -= static_cast<float>(static_cast<int>(part_));
        a_.inMagazine -= shots;
    }
    // A new magazine is in, `bonus` rounds over its size: all of them out of the reserve.
    void Seated(int bonus = 0) {
        const int all = a_.inMagazine + a_.reserve;
        a_.inMagazine = std::min(all, a_.magazineSize + std::max(bonus, 0));
        a_.reserve = all - a_.inMagazine;
        part_ = 1;
    }
    // Thrown out with rounds in it: they are the reserve's again.
    void Eject() {
        a_.reserve += a_.inMagazine;
        a_.inMagazine = 0;
        part_ = 1;
    }
    const Ammo& Now() const { return a_; }

private:
    Ammo a_;
    float part_ = 1;
};

// The left stick as it was just before the thumb left it, while the left hand has the magazine.
class KeptWalk {
public:
    static constexpr float kPush = 0.25f;    // pushed this far is walking
    static constexpr float kRecent = 0.6f;   // s from the stick to the magazine, at most
    static constexpr float kMost = 4.0f;     // s kept, at most
    // `carrying`: the left hand has a magazine now. True: the game gets `x`, `y` for its left stick.
    bool Step(bool on, bool carrying, float sx, float sy, float dt, float* x, float* y) {
        const bool pushed = sx * sx + sy * sy > kPush * kPush;
        if (pushed) {
            x_ = sx;
            y_ = sy;
            since_ = 0;
        } else {
            since_ += dt;
        }
        if (!carrying) time_ = 0;
        if (carrying && !was_) keeps_ = on && since_ <= kRecent;
        was_ = carrying;
        time_ += dt;
        if (!carrying || !on || pushed || time_ > kMost) keeps_ = false;
        if (!keeps_) return false;
        *x = x_;
        *y = y_;
        return true;
    }

private:
    bool was_ = false, keeps_ = false;
    float x_ = 0, y_ = 0, since_ = 1e6f, time_ = 0;
};

}  // namespace rv::reload::hands
