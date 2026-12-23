#pragma once

// Whatever AC the player brings (docs/BODY-PARTS.md): is it still the same one, are its arms ones we can pose, and what does
// each hand hold. Pure (no Windows or game code): body_parts_selftest.
//
// - SameRest: the garage may put other arms or another core on the same names at the same address. The rest pose tells.
// - PartLengths: a chain bone whose live length is far from the rest pose's is a torn look (body/VrikFrame.h TakePose), unless it
//   is that long in every look: then it is the part's own.
// - ArmJudge: an arm that is no arm (a length nobody could have) is left to the game, alone, by its own fade.
// - HeldJudge: what is in the hand, from the game's own weapon slot and its table of parts. A hand without a weapon follows the
//   grip and points nowhere.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "blade/BladeWeapon.h"
#include "body/Havok.h"
#include "body/VrikFrame.h"

namespace rv::vrik {

// ---- Still the same AC ---------------------------------------------------------------------------------------------------

inline constexpr float kSameRestM = 0.0005f, kSameRestTurn = 1e-3f;

// The same bones in the same places at rest. The palm, the elbow's hinge and the arms' lengths all come from there.
inline bool SameRest(const body::Skeleton& a, const body::Skeleton& b) {
    if (a.parents != b.parents || a.reference.size() != b.reference.size()) return false;
    for (size_t i = 0; i < a.reference.size(); ++i) {
        const Qs &x = a.reference[i], &y = b.reference[i];
        if (!(Len(x.t - y.t) <= kSameRestM) || !(Len(x.s - y.s) <= kSameRestTurn)) return false;
        const float same = std::fabs(x.q.x * y.q.x + x.q.y * y.q.y + x.q.z * y.q.z + x.q.w * y.q.w);
        if (!(same >= 1 - kSameRestTurn * kSameRestTurn)) return false;
    }
    return true;
}

// ---- A part's own length -------------------------------------------------------------------------------------------------

class PartLengths {
public:
    static constexpr int kLooks = 90;                    // equal looks in a row, all torn for the length alone
    static constexpr float kLeast = 0.2f, kMost = 3.0f;  // of the rest pose's: past that no part is
    static constexpr float kSameM = 0.001f;

    void Reset() { *this = PartLengths{}; }

    // A look that TakePose refused. True once: `rig` has the parts' own lengths from now on. Never for a blend whose weights
    // are not divided out yet (run58): there every bone of the chain is longer by the same factor.
    bool Look(BodyRig* rig, const std::vector<uint8_t>& local) {
        const size_t n = static_cast<size_t>(rig->n);
        if (!rig->Usable() || local.size() < n * kQs) return Broken();
        std::vector<Found> now;
        int within = 0;
        float least = 1e9f, most = 0;
        for (int i = 0; i < rig->n; ++i) {
            const float rest = Len(rig->restLocal[i].t);
            if (rig->need[i] != 2) continue;
            const Qs x = body::LoadQs(local.data() + static_cast<size_t>(i) * kQs);
            if (!WholeQs(x)) return Broken();
            if (!(rest > kChainM)) continue;
            const float k = Len(x.t) / rest;
            least = std::min(least, k);
            most = std::max(most, k);
            if (k >= kChainLeast && k <= kChainMost) {
                ++within;
                continue;
            }
            if (!(k >= kLeast && k <= kMost)) return Broken();
            now.push_back({i, Len(x.t)});
        }
        const bool oneFactor = most - least < 0.02f * most;
        if (now.empty() || !within || oneFactor) return Broken();
        bool same = now.size() == last_.size();
        for (size_t i = 0; same && i < now.size(); ++i) same = now[i].bone == last_[i].bone && std::fabs(now[i].length - last_[i].length) < kSameM;
        last_.swap(now);
        looks_ = same ? looks_ + 1 : 1;
        if (looks_ < kLooks) return false;
        rig->partLength.resize(n, 0.0f);
        for (const Found& f : last_) rig->partLength[static_cast<size_t>(f.bone)] = f.length;
        looks_ = 0;
        return true;
    }
    int Count() const { return static_cast<int>(last_.size()); }

private:
    struct Found {
        int bone = -1;
        float length = 0;
    };
    bool Broken() {
        looks_ = 0;
        last_.clear();
        return false;
    }
    std::vector<Found> last_;
    int looks_ = 0;
};

// ---- An arm we can pose --------------------------------------------------------------------------------------------------

struct ArmSize {
    float upper = 0, fore = 0, hand = 0;  // metres: shoulder to elbow, to wrist, to hand bone
    V3 shoulder;                          // in the model
    float Reach() const { return upper + fore + hand; }
};
inline ArmSize SizeOf(const BodyRig& rig, int side, const std::vector<Qs>& model) {
    const ArmBones& a = rig.arm[side];
    ArmSize s;
    if (!a.Usable() || model.size() != static_cast<size_t>(rig.n)) return s;
    s.upper = Len(model[a.fore].t - model[a.upper].t);
    s.fore = Len(model[a.wrist].t - model[a.fore].t);
    s.hand = Len(model[a.hand].t - model[a.wrist].t);
    s.shoulder = model[a.upper].t;
    return s;
}

// Why these bones are no arm to pose ("": they are one). Every arm seen so far (seven skeletons, docs/BODY-PARTS.md) is 2.6 and
// 2.3 m; the bounds are wide: they are to catch what is no arm at all.
inline const char* NoArm(const ArmSize& s) {
    if (!Finite(s.shoulder) || !std::isfinite(s.Reach())) return "its bones are nowhere";
    if (!(s.upper > 0.4f) || !(s.fore > 0.4f)) return "its upper arm or forearm has no length";
    if (s.upper > 8 || s.fore > 8) return "its upper arm or forearm is longer than any AC's";
    if (s.upper > 4 * s.fore || s.fore > 4 * s.upper) return "its upper arm and forearm do not fit each other";
    if (s.hand > 1.5f) return "its hand is not at its wrist";
    return "";
}

// One arm, look by look: a few bad ones leave it to the game (its fade runs out), a good while of sound ones takes it back.
class ArmJudge {
public:
    static constexpr int kBad = 5, kGood = 60;
    void Reset() { *this = ArmJudge{}; }
    // Returns whether the arm is to be left alone.
    bool Look(const ArmSize& s) {
        const char* no = NoArm(s);
        if (no[0]) {
            why_ = no;
            good_ = 0;
            if (++bad_ >= kBad) left_ = true;
        } else {
            bad_ = 0;
            if (left_ && ++good_ >= kGood) left_ = false;
        }
        return left_;
    }
    bool Left() const { return left_; }
    const char* Why() const { return left_ ? why_ : ""; }

private:
    int bad_ = 0, good_ = 0;
    bool left_ = false;
    const char* why_ = "";
};

// ---- What is in the hand -------------------------------------------------------------------------------------------------

enum class Held : uint8_t {
    Unknown,  // nobody could say: as a gun
    Bare,     // no weapon: the hand follows the grip, no ray, no dot
    Gun,
    Melee,    // a blade, a lance, a pile bunker: pointed like a gun, as the pulse blade was in every run
    Shield    // [guess] no arm weapon of the game's is one; should one be, it is pointed like a gun
};
inline const char* HeldText(Held h) {
    switch (h) {
        case Held::Unknown: return "not known (held as a gun)";
        case Held::Bare: return "NOTHING: the hand follows the grip and points nowhere";
        case Held::Gun: return "a gun";
        case Held::Melee: return "a melee weapon";
        case Held::Shield: return "a shield";
    }
    return "?";
}
// The first of the exe's own list of melee ids; the others are 20010000, 20020000 and so on, one for each kind.
inline constexpr int kFistFirst = 20000000, kFistLast = 20009999;

struct HeldLook {
    bool slotRead = false, slotEmpty = false;
    int id = 0, type = -1;
    bool partRead = false, partThere = false;  // the AC's table of parts: is there a weapon's model in this hand
};
inline Held HeldOf(const HeldLook& l) {
    if (!l.slotRead) return l.partRead && !l.partThere ? Held::Bare : Held::Unknown;
    if (l.slotEmpty) return Held::Bare;
    // 2000xxxx with no model in the hand: the bare fist's own row [guess]; with a model it is a weapon.
    if (l.id >= kFistFirst && l.id <= kFistLast && l.partRead && !l.partThere) return Held::Bare;
    if (l.type == blade::kShieldType || l.type == blade::kShieldType2) return Held::Shield;
    return blade::IsMelee(l.id, l.type) ? Held::Melee : Held::Gun;
}

// A hand is bare only after a few looks that say so (a weapon that is just being changed is not gone); a weapon is there at once.
class HeldJudge {
public:
    static constexpr int kLooks = 2;                     // a quarter of a second apart
    void Reset() { *this = HeldJudge{}; }
    // True when what the hand holds is another thing than before.
    bool Look(const HeldLook& l) {
        Held h = HeldOf(l);
        bare_ = h == Held::Bare ? bare_ + 1 : 0;
        if (h == Held::Bare && bare_ < kLooks) return false;
        // A look that failed says nothing: what is known stands.
        if (h == Held::Unknown && now_ != Held::Unknown && ++blind_ < 20) return false;
        if (h != Held::Unknown) blind_ = 0;
        const int id = l.slotRead && h != Held::Bare ? l.id : 0, type = id ? l.type : -1;
        if (seen_ && h == now_ && id == id_ && type == type_) return false;
        seen_ = true;
        now_ = h;
        id_ = id;
        type_ = type;
        return true;
    }
    Held Now() const { return now_; }
    int Id() const { return id_; }
    int Type() const { return type_; }

private:
    Held now_ = Held::Unknown;
    int id_ = 0, type_ = -1, bare_ = 0, blind_ = 0;
    bool seen_ = false;
};

// ---- The one line of the log ----------------------------------------------------------------------------------------------

// Which case an arm is, and what was measured of it.
inline std::string ArmText(int side, const ArmSize& s, const HeldJudge& held, const ArmJudge& judge, float armLength) {
    char t[384];
    std::snprintf(t, sizeof(t), "%s arm: upper %.3f + fore %.3f m (made x%.2f), shoulder %.2f out, %.2f up; it holds ", side == 0 ? "L" : "R", s.upper, s.fore,
                  armLength, std::fabs(s.shoulder.x), s.shoulder.y);
    std::string out = t;
    out += HeldText(held.Now());
    if (held.Id()) {
        std::snprintf(t, sizeof(t), " (%d, type 0x%02X)", held.Id(), held.Type() & 0xFF);
        out += t;
    }
    if (judge.Left()) out += std::string("; LEFT TO THE GAME: ") + judge.Why();
    return out;
}

}  // namespace rv::vrik
