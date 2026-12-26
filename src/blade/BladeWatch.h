#pragma once
// What there is to hear and feel of a blade (docs/BLADE.md "Sound and feel"): the newest Blade in, once a turn of the
// player's thread; out, each event once, and what the hum is to be. Pure: carry_sound_selftest.
//
//   on going up, going down   Ignite, Out
//   `swings`, `hits`          Swing (or Stab, `stab`), Hit: each count once; several since the last turn are one sound
//   `refused`                 Refused (counted by who hears blade/Blade.h's Parts::event say NoPower); also when `why`
//                             turns to NoEnergy with the blade already off
//   a slow blade held in something (hits, one after another, no swing)   the burn, not a hit each time
//   `burns` (`rules contact`)  the burn, for as long as it is so. `blow`: how hard the newest hit was when no swing made it: the
//                             AC's own speed did, with the arm held still
//   a value older than 0.25 s, or the AC not in play   nothing: the hum is gone in 30 ms, and what is counted
//                             meanwhile is not played afterwards. Nor is anything from before the first look.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeSynth.h"
#include "blade/BladeTypes.h"
#include "blade/BladeVoice.h"

namespace rv::blade {

inline constexpr uint64_t kStaleMs = 250;   // the contract's
inline constexpr uint64_t kForgetMs = 1000;  // away this long: what happened meanwhile is not told
inline constexpr float kFastTip = 110.0f;   // m/s against the AC's body: as good as a full swing
inline constexpr float kLowEnergy = 0.15f;

struct Heard {
    struct One {
        synth::Cue cue = synth::Cue::Count;
        float gain = 1, rate = 1;
    };
    static constexpr int kMost = 4;
    One one[kMost];
    int count = 0;
    HumTarget hum;
    void Say(synth::Cue c, float gain = 1, float rate = 1) {
        if (count < kMost) one[count++] = {c, gain, rate};
    }
    bool Has(synth::Cue c) const {
        for (int i = 0; i < count; ++i) {
            if (one[i].cue == c) return true;
        }
        return false;
    }
};

class BladeWatch {
public:
    // `b`: the newest value, null when there is none. `refused`: counts each switching on that had no energy.
    Heard Step(const Blade* b, uint32_t refused, uint64_t now, bool playing, float blow = 0) {
        Heard h;
        const bool fresh = b && playing && (now <= b->tickMs || now - b->tickMs <= kStaleMs);
        if (!playing) known_ = false;  // a menu: what is counted there is nobody's
        if (!fresh) return h;
        if (!known_ || now - seenAt_ > kForgetMs) {
            last_ = *b;
            refused_ = refused;
            hitAt_ = burnUntil_ = 0;
            known_ = true;
        }
        seenAt_ = now;
        const float swing = Share(b->swing), go = std::max(swing, 0.8f * Share(b->tipSpeed / kFastTip));
        const bool on = b->on && b->there;

        if (on && !(last_.on && last_.there)) h.Say(synth::Cue::Ignite);
        if (!on && last_.on && last_.there && b->why != Off::NotInPlay) {
            h.Say(synth::Cue::Out, 1.0f, b->why == Off::NoEnergy ? 0.88f : 1.0f);  // starved, it dies lower
        }
        const bool starved = b->why == Off::NoEnergy && last_.why != Off::NoEnergy && !on && !last_.on;
        if ((refused != refused_ || starved) && (!clickAt_ || now - clickAt_ >= 150)) {
            h.Say(synth::Cue::Refused);
            clickAt_ = now;
        }
        refused_ = refused;
        if (on && b->swings != last_.swings) h.Say(b->stab ? synth::Cue::Stab : synth::Cue::Swing, 0.45f + 0.55f * go, 0.94f + 0.14f * go);
        if (b->hits != last_.hits) {
            const float hard = std::max(go, Share(blow));
            const bool held = hard < 0.25f && hitAt_ && now - hitAt_ < 400;
            burnUntil_ = now + 220;
            // Harder is louder and deeper.
            if (!held && (!cutAt_ || now - cutAt_ >= 90)) {
                h.Say(synth::Cue::Hit, 0.60f + 0.40f * hard, 1.08f - 0.16f * hard);
                cutAt_ = now;
            }
            hitAt_ = now;
        }
        if (on && b->burns) burnUntil_ = std::max(burnUntil_, now + 60);
        last_ = *b;

        h.hum.alive = true;
        h.hum.lit = b->there ? Share(b->lit) : 0.0f;
        h.hum.swing = h.hum.lit > 0 ? go : 0.0f;
        h.hum.burn = now < burnUntil_ ? 1.0f : 0.0f;
        h.hum.dying = b->energyShare >= 0 ? Share((kLowEnergy - b->energyShare) / kLowEnergy) : 0.0f;
        return h;
    }

private:
    static float Share(float v) { return v > 0 ? std::min(v, 1.0f) : 0.0f; }  // NaN: 0
    Blade last_;
    bool known_ = false;
    uint64_t seenAt_ = 0, hitAt_ = 0, cutAt_ = 0, burnUntil_ = 0, clickAt_ = 0;
    uint32_t refused_ = 0;
};

// How fast the beam comes nearer the head: from its distance at each new pose, smoothed. m/s, over 0 nearer.
class Approach {
public:
    void Reset() { have_ = false; }
    float Step(float metres, int64_t timeNs, float dt) {
        if (!have_ || timeNs < timeNs_ || timeNs - timeNs_ > 200000000) {
            have_ = true;
            speed_ = raw_ = 0;
        } else if (timeNs > timeNs_) {
            raw_ = std::clamp((metres_ - metres) / (static_cast<float>(timeNs - timeNs_) * 1e-9f), -30.0f, 30.0f);
        }
        metres_ = metres;
        timeNs_ = timeNs;
        speed_ += (raw_ - speed_) * (1.0f - std::exp(-std::clamp(dt, 0.0f, 0.1f) / 0.025f));
        return speed_;
    }

private:
    bool have_ = false;
    float metres_ = 0, raw_ = 0, speed_ = 0;
    int64_t timeNs_ = 0;
};

}  // namespace rv::blade
