#pragma once
// The sign at each gun: what it says, and how it comes and goes (docs/RELOAD.md "The sign at the gun"). The owner, 2026-12-24: "Reloading, We
// need better indicator of reload needed per weapon".
//
// What a gun needs is not decided here: the hands' flow knows (ReloadFlow.h's Output: whose magazine is wanted, on its way, whose part is to be
// worked), the same answer that lights the magazines at the hips (HipRack.h) and the part on the gun (PartGlow.h). So the three never
// contradict each other: the glow says WHERE, the sign says that, and WHAT to do.
//
//   SaysOf   (the arms' thread)     one step of the hands, for both guns
//   GunSign  (the Present thread)   ... to what is seen: no picture for a moment only, none that jumps, gone at once when the gun is loaded
//   LowTick  (the arms' thread)     `tick`
// Pure: reload_sign_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "reload/ReloadFlow.h"
#include "reload/ReloadTypes.h"
#include "reload/SignConfig.h"

namespace rv::reload::sign {

// One gun, of one step of the hands.
struct GunSays {
    bool known = false;            // in its hand, read, and reloaded by hand; else it has no sign
    uint32_t weapon = 0;
    int left = 0, size = 0;        // rounds
    Picture needs = Picture::None; // but for Low, which is a matter of the words (LowAt)
};
struct Says {
    bool play = false;             // false: a menu, the garage, a scene, the controllers lost
    GunSays gun[kArms];
    float wave = 0;                // RackLights::Wave: all that glows for a reload breathes as one, once in 1.7 s
    uint64_t tickMs = 0;
};

// How many rounds are low. A magazine of three or fewer never is: one of three is no fifth.
inline int LowAt(int size, float share) { return size < 4 || !(share > 0) ? 0 : std::max(1, static_cast<int>(static_cast<float>(size) * share + 1e-3f)); }

inline Says SaysOf(const hands::Input& in, const hands::Output& out, float wave, uint64_t tickMs) {
    Says s;
    s.play = in.mode == hands::Mode::Play;
    s.wave = wave;
    s.tickMs = tickMs;
    const Flow& f = out.flow;
    const bool carried = f.stage == Stage::InHand || f.stage == Stage::Magnet || f.stage == Stage::Seating;
    for (int i = 0; i < kArms; ++i) {
        const Ammo& a = in.ammo[i];
        GunSays& g = s.gun[i];
        g.known = a.ok && ByHand(a.feed) && a.magazineSize > 0;
        if (!g.known) continue;
        g.weapon = a.weapon;
        g.left = std::max(0, a.inMagazine);
        g.size = a.magazineSize;
        if (g.left > 0) continue;
        if (out.partAt[i] >= 0) g.needs = out.partPulls[i] ? Picture::Rack : Picture::Press;
        else if (carried && static_cast<int>(WeaponOf(f)) == i) g.needs = Picture::Magazine;
        else if (out.wants[i]) g.needs = Picture::Empty;
        else if (a.reserve <= 0) g.needs = Picture::Spent;
        // Else it was loaded this moment and the game has not counted the rounds yet (ReloadFlow.h kSettle): it needs nothing.
    }
    return s;
}

// Whether that still holds: in play, and not older than this. Nobody switches a sign off, so it must go out by itself when the hands say no more.
inline constexpr uint64_t kSaysMs = 100;
inline bool Holds(const Says& s, uint64_t nowMs) { return s.play && (nowMs <= s.tickMs || nowMs - s.tickMs <= kSaysMs); }

// What a gun's sign should be now.
inline Picture Wanted(const GunSays& g, const Config& c) {
    if (g.needs != Picture::None) return g.needs;
    return g.left > 0 && g.left <= LowAt(g.size, c.low) ? Picture::Low : Picture::None;
}

inline constexpr float kSteady = 0.03f;      // s a new picture has to be wanted before it comes: with kIn under a fifth of a second
inline constexpr float kIn = 0.14f;          // s to come
inline constexpr float kOut = 0.12f;         // ... and to go
inline constexpr float kTurn = 0.14f;        // ... and from one picture to the next
inline constexpr float kBackAfter = 0.35f;   // s a picture stays before one that lies BEFORE it in a reload takes its place
inline constexpr float kUnreadS = 0.5f;      // s a gun that is not read keeps its sign (ReloadFlow.h kAmmoHold)
inline constexpr float kSpentAfter = 1.2f;   // s without a word of a reload before a gun counts as spent: past ReloadFlow.h's kSettle
inline constexpr float kSpentRests = 4.0f;   // s until a spent gun's sign is only half there: nothing can be done about it
inline constexpr float kSpentRest = 0.45f;

// How large each is, of the whole sign, and how solid: low is a quiet tick.
inline float SizeOf(Picture p) { return p == Picture::Low || p == Picture::Spent ? 0.70f : 1.0f; }
inline float StrengthOf(Picture p) { return p == Picture::Low ? 0.80f : 1.0f; }

struct Shown {
    Picture now = Picture::None, before = Picture::None;
    float mix = 1;     // from `before` to `now`
    float solid = 0;   // 0: nothing is drawn
    float size = 1;
    float since = 0;   // s this step of the reload is shown
    int left = 0;
    float share = 0;   // of the magazine
};

// One gun's.
class GunSign {
public:
    void Reset() { *this = GunSign{}; }

    // `g` null: nothing may be seen now (a menu, no word from the hands). `keep`: how much of it where it stands may be seen (SignPlace.h).
    void Step(const GunSays* g, const Config& c, float keep, float dt) {
        dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.1f) : 0.0f;
        Picture want = Picture::None;
        if (!g) {
            unread_ = kUnreadS;
        } else if (!g->known) {
            unread_ += dt;
            if (unread_ < kUnreadS) want = asked_;  // for a moment: as it was
        } else {
            unread_ = 0;
            if (g->weapon != weapon_) {  // another gun: nothing of the old one's
                weapon_ = g->weapon;
                if (now_ != Picture::None) sinceTurn_ = 0;
                now_ = asked_ = Picture::None;
            }
            want = Wanted(*g, c);
            if (solid_ <= 0 || (want == Picture::Low && g->left > 0)) {  // loaded, it goes with its own number, not with the new one
                left_ = g->left;
                share_ = g->size > 0 ? static_cast<float>(g->left) / static_cast<float>(g->size) : 0.0f;
            }
        }
        if (want != asked_) {
            asked_ = want;
            wait_ = 0;
        }
        wait_ += dt;
        since_ += dt;
        sinceTurn_ += dt;
        // Spent only when nobody says anything else for a while; until then the gun needs nothing.
        const Picture to = asked_ == Picture::Spent && wait_ < kSpentAfter ? Picture::None : asked_;
        // On in the reload, or gone: at once. Back, or here again so soon: not before the last one was there for a while.
        const bool on = now_ != Picture::None && Order(to) >= Order(now_) && !back_;
        if (to != now_ && wait_ >= kSteady && (to == Picture::None || (mix_ >= 1 && (on || sinceTurn_ >= kBackAfter)))) {
            const bool same = (now_ == Picture::Empty && to == Picture::Magazine) || (now_ == Picture::Magazine && to == Picture::Empty);
            if (to != Picture::None) {
                before_ = solid_ > 0 ? drawn_ : to;
                drawn_ = to;
                mix_ = before_ != drawn_ ? 0.0f : 1.0f;
                if (!same) since_ = 0;  // the magazine goes on moving
            }
            back_ = to != Picture::None && now_ != Picture::None && Order(to) < Order(now_);
            now_ = to;
            sinceTurn_ = 0;
        }
        mix_ = std::min(1.0f, mix_ + dt / kTurn);
        const bool there = now_ != Picture::None;
        solid_ = there ? std::min(1.0f, solid_ + dt / kIn) : std::max(0.0f, solid_ - dt / kOut);
        keep = std::isfinite(keep) ? std::clamp(keep, 0.0f, 1.0f) : 0.0f;
        if (solid_ <= 0 || !placed_) keep_ = keep;
        else keep_ += std::clamp(keep - keep_, -dt / kOut, dt / kIn);
        placed_ = solid_ > 0;
        const float rest = drawn_ == Picture::Spent && since_ > kSpentRests ? kSpentRest : 1.0f;
        rest_ += std::clamp(rest - rest_, -dt / 1.0f, dt / kIn);
    }

    Shown Now() const {
        Shown s;
        s.now = drawn_;
        s.before = before_;
        const float k = Smooth(mix_);
        s.mix = k;
        s.solid = Smooth(solid_) * keep_ * rest_ * (StrengthOf(before_) + (StrengthOf(drawn_) - StrengthOf(before_)) * k);
        s.size = SizeOf(before_) + (SizeOf(drawn_) - SizeOf(before_)) * k;
        s.since = since_;
        s.left = left_;
        s.share = share_;
        return s;
    }
    // What it says, however solid: for the log.
    Picture Says() const { return now_; }

private:
    static float Smooth(float t) { return t * t * (3 - 2 * t); }
    static int Order(Picture p) { return p == Picture::Press ? static_cast<int>(Picture::Rack) : static_cast<int>(p); }  // either part may come first
    Picture asked_ = Picture::None, now_ = Picture::None;     // wanted; taken
    Picture drawn_ = Picture::None, before_ = Picture::None;  // the picture itself, which stays while the sign goes out
    uint32_t weapon_ = 0;
    float wait_ = 0, since_ = 0, sinceTurn_ = 1e6f, unread_ = 0;
    float mix_ = 1, solid_ = 0, keep_ = 1, rest_ = 1;
    bool placed_ = false, back_ = false;  // back_: the last turn went back: no hurry with the next
    int left_ = 0;
    float share_ = 0;
};

// `tick`: once a magazine, as it gets low.
class LowTick {
public:
    bool Step(const GunSays& g, bool play, float share) {
        if (!play || !g.known) return false;
        const int low = LowAt(g.size, share);
        const bool fresh = g.weapon != weapon_ || g.left > low;
        const bool now = !fresh && armed_ && g.left > 0 && g.left <= low;
        if (fresh) armed_ = g.left > low;
        if (now) armed_ = false;
        weapon_ = g.weapon;
        return now;
    }

private:
    uint32_t weapon_ = 0;
    bool armed_ = false;
};
inline constexpr float kTickStrength = 0.35f, kTickMs = 16;

}  // namespace rv::reload::sign
