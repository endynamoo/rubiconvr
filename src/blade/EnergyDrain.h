#pragma once

// What the blade costs (docs/BLADE.md "The energy"): one step per call, from the player's energy module
// (bridge/EnergyObjects.h) and the time gone by. It owes its share by the clock and pays it as a cost of the game's own
// frame, so the gauge falls evenly at any frame rate:
//   - one payment at a time: the next one waits until the game has taken the last, so a menu or a pause, where the game
//     takes nothing, costs one frame's worth and no more;
//   - never more than is left: the last payment lands on zero, and the game's own empty state begins;
//   - the energy is never raised, and what the game gives back or spends meanwhile stays.
// Pure: blade_energy_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "blade/BladeTypes.h"
#include "bridge/EnergyObjects.h"

namespace rv::blade {

struct EnergyCost {
    float drainShare = Tuning{}.drainShare;    // of the whole a second
    float igniteShare = Tuning{}.igniteShare;  // once, as it is lit
};

enum class EnergySays : uint8_t {
    Off,        // the blade is out
    NotRead,    // no player, a check failed, or not in play: nothing taken
    NoWrite,    // read, but the bridge's energy write is off: nothing taken
    Drains,
    Stands,     // the game takes no costs just now (a pause, a menu): nothing more is owed
    Refused,    // the write did not go through
    Endless,    // the game itself takes nothing (its infinite energy)
    Empty,      // at zero, or an empty generator before its recharge
    Locked,     // the game has locked the energy
    TooLittle,  // not enough to light it
};

inline const char* EnergyText(EnergySays s) {
    switch (s) {
        case EnergySays::Off: return "the blade is out";
        case EnergySays::NotRead: return "not read, the blade burns for free";
        case EnergySays::NoWrite: return "read only, the blade burns for free";
        case EnergySays::Drains: return "the blade burns it";
        case EnergySays::Stands: return "the game stands still, nothing taken";
        case EnergySays::Refused: return "the cost could not be written";
        case EnergySays::Endless: return "the game's energy is endless, nothing taken";
        case EnergySays::Empty: return "empty";
        case EnergySays::Locked: return "locked by the game";
        case EnergySays::TooLittle: return "too little left to light it";
    }
    return "?";
}

class EnergyDrain {
public:
    static constexpr float kLongestStep = 0.25f;  // s: a longer gap counts as this
    static constexpr float kMostOwed = 0.25f;     // s of the drain: what a hitch may leave to pay
    static constexpr float kStands = 0.25f;       // s: a payment not taken for this long, the game stands still

    // One step. `dt`: seconds since the last. True: the energy carries the blade (or could not be read: *share is -1, and
    // whether it may be on is the hand's to say). False: no energy, it goes out or does not light.
    bool Step(const bridge::EnergyModule& e, float dt, bool on, bool mayWrite, const EnergyCost& cost, float* share) {
        *share = -1;
        why_ = "";
        dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, kLongestStep) : 0.0f;
        bridge::EnergyState s;
        if (!e.Read(&s, &why_)) {
            Forget();
            if (!on) Unlit();
            return Say(on ? EnergySays::NotRead : EnergySays::Off, true);
        }
        if (e.Address() != module_) {  // another AC, or the next mission's
            Forget();
            module_ = e.Address();
        }
        *share = s.Share();
        // The game took the last payment when the frame's sum fell below it, or the energy itself moved.
        if (waiting_) {
            if (s.Cost() < paidCost_ || s.Now() != paidNow_) waiting_ = false;
            else waited_ += dt;
        }
        if (!on) {
            Unlit();
            return Say(EnergySays::Off, true);
        }
        if (s.Locked()) return Out(EnergySays::Locked);
        if (s.Empty() || s.Now() <= 0) return Out(EnergySays::Empty);
        const float whole = s.Max(), drain = Sane(cost.drainShare) * whole, ignite = Sane(cost.igniteShare) * whole;
        const bool free = s.Endless() || !s.costs || !mayWrite;
        if (!lit_) {
            if (!free) {
                if (s.Left() < ignite) return Out(EnergySays::TooLittle);
                ignition_ = ignite;
            }
            lit_ = true;
            ++lights;
        } else if (!free) {
            owed_ = std::min(owed_ + drain * dt, drain * kMostOwed);
        }
        if (free) {
            owed_ = ignition_ = 0;
            return Say(mayWrite ? EnergySays::Endless : EnergySays::NoWrite, true);
        }
        if (waiting_) {
            if (waited_ < kStands) return Say(EnergySays::Drains, true);
            owed_ = 0;
            return Say(EnergySays::Stands, true);
        }
        const float want = owed_ + ignition_;
        // Nothing left to take: the game's own costs took the rest this very frame, and its next one is the empty state.
        if (!(want > 0) || !(s.Left() > 0)) return Say(EnergySays::Drains, true);
        bridge::EnergyState after;
        const float got = e.Take(want, &after, &why_);
        if (!(got > 0)) {
            ++refused;
            return Say(EnergySays::Refused, true);
        }
        owed_ = ignition_ = 0;
        waiting_ = true;
        waited_ = 0;
        paidCost_ = after.Cost();
        paidNow_ = after.Now();
        taken += got;
        ++payments;
        *share = after.Share();
        return Say(EnergySays::Drains, true);
    }

    // Out of play (a menu, the garage, a scene) or no module, `why`: nothing is owed from before.
    void Leave(bool on, const char* why) {
        Forget();
        if (!on) Unlit();
        why_ = why;
        Say(on ? EnergySays::NotRead : EnergySays::Off, true);
    }

    EnergySays Says() const { return says_; }
    const char* Why() const { return why_; }

    double taken = 0;       // all it took, in the game's units
    uint32_t payments = 0;
    uint32_t lights = 0;
    uint32_t refused = 0;

private:
    static float Sane(float share) { return std::isfinite(share) ? std::clamp(share, 0.0f, 10.0f) : 0.0f; }
    void Forget() {
        owed_ = 0;
        waiting_ = false;
        module_ = 0;
    }
    void Unlit() {
        lit_ = false;
        owed_ = ignition_ = 0;
    }
    bool Out(EnergySays s) {
        Unlit();
        return Say(s, false);
    }
    bool Say(EnergySays s, bool carried) {
        says_ = s;
        return carried;
    }

    uint64_t module_ = 0;
    bool lit_ = false;
    float owed_ = 0, ignition_ = 0;
    bool waiting_ = false;  // for the game to take the last payment
    float waited_ = 0, paidCost_ = 0, paidNow_ = 0;
    EnergySays says_ = EnergySays::Off;
    const char* why_ = "";
};

}  // namespace rv::blade
