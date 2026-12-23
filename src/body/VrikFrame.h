#pragma once

// The VRIK body, one answer per game frame (docs/VRIK-V1-BUILD.md 12): the game's pose taken once, whole, at
// the camera write; the chest and both arms solved once from it; the same bytes put back wherever and as often
// as the game overwrites them. Pure (no Windows or game code): vrik_frame_selftest replays run51's failure.
//
// run51 (2026-12-22, the owner: "the hands and arms spin like crazy") solved again at every write of the
// game's, from whatever the arrays held at that moment: half-blended samples, our own last answer, or both.
//
// - BodyRig: what never changes for a skeleton: the trees, the hinges, the chest's front, the rest pose.
// - TakePose: the game's own pose for this frame, or no (a torn look). Bones that hold ours come from the ledger.
// - BodySolver: the pose with the player's chest and arms in it, and everything that must be continuous.
// - ApplySolution: the answer into the arrays' bytes; never solves.
//
// Three frames of reference. MODEL: the pose's own; this skeleton looks along -Z and has its left at +X, and
// the physics body's rotation carries it into the world as it is, so that rotation's +Z is the AC's BACK
// (run51: within 30 degrees of opposite the chase camera in 82 % of all seconds, and the picture shows the AC from
// behind). VIEW: the head camera's yaw base, where the player's hands are. CHEST: the turned chest's own axes.
// Whatever must be smooth is kept smooth in VIEW: the body turning under the player is no motion of the arms.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "aim/BarrelAim.h"
#include "body/VrikMath.h"
#include "body/VrikPlan.h"
#include "body/VrikSolution.h"
#include "body/WeaponWeight.h"

namespace rv::vrik {

// ---- The skeleton ------------------------------------------------------------------------------------------------

inline constexpr float kMostPalm = 1.5f;  // metres from the hand bone: a weapon bone further out is not in the hand
// A chain bone longer than kChainM at rest and outside this share of that length is a torn look (TakePose).
inline constexpr float kChainM = 0.5f, kChainLeast = 0.5f, kChainMost = 1.45f;

struct BodyRig {
    int n = 0;
    std::vector<int16_t> parents;
    std::vector<int> order;                  // every bone, parents before children
    std::vector<Qs> restLocal, restModel;
    ArmBones arm[2];
    int head = -1;
    int spine = -1;                          // the bone the chest turns at, with everything above it (-1: none)
    int chest = -1;                          // the bone that carries the shoulders (Spine1)
    std::vector<int> armTree[2], torsoTree;  // parents before children
    std::vector<int> carriers;               // what turns the shoulders: the bones from the chest's turn to both upper arms, without either
    std::vector<int> jointTree[2];           // from the shoulder joint on (the arm with what it hangs from)
    std::vector<int> loose[2];               // its bones whose place in their parent is fixed (body/ArmGrip.h): all but the three ArmOffsets knows
    std::vector<uint8_t> inHand;             // 1: it hangs from a Hand bone: the weapon, the fingers
    V3 palm[2];                              // the grip of the gun in the hand bone's frame: where the player's hand is
    V3 fingersOwn[2], acrossOwn[2];          // the hand's own directions in that frame (HandAxes)
    bool haveAxes[2] = {};
    std::vector<uint8_t> need;               // 1: must be known, 2: the arms hang from it or it is their chain
    std::vector<uint8_t> hips;               // 1: it carries the chest (the bone the chest turns at, and what that hangs from)
    int needed = 0;
    std::vector<float> partLength;           // a chain bone's own length where it is not the rest pose's (body/BodyParts.h; empty or 0: it is)
    V3 front{0, 0, -1};                      // the model's front, from the rest pose's shoulders
    float frontYaw = kPi;                    // its yaw in model space
    V3 hinge[2];                             // the elbow's hinge in the upper arm's own frame
    V3 coneLocal[2];                         // the rest upper arm's direction in the shoulder joint's frame
    int coneBone[2] = {-1, -1};
    // Why no arms can be put on it ("": they can): in a few words that stay, and all of it with the names and the numbers.
    const char* why = "no skeleton was looked at yet";
    std::string whyAll = why;

    bool Usable() const { return n > 0 && n <= kMostBones && arm[0].Usable() && arm[1].Usable() && head >= 0; }
};

// The elbow's hinge from the rest pose: the axis of the upper arm's frame nearest the bent elbow's; +Y (what
// the live arms show in every pose, both sides, run51; Genkō's skeleton has the same) when the rest arm is
// too straight to tell.
inline V3 RestHinge(const std::vector<Qs>& rest, const ArmBones& a) {
    const V3 u = rest[a.fore].t - rest[a.upper].t, f = rest[a.wrist].t - rest[a.fore].t;
    V3 h = Cross(u, f);
    if (!(Len(h) > std::sin(15 * kRad) * Len(u) * Len(f)) || !Unit(&h)) return {0, 1, 0};
    h = Rot(QConj(rest[a.upper].q), h);
    const float x = std::fabs(h.x), y = std::fabs(h.y), z = std::fabs(h.z);
    if (y >= x && y >= z) return {0, h.y < 0 ? -1.0f : 1.0f, 0};
    if (x >= z) return {h.x < 0 ? -1.0f : 1.0f, 0, 0};
    return {0, 0, h.z < 0 ? -1.0f : 1.0f};
}

// What an arm lacks ("": nothing): FindArm's rule (body/VrikMath.h) in words.
inline std::string ArmLacks(const std::vector<std::string>& names, const std::vector<int16_t>& parents, int side) {
    const std::string p = side == 0 ? "L_" : "R_";
    const int upper = FindBone(names, p + "UpperArm"), fore = FindBone(names, p + "ForeArm"), hand = FindBone(names, p + "Hand");
    if (upper < 0) return "no " + p + "UpperArm";
    if (fore < 0) return "no " + p + "ForeArm";
    if (hand < 0) return "no " + p + "Hand";
    if (!IsUnder(parents, fore, upper)) return p + "ForeArm does not hang from " + p + "UpperArm";
    if (!IsUnder(parents, hand, fore)) return p + "Hand does not hang from " + p + "ForeArm";
    return FindArm(names, parents, side).Usable() ? "" : p + "Wrist is not between " + p + "ForeArm and " + p + "Hand";
}

// Each reason for itself: run90's log named four at once, and the one it was could only be guessed from the bone count.
inline void SayWhyNot(const std::vector<std::string>& names, const std::vector<int16_t>& parents, BodyRig* r) {
    r->why = "";
    r->whyAll.clear();
    const auto add = [&](const char* why, const std::string& all) {
        if (!r->why[0]) r->why = why;
        r->whyAll += (r->whyAll.empty() ? "" : "; ") + all;
    };
    if (r->n > kMostBones)
        add("the skeleton has more bones than there is room for", "it has " + std::to_string(r->n) + " bones, and there is room for " + std::to_string(kMostBones));
    if (r->head < 0) add("the skeleton has no Head bone", "it has no Head bone");
    for (int side = 0; side < 2; ++side) {
        const std::string lacks = ArmLacks(names, parents, side);
        if (!lacks.empty()) add(side == 0 ? "the skeleton has no whole left arm" : "the skeleton has no whole right arm", std::string(side == 0 ? "its left" : "its right") + " arm is not whole: " + lacks);
    }
}

inline BodyRig MakeBodyRig(const std::vector<std::string>& names, const std::vector<int16_t>& parents, const std::vector<Qs>& rest) {
    BodyRig r;
    const int n = static_cast<int>(std::min({names.size(), parents.size(), rest.size()}));
    if (n <= 0 || static_cast<size_t>(n) != parents.size()) {
        r.why = parents.empty() ? "the skeleton has no bones" : "the skeleton's rest pose or its bones' names could not be read";
        r.whyAll = "of its " + std::to_string(parents.size()) + " bones the rest pose has " + std::to_string(rest.size()) + ", and " + std::to_string(names.size()) + " have a name";
        return r;
    }
    r.parents = parents;
    r.restLocal.assign(rest.begin(), rest.begin() + n);
    r.restModel.resize(static_cast<size_t>(n));
    std::vector<int> depth(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        if (!ModelFromLocal(r.restLocal, parents, i, &r.restModel[i])) {  // a loop or a bad parent
            BodyRig none;
            none.why = "the skeleton's bones are no tree";
            none.whyAll = "bone " + std::to_string(i) + " of its " + std::to_string(n) + " hangs from no other, or from itself";
            return none;
        }
        for (int p = parents[i]; p >= 0; p = parents[p]) ++depth[i];
        r.order.push_back(i);
    }
    std::stable_sort(r.order.begin(), r.order.end(), [&](int x, int y) { return depth[x] < depth[y]; });
    r.n = n;
    r.head = FindBone(names, "Head");
    for (int side = 0; side < 2; ++side) r.arm[side] = FindArm(names, parents, side);
    SayWhyNot(names, parents, &r);
    if (!r.Usable()) return r;
    auto tree = [&](int root) {
        std::vector<int> t;
        for (int i : r.order)
            if (IsUnder(parents, i, root)) t.push_back(i);
        return t;
    };
    // The waist: the lowest bone both arms hang from and the legs do not. In the AC's skeletons (run32's lists)
    // the legs are under Pelvis < Root, and the body part beside them: Spine < BD_Root < Root_Rot_XYZ < Root.
    const int pelvis = FindBone(names, "Pelvis");
    for (const char* name : {"Spine", "BD_Root", "SpineLink", "Spine1"}) {
        const int b = FindBone(names, name);
        if (b < 0 || !IsUnder(parents, r.arm[0].upper, b) || !IsUnder(parents, r.arm[1].upper, b)) continue;
        if (pelvis >= 0 && IsUnder(parents, pelvis, b)) continue;
        r.spine = b;
        break;
    }
    if (r.spine >= 0) {
        r.torsoTree = tree(r.spine);
        const int c = FindBone(names, "Spine1");
        r.chest = c >= 0 && IsUnder(parents, c, r.spine) ? c : r.spine;
        for (int i : r.torsoTree)
            if (i != r.spine && ((i != r.arm[0].upper && IsUnder(parents, r.arm[0].upper, i)) || (i != r.arm[1].upper && IsUnder(parents, r.arm[1].upper, i))))
                r.carriers.push_back(i);
    }
    r.need.assign(static_cast<size_t>(n), 0);
    auto line = [&](int from) {
        for (int b = from; b >= 0; b = parents[b]) r.need[b] = 2;
    };
    for (int b : r.torsoTree) r.need[b] = 1;
    line(r.head);
    r.hips.assign(static_cast<size_t>(n), 0);
    for (int b = r.spine; b >= 0; b = parents[b]) r.hips[b] = 1;
    ModelAxes ax;
    if (AxesFromShoulders(r.restModel[r.arm[0].upper].t, r.restModel[r.arm[1].upper].t, &ax)) {
        r.front = ax.fwd;
        r.frontYaw = std::atan2(ax.fwd.x, ax.fwd.z);
    }
    for (int side = 0; side < 2; ++side) {
        const ArmBones& a = r.arm[side];
        r.armTree[side] = tree(a.upper);
        r.jointTree[side] = tree(a.joint >= 0 && IsUnder(parents, a.upper, a.joint) ? a.joint : a.upper);
        r.inHand.resize(static_cast<size_t>(n), 0);
        for (int b : r.jointTree[side]) {
            if (b != r.jointTree[side].front() && b != a.fore && b != a.wrist) r.loose[side].push_back(b);
            if (b != a.hand && IsUnder(parents, b, a.hand)) r.inHand[static_cast<size_t>(b)] = 1;
        }
        {
            // The hand bone is the wrist; a hand holds its gun by the weapon bone, 0.64 m on (0.573, 0.212, 0.175 live).
            const Qs& hand = r.restModel[a.hand];
            const Quat own = QConj(hand.q);
            V3 f, x;
            if (HandAxes(r.restModel, a, &f, &x)) {
                r.haveAxes[side] = true;
                r.fingersOwn[side] = Rot(own, f);
                r.acrossOwn[side] = Rot(own, x);
            }
            if (a.weapon >= 0) r.palm[side] = Rot(own, r.restModel[a.weapon].t - hand.t);
            else if (a.finger[2][0] >= 0) r.palm[side] = Rot(own, r.restModel[a.finger[2][0]].t - hand.t) * 0.5f;
            if (!(Len(r.palm[side]) < kMostPalm)) r.palm[side] = {};
        }
        for (int b : r.armTree[side]) r.need[b] = 1;
        r.hinge[side] = RestHinge(r.restModel, a);
        const int frame = a.joint >= 0 ? a.joint : a.clavicle;
        V3 dir = r.restModel[a.fore].t - r.restModel[a.upper].t;
        if (frame >= 0 && Unit(&dir)) {
            r.coneLocal[side] = Rot(QConj(r.restModel[frame].q), dir);
            r.coneBone[side] = frame;
        }
    }
    for (int side = 0; side < 2; ++side) line(r.arm[side].hand);
    for (uint8_t v : r.need) r.needed += v ? 1 : 0;
    return r;
}

// ---- The game's pose for this frame ----------------------------------------------------------------------------------

struct GamePose {
    bool ok = false;
    const char* why = "";   // when not ok (a constant)
    int bone = -1;          // the bone that gave it away
    uint64_t frame = 0;
    double at = 0;          // seconds, when it was read
    int apart = 0;          // leg bones that stand in the model array where the local one does not put them
    float hipsApart = 0;    // ... and by how many metres the hips do (the most one of them)
    std::vector<Qs> local, model;
    std::vector<uint8_t> keep;  // 1: `local` is ours for this bone (body/ArmGrip.h), and goes into the game's array with every answer
};

// How far a bone that carries the chest may be from its parent, over its length at rest: a tank's hips are 2 m up at rest, a
// two-legged AC's 6.65 m, and it crouches to 3.26 m for the launch [live, run32].
inline constexpr float kHipsMove = 8.0f;

// The game's own pose out of the arrays' bytes (`local` empty: the skeleton has only the model array). A bone
// that holds ours gives the game's value the ledger kept; when that was caught half-blended, the last whole
// pose's. Refused, with `out` not ok, when the look is torn: a chain bone that is not a whole transform, more
// than a tenth of the others not whole, or two arrays that are not one pose. A bone's length is a coarse test only
// (half to one and a half times the rest pose's): the equipped parts decide it, not the skeleton's rest pose. What carries
// the chest goes up and down with the legs instead, by metres (kHipsMove).
//
// `footing`: on uneven ground the game sets the feet down in the model array alone, legs and hips, for as long as the AC stands
// there. That is no torn look. It was taken for one until run81: everything above the hips is ours by then, so the legs were all
// that was left to ask; a quarter of a second later the arms went to the game's, the game's own upper body then agreed, they
// came back, and so on, once to twice a second. So the legs are not asked, and the hips are where they are drawn.
//
// `mixed`: as until run89, a bone whose two arrays disagree got its place from the model values of itself and its parent, also when
// those were kept by the ledger. They may be seconds apart: the game writes some bones of an arm again and leaves others (it does
// when it fires on the move), and a weapon of then against a hand of now lay metres beside it (docs/VRIK-V1-BUILD.md 14).
inline bool TakePose(const BodyRig& rig, const std::vector<uint8_t>& model, const std::vector<uint8_t>& local, const Ledger& ledger,
                     const GamePose* last, GamePose* out, bool footing = true, bool mixed = false) {
    out->ok = false;
    out->keep.clear();
    out->bone = -1;
    out->apart = 0;
    out->hipsApart = 0;
    const size_t n = static_cast<size_t>(rig.n), size = n * kQs;
    if (!rig.Usable() || model.size() < size || (!local.empty() && local.size() < size)) {
        out->why = "the arrays are not the skeleton's";
        return false;
    }
    if (last && (!last->ok || last->local.size() != n)) last = nullptr;
    std::vector<Qs> m(n), l(n);
    std::vector<uint8_t> whole(n, 1), ours(n, 0);
    auto value = [&](Array a, const std::vector<uint8_t>& bytes, int i, bool* mine) {
        const Kept* k = ledger.Live(a, i);
        *mine = k != nullptr;
        if (k && !k->sane) whole[i] = 0;
        return body::LoadQs(k ? k->game : bytes.data() + static_cast<size_t>(i) * kQs);
    };
    for (int i : rig.order) {
        bool mineModel = false, mineLocal = false;
        m[i] = value(Array::Model, model, i, &mineModel);
        const int p = rig.parents[i];
        if (local.empty()) l[i] = p >= 0 ? LocalFromModel(m[p], m[i]) : m[i];
        else {
            whole[i] = 1;  // the model value's soundness is the agreement test's, below
            l[i] = value(Array::Local, local, i, &mineLocal);
        }
        if (!WholeQs(l[i])) whole[i] = 0;
        if (rig.need[i] == 2) {
            // The hips may slide out but have no length of their own; every other bone of the chain may be the part's own length.
            const float own = rig.partLength.empty() || rig.hips[i] ? 0.0f : rig.partLength[i];
            const float rest = own > 0 ? own : Len(rig.restLocal[i].t), now = Len(l[i].t);
            if (rig.hips[i] ? now > rest + kHipsMove : rest > kChainM && (now < rest * kChainLeast || now > rest * kChainMost)) whole[i] = 0;
        }
        // Ours, or carried by one of ours: no witness for whether the game's two arrays agree.
        ours[i] = mineModel || mineLocal || (p >= 0 && ours[p]);
        const bool mine = local.empty() ? mineModel : mineLocal;
        const uint8_t need = rig.need[i];
        if (whole[i]) continue;
        if (need == 2 && !(mine && last)) {
            out->why = "a bone of the arms' chain is not a whole transform (the game was writing)";
            out->bone = i;
            return false;
        }
        l[i] = last ? last->local[i] : rig.restLocal[i];
    }
    int torn = 0;
    for (int i = 0; i < rig.n; ++i) {
        if (whole[i] || !rig.need[i] || ledger.Live(local.empty() ? Array::Model : Array::Local, i)) continue;
        ++torn;
        out->bone = i;
    }
    if (torn * 10 > rig.needed) {
        out->why = "too many bones are not whole transforms (the game was writing)";
        return false;
    }
    if (!local.empty()) {
        int checked = 0, agree = 0;
        for (int i = 0; i < rig.n; ++i) {
            const int p = rig.parents[i];
            if (!whole[i]) continue;
            const QsDiff d = Diff(p >= 0 ? Mul(m[p], l[i]) : l[i], m[i]);
            const bool same = d.metres < 0.02f && d.radians < 1.0f * kRad;
            if (footing && (!rig.need[i] || (rig.hips[i] && i != rig.spine))) {
                if (same || ours[i]) continue;
                if (!rig.need[i]) {
                    ++out->apart;
                } else if (WholeQs(m[i]) && (p < 0 || WholeQs(m[p]))) {
                    out->hipsApart = std::max(out->hipsApart, d.metres);
                    l[i] = p >= 0 ? LocalFromModel(m[p], m[i]) : m[i];
                }
                continue;
            }
            if (!ours[i]) {
                ++checked;
                if (same) ++agree;
                else out->bone = i;
            }
            // A bone the game places in the model array alone (a weapon bone stood 4.5 m from its local place in
            // three of run51's looks): it keeps that place against its parent.
            if (!same && p >= 0 && rig.need[i] == 1 && (mixed || !ours[i]) && WholeQs(m[i]) && WholeQs(m[p])) {
                const Kept *a = ledger.Live(Array::Model, i), *b = ledger.Live(Array::Model, p);
                if ((!a || a->sane) && (!b || b->sane)) l[i] = LocalFromModel(m[p], m[i]);
            }
        }
        if (checked >= 4 && agree * 10 < checked * 9) {
            out->why = "the local and the model array are not one pose (the game was between them)";
            return false;
        }
    }
    // None of the upper body's bones is scaled when the game is done [live, run58: 3534 looks]. The hundredth that passes for whole
    // came back a little larger every time it went through the arrays (runs 65 to 82).
    if (!mixed)
        for (int i = 0; i < rig.n; ++i)
            if (rig.need[i]) l[i].s = {1, 1, 1};
    out->bone = -1;
    out->local.swap(l);
    out->model.resize(n);
    for (int i : rig.order) {
        const int p = rig.parents[i];
        out->model[i] = p >= 0 ? Mul(out->model[p], out->local[i]) : out->local[i];
    }
    out->why = "";
    out->ok = true;
    return true;
}

// The arms' own offsets (the forearm in the upper arm, the wrist in the forearm), kept from before arm_length and
// arm_stretch moved them. The game often writes only a bone's turn and leaves its place: ours stays behind, byte
// different from what we wrote, so the ledger takes it for the game's and the arm would be made longer again on top
// of itself (run64: 1.1, 1.21 and 1.33 times, changing from frame to frame). They are lengths of the equipped parts
// and do not change in play (run63: 2.594 to 2.596 m in 744 looks).
class ArmOffsets {
public:
    static constexpr float kSameM = 0.0005f;
    static constexpr float kOursShare = 0.01f;  // of its length: so near a place we wrote is ours (Wrote)
    static constexpr int kLooks = 5;          // a new length is believed after this many equal looks in a row
    static constexpr int kLongLooks = 60;     // ... a longer one after so many
    static constexpr double kGone = 1.0;      // seconds after the last longer arm until every length is the game's again

    void Reset() {
        for (auto& arm : own_)
            for (Own& o : arm) {
                o.looks = 0;
                o.have = false;
            }
        asked_ = false;
        last_ = 0;
    }

    // `pose`: this frame's, just taken; its arms get their own offsets back. True when one had ours in it.
    bool Hold(const BodyRig& rig, const Config& c, double now, GamePose* pose) {
        if (!rig.Usable() || !pose->ok) return false;
        const bool ask = c.armLength != 1.0f || c.armStretch > 0 || c.freeReach;
        if (ask) {
            asked_ = true;
            last_ = now;
        } else if (asked_ && now - last_ > kGone) {
            asked_ = false;
        }
        bool any = false;
        for (int side = 0; side < 2; ++side) {
            const int joint = rig.jointTree[side].empty() ? -1 : rig.jointTree[side][0];
            const int bone[kOwn] = {rig.arm[side].fore, rig.arm[side].wrist, joint};
            bool mine = false;
            for (int k = 0; k < kOwn; ++k) {
                if (bone[k] < 0) continue;
                Own& o = own_[side][k];
                V3& t = pose->local[static_cast<size_t>(bone[k])].t;
                if (o.looks && Len(t - o.seen) < kSameM) ++o.looks;
                else o.looks = 1;
                o.seen = t;
                // Ours is never shorter than the game's while arm_length is 1 or more, so a shorter one is the game's.
                // (The shoulder joint is moved any way: its place is the one from before.) What we did not write, and stands long
                // enough, is the game's too: another arm part, longer than the one before.
                const bool ownNow = !asked_ || (k < 2 && c.armLength >= 1.0f && Len(t) < Len(o.t));
                const bool another = told_ && o.looks >= kLongLooks && !Wrote(o, t);
                if (!o.have || (o.looks >= kLooks && ownNow) || another) {
                    // The very first look may have ours in it already: the AC was found again in the same arrays. But as the
                    // arms fade out ours comes down to the arm's own length: what is still as long as it was before is the game's.
                    const V3 rest = rig.restLocal[bone[k]].t;
                    const bool before = Len(t - o.t) < Slack(o.t) && !Wrote(o, t, true);
                    o.t = !o.have && told_ && Wrote(o, t) && !before && Len(t - rest) > 0.001f ? rest : t;
                    o.have = true;
                }
                if (!asked_ || Len(t - o.t) < kSameM) continue;
                t = o.t;
                mine = true;
            }
            if (!mine) continue;
            any = true;
            for (int i : rig.jointTree[side]) {
                const int p = rig.parents[i];
                if (p >= 0) pose->model[i] = Mul(pose->model[p], pose->local[i]);
            }
        }
        return any;
    }

    // What was just put into the pose for these bones (their places in their parents), kept through Reset: what the game leaves
    // standing is one of the last few of these, or nearly (Wrote). Without a word of it the lengths are judged as before.
    void Told(const BodyRig& rig, const std::vector<Qs>& posed) {
        if (!rig.Usable() || posed.size() != static_cast<size_t>(rig.n)) return;
        told_ = true;
        for (int side = 0; side < 2; ++side) {
            const int bone[kOwn] = {rig.arm[side].fore, rig.arm[side].wrist, rig.jointTree[side].empty() ? -1 : rig.jointTree[side][0]};
            for (int k = 0; k < kOwn; ++k) {
                if (bone[k] < 0 || rig.parents[bone[k]] < 0) continue;
                Own& o = own_[side][k];
                o.wrote[o.writes++ % kWrites] = LocalFromModel(posed[rig.parents[bone[k]]], posed[bone[k]]).t;
            }
        }
    }

private:
    static constexpr int kWrites = 16;
    struct Own {
        V3 t, seen;
        int looks = 0;
        bool have = false;
        V3 wrote[kWrites];
        uint32_t writes = 0;
    };
    // Ours is left standing a little changed: run65 had 2.860 and 2.558 m where we wrote 2.853 and 2.552. With half a millimetre to
    // spare it was taken for another, longer part and made longer again: 1.21 times the arm (run65; run80 for 179 s, run81).
    static float Slack(V3 t) { return std::max(kSameM, kOursShare * Len(t)); }
    static bool Wrote(const Own& o, V3 t, bool exact = false) {
        for (uint32_t i = 0; i < std::min<uint32_t>(o.writes, kWrites); ++i)
            if (Len(o.wrote[i] - t) < (exact ? kSameM : Slack(o.wrote[i]))) return true;
        return false;
    }
    static constexpr int kOwn = 3;  // the forearm's, the wrist's, the shoulder joint's
    Own own_[2][kOwn];
    bool asked_ = false;
    bool told_ = false;
    double last_ = 0;
};

// ---- The solve ----------------------------------------------------------------------------------------------------------

inline constexpr float kTiltSeconds = 0.1f;             // the chest's own lean, from the game, evened out over this
inline constexpr float kEyeSeconds = 0.5f;              // the eyes' place in the model: the camera does not bob with the walk
inline constexpr float kMostEyeForward = 1.5f;          // metres: an eye_forward past this is a debugging view
inline constexpr float kSoftShare = 0.07f;              // of the arm: where a reach starts to ease (SoftReach)
// How many times its own length an arm stretches (arm_stretch) for a hand `dist` from its shoulder: 1 until the reach
// starts to ease, then evenly up to the whole stretch at the farthest reach, so the elbow straightens as it grows.
inline float ArmGrowth(float dist, float own, float whole, float stretch) {
    const float from = own * (1.0f - kSoftShare);
    if (!(stretch > 0) || !(whole > from) || !(dist > from)) return 1.0f;
    return 1.0f + stretch * std::min((dist - from) / (whole - from), 1.0f);
}
// ---- `reach free`: the hand is on its goal, always, and the body gives way (docs/VRIK-V1-BUILD.md 13) ---------------------
//
// In this order as the hand goes out: the shoulder joint reaches (ShoulderGive), the chest leans (BodySolver::Lean), and what
// is left the arm grows by, upper arm and forearm alike (FreeGrowth), so that it never comes quite straight and never falls
// short. Each starts gently before the one ahead of it is used up. A hand close to the shoulder pushes the shoulder back.
inline constexpr float kGiveFrom = 0.88f;       // of the arm's reach: from here on the shoulder comes along
inline constexpr float kGiveShare = 0.6f;       // ... by this much of the way at first
inline constexpr float kLeanFrom = 0.92f;       // of the reach, after the shoulder: from here on the chest leans
inline constexpr float kLeanSeconds = 0.12f;    // the lean is evened out over this; the arm makes up for it in every frame
inline constexpr float kMostGrowth = 1.6f;      // past this the hand is nowhere a person's can be (a controller left on a desk)
inline constexpr float kFoldedDeg = 8.0f;       // the elbow's least angle then (20 deg was tried: the arm's snaps with a hand at
                                                // the shoulder stayed, and the joint went out 0.9 m instead of 0.4)
inline constexpr float kAimSeconds = 0.2f;       // the hand turns from its grip to the controller's ray in this time as it takes a gun, and
                                                // back as it lets go: up to 94 degrees, and no joint speed holds it any more
inline constexpr float kFoldedRoom = 1.15f;     // of the reach at that angle: closer than this the shoulder goes back

// How far the shoulder joint goes toward a goal `d` from it (negative: away from it). `least` and `reach`: the arm's
// reach folded and straight; `most`: the farthest the joint goes out.
inline float ShoulderGive(float d, float least, float reach, float most) {
    const float close = least * kFoldedRoom, from = reach * kGiveFrom;
    if (d < close) return d - close;
    if (!(d > from) || !(most > 1e-4f)) return 0.0f;
    return most * (1.0f - std::exp(-kGiveShare * (d - from) / most));
}
// How many times longer an arm of `reach` gets for a goal `d` away: so much that the elbow opens as the old eased reach
// opened it (SoftReach: ever straighter, never quite), with the hand exactly on the goal.
inline float FreeGrowth(float d, float reach) {
    const float eased = SoftReach(d, reach, kSoftShare * reach);
    return eased > 1e-3f ? std::clamp(d / eased, 1.0f, kMostGrowth) : 1.0f;
}

inline constexpr float kElbowSpeed = 360 * kRad;        // the elbow's fastest turn about the reach

struct SolveInput {
    uint64_t frame = 0;
    double now = 0;                  // seconds
    const GamePose* pose = nullptr;  // the newest whole pose (its own time says how old it is)
    bool haveView = false;           // yawRad was read this frame
    float yawRad = 0;                // the view's base in model space: its yaw minus the physics body's
    float eyeForward = 0;            // the head camera ahead of the Head bone, along the view's base, AC metres
    bool haveHead = false;
    stereo::Pose ref, head;          // OpenXR LOCAL: the view base's reference, the headset now (with `haveEye`: the camera's)
    bool haveEye = false;            // the camera's own eye of this frame (camwrite::DrawnEye, EyeInModel):
    V3 eye;                          // ... between the two eyes, in the model, with that head's movement in it
    bool hand[2] = {};
    stereo::Pose grip[2];
    bool aiming[2] = {};             // `aim` is there (the controller's aim pose: -Z ahead, +Y up)
    stereo::Pose aim[2];
    bool empty[2] = {};              // no weapon in that hand (carry/CarryPose.h, body/BodyParts.h): it lies as the grip is held
    bool leave[2] = {};              // that arm is left to the game (body/BodyParts.h ArmJudge): its fade runs out
    Quat lean;                       // the physics body's whole rotation undone after its yaw (identity: it stands upright)
    float curl[2] = {};              // the triggers, 0..1 (fingers on)
    void (*pullGoal)(int side, HandGoal* goal) = nullptr;  // reloads by hand: the goal eased to a magazine well (reload/Reload.h)
    // Steady hands and the weapon's weight (body/WeaponWeight.h); nullptr: the arms follow the hands as they come. `grip` and `aim`
    // stay the real hand; `handClock`: seconds, when it was looked at.
    const heft::Config* feel = nullptr;
    heft::Load load[2];
    double handClock = 0;
};

// A place in the world in the model of an AC that stands at `at`: the camera's eye as the arms need it. Both are of the
// same camera write, so 300 m/s and a turning or leaning body are out of it.
inline V3 EyeInModel(const body::Xf& at, V3 world) { return body::ToLocalDir(at, world - at.t); }
// The rotation of a rigid matrix.
inline Quat TurnOf(const body::Xf& at) { return FromAxes(at.r0, at.r1, at.r2); }

struct ArmReport {
    bool on = false, hand = false, posed = false;
    HandGoal goal;       // model space; `grip`: where the HAND BONE should be
    V3 palm;             // ... and where the player's own hand is, model space (`hand palm`: the gun's grip goes there)
    V3 palmInHand;       // the point that goes there, in the hand bone's frame (0: the bone itself)
    float give = 0;      // how far the shoulder joint went along (negative: back), metres
    ArmSolved solved;
    float scale = 0, fade = 0;
    float longer = 1;    // the arm against the game's (arm_length, arm_stretch)
    float whole = 0;     // the farthest it reaches with both, shoulder to grip, metres
    float miss = 0;      // the posed hand to the goal, metres (`hand palm`: the gun's grip to the player's hand)
    // The gun, as posed.
    bool aimed = false;  // the barrel follows the controller's aim ray
    float offDeg = 0;    // the posed barrel from the ray asked for
    float bendDeg = 0;   // the ray asked for from the forearm
    bool limited = false;  // the wrist limit held the barrel short of it
    float trailDeg = 0;    // the weapon's weight: so far the gun points behind the real hand (`asked for` is after it)
    V3 muzzle, barrel;   // model space; `barrel` unit
    V3 viewMuzzle, viewBarrel;  // the same in the view base's frame, from the eyes (x right, y up, z ahead)
};

struct SolveReport {
    ArmReport arm[2];
    float torsoFade = 0, twistDeg = 0, wantDeg = 0, frontDeg = 0;  // the chest's turn, asked for, the body's front in the view
    float spinDeg = 0;   // the largest turn of one posed bone since the last solve, as the player sees it
    float spinRate = 0;  // the same per second
    int spinBone = -1;
    int slowed = 0;      // bones the joint speed limit held back
    bool eyeCamera = false;  // the hands are measured from the camera's own eye
    V3 eye, eyeBone;         // the origin in use, and what `eye bone` makes of it: model space, before the head's movement
    float leanDeg = 0;   // the chest's lean after the hands
    float gameLeanDeg = 0;  // the game's own lean of it, which `upper still` leaves out
    const char* why = "";
};

class BodySolver {
public:
    void Reset() { *this = BodySolver{}; }

    // One frame. `posed`: the whole body in model space. False when nothing is posed: no whole pose or view yet,
    // or every fade is out. Nothing here is ever reset by a failure: the last goal, view and pose carry on for
    // kHoldSeconds, then the fades run out over kFadeSeconds.
    bool Step(const BodyRig& rig, const Config& c, const SolveInput& in, std::vector<Qs>* posed, SolveReport* rep) {
        *rep = SolveReport{};
        const float dt = have_ ? static_cast<float>(std::clamp(in.now - last_, 0.0, 0.25)) : 0.0f;
        const bool steady = have_ && in.now - last_ < 0.25;  // near enough to the last solve to be compared with it
        last_ = in.now;
        have_ = true;
        if (!rig.Usable() || !in.pose || !in.pose->ok) {
            rep->why = "no whole pose of the game's yet";
            return false;
        }
        if (in.haveView) {
            yaw_ = in.yawRad;
            haveYaw_ = true;
        }
        if (in.haveHead) {
            ref_ = in.ref;
            head_ = in.head;
            haveHead_ = true;
        }
        if (!haveYaw_ || !haveHead_) {
            rep->why = haveYaw_ ? "no head pose or no head reference yet" : "the view's or the body's yaw was not read yet";
            return false;
        }
        const bool fresh = in.now - in.pose->at <= kHoldSeconds;
        const bool good = fresh && in.haveView && in.haveHead;
        if (!fresh) rep->why = "no whole pose of the game's for a quarter of a second";
        else if (!good) rep->why = "the view or the head was not read";

        local_ = in.pose->local;
        *posed = in.pose->model;
        std::vector<Qs>& m = *posed;
        const Quat view = AxisAngle({0, 1, 0}, yaw_);
        step_ = {view, dt, steady, c.jointSpeed * kRad, rep};

        // The origin of the hands: where the head camera's base sits in the model. `eye camera`: that place itself. `eye bone`
        // (until run70): a guess at it, the animated Head bone evened out over half a second, without eye_up; the animation
        // drops that bone by 1 to 4 m in a boost or a landing and the camera stays, so the hands sank below the player's.
        const V3 eye = in.pose->model[rig.head].t;
        eye_ = haveEye_ ? Lerp(eye_, eye, 1.0f - std::exp(-dt / kEyeSeconds)) : eye;
        haveEye_ = true;
        MapSettings ahead;
        ahead.yawRad = yaw_;
        // Not a camera set back to look at the AC from outside (run51's eye_forward -10).
        const bool atEyes = std::fabs(in.eyeForward) <= kMostEyeForward;
        const V3 byBone = eye_ + Rot(in.lean, BaseToModel({0, 0, atEyes ? in.eyeForward : 0.0f}, ahead));
        if (!c.eyeCamera || !atEyes) {
            fromCamera_ = false;
        } else if (in.haveEye && Finite(in.eye)) {
            // MapHand adds the head's movement itself (moveScale 1): taken off here, so the hand is exact from the drawn eye
            // also where the camera moves by another rule (room scale, `scale`).
            const V3 moved = camwrite::InStartFrame(in.ref, stereo::Sub(in.head.p, in.ref.p)) * MapSettings{}.moveScale;
            origin_ = in.eye - Rot(in.lean, BaseToModel(moved, ahead));
            fromCamera_ = true;
        }
        if (!fromCamera_) origin_ = byBone;  // (a frame without the camera's eye keeps the last one: the model carries it)
        rep->eyeCamera = fromCamera_;
        rep->eye = origin_;
        rep->eyeBone = byBone;

        // Where each hand should be: before the chest, which leans after them.
        for (int side = 0; side < 2; ++side) Goal(rig, c, in, side, good, dt);

        // The chest. Its yaw is given outright (the player's shoulders do not swing with the AC's walk); its lean is none
        // (`upper still`), or stays the game's.
        const bool wantTorso = c.torso && rig.spine >= 0;
        const float tf = torsoFade_.Step(wantTorso && good, in.now, dt);
        const float bodyFront = WrapPi(rig.frontYaw - yaw_);
        rep->torsoFade = tf;
        rep->frontDeg = bodyFront / kRad;
        HeadYaw(ref_, head_, &headYaw_);
        if (tf > 0) {
            const float twist = torso_.Step(headYaw_, bodyFront, dt, {c.torsoLimitDeg * kRad, c.torsoSmooth, c.torsoSlackDeg * kRad});
            rep->twistDeg = twist / kRad;
            rep->wantDeg = torso_.want / kRad;
            Quat game = local_[rig.spine].q;
            rep->gameLeanDeg = AngleBetween(Rot(QMul(m[rig.spine].q, QConj(rig.restModel[rig.spine].q)), {0, 1, 0}), {0, 1, 0}) / kRad;
            if (c.upperStill) {
                // Upright as at rest, whatever the bones under it do (the hips still carry it: its place is theirs). The bones keep
                // their lengths, which are this AC's parts'.
                haveTilt_ = false;
                game = Nlerp(game, InParent(rig, m, rig.spine, rig.restModel[rig.spine].q), tf);
                for (int b : rig.carriers) local_[b].q = Nlerp(local_[b].q, rig.restLocal[b].q, tf);
            }
            tilt_ = haveTilt_ ? Nlerp(tilt_, game, 1.0f - std::exp(-dt / kTiltSeconds)) : game;
            haveTilt_ = true;
            local_[rig.spine].q = Nlerp(game, tilt_, tf);
            Compose(rig, rig.torsoTree, &m);
            const V3 f = Rot(QMul(m[rig.chest].q, QConj(rig.restModel[rig.chest].q)), rig.front);
            const float turn = f.x * f.x + f.z * f.z > 0.04f ? WrapPi(rig.frontYaw + twist - std::atan2(f.x, f.z)) * tf : 0.0f;
            const Quat q = Held(kChestSlot, rig.spine, QMul(AxisAngle({0, 1, 0}, turn), m[rig.spine].q));
            local_[rig.spine].q = InParent(rig, m, rig.spine, q);
            Compose(rig, rig.torsoTree, &m);
            Lean(rig, c, dt, tf, &m);
        } else {
            torso_.Reset();
            haveTilt_ = false;
            lean_ = {};
            if (rig.spine >= 0) Leave(kChestSlot, m[rig.spine].q);
        }

        // The chest's own axes, for the elbows.
        ModelAxes ax;
        {
            const int chest = rig.chest >= 0 ? rig.chest : rig.arm[0].joint;
            V3 f = chest >= 0 ? Rot(QMul(m[chest].q, QConj(rig.restModel[chest].q)), rig.front) : rig.front;
            f.y = 0;
            ax.fwd = UnitOr(f, rig.front);
            ax.up = {0, 1, 0};
            ax.right = Cross(ax.up, ax.fwd);
        }
        bool any = tf > 0;
        for (int side = 0; side < 2; ++side)
            if (Arm(rig, c, in, side, dt, ax, &m)) any = true;
        if (!any && !rep->why[0]) rep->why = in.hand[0] || in.hand[1] ? "the arms are off, or just coming in" : "no hand poses (controllers off, or not tracked)";
        return any;
    }

private:
    static constexpr int kParts = 4;                   // upper arm, forearm, wrist, hand
    static constexpr int kChestSlot = 0, kSlots = 1 + 2 * kParts;
    static int Slot(int side, int part) { return 1 + side * kParts + part; }

    struct ArmState {
        TimedFade fade;
        GoalSmoother goal;    // in the VIEW's frame, from the head (or the shoulder)
        ElbowKeeper elbow;
        float elbowWay = 0;      // aim::ElbowBehindGun's
        aim::SteadyTurn steady;  // the barrel asked for, in the VIEW's frame (aim::AskedBarrel)
        heft::Held held;         // the weapon in that hand: steadied, and as heavy as it is (before the two above)
        bool trails = false;     // ... it points elsewhere than the real hand now, whose goal this is (for the reloads by hand):
        HandGoal real;
        Quat realAsked;
        // This frame's, from Goal().
        bool on = false;         // the fade is up and there is a goal
        MapSettings map;
        float l1 = 0, l2 = 0, l3 = 0;  // the game's lengths: upper arm, forearm, wrist to hand
        Quat asked;              // the barrel's frame, model space (also while the hand is empty)
        float aimShare = 0;      // 1: the hand is turned by the ray, 0: as the grip is held
        Quat inHand;             // the barrel's frame in the hand bone's
        bool have = false;    // `turn` holds a solve
        Quat turn[kParts];    // each part in its parent, as last solved
    };
    struct StepNow {
        Quat view;
        float dt = 0;
        bool steady = false;
        float speed = 0;
        SolveReport* rep = nullptr;
    };

    static Quat ParentTurn(const BodyRig& rig, const std::vector<Qs>& m, int bone) {
        const int p = rig.parents[bone];
        return p >= 0 ? m[p].q : Quat{};
    }
    static Quat InParent(const BodyRig& rig, const std::vector<Qs>& m, int bone, Quat q) {
        return QNorm(QMul(QConj(ParentTurn(rig, m, bone)), q));
    }
    // The rotation of `bone`'s parent when `from`, above it, is turned to `q` (model space): the bones between them
    // as the game has them this frame.
    Quat ParentUnder(const BodyRig& rig, int from, int bone, Quat q) const {
        int path[8], n = 0;
        for (int b = rig.parents[bone]; b >= 0 && b != from && n < 8; b = rig.parents[b]) path[n++] = b;
        while (n) q = QMul(q, local_[path[--n]].q);
        return QNorm(q);
    }
    // The weapon bone in its hand: as the game has it, or as at rest when the game keeps it elsewhere.
    static Qs WeaponInHand(const BodyRig& rig, const ArmBones& a, const std::vector<Qs>& game) {
        Qs x;
        if (a.weapon < 0 || a.weapon >= rig.n) return x;
        x = LocalFromModel(game[a.hand], game[a.weapon]);
        if (WholeQs(x) && Len(x.t) <= aim::kWeaponNear) return x;
        x = LocalFromModel(rig.restModel[a.hand], rig.restModel[a.weapon]);
        if (!(Len(x.t) <= aim::kWeaponNear)) x.t = {};
        return x;
    }
    void Compose(const BodyRig& rig, const std::vector<int>& bones, std::vector<Qs>* m) const {
        for (int b : bones) {
            const int p = rig.parents[b];
            (*m)[b] = p >= 0 ? Mul((*m)[p], local_[b]) : local_[b];
        }
    }

    // A posed bone's turn, no further from its last one (as the player sees it) than the speed limit allows.
    // `limit` off (the arms, `reach free`): only watched. A bone held back takes the hand off its goal and the gun off its ray.
    Quat Held(int slot, int bone, Quat model, bool limit = true) {
        Quat v = QNorm(QMul(QConj(step_.view), model));
        if (haveSeen_[slot] && step_.steady) {
            if (limit && step_.speed > 0 && step_.dt > 0) v = TurnToward(seen_[slot], v, step_.speed * step_.dt, &step_.rep->slowed);
            const float deg = QAngle(seen_[slot], v) / kRad;
            if (deg > step_.rep->spinDeg) {
                step_.rep->spinDeg = deg;
                step_.rep->spinRate = step_.dt > 0 ? deg / step_.dt : 0;
                step_.rep->spinBone = bone;
            }
        }
        seen_[slot] = v;
        haveSeen_[slot] = true;
        return QNorm(QMul(step_.view, v));
    }
    // A bone left to the game: the next hold starts from where the game has it.
    void Leave(int slot, Quat model) {
        seen_[slot] = QNorm(QMul(QConj(step_.view), model));
        haveSeen_[slot] = true;
    }

    // The rotation of the hand bone for a goal: the gun along the controller's ray, else the grip's own directions.
    static bool HandTurn(const BodyRig& rig, int side, const ArmState& s, const ArmReport& r, Quat* out) {
        const Quat aimed = QMul(s.asked, QConj(s.inHand));
        if (s.aimShare >= 1) {
            *out = aimed;
            return true;
        }
        V3 want[3], own[3];
        if (!rig.haveAxes[side] || !MakeFrame(r.goal.fingers, r.goal.thumb, want) || !MakeFrame(rig.fingersOwn[side], rig.acrossOwn[side], own)) {
            *out = aimed;
            return r.aimed;
        }
        *out = QNorm(QMul(FromAxes(want[0], want[1], want[2]), QConj(FromAxes(own[0], own[1], own[2]))));
        if (s.aimShare > 0) *out = Nlerp(*out, aimed, s.aimShare * s.aimShare * (3 - 2 * s.aimShare));
        return true;
    }

    // The player's hand in the model, before the chest and the arm are posed. `r.goal.grip` is the hand bone's place, `r.palm`
    // the player's own hand's (one place with `hand wrist`).
    void Goal(const BodyRig& rig, const Config& c, const SolveInput& in, int side, bool good, float dt) {
        const ArmBones& a = rig.arm[side];
        ArmState& s = arm_[side];
        ArmReport& r = step_.rep->arm[side];
        r.on = side == 0 ? c.left : c.right;
        r.hand = in.hand[side];
        const std::vector<Qs>& game = in.pose->model;
        s.l1 = Len(game[a.fore].t - game[a.upper].t);
        s.l2 = Len(game[a.wrist].t - game[a.fore].t);
        s.l3 = Len(game[a.hand].t - game[a.wrist].t);
        s.map = MapSettings{};
        s.map.scale = r.scale = c.autoScale ? (s.l1 + s.l2 + s.l3) / c.humanArm : c.scale;
        s.map.fromShoulder = c.fromShoulder;
        const bool hand = r.on && in.hand[side] && in.haveHead && !in.leave[side];
        if (hand) {
            stereo::Pose grip = in.grip[side], aim = in.aim[side];
            if (in.feel) s.held.Step(*in.feel, in.load[side], in.handClock, in.aiming[side], &grip, &aim);
            else s.held.Reset();
            const bool still = in.feel && in.feel->Steady();  // once is enough
            r.trailDeg = s.held.TrailDeg();
            const float mirror = side == 0 ? -1.0f : 1.0f;
            const float* o = c.wristOffset;
            const Quat onGrip = QMul(AxisAngle({0, 1, 0}, mirror * o[1] * kRad), QMul(AxisAngle({1, 0, 0}, o[0] * kRad), AxisAngle({0, 0, 1}, mirror * o[2] * kRad)));
            grip.q = QMul(grip.q, onGrip);
            s.goal.Step(MapHand(ref_, head_, grip, V3{}, side, s.map), dt, c.smooth);  // map.yawRad 0: in the view's frame
            if (in.aiming[side]) s.steady.Step(aim::AskedBarrel(ref_, aim, c.aimOffset[side]), dt, still ? 0 : c.steadyHz, c.steadyBeta);
            s.trails = r.trailDeg > 0;
            if (s.trails) {
                grip = in.grip[side];
                grip.q = QMul(grip.q, onGrip);
                s.real = MapHand(ref_, head_, grip, V3{}, side, s.map);
                s.realAsked = aim::AskedBarrel(ref_, in.aim[side], c.aimOffset[side]);
            }
        }
        r.fade = s.fade.Step(hand && good, in.now, dt);
        s.on = r.fade > 0 && c.weight > 0 && s.goal.have;
        if (!s.on) {
            if (!(r.fade > 0)) {
                s.goal.Reset();
                s.steady.Reset();
                s.held.Reset();
                s.trails = false;
                s.have = false;
            }
            return;
        }
        s.map.yawRad = yaw_;
        s.map.flipX = c.flipX;
        // The barrel along the controller's ray: the weapon bone's rotation from it, the hand's from that.
        s.inHand = QNorm(QMul(WeaponInHand(rig, a, game).q, aim::BarrelInBone(c.barrel, c.barrelUp, side)));
        const bool ray = c.aim && c.wrist && s.steady.have;
        r.aimed = ray && !in.empty[side];
        s.asked = ray ? aim::BarrelToModel(s.steady.q, s.map, in.lean) : Quat{};
        const float share = r.aimed ? 1.0f : 0.0f, step = dt / kAimSeconds;
        s.aimShare = s.have && ray && c.freeReach ? s.aimShare + std::clamp(share - s.aimShare, -step, step) : share;
        const HandGoal& v = s.goal.g;
        // (`origin shoulder`: from the AC's shoulder, known only once the chest is posed.)
        r.goal.grip = Rot(in.lean, BaseToModel(v.grip, s.map)) + (c.fromShoulder ? V3{} : origin_);
        r.goal.fingers = Rot(in.lean, BaseToModel(v.fingers, s.map));
        r.goal.thumb = Rot(in.lean, BaseToModel(v.thumb, s.map));
        if (!c.fromShoulder) Settle(rig, c, in, side);
    }
    // From the player's hand (r.goal.grip as mapped) to the hand bone's place, and a reload's pull on it.
    void Settle(const BodyRig& rig, const Config& c, const SolveInput& in, int side) {
        ArmReport& r = step_.rep->arm[side];
        Quat turn;
        const bool own = c.handPalm && c.wrist && HandTurn(rig, side, arm_[side], r, &turn);
        const V3 palm = r.goal.grip;
        if (own) r.goal.grip = r.goal.grip - Rot(turn, rig.palm[side]);
        if (in.pullGoal && arm_[side].trails) PullReal(rig, c, in, side, palm, own);
        else if (in.pullGoal) in.pullGoal(side, &r.goal);
        r.palm = r.goal.grip;
        if (own && HandTurn(rig, side, arm_[side], r, &turn)) r.palm = r.goal.grip + Rot(turn, rig.palm[side]);
    }

    // The reloads are told where the REAL hand is, not the one that holds a heavy gun; what they pull it by goes on top of that one.
    void PullReal(const BodyRig& rig, const Config& c, const SolveInput& in, int side, V3 palm, bool own) {
        ArmState& s = arm_[side];
        ArmReport& r = step_.rep->arm[side];
        ArmReport real = r;
        const V3 from = c.fromShoulder ? palm - Rot(in.lean, BaseToModel(s.goal.g.grip, s.map)) : origin_;
        real.goal.grip = Rot(in.lean, BaseToModel(s.real.grip, s.map)) + from;
        real.goal.fingers = Rot(in.lean, BaseToModel(s.real.fingers, s.map));
        real.goal.thumb = Rot(in.lean, BaseToModel(s.real.thumb, s.map));
        ArmState as = s;
        if (as.steady.have) as.asked = aim::BarrelToModel(s.realAsked, s.map, in.lean);
        Quat turn;
        if (own && HandTurn(rig, side, as, real, &turn)) real.goal.grip = real.goal.grip - Rot(turn, rig.palm[side]);
        const HandGoal before = real.goal;
        in.pullGoal(side, &real.goal);
        r.goal.grip = r.goal.grip + (real.goal.grip - before.grip);
        r.goal.fingers = UnitOr(r.goal.fingers + (real.goal.fingers - before.fingers), r.goal.fingers);
        r.goal.thumb = UnitOr(r.goal.thumb + (real.goal.thumb - before.thumb), r.goal.thumb);
    }

    // The arm's reach from shoulder to hand bone, with `arm_length`: straight as far as the elbow goes, and folded.
    static ArmLimits FreeLimits(const Config& c) {
        ArmLimits l = c.limits;
        l.elbowMinDeg = std::min(l.elbowMinDeg, kFoldedDeg);
        l.shoulderDeg = 180;
        return l;
    }
    static float Straight(const ArmState& s, const Config& c) { return ReachFor(s.l1, s.l2, c.limits.elbowMaxDeg) * c.armLength + s.l3; }
    static float Folded(const ArmState& s, const Config& c) { return ReachFor(s.l1, s.l2, FreeLimits(c).elbowMinDeg) * c.armLength; }

    // The chest turned and leaned toward hands that are further than the shoulders reach, both arms' wishes added up. Evened
    // out over time in the VIEW's frame; the arms are solved on the chest as it is, so the hands do not feel it.
    void Lean(const BodyRig& rig, const Config& c, float dt, float tf, std::vector<Qs>* m) {
        V3 want{};
        if (c.freeReach && !c.fromShoulder && c.chestLeanDeg > 0) {
            const V3 pivot = (*m)[rig.spine].t;
            for (int side = 0; side < 2; ++side) {
                const ArmState& s = arm_[side];
                const ArmReport& r = step_.rep->arm[side];
                if (!s.on) continue;
                const V3 shoulder = (*m)[rig.arm[side].upper].t;
                V3 to = r.goal.grip - shoulder;
                const float d = Len(to), reach = Straight(s, c);
                const float left = d - ShoulderGive(d, Folded(s, c), reach, c.shoulderGive) - reach * kLeanFrom;
                if (!(left > 0) || !Unit(&to)) continue;
                const V3 lever = shoulder - pivot;
                want = want + Cross(lever, to * (left * std::min(r.fade * c.weight, 1.0f))) * (1.0f / std::max(Dot(lever, lever), 1.0f));
            }
            const float most = c.chestLeanDeg * kRad, turn = Len(want);
            if (turn > 1e-6f) want = want * (SoftReach(turn, most, most * 0.5f) / turn);
        }
        want = Rot(QConj(step_.view), want);
        lean_ = Lerp(lean_, want, 1.0f - std::exp(-dt / kLeanSeconds));
        const float turn = Len(lean_) * tf;
        step_.rep->leanDeg = turn / kRad;
        if (!(turn > 1e-5f)) return;
        local_[rig.spine].q = InParent(rig, *m, rig.spine, QMul(AxisAngle(Rot(step_.view, lean_), turn), (*m)[rig.spine].q));
        Compose(rig, rig.torsoTree, m);
    }

    bool Arm(const BodyRig& rig, const Config& c, const SolveInput& in, int side, float dt, const ModelAxes& ax, std::vector<Qs>* m) {
        const ArmBones& a = rig.arm[side];
        // The wrist is one joint or two (WristRoll): the Hand bone is set too wherever it is its own bone, or the
        // game's own bend of it (up to 11 degrees while its arm aims, run51) stays on top of ours.
        const int bone[kParts] = {a.upper, a.fore, a.wrist, a.hand};
        const int parts = a.hand != a.wrist ? kParts : kParts - 1;
        ArmState& s = arm_[side];
        ArmReport& r = step_.rep->arm[side];
        const float l1 = s.l1, l2 = s.l2, l3 = s.l3;
        const MapSettings& map = s.map;
        const bool free = c.freeReach;
        const float w = std::min(r.fade * c.weight, 1.0f);
        if (!s.on) {
            s.elbow.Reset();
            for (int k = 0; k < parts; ++k) Leave(Slot(side, k), (*m)[bone[k]].q);
            return false;
        }

        // The arm from its rest pose on this frame's shoulder: the answer does not depend on how the game holds it.
        auto poseRest = [&](float longer) {
            scratch_ = *m;
            for (int b : rig.armTree[side]) {
                Qs l = rig.restLocal[b];
                if (b == a.upper || b == a.fore || b == a.wrist || b == a.hand) l.t = local_[b].t;
                if (b == a.fore || b == a.wrist) l.t = l.t * longer;
                scratch_[b] = Mul(scratch_[rig.parents[b]], l);
            }
        };
        if (c.fromShoulder) {
            r.goal.grip = r.goal.grip + (*m)[a.upper].t;
            Settle(rig, c, in, side);
        }
        const Qs held = WeaponInHand(rig, a, in.pose->model);
        const Quat inBone = aim::BarrelInBone(c.barrel, c.barrelUp, side), asked = s.asked;
        const V3 barrelInHand = Rot(s.inHand, {1, 0, 0});

        ArmGoal g;
        g.haveHand = c.wrist;
        g.fingers = r.goal.fingers;
        g.thumb = r.goal.thumb;
        Quat turn;
        const bool haveTurn = c.wrist && HandTurn(rig, side, s, r, &turn);
        const V3 palm = haveTurn && c.handPalm ? rig.palm[side] : V3{};  // the player's hand in the hand bone's frame
        r.palmInHand = palm;
        g.haveTurn = r.aimed || (free && haveTurn);
        g.turn = turn;
        g.grip = r.goal.grip;
        V3 shoulder, reach;
        float longer = c.armLength;
        const ArmLimits limits = free ? FreeLimits(c) : c.limits;
        // `reach free`: the gun points where the player's does, however the wrist looks, unless the file sets a limit itself.
        const float wristLimit = free && !c.wristLimitSet ? 180.0f : c.wristLimitDeg;
        if (free) {
            // The shoulder joint first, then the arm's own length; the chest has leaned already.
            const V3 at = (*m)[a.upper].t;
            const float straight = Straight(s, c);
            const float give = r.give = ShoulderGive(Len(g.grip - at), Folded(s, c), straight, c.shoulderGive) * w;
            const int joint = rig.jointTree[side].front();
            if (std::fabs(give) > kLongerM) {
                local_[joint].t = local_[joint].t + Rot(QConj(ParentTurn(rig, *m, joint)), UnitOr(g.grip - at, ax.fwd) * give);
                Compose(rig, rig.jointTree[side], m);
            }
            shoulder = (*m)[a.upper].t;
            reach = UnitOr(g.grip - shoulder, ax.fwd);
            longer = c.armLength * FreeGrowth(Len(g.grip - shoulder), straight);
            r.whole = straight * kMostGrowth;
            poseRest(longer);
        } else {
            poseRest(c.armLength);
            shoulder = scratch_[a.upper].t;
            const float ownLen = (l1 + l2) * c.armLength + l3;     // the arm as long as it is meant to be ...
            const float whole = r.whole = ownLen * (1.0f + c.armStretch);  // ... and stretched as far as it may
            reach = UnitOr(g.grip - shoulder, ax.fwd);
            const float dist = SoftReach(Len(g.grip - shoulder), whole, kSoftShare * whole);
            g.grip = shoulder + reach * dist;
            longer = ArmGrowth(dist, ownLen, whole, c.armStretch) * c.armLength;
            if (longer != c.armLength) poseRest(longer);
        }
        r.longer = longer;
        g.up = ax.up;
        auto toChest = [&](V3 x) { return V3{Dot(x, ax.right), Dot(x, ax.up), Dot(x, ax.fwd)}; };
        V3 toElbow = ElbowField(ax, side, reach, c.elbowOut, c.elbowDown, c.elbowBack);
        TwoBone plain;
        if (r.aimed && c.elbowAim > 0 && SolveTwoBone(shoulder, l1 * longer, l2 * longer, g.grip, toElbow, limits, &plain))
            toElbow = aim::ElbowBehindGun(toElbow, reach, Rot(asked, {1, 0, 0}), UnitOr(plain.wrist - plain.elbow, reach), c.elbowAim, &s.elbowWay);
        const V3 elbow = s.elbow.Step(toChest(reach), toChest(toElbow), kElbowSpeed, dt);
        g.elbowDir = ax.right * elbow.x + ax.up * elbow.y + ax.fwd * elbow.z;
        g.haveElbow = true;
        if (rig.coneBone[side] >= 0 && !free) {  // (a hand held off its goal by the shoulder's cone is not the player's)
            g.coneAxis = Rot((*m)[rig.coneBone[side]].q, rig.coneLocal[side]);
            g.haveCone = Unit(&g.coneAxis);
        }
        g.haveHinge = true;
        if (!HingeAxis(c.hinge, &g.hingeLocal)) g.hingeLocal = rig.hinge[side];
        r.solved = SolveArm(&scratch_, rig.parents, a, g, limits);
        if (r.solved.ok && free && r.aimed && Len(palm) > 0) {
            // A wrist at its limit turns the gun about the player's hand, not about the wrist: solved again for that turn.
            const V3 fore = UnitOr(scratch_[a.wrist].t - scratch_[a.fore].t, ax.fwd);
            const aim::WristBend bend = aim::LimitBend(Rot(scratch_[a.hand].q, barrelInHand), fore, wristLimit);
            if (bend.askedDeg - bend.deg > 0.05f) {
                g.turn = QNorm(QMul(bend.turn, scratch_[a.hand].q));
                g.grip = r.palm - Rot(g.turn, palm);
                longer = r.longer = c.armLength * FreeGrowth(Len(g.grip - shoulder), Straight(s, c));
                poseRest(longer);
                const ArmSolved again = SolveArm(&scratch_, rig.parents, a, g, limits);
                if (again.ok) r.solved = again;
                r.bendDeg = bend.askedDeg;
                r.limited = held_ = true;
            }
        }
        if (r.solved.ok) {
            Quat own = scratch_[a.hand].q, wrist = scratch_[a.wrist].q;
            if (c.wrist) {
                // Aiming: the wrist inside its limit, then shared between its two joints: the roll about the forearm on the
                // Wrist bone, the bend on the Hand bone (only where the two are in one place). A hand that follows the grip
                // has no limit, and far bent back its roll would spin: there both bones turn as one piece.
                const V3 fore = UnitOr(scratch_[a.wrist].t - scratch_[a.fore].t, ax.fwd);
                const aim::WristBend bend = aim::LimitBend(Rot(own, barrelInHand), fore, r.aimed && !held_ ? wristLimit : 180.0f);
                if (!held_) {
                    r.bendDeg = bend.askedDeg;
                    r.limited = bend.askedDeg - bend.deg > 0.05f;
                }
                held_ = false;
                own = QNorm(QMul(bend.turn, own));
                wrist = QNorm(QMul(bend.turn, wrist));
                if (r.aimed && parts == kParts && Len(scratch_[a.hand].t - scratch_[a.wrist].t) < 0.02f) {
                    const Quat atRest = QMul(scratch_[a.fore].q, QConj(rig.restModel[a.fore].q));
                    const Quat roll = aim::WristRoll(own, QMul(atRest, rig.restModel[a.hand].q), barrelInHand, fore);
                    wrist = QNorm(QMul(roll, QMul(atRest, rig.restModel[a.wrist].q)));
                }
            }
            s.turn[0] = InParent(rig, scratch_, a.upper, scratch_[a.upper].q);
            s.turn[1] = InParent(rig, scratch_, a.fore, scratch_[a.fore].q);
            s.turn[2] = InParent(rig, scratch_, a.wrist, wrist);
            if (parts == kParts) s.turn[3] = QNorm(QMul(QConj(ParentUnder(rig, a.wrist, a.hand, wrist)), own));
            s.have = true;
        }
        if (!s.have) {
            for (int k = 0; k < parts; ++k) Leave(Slot(side, k), (*m)[bone[k]].q);
            return false;
        }

        // From the game's arm to the player's by turning each joint, so half way in is an arm half way there (the
        // first build moved the goal instead, and its elbow was at the hint's side from the first hundredth on).
        if (!c.wrist)  // the hand rides the forearm as the game holds it
            for (int k = 2; k < parts; ++k) s.turn[k] = local_[bone[k]].q;
        for (int k = 0; k < parts; ++k) local_[bone[k]].q = w >= 1.0f ? s.turn[k] : Nlerp(local_[bone[k]].q, s.turn[k], w);
        for (int b : {a.fore, a.wrist}) local_[b].t = local_[b].t * (1.0f + (longer - 1.0f) * w);
        Compose(rig, rig.armTree[side], m);
        Quat want[kParts];
        for (int k = 0; k < parts; ++k) want[k] = (*m)[bone[k]].q;
        for (int k = 0; k < parts; ++k) {
            local_[bone[k]].q = InParent(rig, *m, bone[k], Held(Slot(side, k), bone[k], want[k], !free));
            Compose(rig, rig.armTree[side], m);
        }
        // The gun as it is now posed: where its muzzle is and where it points.
        {
            const Qs weapon = Mul((*m)[a.hand], held);
            const Quat barrel = QMul(weapon.q, inBone);
            r.barrel = Rot(barrel, {1, 0, 0});
            r.muzzle = aim::MuzzleAt(weapon.t, barrel, c.muzzle);
            r.offDeg = r.aimed ? AngleBetween(r.barrel, Rot(asked, {1, 0, 0})) / kRad : 0.0f;
            r.viewBarrel = ModelToBase(Rot(QConj(in.lean), r.barrel), map);
            r.viewMuzzle = ModelToBase(Rot(QConj(in.lean), r.muzzle - origin_), map);
        }
        if (c.fingers) CurlFingers(m, rig.parents, a, in.curl[side] * w, c.fingerDeg, c.fingerFlip);
        r.miss = Len((*m)[a.hand].t + Rot((*m)[a.hand].q, palm) - (Len(palm) > 0 ? r.palm : r.goal.grip));
        r.posed = true;
        return true;
    }

    bool have_ = false;
    double last_ = 0;
    bool haveYaw_ = false, haveHead_ = false, haveEye_ = false, haveTilt_ = false;
    float yaw_ = 0, headYaw_ = 0;
    stereo::Pose ref_, head_;
    V3 eye_, origin_;
    V3 lean_;                  // the chest's lean, axis times radians, in the VIEW's frame
    bool held_ = false;        // within one Arm(): the wrist's limit is in the solve already
    bool fromCamera_ = false;  // origin_ is the camera's own eye
    Quat tilt_;
    TimedFade torsoFade_;
    TorsoFollow torso_;
    ArmState arm_[2];
    Quat seen_[kSlots];
    bool haveSeen_[kSlots] = {};
    StepNow step_;
    std::vector<Qs> local_, scratch_;
};

// ---- The answer, and its bytes ---------------------------------------------------------------------------------------------

// `posed` beside the pose it came from, as the published answer: which bones moved, and which of them changed
// their place in their parent. False (with `why`) when a value may not be written; `s` is then as it was.
inline bool MakeSolution(const BodyRig& rig, const GamePose& pose, const std::vector<Qs>& posed, uint64_t frame, uint64_t tickMs,
                         Solution* s, const char** why, int* bone = nullptr) {
    if (bone) *bone = -1;
    if (!pose.ok || rig.n > kMostBones || posed.size() != static_cast<size_t>(rig.n)) {
        *why = "no pose to publish";
        return false;
    }
    const Plan plan = PlanWrites(pose.model, &pose.local, posed, rig.parents, Space::Both);
    if (!plan.ok && std::strcmp(plan.why, kSamePose) != 0) {
        *why = plan.why;
        if (bone) *bone = plan.bone;
        return false;
    }
    s->frame = frame;
    s->poseFrame = pose.frame;
    s->tickMs = tickMs;
    ++s->count;
    s->bones = plan.ok ? rig.n : 0;
    std::memset(s->moved, 0, static_cast<size_t>(rig.n));
    for (int i = 0; i < rig.n; ++i) {
        s->game[i] = s->solved[i] = pose.model[i];
        s->local[i] = pose.local[i];
    }
    for (const BoneWrite& w : plan.writes) {
        s->moved[w.bone] |= w.array == Array::Model ? kMovedModel : kMovedLocal;
        (w.array == Array::Model ? s->solved : s->local)[w.bone] = w.value;
    }
    // The bones whose place is ours stand in the local array too: the game makes the model array from it, and leaves a place there as
    // it finds it.
    if (pose.keep.size() == static_cast<size_t>(rig.n))
        for (int i = 0; i < rig.n; ++i)
            if (pose.keep[i] && (s->moved[i] & kMovedModel)) s->moved[i] |= kMovedLocal;  // (`local` is the pose's own already, or the plan's)
    *why = "";
    return true;
}

struct Applied {
    int model = 0, local = 0;  // bones written
    int same = 0;              // already holding their bytes
    int refused = 0;           // the write failed
};

// The answer into the arrays: every moved bone that does not hold its bytes already is written, neighbours in
// one go, and entered in the ledger. `bytes[a]`: the array as just read (empty: not written); left as it is after.
// `write(array, first bone, bytes, bones)` does the writing and says whether it did. `stale` gets the bones an
// earlier answer held and this one leaves to the game. Nothing is solved here.
template <class Write>
Applied ApplySolution(const Solution& s, Space space, std::vector<uint8_t> bytes[kArrays], Ledger* ledger, std::vector<Kept>* stale,
                      Write&& write) {
    Applied done;
    for (Array a : {Array::Local, Array::Model}) {
        if (space == (a == Array::Local ? Space::Model : Space::Local)) continue;
        std::vector<uint8_t>& now = bytes[static_cast<int>(a)];
        if (s.bones <= 0 || now.size() < static_cast<size_t>(s.bones) * kQs) continue;
        const uint8_t flag = a == Array::Local ? kMovedLocal : kMovedModel;
        const Qs* value = a == Array::Local ? s.local : s.solved;
        uint8_t next[kMostBones * kQs];
        bool any = false;
        for (int i = 0; i < s.bones;) {
            int end = i;
            for (; end < s.bones && (s.moved[end] & flag); ++end) {
                uint8_t* to = next + (end - i) * kQs;
                std::memcpy(to, now.data() + static_cast<size_t>(end) * kQs, kQs);
                StoreQs(to, value[end]);
                if (std::memcmp(to, now.data() + static_cast<size_t>(end) * kQs, kQs) == 0) break;
            }
            if (end == i) {
                if (s.moved[i] & flag) {
                    ledger->Same(a, i);
                    ++done.same;
                    any = true;
                }
                ++i;
                continue;
            }
            const int count = end - i;
            if (write(a, i, next, count)) {
                for (int b = 0; b < count; ++b) {
                    uint8_t* cur = now.data() + static_cast<size_t>(i + b) * kQs;
                    ledger->Wrote(a, i + b, next + b * kQs, cur);
                    std::memcpy(cur, next + b * kQs, kQs);
                }
                (a == Array::Local ? done.local : done.model) += count;
                any = true;
            } else {
                done.refused += count;
            }
            i = end;
        }
        if (any) ledger->Batch(a, stale);
    }
    return done;
}

}  // namespace rv::vrik
