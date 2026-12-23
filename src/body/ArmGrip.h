#pragma once

// How the hand holds its weapon, once and for all (docs/VRIK-V1-BUILD.md 14). Pure (no Windows or game code): arm_grip_selftest.
//
// Runs 81 to 89, the owner: "as it fires it sends the weapon to the left and breaks bones". Everything on the arm that the solver does
// not turn itself (the weapon bone, the fingers, the armour's helpers) was taken anew from the game's arrays in every frame. While
// it fires and walks the game writes only some of those bones again; the others still held ours, and stood for a pose of the game's
// from seconds before. A weapon of then against a hand of now lies metres beside it, and what was wrong went back into the arrays,
// where the game leaves a place as it finds it. The solver then put the barrel of THAT weapon on the ray: no number was off.
//
// So: a bone of the arm has ONE place in its parent, the skeleton's own (bones do not stretch), or another one when the game writes
// it there itself, look after look, while the arm is calm. The weapon and the fingers also have one turn, learned the same way for
// each weapon. Nothing of the game's firing, recoil, bracing or reloading reaches them. The helpers of the armour turn as the game
// turns them, but for the time of a shot or a reload, when they stay.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "body/VrikFrame.h"

namespace rv::vrik {

// What the caller knows of one arm this frame.
struct GripLook {
    int weapon = 0;     // the game's number of what it holds (0: nothing, or not read): another one is learned anew
    bool calm = false;  // nothing is fired, reloaded, slashed or on its way to a holster, and has not been for a moment
};

// A bone's place in its parent: the skeleton's, as long as the equipped part is where that is another length (BodyParts.h).
inline V3 OwnPlace(const BodyRig& rig, int bone) {
    const V3 rest = rig.restLocal[static_cast<size_t>(bone)].t;
    const float own = rig.partLength.empty() ? 0.0f : rig.partLength[static_cast<size_t>(bone)], length = Len(rest);
    return own > 0 && length > 1e-4f ? rest * (own / length) : rest;
}

class ArmGrip {
public:
    static constexpr int kLooks = 40;                       // equal looks, calm, until a hold is believed
    static constexpr int kSights = 8;                       // another place than the skeleton's: so often written by the game, the same each time
    static constexpr int kForget = 720;                     // ... and forgotten again when it is not seen for so many looks
    static constexpr float kSameM = 0.002f, kSameDeg = 1.0f;  // ... equal to this
    static constexpr float kPlaceM = 0.02f;                 // a value whose place is further from the bone's own is no turn to go by
    static constexpr float kFarM = 0.25f, kFarDeg = 45.0f;  // a hold further from the skeleton's is never believed
    static constexpr float kEaseSeconds = 0.1f;             // the helpers' turns

    void Reset() { *this = ArmGrip{}; }

    // `pose`: this frame's, just taken. The arm's bones get their own places, the hand its hold. `ledger`: which of the values the
    // game has written again since the last look; an old one teaches nothing.
    void Hold(const BodyRig& rig, int side, const GripLook& look, const Ledger& ledger, double now, GamePose* pose) {
        Arm& a = arm_[side];
        const std::vector<int>& loose = rig.loose[side];
        if (!rig.Usable() || !pose->ok || loose.empty()) return;
        if (a.bone.size() != loose.size()) {
            a = Arm{};
            a.bone.resize(loose.size());
            for (size_t i = 0; i < loose.size(); ++i) {
                Bone& b = a.bone[i];
                b.own = rig.restLocal[loose[i]];
                b.own.t = OwnPlace(rig, loose[i]);
                b.own.s = {1, 1, 1};
                b.hold = b.own;
            }
        }
        if (a.weapon != look.weapon) {
            a.weapon = look.weapon;
            a.group[1] = Group{};
            for (size_t i = 0; i < loose.size(); ++i) {  // the old weapon's place is not the new one's
                if (!rig.inHand[static_cast<size_t>(loose[i])]) continue;
                a.bone[i].hold.t = a.bone[i].own.t;
                if (loose[i] == rig.arm[side].weapon) a.bone[i].hold.q = a.bone[i].own.q;
            }
        }
        const float dt = a.last > 0 ? static_cast<float>(std::clamp(now - a.last, 0.0, 0.25)) : 0.0f;
        a.last = now;
        Learn(rig, side, look, ledger, *pose, 0);
        Learn(rig, side, look, ledger, *pose, 1);

        // The game's own hold against ours, for the log.
        const int gun = rig.arm[side].weapon;
        for (size_t i = 0; i < loose.size(); ++i) {
            Bone& b = a.bone[i];
            const int n = loose[i];
            const Qs& raw = pose->local[static_cast<size_t>(n)];
            const bool sound = WholeQs(raw) && Len(raw.t - b.hold.t) <= kPlaceM;
            if (n == gun) a.gameOff = std::max(a.gameOff, Len(raw.t - b.hold.t));
            if (b.turns) {
                // A solved bone: its place alone is ours to say.
            } else if (rig.inHand[static_cast<size_t>(n)]) {
                if (!a.group[1].learned && n != gun && sound) b.hold.q = QNorm(raw.q);
            } else if (sound && (look.calm || !b.seen)) {
                b.hold.q = b.seen ? Nlerp(b.hold.q, raw.q, 1.0f - std::exp(-dt / kEaseSeconds)) : QNorm(raw.q);
                b.seen = true;
            }
            Qs& to = pose->local[static_cast<size_t>(n)];
            if (!b.turns) to.q = b.hold.q;
            to.t = b.hold.t;
            to.s = {1, 1, 1};
        }
        // The arm's other bones (the shoulder joint, the forearm, the wrist) have their lengths from ArmOffsets, and no scale.
        for (int b : rig.jointTree[side]) {
            const int p = rig.parents[b];
            pose->local[static_cast<size_t>(b)].s = {1, 1, 1};
            pose->model[static_cast<size_t>(b)] = p >= 0 ? Mul(pose->model[static_cast<size_t>(p)], pose->local[static_cast<size_t>(b)]) : pose->local[static_cast<size_t>(b)];
        }
        pose->keep.resize(static_cast<size_t>(rig.n), 0);
        for (int n : loose) pose->keep[static_cast<size_t>(n)] = 1;
    }

    // A bone's place in its parent as it is held; false: not one of ours.
    bool Place(const BodyRig& rig, int bone, Qs* out) const {
        for (int side = 0; side < 2; ++side) {
            const std::vector<int>& loose = rig.loose[side];
            if (arm_[side].bone.size() != loose.size()) continue;
            for (size_t i = 0; i < loose.size(); ++i)
                if (loose[i] == bone) {
                    *out = arm_[side].bone[i].hold;
                    return true;
                }
        }
        return false;
    }

    bool Learned(int side) const { return arm_[side].group[1].learned; }
    int Weapon(int side) const { return arm_[side].weapon; }
    // How far the game's own weapon lay from its hold, at most, since the last call.
    float TakeGameOff(int side) { return std::exchange(arm_[side].gameOff, 0.0f); }
    // How far the hold is from the skeleton's own, metres and degrees (0: the skeleton's).
    QsDiff FromRest(const BodyRig& rig, int side) const {
        for (size_t i = 0; i < arm_[side].bone.size() && i < rig.loose[side].size(); ++i)
            if (rig.loose[side][i] == rig.arm[side].weapon) return Diff(arm_[side].bone[i].own, arm_[side].bone[i].hold);
        return {};
    }

private:
    struct Bone {
        Qs own, hold;        // the skeleton's; and as held
        Qs look;             // the value the present row of equal looks began with
        uint32_t took = 0;   // the ledger's count at the last look
        bool seen = false;   // `hold.q` is the game's
        bool turns = false;  // the solver turns it: only its place is held
    };
    struct Group {
        bool learned = false;
        int looks = 0;            // equal ones in a row, with every place as it is held
        int sights = 0, unseen = 0;  // another place: seen so often, and not seen again for so many looks
    };
    struct Arm {
        std::vector<Bone> bone;  // rig.loose's
        Group group[2];          // 0: the arm's own, by its place; 1: what is in the hand, by place and turn
        int weapon = 0;
        double last = 0;
        float gameOff = 0;
    };

    // One more look at the bones of a group. All of them must be the game's own fresh value, whole, near the skeleton's, and the same
    // as in the looks before.
    void Learn(const BodyRig& rig, int side, const GripLook& look, const Ledger& ledger, const GamePose& pose, int group) {
        Arm& a = arm_[side];
        Group& g = a.group[group];
        const std::vector<int>& loose = rig.loose[side];
        const ArmBones& arm = rig.arm[side];
        bool good = look.calm, same = true, sameTurns = true, fresh = true, placed = true;
        for (size_t i = 0; i < loose.size(); ++i) {
            const int n = loose[i];
            if ((rig.inHand[static_cast<size_t>(n)] != 0) != (group == 1)) continue;
            Bone& b = a.bone[i];
            b.turns = n == arm.upper || n == arm.fore || n == arm.wrist || n == arm.hand;
            const Qs& raw = pose.local[static_cast<size_t>(n)];
            // The ledger has a value of the game's for a bone that holds ours: new only when its count has moved on.
            const Kept* k = ledger.Live(Array::Local, n);
            const bool written = !k || k->took != b.took;
            b.took = k ? k->took : 0;
            const QsDiff off = Diff(b.own, raw), now = Diff(b.look, raw), hold = Diff(b.hold, raw);
            const bool turn = group == 1;
            good = good && WholeQs(raw) && off.metres <= kFarM && (n != arm.weapon || off.radians <= kFarDeg * kRad);
            sameTurns = sameTurns && (!turn || now.radians <= kSameDeg * kRad);
            same = same && now.metres <= kSameM;
            placed = placed && hold.metres <= kSameM;
            // Not written again, but what is held already: it says nothing new, and nothing against it.
            fresh = fresh && (written || (hold.metres <= kSameM && (!turn || hold.radians <= kSameDeg * kRad)));
        }
        if (g.learned) return;
        if (!good) {
            g = Group{};
            return;
        }
        if (!fresh) return;
        const auto begin = [&] {
            for (size_t i = 0; i < loose.size(); ++i)
                if ((rig.inHand[static_cast<size_t>(loose[i])] != 0) == (group == 1)) a.bone[i].look = pose.local[static_cast<size_t>(loose[i])];
        };
        if (placed && !g.sights) {
            if (!g.looks || !same || !sameTurns) {
                begin();
                g.looks = 0;
            }
            if (++g.looks < kLooks) return;
        } else if (placed) {
            // The game mostly writes a bone's turn and leaves its place as it finds it, and it finds ours: nothing against the other place.
            if (++g.unseen > kForget) g = Group{};
            return;
        } else {
            if (!g.sights || !same || !sameTurns) {
                begin();
                g.sights = 0;
            }
            g.looks = g.unseen = 0;
            if (++g.sights < kSights) return;
        }
        g.learned = true;
        for (size_t i = 0; i < loose.size(); ++i) {
            if ((rig.inHand[static_cast<size_t>(loose[i])] != 0) != (group == 1)) continue;
            Bone& b = a.bone[i];
            b.hold.t = b.look.t;
            if (group == 1) b.hold.q = QNorm(b.look.q);
        }
    }

    Arm arm_[2];
};

// ---- What is drawn ------------------------------------------------------------------------------------------------------------

// The hand and what it holds as they stand in the pose's model array, against the hold: whatever the solve believes, a gun beside
// its hand is seen here. The most since the last Take().
struct GripSeen {
    int looks = 0;
    float gunM = 0, gunDeg = 0;  // the weapon from its place in the hand
    float bonesM = 0;            // any other bone of the hand or the arm from its place on the one it hangs from
    int bone = -1;               // ... and which
};
inline void LookAtGrip(const BodyRig& rig, int side, const ArmGrip& grip, const std::vector<Qs>& model, GripSeen* s) {
    if (!rig.Usable() || model.size() != static_cast<size_t>(rig.n)) return;
    ++s->looks;
    for (int n : rig.loose[side]) {
        const int p = rig.parents[n];
        if (p < 0) continue;
        Qs hold = rig.restLocal[static_cast<size_t>(n)];  // (nothing is held yet, or `grip game`)
        grip.Place(rig, n, &hold);
        const Qs now = LocalFromModel(model[static_cast<size_t>(p)], model[static_cast<size_t>(n)]);
        const float m = Len(now.t - hold.t);
        if (n == rig.arm[side].weapon) {
            s->gunM = std::max(s->gunM, m);
            s->gunDeg = std::max(s->gunDeg, QAngle(now.q, hold.q) / kRad);
        } else if (m > s->bonesM) {
            s->bonesM = m;
            s->bone = n;
        }
    }
}

}  // namespace rv::vrik
