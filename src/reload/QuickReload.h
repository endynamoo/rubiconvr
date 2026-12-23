#pragma once
// Manual reloads: the quick reload as a movement (docs/RELOAD.md "The quick reload"). The gun is brought down onto the
// glowing magazine at a hip, thumb and grip held, closed in either order and whenever: once its well is within `quick_reach`
// the magazine leaves the hip, jumps under the gun and hangs there in line with the well. Pushing the gun down onto it sends it
// in; without a push it goes by itself after `quick` seconds. Only then are the rounds there. Thumb or grip let go before either:
// it is back at the hip, nothing lost.
//
// A dip is enough: once pushed, it goes in whatever the hand does. Run76's pilot, in a fight, was down and up again in half a second,
// the grip open before the magazine had jumped, and got nothing.
//
// Why so: `quick_way hold`, the first one, asked for a hand somewhere at a hip and then only for time. Run71's pilot did it
// from 39, 21 and 49 cm and saw nothing come from anywhere. Now the gun has to meet a thing one can see, and the push is the
// slam's little sister, made with the arm that has the gun. It brings no extra rounds.
//
// The push is the hand's own way in the player's body, toward the hip along the magazine, since it was last highest: leaking a
// little every second while the gun is still on its way, so that a gun brought down in one go arrives with its push already
// made, and one that sinks there slowly does not. Pure: reload_flow_selftest.
#include <algorithm>
#include <cmath>

namespace rv::reload::hands {

inline constexpr float kQuickJump = 0.18f;   // s from the hip to the gun: seen, but no wait
inline constexpr float kQuickHome = 0.10f;   // s from under the well into it
inline constexpr float kQuickUnder = 8.0f;   // cm before the well it hangs meanwhile
inline constexpr float kQuickLetGo = 0.10f;  // s thumb or grip may be open
inline constexpr float kQuickLeak = 30.0f;   // cm/s: a hand that sinks slower than this pushes nothing
// `quick_grip off` (the owner, 2026-12-23: "Make it so it doesn't need grip either when you do it"): an EMPTY gun brought down onto a hip's
// magazine takes it with no button at all. In the runs up to 92 the pilot's pushes were 15 to 45 cm; one of 10 is no arm that merely hangs there.
inline constexpr float kBarePush = 10.0f;    // cm

class QuickReload {
public:
    void Reset() { *this = QuickReload{}; }
    // Each step, whatever goes on. `down`: the hand's place along the way onto the magazine, cm, growing as it goes down.
    // `runs`: the magazine is on its way to this hand's gun.
    void Watch(bool seen, float down, bool runs, float dt) {
        if (!seen || !std::isfinite(down)) return;  // not seen for a moment: what was pushed stays
        from_ = std::min(from_ + (runs ? 0.0f : kQuickLeak * dt), down);
        pushed_ = down - from_;
    }
    void Begin() {
        going_ = pushedIn_ = false;
        most_ = pushed_;
        time_ = loose_ = in_ = 0;
    }
    enum class Now { OnItsWay, LetGo, Home };
    // `wait`: s it hangs under the gun before it goes in without a push.
    Now Run(bool held, float push, float wait, float dt) {
        time_ += dt;
        if (!going_) {
            most_ = std::max(most_, pushed_);
            const bool pushed = most_ >= push;
            loose_ = held || pushed ? 0 : loose_ + dt;
            if (loose_ > kQuickLetGo) return Now::LetGo;
            going_ = time_ >= kQuickJump && (pushed || time_ >= kQuickJump + wait);
            pushedIn_ = going_ && pushed;
            if (!going_) return Now::OnItsWay;
        }
        in_ += dt / kQuickHome;
        return in_ < 1 ? Now::OnItsWay : Now::Home;
    }
    // How far it is the gun's: 0 at the hip, 1 in line with the well.
    float OnGun() const {
        const float t = std::clamp(time_ / kQuickJump, 0.0f, 1.0f);
        return t * t * (3 - 2 * t);
    }
    float Line() const { return -kQuickUnder * (1 - std::min(in_, 1.0f) * std::min(in_, 1.0f)); }  // cm, 0: home
    float Pushed() const { return pushed_; }
    bool PushedIn() const { return pushedIn_; }  // not by waiting

private:
    bool going_ = false, pushedIn_ = false;
    float time_ = 0, loose_ = 0, in_ = 0;
    float from_ = 1e6f, pushed_ = 0;
    float most_ = 0;  // ... since the magazine left the hip
};

}  // namespace rv::reload::hands
