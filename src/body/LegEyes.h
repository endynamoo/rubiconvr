#pragma once

// How high the head camera stands, on every kind of legs (docs/LEGS.md 3).
//
// Its place was chosen by the owner on a two-legged AC: eye_up 0.35 over the head of the REST pose, eye_forward 1.0 ahead of it.
// That AC stands lower than its rest pose has it: hips and head by 0.43 m in every run (kTwo). So what was chosen is a camera
// 0.78 m over the head as it stands, and 1.0 m ahead of it. The same on other legs, from the AC's own bones:
// - StandWatch measures how far under its rest pose the AC stands; the camera goes down by what that is more than on two legs.
// - FitEyes finds the axis the chest turns on. A head carried well ahead of the hips swings round them as the chest turns against
//   the legs; the camera, put on the rest pose's head, would turn with the legs. So it stands over that axis, and the head's own
//   distance ahead of it the way the player faces.
// Two legs: as chosen, to the byte; what the rule would say there is only written in the log, as its check. Legs of a kind not
// known, no head, no hips, not measured yet: the rest pose's head, as before.
//
// Pure (no Windows or game code): legs_selftest.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "body/Legs.h"
#include "body/VrikMath.h"

namespace rv::legs {

using camwrite::V3;

// The bone the chest turns at with all it carries: the same rule as BodyRig::spine (body/VrikFrame.h).
inline int TurnBone(const std::vector<std::string>& names, const std::vector<int16_t>& parents) {
    if (names.size() != parents.size()) return -1;
    const int left = vrik::FindBone(names, "L_UpperArm"), right = vrik::FindBone(names, "R_UpperArm"), pelvis = vrik::FindBone(names, "Pelvis");
    if (left < 0 || right < 0) return -1;
    for (const char* name : {"Spine", "BD_Root", "SpineLink", "Spine1"}) {
        const int b = vrik::FindBone(names, name);
        if (b < 0 || !vrik::IsUnder(parents, left, b) || !vrik::IsUnder(parents, right, b)) continue;
        if (pelvis >= 0 && vrik::IsUnder(parents, pelvis, b)) continue;
        return b;
    }
    return -1;
}

// ---- The place, from the rest pose -------------------------------------------------------------------------------------

struct EyeFit {
    bool ok = false;    // the rule has an answer
    bool own = false;   // ... and the camera takes it (not on two legs)
    int head = -1;      // the bone
    V3 at;              // in the model: on the axis the chest turns on, at the head's height
    float ahead = 0;    // metres from there to the head, the way the chest faces
    float hips = 0;     // that axis' bone, over the ground
    uint32_t key = 0;   // this AC's: its skeleton's name, its size and those heights (never 0 when ok)
};

inline constexpr float kMostAhead = 3.0f;                     // metres: further is no head on a neck
inline constexpr float kLeastHead = 2.0f, kMostHead = 25.0f;  // metres over the ground

// `rest(i)`: bone i's place in the rest pose, in the model.
template <class Rest>
EyeFit FitEyes(const std::vector<std::string>& names, const std::vector<int16_t>& parents, const std::string& skeleton, Rest&& rest) {
    EyeFit f;
    const int head = vrik::FindBone(names, "Head"), turn = TurnBone(names, parents);
    if (head < 0 || turn < 0) return f;
    const V3 h = rest(head), t = rest(turn);
    V3 front{0, 0, -1};
    vrik::ModelAxes ax;
    if (vrik::AxesFromShoulders(rest(vrik::FindBone(names, "L_UpperArm")), rest(vrik::FindBone(names, "R_UpperArm")), &ax)) front = ax.fwd;
    const float ahead = (h.x - t.x) * front.x + (h.z - t.z) * front.z;
    if (!std::isfinite(ahead) || std::fabs(ahead) > kMostAhead || !(h.y > kLeastHead && h.y < kMostHead) || !(t.y > 0 && t.y < h.y)) return f;
    f.head = head;
    f.at = {t.x, h.y, t.z};
    f.ahead = ahead;
    f.hips = t.y;
    const Kind kind = Find(names, skeleton).kind;
    f.own = kind != Kind::Two && kind != Kind::Unknown;
    uint32_t k = 2166136261u;
    const auto add = [&](uint32_t v) { k = (k ^ v) * 16777619u; };
    for (char c : skeleton) add(static_cast<uint8_t>(c));
    add(static_cast<uint32_t>(names.size()));
    for (float v : {h.x, h.y, h.z, t.x, t.y, t.z}) {
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        add(bits);
    }
    f.key = k ? k : 1;
    f.ok = true;
    return f;
}

// ---- How low it stands -------------------------------------------------------------------------------------------------

struct Stance {
    V3 place;            // where the AC is in the world, metres
    float below = 0;     // how far its hips are under the rest pose's now, metres
    V3 head;             // the game's own pose of its head, in the model: a paused game's stands still to the bit
    bool feet = false;   // it stands on even ground, and this is this frame's pose
};

// Of all the ways it stands (at ease, ready to fire, after a landing) the tallest counts, as on two legs, where the height was
// chosen: so the camera can only rise after the first measurement, and never goes along with a crouch.
class StandWatch {
public:
    static constexpr float kTwo = 0.43f;      // metres the two-legged AC stands under its rest pose: its hips at 6.74 of 7.17 (run81),
                                              // the camera 0.77 to 0.79 over its head in runs 73 to 81, where eye_up is 0.35
    static constexpr float kStill = 0.5f;     // m/s
    static constexpr double kCalm = 0.7;      // seconds it stands still before it is believed ...
    static constexpr float kSpread = 0.15f;   // ... with its hips within this in them, metres
    static constexpr float kMost = 3.0f;      // metres: further from the rest pose is no standing (a launch, a menu's pose)
    static constexpr float kUp = 1.0f, kDown = 2.0f;  // the camera goes no further from the rest pose's head than this
    static constexpr float kRate = 0.5f;      // m/s: how fast it goes to its place
    static constexpr float kStep = 0.05f;     // metres: less is not worth a move

    // Another AC starts over; the same one again (a new sortie, a reload) keeps what was measured.
    void Of(uint32_t key) {
        if (key == key_) return;
        *this = StandWatch{};
        key_ = key;
    }

    // Once a frame. True when there is a new measurement.
    bool Tick(const Stance& s, double now) {
        const double dt = have_ ? now - last_ : 0.0;
        const bool step = have_ && dt > 0 && dt < 0.25;
        const float moved = camwrite::Len(s.place - at_);
        const bool alive = camwrite::Len(s.head - head_) > 0;
        at_ = s.place;
        head_ = s.head;
        last_ = now;
        have_ = true;
        bool fresh = false;
        if (!step || !s.feet || !std::isfinite(s.below) || std::fabs(s.below) > kMost || !(moved <= kStill * static_cast<float>(dt))) {
            calm_ = 0;
        } else {
            if (calm_ <= 0) least_ = most_ = s.below;
            least_ = std::min(least_, s.below);
            most_ = std::max(most_, s.below);
            alive_ = calm_ > 0 && (alive_ || alive);  // (the first look only starts it)
            calm_ += dt;
            if (most_ - least_ > kSpread) calm_ = 0;
            if (calm_ >= kCalm) {
                const float middle = 0.5f * (least_ + most_);
                if (alive_ && (!measured_ || middle < stands_ - kStep)) {
                    stands_ = middle;
                    measured_ = fresh = true;
                }
                calm_ = 0;
            }
        }
        if (step) down_ += std::clamp(Target() - down_, -kRate * static_cast<float>(dt), kRate * static_cast<float>(dt));
        return fresh;
    }

    uint32_t Key() const { return key_; }
    bool Measured() const { return measured_; }
    float Stands() const { return stands_; }  // metres under the rest pose
    float Target() const { return measured_ ? std::clamp(stands_ - kTwo, -kUp, kDown) : 0.0f; }
    float Down() const { return down_; }      // how far down the camera is taken now

private:
    uint32_t key_ = 0;
    bool have_ = false, measured_ = false, alive_ = false;
    V3 at_, head_;
    double last_ = 0, calm_ = 0;
    float least_ = 0, most_ = 0, stands_ = 0, down_ = 0;
};

// ---- Between the threads -------------------------------------------------------------------------------------------------

// How far down the camera is taken, from whoever sees the AC stand (body/Vrik.cpp) to whoever places its eyes (body/AcEyes.cpp):
// one word with the AC's key, so that one AC's number is never used on another.
inline std::atomic<uint64_t> g_down{0};
inline void SayDown(uint32_t key, float down) {
    uint32_t bits;
    std::memcpy(&bits, &down, sizeof(bits));
    g_down.store(static_cast<uint64_t>(key) << 32 | bits, std::memory_order_relaxed);
}
inline float DownFor(uint32_t key) {
    const uint64_t v = g_down.load(std::memory_order_relaxed);
    if (!key || static_cast<uint32_t>(v >> 32) != key) return 0;
    const uint32_t bits = static_cast<uint32_t>(v);
    float down;
    std::memcpy(&down, &bits, sizeof(down));
    return std::isfinite(down) ? std::clamp(down, -StandWatch::kUp, StandWatch::kDown) : 0.0f;
}

// The log's line for each measurement.
inline std::string StandText(const EyeFit& f, const StandWatch& w) {
    char s[320];
    std::snprintf(s, sizeof(s),
                  "legs: it stands %.2f m under its rest pose (the AC the eyes were tuned on: %.2f), its head %.2f m ahead of its hips: %s %.2f m %s",
                  w.Stands(), StandWatch::kTwo, f.ahead, f.own ? "the eyes go" : "the eyes stay as tuned; by the rule for other legs they would go",
                  std::fabs(w.Target()), w.Target() >= 0 ? "down" : "up");
    return s;
}

}  // namespace rv::legs
