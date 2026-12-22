#pragma once
// Manual reloads: what the hands feel at each event (docs/RELOAD.md "Sound and feel"), and how heavy a weapon's
// magazine is, for its sound and its feel alike. Played by reload/Reload.cpp through xr/XrInput.h Vibrate, one
// PatternPlayer a hand. Pure: reload_sound_selftest, reload_flow_selftest.
#include <algorithm>
#include <cstdint>

#include "reload/ReloadTypes.h"

namespace rv::reload {

inline constexpr int kEvents = static_cast<int>(Event::Count);

// ---- How heavy ---------------------------------------------------------------------------------------------

// Few rounds in a magazine are big rounds: a bazooka's shell is a lift, a machine gun's magazine a hand's work.
enum class Weight : uint8_t { Light, Medium, Heavy };
inline constexpr int kWeights = 3;

inline Weight WeightOf(const Ammo& a) {
    if (a.feed == Feed::Single) return Weight::Heavy;
    if (a.magazineSize <= 0) return Weight::Medium;  // not known
    return a.magazineSize <= 6 ? Weight::Heavy : a.magazineSize <= 24 ? Weight::Medium : Weight::Light;
}

// Heavier is slower: every time in a sound and in a pattern is multiplied by this.
inline constexpr float Stretch(Weight w) { return w == Weight::Light ? 0.85f : w == Weight::Heavy ? 1.25f : 1.0f; }
inline constexpr float Strength(Weight w) { return w == Weight::Light ? 0.8f : w == Weight::Heavy ? 1.2f : 1.0f; }

// ---- Which side ----------------------------------------------------------------------------------------------

// The arm an event is heard at, from Flow::hand (the hand with the magazine). The old magazine leaves the weapon
// and the new one lands in it, so those two are the other arm's. A dry fire has no magazine in a hand: call the
// sound with the weapon's own arm.
inline Arm HeardAt(Event e, Arm magazineHand) {
    return e == Event::OldOut || e == Event::Seated || e == Event::Perfect ? Other(magazineHand) : magazineHand;
}

// A magazine slammed in is heard and felt as Perfect.
inline Event HeardAs(const Flow& f) { return f.event == Event::Seated && f.perfect ? Event::Perfect : f.event; }

// ---- The patterns ------------------------------------------------------------------------------------------------

// One vibration. `hz` 0: the runtime's own choice (XR_FREQUENCY_UNSPECIFIED); Touch controllers mostly ignore it.
struct Pulse {
    float atMs, ms;    // from the event, and how long
    float strength;    // 0..1
    float hz;
};
struct Pattern {
    const Pulse* pulses = nullptr;
    int count = 0;
};
// `magazine`: the hand with the magazine. `weapon`: the hand of the arm it goes into (or that fired dry).
struct Feel {
    Pattern magazine, weapon;
};

namespace feel {
// A new vibration replaces the one running (OpenXR), so no two of a pattern overlap. The times are the sound's
// (reload/ReloadSynth.h): the knock in the hand is the knock heard.
inline constexpr Pulse kGrab[] = {{0, 18, 0.55f, 0}, {38, 14, 0.40f, 0}, {60, 70, 0.80f, 70}, {140, 180, 0.22f, 60}};
inline constexpr Pulse kEmpty[] = {{0, 20, 0.35f, 0}, {135, 20, 0.30f, 0}};
inline constexpr Pulse kOut[] = {{0, 20, 0.60f, 0}, {92, 30, 0.75f, 0}, {180, 60, 0.35f, 80}, {375, 55, 0.65f, 70}};
inline constexpr Pulse kPull[] = {{0, 75, 0.10f, 0}, {80, 75, 0.18f, 0}, {160, 75, 0.28f, 0}, {240, 85, 0.42f, 0}, {340, 40, 0.90f, 0}};
inline constexpr Pulse kPullWeapon[] = {{340, 40, 0.60f, 0}};
inline constexpr Pulse kLetGo[] = {{0, 15, 0.35f, 0}, {30, 90, 0.18f, 0}};
inline constexpr Pulse kSeatHand[] = {{0, 75, 1.00f, 60}, {86, 25, 0.50f, 0}};
inline constexpr Pulse kSeatWeapon[] = {{0, 80, 1.00f, 60}, {86, 30, 0.60f, 0}, {265, 50, 0.90f, 0}};
// The slam: harder and longer than a seating, then the ring of it, in both hands.
inline constexpr Pulse kSlamHand[] = {{0, 110, 1.00f, 50}, {118, 40, 0.85f, 0}, {200, 150, 0.45f, 70}, {360, 160, 0.20f, 60}};
inline constexpr Pulse kSlamWeapon[] = {{0, 110, 1.00f, 50}, {118, 60, 1.00f, 0}, {195, 45, 0.85f, 0}, {260, 180, 0.40f, 70}};
inline constexpr Pulse kDrop[] = {{0, 15, 0.30f, 0}};
inline constexpr Pulse kDry[] = {{0, 25, 0.60f, 0}};
template <int N>
constexpr Pattern Of(const Pulse (&p)[N]) {
    return {p, N};
}
}  // namespace feel

inline Feel FeelOf(Event e) {
    using namespace feel;
    switch (e) {
        case Event::Grabbed: return {Of(kGrab), {}};
        case Event::NothingLeft: return {Of(kEmpty), {}};
        case Event::OldOut: return {{}, Of(kOut)};
        case Event::MagnetOn: return {Of(kPull), Of(kPullWeapon)};
        case Event::MagnetOff: return {Of(kLetGo), {}};
        case Event::Seated: return {Of(kSeatHand), Of(kSeatWeapon)};
        case Event::Perfect: return {Of(kSlamHand), Of(kSlamWeapon)};
        case Event::Dropped: return {Of(kDrop), {}};
        case Event::DryFire: return {{}, Of(kDry)};
        default: return {};
    }
}

// A pulse as this weapon gives it.
inline Pulse Weighed(Pulse p, Weight w) {
    p.atMs *= Stretch(w);
    p.ms *= Stretch(w);
    p.strength = std::min(1.0f, p.strength * Strength(w));
    return p;
}

// The pulses that begin in [fromMs, toMs) after the event, into `out`; how many. A player calls it once a frame
// with the last call's `toMs`: each pulse once, and the newest wins when a slow frame holds two.
inline int Due(const Pattern& p, Weight w, float fromMs, float toMs, Pulse* out, int most) {
    int n = 0;
    for (int i = 0; i < p.count && n < most; ++i) {
        const Pulse one = Weighed(p.pulses[i], w);
        if (one.atMs >= fromMs && one.atMs < toMs) out[n++] = one;
    }
    return n;
}

// One hand's running pattern: its pulses one by one, as their time comes. A new pattern takes the place of the old.
class PatternPlayer {
public:
    void Stop() { p_ = {}; }
    // `ends`: this event stops what was running, even with no pattern of its own for this hand.
    void Start(const Pattern& p, Weight w, double nowSec, bool ends) {
        if (p.count <= 0) {
            if (ends) Stop();
            return;
        }
        p_ = p;
        weight_ = w;
        at_ = nowSec;
        done_ = 0;
    }
    // The pulse to start now, if one is due (the newest, when a slow frame holds two).
    bool Next(double nowSec, Pulse* out) {
        if (p_.count <= 0) return false;
        const float to = static_cast<float>((nowSec - at_) * 1000.0) + 0.5f;  // the first at once
        Pulse due[8];
        const int n = Due(p_, weight_, done_, to, due, 8);
        done_ = std::max(done_, to);
        if (done_ > Weighed(p_.pulses[p_.count - 1], weight_).atMs) Stop();
        if (n > 0) *out = due[n - 1];
        return n > 0;
    }

private:
    Pattern p_;
    Weight weight_ = Weight::Medium;
    double at_ = 0;
    float done_ = 0;
};

}  // namespace rv::reload
