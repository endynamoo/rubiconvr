#pragma once
// What the hands feel (docs/BLADE.md "Sound and feel"): one running pattern a hand, and under it a steady hum.
// OpenXR plays one vibration a hand and a new one ends the last, so whoever is stronger has the hand: a pattern over
// the hum, a reload's pattern (played by the reload itself) over both. The player's thread. Pure: carry_sound_selftest.
#include <algorithm>
#include <cstdint>

#include "reload/ReloadFeel.h"

namespace rv::sound {

using reload::Pattern;
using reload::Pulse;

class Hands {
public:
    // A new pattern takes the place of the old.
    void Start(int hand, const Pattern& p, float strength, uint64_t now) {
        if (p.count <= 0 || !(strength > 0)) return;
        Hand& h = hand_[hand & 1];
        h.pattern = p;
        h.strength = strength;
        h.next = 0;
        h.beganAt = now;
        float end = 0;
        for (int i = 0; i < p.count; ++i) end = std::max(end, p.pulses[i].atMs + p.pulses[i].ms);
        h.busyUntil = now + static_cast<uint64_t>(end);
    }
    // Each turn, while there is a hum: 0..1.
    void Hum(int hand, float strength) { hand_[hand & 1].hum = std::max(hand_[hand & 1].hum, strength); }
    // Another part of the mod vibrates this hand until then.
    void Hold(int hand, uint64_t until) { hand_[hand & 1].heldUntil = std::max(hand_[hand & 1].heldUntil, until); }
    void Stop() {
        for (Hand& h : hand_) h = Hand{};
    }

    static constexpr uint64_t kHumEvery = 30;  // ms: a hum is short vibrations, each before the last one ends
    static constexpr float kHumMs = 60;

    // The vibration to give this hand now, if there is one. Once a turn; forgets the turn's hum.
    bool Next(int hand, uint64_t now, Pulse* out) {
        Hand& h = hand_[hand & 1];
        const float hum = std::min(1.0f, h.hum);
        h.hum = 0;
        if (h.next < h.pattern.count) {
            bool due = false;
            // Two due in a slow turn: the newest.
            while (h.next < h.pattern.count && now >= h.beganAt + static_cast<uint64_t>(h.pattern.pulses[h.next].atMs)) {
                *out = h.pattern.pulses[h.next++];
                due = true;
            }
            if (due) {
                out->strength = std::min(1.0f, out->strength * h.strength);
                return true;
            }
        }
        if (now < h.busyUntil || now < h.heldUntil || hum < 0.01f || now - h.hummedAt < kHumEvery) return false;
        h.hummedAt = now;
        *out = {0, kHumMs, hum, 0};
        return true;
    }

private:
    struct Hand {
        Pattern pattern;
        float strength = 1, hum = 0;
        int next = 0;
        uint64_t beganAt = 0, busyUntil = 0, heldUntil = 0, hummedAt = 0;
    };
    Hand hand_[2];
};

}  // namespace rv::sound
