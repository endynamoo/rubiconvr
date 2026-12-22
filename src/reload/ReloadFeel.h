#pragma once
// Manual reloads: what the hands feel at each event (docs/RELOAD.md "Sound and feel"), and how heavy a weapon's
// magazine is, for its sound and its feel alike. Played by reload/Reload.cpp through xr/XrInput.h Vibrate, one
// PatternPlayer a hand. The weapon's own moving parts (docs/RELOAD-PARTS.md): PartPull while one is pushed, PartTeeth while
// the rack is pulled, PartReminder while one waits. Pure: reload_sound_selftest, reload_flow_selftest.
#include <algorithm>
#include <cmath>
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
// A part too short to push (PartStep::tap) clicks shut, whatever the weapon.
inline Weight WeightOfPart(const Ammo& a, bool tap) { return tap ? Weight::Light : WeightOf(a); }

// Heavier is slower: every time in a sound and in a pattern is multiplied by this.
inline constexpr float Stretch(Weight w) { return w == Weight::Light ? 0.85f : w == Weight::Heavy ? 1.25f : 1.0f; }
inline constexpr float Strength(Weight w) { return w == Weight::Light ? 0.8f : w == Weight::Heavy ? 1.2f : 1.0f; }

// ---- Which side ----------------------------------------------------------------------------------------------

// What happens at the weapon; the rest is heard at the hand that does it.
inline constexpr bool AtWeapon(Event e) {
    switch (e) {
        case Event::OldOut:
        case Event::Seated:
        case Event::DryFire:
        case Event::PartUp:
        case Event::PartShut:
        case Event::Perfect:
        case Event::Halfway:
        case Event::HalfwaySlam:
        case Event::PerfectEnd:
        case Event::StillOpen: return true;
        default: return false;
    }
}
// The arm an event is heard at, from Flow::hand (the hand with the magazine). The old magazine leaves the weapon
// and the new one lands in it, so those are the other arm's. A dry fire has no magazine in a hand, and a quick reload has
// both in one: SideOf knows.
inline Arm HeardAt(Event e, Arm magazineHand) {
    return AtWeapon(e) && e != Event::DryFire && e != Event::StillOpen ? Other(magazineHand) : magazineHand;
}
inline Arm SideOf(const Flow& f) { return AtWeapon(f.event) ? f.eventWeapon : f.hand; }

// How an event is heard and felt. Only the sound that ENDS a reload has the bolt and the ring: with a part of the weapon
// still up (Flow::partsLeft) neither the magazine nor another part may sound as if the gun were loaded. The quick reload
// does it all in one go: its Seated is the whole sound, and the parts that shut by themselves a step later add none. (Its
// own weapon's: the other gun's part may shut by itself meanwhile, and that one is heard.)
inline Event HeardAs(const Flow& f) {
    const bool more = f.partsLeft > 0, quick = f.own && f.eventWeapon == f.hand;
    switch (f.event) {
        case Event::Seated:
            if (more && !quick) return f.perfect ? Event::HalfwaySlam : Event::Halfway;
            return f.perfect ? Event::Perfect : Event::Seated;
        case Event::PartShut:
            if (quick && !f.byHand) return Event::None;
            return more ? Event::Halfway : f.perfect ? Event::PerfectEnd : Event::PartShut;
        case Event::DryFire: return f.part >= 0 ? Event::StillOpen : Event::DryFire;
        default: return f.event;
    }
}

// The events a weapon's own parts bring (Flow::event): `parts_haptics` is for these.
inline constexpr bool OfParts(Event e) { return e == Event::PartUp || e == Event::PartTouched || e == Event::PartShut; }

// What did it: the same event is another sound from a part that is pressed and from a rack that is pulled back and let go (PartKind::Pull;
// its PartUp is the end of the pull, its PartShut is home).
enum class By : uint8_t { Else, Part, Rack };

// The made set (`sound made`) has no rack of its own: the end of its pull is the catches of a magazine taken.
inline constexpr Event MadeAs(Event heard, By by) { return heard == Event::PartUp && by == By::Rack ? Event::Grabbed : heard; }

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
    bool fixed = false;  // a recording's times: the same whatever the weapon weighs
};
// `magazine`: the hand with the magazine. `weapon`: the hand of the arm it goes into (or that fired dry).
struct Feel {
    Pattern magazine, weapon;
};

namespace feel {
// A new vibration replaces the one running (OpenXR), so no two of a pattern overlap. The times are the sound's
// (reload/ReloadSynth.h): the knock in the hand is the knock heard.
inline constexpr Pulse kGrab[] = {{0, 14, 0.55f, 0}, {38, 12, 0.45f, 0}, {60, 35, 0.85f, 70}, {112, 70, 0.20f, 60}};
inline constexpr Pulse kEmpty[] = {{0, 14, 0.40f, 0}, {135, 14, 0.35f, 0}};
inline constexpr Pulse kOut[] = {{0, 18, 0.60f, 0}, {92, 28, 0.80f, 0}, {180, 14, 0.40f, 0}, {375, 30, 0.65f, 70}};
inline constexpr Pulse kPull[] = {{0, 75, 0.10f, 0}, {80, 75, 0.18f, 0}, {160, 75, 0.28f, 0}, {240, 85, 0.42f, 0}, {340, 40, 0.90f, 0}};
inline constexpr Pulse kPullWeapon[] = {{340, 40, 0.60f, 0}};
inline constexpr Pulse kLetGo[] = {{0, 15, 0.35f, 0}, {30, 90, 0.18f, 0}};
inline constexpr Pulse kSeatHand[] = {{0, 45, 1.00f, 60}, {86, 16, 0.50f, 0}};
inline constexpr Pulse kSeatWeapon[] = {{0, 50, 1.00f, 60}, {86, 18, 0.60f, 0}, {265, 35, 0.95f, 0}};
// The slam: harder and longer than a seating, then the ring of it, in both hands.
inline constexpr Pulse kSlamHand[] = {{0, 70, 1.00f, 50}, {118, 40, 0.90f, 0}, {172, 110, 0.35f, 70}};
inline constexpr Pulse kSlamWeapon[] = {{0, 70, 1.00f, 50}, {118, 50, 1.00f, 0}, {180, 120, 0.35f, 70}};
inline constexpr Pulse kDrop[] = {{0, 15, 0.30f, 0}};
// The only sign that a gun is empty, now that the game does not reload it. One short, sharp pulse: a click, as it is heard.
inline constexpr Pulse kDry[] = {{0, 12, 1.00f, 0}};
// The weapon's own parts. The cover springs up: the catch, its way, the stop.
inline constexpr Pulse kUp[] = {{0, 12, 0.40f, 0}, {16, 86, 0.15f, 90}, {110, 35, 0.90f, 70}, {166, 12, 0.25f, 0}};
inline constexpr Pulse kTouch[] = {{0, 12, 0.35f, 0}};
inline constexpr Pulse kTouchWeapon[] = {{0, 12, 0.18f, 0}};
// It locks: two blows, the cover and the bolt, in both hands.
inline constexpr Pulse kShutHand[] = {{0, 30, 0.95f, 60}, {100, 50, 1.00f, 55}, {165, 60, 0.25f, 70}};
inline constexpr Pulse kShutWeapon[] = {{0, 30, 0.90f, 60}, {100, 60, 1.00f, 50}, {172, 70, 0.30f, 70}};
// ... after a slam: the blows run into each other, and the ring goes on in the hands.
inline constexpr Pulse kEndHand[] = {{0, 45, 1.00f, 50}, {84, 90, 1.00f, 45}, {184, 110, 0.50f, 70}, {304, 140, 0.28f, 65}, {454, 130, 0.13f, 60}};
inline constexpr Pulse kEndWeapon[] = {{0, 45, 1.00f, 50}, {84, 105, 1.00f, 45}, {199, 120, 0.55f, 70}, {329, 150, 0.30f, 65}, {489, 140, 0.14f, 60}};
// In, but not loaded: the thump without the bolt; slammed, the blow without the ring.
inline constexpr Pulse kHalfHand[] = {{0, 45, 0.85f, 60}, {86, 16, 0.45f, 0}};
inline constexpr Pulse kHalfWeapon[] = {{0, 45, 0.80f, 60}, {86, 18, 0.55f, 0}};
inline constexpr Pulse kHalfSlamHand[] = {{0, 70, 1.00f, 50}, {118, 16, 0.60f, 0}};
inline constexpr Pulse kHalfSlamWeapon[] = {{0, 70, 1.00f, 50}, {118, 20, 0.70f, 0}};
// The trigger with a part still up: the click, the loose cover after it, and a tap in the hand that has to shut it.
inline constexpr Pulse kOpen[] = {{0, 12, 1.00f, 0}, {70, 14, 0.60f, 0}, {122, 14, 0.50f, 0}};
inline constexpr Pulse kOpenHand[] = {{122, 18, 0.50f, 0}};
// Nobody shuts it (PartReminder).
inline constexpr Pulse kWaits[] = {{0, 18, 0.35f, 0}, {110, 18, 0.35f, 0}};

// The same with the recorded sounds (sound/Pack.h): each pulse where the recording has its blow (tools/make_sound_pack.py
// prints them), whatever the weapon weighs. Drawn into a hand by the magnet, the ticks grow until it catches.
inline constexpr Pulse kRecTake[] = {{0, 16, 0.80f, 0}, {38, 22, 0.85f, 0}, {78, 14, 0.45f, 0}, {116, 30, 0.70f, 70}};
inline constexpr Pulse kRecMagnet[] = {{0, 14, 0.40f, 0}, {18, 36, 0.12f, 0}, {56, 60, 0.22f, 0}, {118, 56, 0.34f, 0}, {176, 30, 0.95f, 0}, {276, 24, 0.25f, 0}};
inline constexpr Pulse kRecMagnetWeapon[] = {{176, 30, 0.60f, 0}};
inline constexpr Pulse kRecHomeHand[] = {{0, 45, 1.00f, 60}, {58, 20, 0.55f, 0}, {106, 20, 0.50f, 0}, {208, 40, 0.22f, 70}};
inline constexpr Pulse kRecHomeWeapon[] = {{0, 50, 1.00f, 60}, {58, 24, 0.65f, 0}, {106, 24, 0.60f, 0}, {208, 50, 0.30f, 70}};
inline constexpr Pulse kRecHalfHand[] = {{0, 45, 0.85f, 60}, {58, 16, 0.45f, 0}};
inline constexpr Pulse kRecHalfWeapon[] = {{0, 45, 0.80f, 60}, {58, 18, 0.50f, 0}};
inline constexpr Pulse kRecSlamHand[] = {{0, 85, 1.00f, 50}, {114, 40, 0.90f, 0}, {168, 60, 0.45f, 70}, {252, 100, 0.35f, 70}};
inline constexpr Pulse kRecSlamWeapon[] = {{0, 90, 1.00f, 50}, {114, 46, 1.00f, 0}, {168, 70, 0.50f, 70}, {252, 110, 0.40f, 70}};
inline constexpr Pulse kRecHalfSlamHand[] = {{0, 80, 1.00f, 50}, {114, 24, 0.65f, 0}};
inline constexpr Pulse kRecHalfSlamWeapon[] = {{0, 80, 1.00f, 50}, {114, 28, 0.75f, 0}};
inline constexpr Pulse kRecShutHand[] = {{0, 26, 0.65f, 0}, {90, 55, 1.00f, 55}, {150, 60, 0.28f, 70}};
inline constexpr Pulse kRecShutWeapon[] = {{0, 26, 0.60f, 0}, {90, 58, 1.00f, 50}, {150, 70, 0.32f, 70}};
inline constexpr Pulse kRecEndHand[] = {{0, 50, 1.00f, 60}, {90, 90, 1.00f, 45}, {184, 80, 0.45f, 70}, {268, 90, 0.25f, 65}};
inline constexpr Pulse kRecEndWeapon[] = {{0, 50, 1.00f, 60}, {90, 100, 1.00f, 45}, {194, 80, 0.48f, 70}, {278, 100, 0.28f, 65}};
// A part shut with more still up: the main blow, no ring after it.
inline constexpr Pulse kRecNextHand[] = {{0, 22, 0.50f, 0}, {90, 40, 0.80f, 55}};
inline constexpr Pulse kRecNextWeapon[] = {{0, 22, 0.45f, 0}, {90, 44, 0.80f, 50}};
// The rack at the end of its pull: its last teeth and the stop, in the hand that has it.
inline constexpr Pulse kRecBackHand[] = {{0, 10, 0.35f, 0}, {12, 10, 0.40f, 0}, {40, 30, 0.90f, 0}, {106, 14, 0.35f, 0}, {142, 12, 0.25f, 0}};
inline constexpr Pulse kRecBackWeapon[] = {{40, 24, 0.50f, 0}, {106, 12, 0.20f, 0}};
// ... let go, it slams home: the spring, two hard kicks in both hands, the rattle.
inline constexpr Pulse kRecRackHand[] = {{0, 24, 0.35f, 90}, {28, 50, 1.00f, 50}, {82, 50, 1.00f, 55}, {136, 30, 0.45f, 0}, {178, 50, 0.30f, 70}};
inline constexpr Pulse kRecRackWeapon[] = {{28, 52, 1.00f, 50}, {82, 52, 1.00f, 50}, {136, 38, 0.48f, 0}, {178, 50, 0.35f, 70}, {232, 60, 0.20f, 65}};
// ... after a slam: the second kick runs on.
inline constexpr Pulse kRecRackEndHand[] = {{0, 24, 0.35f, 90}, {28, 52, 1.00f, 50}, {82, 90, 1.00f, 45}, {178, 70, 0.45f, 70}, {254, 100, 0.28f, 65}};
inline constexpr Pulse kRecRackEndWeapon[] = {{28, 52, 1.00f, 50}, {82, 90, 1.00f, 45}, {178, 70, 0.48f, 70}, {254, 110, 0.30f, 65}};
// ... with another part still to do: the kicks alone, softer.
inline constexpr Pulse kRecRackNext[] = {{28, 40, 0.75f, 0}, {82, 36, 0.70f, 0}};
// The click alone, and a tap in the hand that has to shut the part.
inline constexpr Pulse kRecOpenHand[] = {{0, 18, 0.50f, 0}};
template <int N>
constexpr Pattern Of(const Pulse (&p)[N]) {
    return {p, N};
}
template <int N>
constexpr Pattern Rec(const Pulse (&p)[N]) {
    return {p, N, true};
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
        case Event::PartUp: return {{}, Of(kUp)};
        case Event::PartTouched: return {Of(kTouch), Of(kTouchWeapon)};
        case Event::PartShut: return {Of(kShutHand), Of(kShutWeapon)};
        case Event::Halfway: return {Of(kHalfHand), Of(kHalfWeapon)};
        case Event::HalfwaySlam: return {Of(kHalfSlamHand), Of(kHalfSlamWeapon)};
        case Event::PerfectEnd: return {Of(kEndHand), Of(kEndWeapon)};
        case Event::StillOpen: return {Of(kOpenHand), Of(kOpen)};
        default: return {};
    }
}
// ... with the recorded sounds. An event without a recording is silent, and felt as ever.
inline Feel RecordedFeelOf(Event e, By by) {
    using namespace feel;
    const bool rack = by == By::Rack;
    switch (e) {
        case Event::Grabbed: return {Rec(kRecTake), {}};
        case Event::MagnetOn: return {Rec(kRecMagnet), Rec(kRecMagnetWeapon)};
        case Event::Seated: return {Rec(kRecHomeHand), Rec(kRecHomeWeapon)};
        case Event::Perfect: return {Rec(kRecSlamHand), Rec(kRecSlamWeapon)};
        case Event::DryFire: return {{}, Rec(kDry)};
        case Event::PartUp:
            if (rack) return {Rec(kRecBackHand), Rec(kRecBackWeapon)};
            return FeelOf(e);
        case Event::PartShut:
            if (rack) return {Rec(kRecRackHand), Rec(kRecRackWeapon)};
            return {Rec(kRecShutHand), Rec(kRecShutWeapon)};
        case Event::PerfectEnd:
            if (rack) return {Rec(kRecRackEndHand), Rec(kRecRackEndWeapon)};
            return {Rec(kRecEndHand), Rec(kRecEndWeapon)};
        case Event::Halfway:
            if (rack) return {Rec(kRecRackNext), Rec(kRecRackNext)};
            if (by == By::Part) return {Rec(kRecNextHand), Rec(kRecNextWeapon)};
            return {Rec(kRecHalfHand), Rec(kRecHalfWeapon)};
        case Event::HalfwaySlam: return {Rec(kRecHalfSlamHand), Rec(kRecHalfSlamWeapon)};
        case Event::StillOpen: return {Rec(kRecOpenHand), Rec(kDry)};
        default: return FeelOf(e);
    }
}

// A pulse as this weapon gives it.
inline Pulse Weighed(Pulse p, Weight w, bool fixed = false) {
    if (!fixed) {
        p.atMs *= Stretch(w);
        p.ms *= Stretch(w);
    }
    p.strength = std::min(1.0f, p.strength * Strength(w));
    return p;
}
// When a pattern's last pulse has ended (ms after the event); 0: it has none.
inline float EndOf(const Pattern& p, Weight w) {
    if (p.count <= 0) return 0;
    const Pulse last = Weighed(p.pulses[p.count - 1], w, p.fixed);
    return last.atMs + last.ms;
}

// The pulses that begin in [fromMs, toMs) after the event, into `out`; how many. A player calls it once a frame
// with the last call's `toMs`: each pulse once, and the newest wins when a slow frame holds two.
inline int Due(const Pattern& p, Weight w, float fromMs, float toMs, Pulse* out, int most) {
    int n = 0;
    for (int i = 0; i < p.count && n < most; ++i) {
        const Pulse one = Weighed(p.pulses[i], w, p.fixed);
        if (one.atMs >= fromMs && one.atMs < toMs) out[n++] = one;
    }
    return n;
}

// One hand's running pattern: its pulses one by one, as their time comes. A new pattern takes the place of the old.
class PatternPlayer {
public:
    void Stop() { p_ = {}; }
    // `ends`: this event stops what was running, even with no pattern of its own for this hand. `share`: of every pulse's
    // strength; with none there is no pattern, as for a hand that has none.
    void Start(const Pattern& p, Weight w, double nowSec, bool ends, float share = 1.0f) {
        if (p.count <= 0 || !(share > 0)) {
            if (ends) Stop();
            return;
        }
        p_ = p;
        share_ = share;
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
        if (done_ > Weighed(p_.pulses[p_.count - 1], weight_, p_.fixed).atMs) Stop();
        if (n > 0) {
            *out = due[n - 1];
            out->strength = std::min(1.0f, out->strength * share_);
            ends_ = nowSec + out->ms / 1000.0;
        }
        return n > 0;
    }
    // A pattern has the hand, its last pulse included: a new vibration would cut it off.
    bool Busy(double nowSec) const { return p_.count > 0 || nowSec < ends_; }

private:
    Pattern p_;
    Weight weight_ = Weight::Medium;
    float share_ = 1;
    double at_ = 0, ends_ = -1e9;
    float done_ = 0;
};

// ---- One event, both hands -----------------------------------------------------------------------------------------

struct Sensed {
    Event heard = Event::None;
    Arm side = Arm::Left;
    Weight weight = Weight::Medium;
    Feel feel;
    bool ends = false;  // it stops what still ran in either hand
    By by = By::Else;   // what did it
};

// `a`: Flow::eventWeapon's. `tap`: the part Flow::part is one too short to push (PartStep::tap). `rack`: it is one that is pulled. `recorded`:
// the vibrations go with the recorded sounds, else with the made set.
inline Sensed SensedOf(const Flow& f, const Ammo& a, bool tap = false, bool recorded = false, bool rack = false) {
    Sensed s;
    s.heard = HeardAs(f);
    s.side = SideOf(f);
    s.by = !OfParts(f.event) ? By::Else : rack ? By::Rack : By::Part;
    s.weight = s.by != By::Else ? WeightOfPart(a, tap) : WeightOf(a);
    s.feel = recorded ? RecordedFeelOf(s.heard, s.by) : FeelOf(MadeAs(s.heard, s.by));
    if (f.event == Event::PartShut && !f.byHand) s.feel.magazine = {};  // it went by itself: no hand is on it
    s.ends = f.event == Event::MagnetOff || f.event == Event::Seated || f.event == Event::Dropped ||
             (f.event == Event::PartShut && s.heard != Event::None);
    return s;
}

// `parts`: the word `parts_haptics`. In a quick reload both are one hand: the weapon's pattern takes the place of the
// magazine's, but one that is empty (let go, dropped) must not stop what the magazine's has just begun.
inline void StartFeel(const Sensed& s, const Flow& f, float parts, double nowSec, PatternPlayer (&hand)[kArms]) {
    const float share = OfParts(f.event) ? parts : 1.0f;
    hand[static_cast<int>(f.hand)].Start(s.feel.magazine, s.weight, nowSec, s.ends, share);
    hand[static_cast<int>(f.eventWeapon)].Start(s.feel.weapon, s.weight, nowSec, s.ends && f.hand != f.eventWeapon, share);
}

// ---- A part of the weapon under the hand ---------------------------------------------------------------------------

// While a hand works a part: a pull that grows with how far it has gone, made of short vibrations, each given before the
// last has ended (as sound/Hands.h's hum). A part held still lets most of it go: a hand that rests there is not buzzed.
class PartPull {
public:
    static constexpr float kLeast = 0.10f, kMost = 0.62f;  // at the start of its way, at the end
    static constexpr float kEveryS = 0.030f, kMs = 80;
    static constexpr float kStillS = 0.25f, kStillWay = 0.03f, kStillShare = 0.35f;

    static float Level(float gone) {
        const float g = std::clamp(gone, 0.0f, 1.0f);
        return kLeast + (kMost - kLeast) * g * std::sqrt(g);
    }
    // Once a step, also while another pattern has the hand. `works`: this hand has the part; `gone`: 0 as it was found, 1
    // where it locks. True: the pulse to give now (times `parts_haptics`).
    bool Next(bool works, float gone, Weight w, double nowSec, Pulse* out) {
        if (!works || !std::isfinite(gone)) {
            works_ = false;
            return false;
        }
        if (!works_ || std::fabs(gone - mark_) > kStillWay) {
            mark_ = gone;
            movedAt_ = nowSec;
        }
        if (!works_) givenAt_ = -1e9;
        works_ = true;
        if (nowSec - givenAt_ < kEveryS) return false;
        givenAt_ = nowSec;
        const float share = nowSec - movedAt_ > kStillS ? kStillShare : 1.0f;
        *out = {0, kMs, std::min(1.0f, Level(gone) * share * Strength(w)), 0};
        return true;
    }

private:
    bool works_ = false;
    float mark_ = 0;
    double movedAt_ = 0, givenAt_ = -1e9;
};

// The rack under a hand is a ratchet: a short tick for each tooth it crosses, harder towards the end of the pull, softer on a hand that takes
// it home again. Held still it gives nothing.
class PartTeeth {
public:
    static constexpr int kTeeth = 6;
    static constexpr float kTooth = 0.14f;  // of the part's own way, so they come slowly as the latch gives; after the last there is the stop
    static constexpr float kPlay = 0.04f;   // a hand that trembles on a tooth does not rattle
    static constexpr float kLeast = 0.28f, kMost = 0.55f, kHomeward = 0.6f;
    static constexpr float kMs = 12;

    static float Level(int tooth) { return kLeast + (kMost - kLeast) * static_cast<float>(tooth) / kTeeth; }
    // Once a step, also while another pattern has the hand. `works`: this hand has the rack; `open`: 0 at home, 1 all the way
    // back. True: the tick to give now (times `parts_haptics`).
    bool Next(bool works, float open, Weight w, Pulse* out) {
        if (!works || !std::isfinite(open)) {
            works_ = false;
            return false;
        }
        const float o = std::clamp(open, 0.0f, 1.0f);
        const int over = std::min(static_cast<int>(o / kTooth), kTeeth), under = std::min(static_cast<int>((o + kPlay) / kTooth), kTeeth);
        const int was = works_ ? at_ : over;  // taken on its way: from where it is
        works_ = true;
        at_ = std::max(std::min(was, under), over);
        if (at_ == was) return false;
        const float level = at_ > was ? Level(at_) : Level(at_) * kHomeward;
        *out = {0, kMs, std::min(1.0f, level * Strength(w)), 0};
        return true;
    }

private:
    bool works_ = false;
    int at_ = 0;
};

// The magazine is in, a part is up, and nobody shuts it: a double tick in the gun's hand (`hint`), soon at first, then
// seldom.
class PartReminder {
public:
    static constexpr double kFirstS = 1.2, kThenS = 2.5;
    bool Due(bool waits, double nowSec) {
        if (!waits) {
            next_ = -1;
            return false;
        }
        if (next_ < 0) next_ = nowSec + kFirstS;
        if (nowSec < next_) return false;
        next_ = nowSec + kThenS;
        return true;
    }

private:
    double next_ = -1;
};
inline Pattern Waits() { return feel::Of(feel::kWaits); }

}  // namespace rv::reload
