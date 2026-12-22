#pragma once
// The way from the player to the bones of each arm's weapon (docs/RELOAD-PARTS.md "The watch"): found, checked at every
// look, lost and found again. Read only, through the bridge's guarded memory. Pure (no Windows code): part_watch_selftest.
//
// armoredcore6.exe 1.9.0.0, read in the exe [static]; the classes' names were seen in run14's head probe:
//   [PlayerIns +0x47F8]     CSChrAsmModelIns: the AC's model, put together from 33 parts
//   [.. +0xA8 + part * 8]   one part, or null: a list of its models, at +0x08 up to 16 pointers, at +0x88 how many. Part 6 is
//                           LeftHand0, part 10 RightHand0: the arm weapons. So the arm comes from the place in the table,
//                           never from the model's name (two of one model are no question)
//   [.. +0x08 + i * 8]      CSPartsModelIns: one model. The weapon is the first one with moving bones
//   [[.. +0x190] +0]        its "deco" animation's data, 0x58 bytes: +0x00 the AnimCtrl, +0x10 the poser, +0x18 five running
//                           animations of 0xC bytes {id, -1, handle}. Any of them may be null: a weapon that moves nothing
//   [.. +0x10]              the POSER, "CSPartsModelIns(WP_R_4610).chrDecoAnimData.animpose": it carries an animation over to
//                           the model and has no bones of its own
//   [.. +0xA0] = X + 0x18   X: "AnimCtrl(WP_R_4610).m_animPose", with Havok's hkaPose at X + 0x78: from X + 0x18 that is the
//                           skeleton at +0x60, the local array +0x68, the model array +0x78, the flags +0x88 [live for the
//                           AC's own pose, the same two classes: run32]
// Should an offset be wrong after all, Search() looks for the same classes near by, and the way it finds is taken.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "body/BodyPose.h"
#include "body/Havok.h"
#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "reload/PartPlan.h"
#include "reload/PartWatch.h"
#include "reload/WeaponBones.h"

namespace rv::reload::watch {

using bridge::Memory;
using bridge::PlausiblePointer;

namespace way {
inline constexpr uint32_t kParts = 0xA8;        // CSChrAsmModelIns: the table of its parts
inline constexpr int kPartCount = 33;
inline constexpr uint32_t kModels = 0x08, kModelCount = 0x88;  // a part: its models
inline constexpr int kMostModels = 16;
inline constexpr uint32_t kDecoAnims = 0x18;    // the deco data: its running animations
inline constexpr uint32_t kDecoAnimSize = 0xC;
inline constexpr int kDecoAnimCount = 5;
inline constexpr uint32_t kLayers = 0x10, kLayerCount = 0x04, kLayerSize = 0x98;  // AnimCtrl: an array of layers
inline constexpr uint32_t kLayerAnims = 0x10, kLayerAnimCount = 0x18;             // a layer: the animations by handle
inline constexpr uint32_t kAnimClock = 0x08, kClockTime = 0x18;                   // a running animation: its own seconds
inline constexpr uint32_t kAnimFile = 0x20, kFileBinding = 0x08, kBindingData = 0x20;  // ... and Havok's animation behind it
inline constexpr uint32_t kPlace = 0x20, kPlaceMatrix = 0xA0;  // a CSModelIns: m_locatePose, and the matrix in it
inline constexpr uint32_t kBody = 0x58, kBodyPoser = 0x120;    // the player: CSModelIns(c0001), and there the poser
}  // namespace way

// The game's own names of the 33 parts (table +0x4CB8D50).
inline const char* PartName(int part) {
    static constexpr const char* kNames[way::kPartCount] = {
        "Face", "Helmet", "Armor", "Gauntlet", "Leggings", "CameraDummy", "LeftHand0", "LeftHand1", "LeftHand2", "LeftHand3", "RightHand0",
        "RightHand1", "RightHand2", "RightHand3", "LeftAttach", "RightAttach", "LeftBlade", "LeftShield", "Extension", "AssaultDrive", "LeftBack",
        "RightBack", "Booster", "Generator", "FCS", "VOB", "Gimmick0", "Gimmick1", "Gimmick2", "Gimmick3", "Gimmick4", "Accessories", "Decal"};
    return part >= 0 && part < way::kPartCount ? kNames[part] : "?";
}
inline constexpr int PartOf(Arm arm) { return arm == Arm::Left ? 6 : 10; }
inline constexpr int kHandParts = 4;  // LeftHand0 to 3, RightHand0 to 3

struct Vtables {
    uint64_t asmModel = 0, part = 0, poser = 0, object = 0, skeleton = 0;
    uint64_t place = 0;  // only for measuring (0: not measured)
    bool ok() const { return asmModel && part && poser && object && skeleton; }
};
inline Vtables VtablesOf(const bridge::AddressTable& t) {
    using bridge::Addr;
    return {t.Get(Addr::AsmModelVtable), t.Get(Addr::PartModelVtable), t.Get(Addr::PoserVtable), t.Get(Addr::AnimPoseVtable), t.Get(Addr::HkaSkeletonVtable),
            t.Get(Addr::LocMatrixVtable)};
}

// ---- One look down the way ------------------------------------------------------------------------------------------

enum class Miss : uint8_t { None, Player, Model, NoPart, Part, NoPoser, Poser, Pose, Skeleton, Arrays, Bones };

inline const char* MissText(Miss m) {
    switch (m) {
        case Miss::None: return "found";
        case Miss::Player: return "no player (loading or the title?)";
        case Miss::Model: return "the AC's model of parts is not where it should be";
        case Miss::NoPart: return "no weapon in this hand";
        case Miss::Part: return "what is in this hand is no list of models";
        case Miss::NoPoser: return "this weapon has no moving bones of its own";
        case Miss::Poser: return "its animation's poser is not where it should be";
        case Miss::Pose: return "its pose is not where it should be";
        case Miss::Skeleton: return "its pose has no skeleton";
        case Miss::Arrays: return "its pose's arrays make no sense";
        case Miss::Bones: return "its bones have no names or no order";
    }
    return "?";
}
// The offsets may be wrong (and not: nothing there now).
inline bool WorthASearch(Miss m) { return m == Miss::Model || m == Miss::Part || m == Miss::NoPoser || m == Miss::Poser; }

struct Way {
    Miss miss = Miss::Player;
    uint64_t at = 0, seen = 0;  // where it broke off, and what was there
    uint64_t player = 0, model = 0;  // the AC's model of parts,
    uint64_t part = 0;               // ... and the one weapon model in it (a CSPartsModelIns)
    uint64_t deco = 0, ctrl = 0;  // only by the way of the exe (0: another way led to the poser)
    uint64_t poser = 0, object = 0, pose = 0, skeleton = 0, local = 0, posed = 0, flags = 0;
    int bones = 0;
    bool ok() const { return miss == Miss::None; }
};
// The same objects, every one of them.
inline bool Same(const Way& a, const Way& b) {
    return a.player == b.player && a.model == b.model && a.part == b.part && a.poser == b.poser && a.object == b.object && a.pose == b.pose &&
           a.skeleton == b.skeleton && a.local == b.local && a.posed == b.posed && a.flags == b.flags && a.bones == b.bones;
}

namespace detail {
inline bool Stop(Way* w, Miss miss, uint64_t at, uint64_t seen) {
    w->miss = miss;
    w->at = at;
    w->seen = seen;
    return false;
}
inline uint64_t Pointer(Memory& m, uint64_t at) {
    uint64_t v = 0;
    return m.Read(static_cast<uintptr_t>(at), &v) ? v : 0;
}
}  // namespace detail

// From a poser to its bones: a weapon's, or the AC's own.
inline bool FollowPoser(Memory& m, const Vtables& vt, uint64_t poser, Way* w) {
    using namespace detail;
    if (!m.HasVtable(poser, vt.poser)) return Stop(w, Miss::Poser, poser, PlausiblePointer(poser) ? Pointer(m, poser) : 0);
    w->poser = poser;
    const uint64_t pose = Pointer(m, poser + kPoserPose);
    if (!PlausiblePointer(pose) || !m.HasVtable(pose - kObjectToPose, vt.object)) return Stop(w, Miss::Pose, poser + kPoserPose, pose);
    w->pose = pose;
    w->object = pose - kObjectToPose;
    struct {
        uint64_t skeleton;
        body::HkArray local, model, flags;
    } p;
    static_assert(sizeof(p) == 0x38 && kPoseLocal == kPoseSkeleton + 8 && kPoseModel == kPoseLocal + 0x10 && kPoseFlags == kPoseModel + 0x10);
    if (!m.ReadBytes(static_cast<uintptr_t>(pose + kPoseSkeleton), &p, sizeof(p))) return Stop(w, Miss::Pose, pose + kPoseSkeleton, 0);
    if (!m.HasVtable(p.skeleton, vt.skeleton)) return Stop(w, Miss::Skeleton, pose + kPoseSkeleton, p.skeleton);
    w->skeleton = p.skeleton;
    const int n = p.model.size;
    if (n <= 0 || n > body::kMostBones || p.local.size != n || p.flags.size != n || !PlausiblePointer(p.local.data) || !PlausiblePointer(p.model.data) ||
        !PlausiblePointer(p.flags.data & ~7ull))
        return Stop(w, Miss::Arrays, pose + kPoseLocal, static_cast<uint32_t>(n));
    w->local = p.local.data;
    w->posed = p.model.data;
    w->flags = p.flags.data;
    w->bones = n;
    w->miss = Miss::None;
    return true;
}

// The models of one part: none, one or some. False: there is something else.
inline bool ModelsOf(Memory& m, const Vtables& vt, uint64_t part, std::vector<uint64_t>* out) {
    out->clear();
    if (m.HasVtable(part, vt.part)) {  // not as the exe has it: the model itself
        out->push_back(part);
        return true;
    }
    int32_t n = 0;
    uint64_t p[way::kMostModels] = {};
    if (!PlausiblePointer(part) || !m.Read(static_cast<uintptr_t>(part + way::kModelCount), &n) || n < 0 || n > way::kMostModels) return false;
    if (n && !m.ReadBytes(static_cast<uintptr_t>(part + way::kModels), p, static_cast<size_t>(n) * 8)) return false;
    for (int i = 0; i < n; ++i) {
        if (!p[i]) continue;
        if (!m.HasVtable(p[i], vt.part)) return false;
        out->push_back(p[i]);
    }
    return true;
}

// From one model to its bones.
inline bool FollowModel(Memory& m, const Vtables& vt, const Route& r, uint64_t model, Way* w) {
    using namespace detail;
    w->part = model;
    uint64_t at = model;
    for (int i = 0; i < r.steps; ++i) {
        uint64_t next = 0;
        const uint64_t from = at + r.poser[i];
        if (!m.Read(static_cast<uintptr_t>(from), &next) || (next && !PlausiblePointer(next))) return Stop(w, Miss::Poser, from, next);
        if (!next) return Stop(w, Miss::NoPoser, from, 0);
        if (i == r.steps - 1 && r.Known()) {
            w->deco = at;
            w->ctrl = Pointer(m, at);
        }
        at = next;
    }
    // One bit a bone in a track, and no gun has more.
    if (FollowPoser(m, vt, at, w) && w->bones > kMostTrackBones) return Stop(w, Miss::Arrays, w->pose + kPoseLocal, static_cast<uint32_t>(w->bones));
    return w->ok();
}

// One part's first model with moving bones.
inline Way FollowPart(Memory& m, const Vtables& vt, const Route& r, uint64_t player, int part) {
    using namespace detail;
    Way w;
    if (!PlausiblePointer(player)) return w;
    w.player = player;
    const uint64_t model = Pointer(m, player + r.model);
    if (!m.HasVtable(model, vt.asmModel)) {
        Stop(&w, Miss::Model, player + r.model, model);
        return w;
    }
    w.model = model;
    const uint64_t at = model + way::kParts + static_cast<uint64_t>(part) * 8;
    uint64_t p = 0;
    std::vector<uint64_t> models;
    if (!m.Read(static_cast<uintptr_t>(at), &p) || (p && !ModelsOf(m, vt, p, &models))) {
        Stop(&w, Miss::Part, at, p);
        return w;
    }
    Stop(&w, Miss::NoPart, at, p);
    Way first = w;
    for (size_t i = 0; i < models.size(); ++i) {
        Way one = w;
        if (FollowModel(m, vt, r, models[i], &one)) return one;
        if (!i || first.miss == Miss::NoPoser) first = one;
    }
    return first;
}

// An arm's weapon: Hand0, or the first of its four places that has something.
inline Way FollowArm(Memory& m, const Vtables& vt, const Route& r, uint64_t player, Arm arm) {
    Way first;
    for (int i = 0; i < kHandParts; ++i) {
        const Way w = FollowPart(m, vt, r, player, PartOf(arm) + i);
        if (!i) first = w;
        if (w.miss != Miss::NoPart) return w;
    }
    return first;
}

// Right before a write: the whole way from the player again.
inline bool StillThere(Memory& m, const Vtables& vt, uint64_t player, const Watched& w) {
    if (!w.ok || !player || player != w.player) return false;
    const Way now = FollowArm(m, vt, w.route, player, w.arm);
    return now.ok() && now.part == w.part && now.poser == w.poser && now.object == w.object && now.pose == w.pose && now.skeleton == w.skeleton &&
           now.local == w.local && now.posed == w.posed && now.flags == w.flags && now.bones == w.bones;
}

// ---- What a weapon is made of ------------------------------------------------------------------------------------------

inline std::string ModelName(Memory& m, const Way& w, const std::string& skeletonName) {
    for (uint64_t at : {w.poser, w.object, detail::Pointer(m, w.part + way::kPlace), w.part}) {
        if (!PlausiblePointer(at)) continue;
        const std::string name = ModelIn(body::DebugName(m, at));
        if (!name.empty()) return name;
    }
    return ModelIn(skeletonName);
}

inline bool ReadRig(Memory& m, const Way& w, Rig* out) {
    body::Skeleton s;
    std::string why;
    if (!w.ok() || !body::ParseSkeleton(m, w.skeleton, &s, &why) || s.Count() != w.bones) return false;
    Rig r;
    r.model = ModelName(m, w, s.name);
    r.rest = body::RestModel(s);
    r.names = std::move(s.bones);
    r.parents = std::move(s.parents);
    *out = std::move(r);
    return true;
}

inline bool Same(const body::Xf& a, const body::Xf& b, float eps = 1e-5f) {
    return camwrite::Len(a.t - b.t) <= eps && camwrite::Len(a.r0 - b.r0) <= eps && camwrite::Len(a.r1 - b.r1) <= eps && camwrite::Len(a.r2 - b.r2) <= eps;
}
inline bool SameBones(const Rig& a, const Rig& b) {
    if (a.model != b.model || a.names != b.names || a.parents != b.parents || a.rest.size() != b.rest.size()) return false;
    for (size_t i = 0; i < a.rest.size(); ++i)
        if (!Same(a.rest[i], b.rest[i])) return false;
    return true;
}

// Every weapon met so far, once: no more than the player owns, so none is ever let go of, and a pointer stays good.
class Rigs {
public:
    const Rig* Keep(Rig&& r) {
        for (const Rig& have : all_)
            if (SameBones(have, r) && have.measured == r.measured && Same(have.toWeapon, r.toWeapon)) return &have;
        all_.push_back(std::move(r));
        return &all_.back();
    }
    size_t Count() const { return all_.size(); }

private:
    std::deque<Rig> all_;
};

// ---- One arm: found, pinned, lost, found again ---------------------------------------------------------------------------

class Finder {
public:
    Finder(Arm arm, Rigs* rigs) : arm_(arm), rigs_(rigs) {}

    // One look. `weapon`: the game's id in this arm (0: not known).
    const Watched& Tick(Memory& m, const Vtables& vt, const Route& route, uint64_t player, uint32_t weapon, uint64_t now) {
        way_ = FollowArm(m, vt, route, player, arm_);
        if (way_.ok() && (!out_.ok || !Same(way_, pinned_) || weapon != out_.weapon)) {
            Rig rig;
            if (ReadRig(m, way_, &rig)) {
                // The same model in the same hand is measured only once.
                if (measured_ && SameBones(*measured_, rig)) {
                    rig.toWeapon = measured_->toWeapon;
                    rig.measured = true;
                }
                pinned_ = way_;
                Fill(vt, route, rigs_->Keep(std::move(rig)), weapon);
            } else {
                detail::Stop(&way_, Miss::Bones, way_.skeleton, 0);
            }
        }
        out_.ok = way_.ok();
        if (out_.ok) out_.tickMs = now;
        return out_;
    }

    // Where the weapon model stands in its weapon bone's frame is known now: the same bones, a new generation.
    void Measured(const body::Xf& toWeapon) {
        if (!out_.ok || !out_.rig) return;
        Rig r = *out_.rig;
        r.toWeapon = toWeapon;
        r.measured = true;
        measured_ = rigs_->Keep(std::move(r));
        out_.rig = measured_;
        out_.generation = ++generation_;
    }

    const Watched& Now() const { return out_; }
    const Way& LastWay() const { return way_; }

private:
    void Fill(const Vtables& vt, const Route& route, const Rig* rig, uint32_t weapon) {
        Watched o;
        o.arm = arm_;
        o.weapon = weapon;
        o.player = way_.player;
        o.part = way_.part;
        o.deco = way_.deco;
        o.ctrl = way_.ctrl;
        o.poser = way_.poser;
        o.poserVt = vt.poser;
        o.object = way_.object;
        o.objectVt = vt.object;
        o.pose = way_.pose;
        o.skeleton = way_.skeleton;
        o.local = way_.local;
        o.posed = way_.posed;
        o.flags = way_.flags;
        o.bones = way_.bones;
        o.route = route;
        o.generation = ++generation_;
        o.rig = rig;
        out_ = o;
    }

    Arm arm_;
    Rigs* rigs_;
    Way way_, pinned_;
    Watched out_;
    const Rig* measured_ = nullptr;
    uint32_t generation_ = 0;
};

// ---- The bones of one moment -------------------------------------------------------------------------------------------

struct RawPose {
    std::vector<uint8_t> bytes;  // local, then model, then flags
    int bones = 0;
    bool operator==(const RawPose& o) const { return bones == o.bones && bytes == o.bytes; }
};

inline bool ReadRaw(Memory& m, uint64_t local, uint64_t posed, uint64_t flags, int bones, RawPose* out) {
    const size_t n = static_cast<size_t>(bones), qs = n * body::kQsSize;
    out->bones = bones;
    out->bytes.resize(qs * 2 + n * 4);
    return n && m.ReadBytes(static_cast<uintptr_t>(local), out->bytes.data(), qs) && m.ReadBytes(static_cast<uintptr_t>(posed), out->bytes.data() + qs, qs) &&
           m.ReadBytes(static_cast<uintptr_t>(flags), out->bytes.data() + qs * 2, n * 4);
}
inline bool ReadRaw(Memory& m, const Watched& w, RawPose* out) { return w.ok && ReadRaw(m, w.local, w.posed, w.flags, w.bones, out); }

struct Bones {
    std::vector<body::Xf> model;                 // in the weapon model's own space
    uint64_t unread = 0, hidden = 0, dirty = 0;  // a bit a bone; dirty: worked out from its parent, the game had not yet
};

// As body::PlausibleQs, but a scale of 0 is one: that is how a game hides a part.
inline bool LoadLoose(const uint8_t* p, body::Xf* out) {
    const body::Qs q = body::LoadQs(p);
    if (!body::Finite(q.t) || !body::Finite(q.s) || !(camwrite::Len(q.t) < 1e4f)) return false;
    const float n = std::sqrt(q.q.x * q.q.x + q.q.y * q.q.y + q.q.z * q.q.z + q.q.w * q.q.w);
    if (!(std::fabs(n - 1.0f) <= 0.02f)) return false;
    for (float s : {q.s.x, q.s.y, q.s.z})
        if (s < 0 || s > 100) return false;
    *out = body::FromQs(q);
    return true;
}

inline constexpr float kHiddenScale = 0.025f;  // PartHold shrinks what is not to be seen to 0.02

// One bone where the game itself would draw it: the model array's own entry, or, while that is out of date, its parent's
// place with the local array's (as body/BodyPose.h PoseBoneModel). False: it, or what it hangs on, cannot be read.
inline bool DecodeOne(const RawPose& raw, const std::vector<int16_t>& parents, int bone, body::Xf* out, int* composed) {
    const int n = raw.bones;
    const size_t qs = static_cast<size_t>(n) * body::kQsSize;
    if (bone < 0 || bone >= n || static_cast<int>(parents.size()) != n || raw.bytes.size() != qs * 2 + static_cast<size_t>(n) * 4) return false;
    body::Xf x, one;
    bool have = false;
    int at = bone, steps = 0;
    for (; at >= 0; at = parents[static_cast<size_t>(at)]) {
        uint32_t flag;
        std::memcpy(&flag, raw.bytes.data() + qs * 2 + static_cast<size_t>(at) * 4, 4);
        if (!(flag & body::kBoneModelDirty)) break;
        if (++steps > n || !LoadLoose(raw.bytes.data() + static_cast<size_t>(at) * body::kQsSize, &one)) return false;
        x = have ? body::Compose(x, one) : one;
        have = true;
    }
    if (at >= 0) {
        if (!LoadLoose(raw.bytes.data() + qs + static_cast<size_t>(at) * body::kQsSize, &one)) return false;
        x = have ? body::Compose(x, one) : one;
    }
    *composed = steps;
    *out = x;
    return true;
}

// All of a weapon's. A bone that cannot be read says so and stands nowhere.
inline Bones Decode(const RawPose& raw, const std::vector<int16_t>& parents) {
    Bones b;
    b.model.assign(static_cast<size_t>(raw.bones), body::Xf{});
    for (int i = 0; i < raw.bones && i < kMostTrackBones; ++i) {
        const uint64_t bit = 1ull << i;
        body::Xf& x = b.model[static_cast<size_t>(i)];
        int composed = 0;
        if (!DecodeOne(raw, parents, i, &x, &composed)) {
            b.unread |= bit;
            continue;
        }
        if (composed) b.dirty |= bit;
        if (camwrite::Len(x.r0) < kHiddenScale && camwrite::Len(x.r1) < kHiddenScale && camwrite::Len(x.r2) < kHiddenScale) b.hidden |= bit;
    }
    return b;
}

// ---- The weapon's own animation: which one runs, and its clock ------------------------------------------------------------

struct AnimNow {
    int id[way::kDecoAnimCount] = {-1, -1, -1, -1, -1};
    float time[way::kDecoAnimCount] = {-1, -1, -1, -1, -1};  // its own seconds (-1: not read)
    uint64_t at[way::kDecoAnimCount] = {};                   // the running animation (0: not found)
    int First() const {
        for (int i = 0; i < way::kDecoAnimCount; ++i)
            if (id[i] != -1) return i;
        return -1;
    }
};

inline AnimNow ReadAnim(Memory& m, uint64_t deco, uint64_t ctrl) {
    AnimNow a;
    struct One {
        int32_t id, other;
        uint32_t handle;
    } raw[way::kDecoAnimCount];
    static_assert(sizeof(raw) == way::kDecoAnimCount * way::kDecoAnimSize);
    if (!PlausiblePointer(deco) || !m.ReadBytes(static_cast<uintptr_t>(deco + way::kDecoAnims), raw, sizeof(raw))) return a;
    uint32_t layers = 0;
    uint64_t layer = 0;
    const bool clocks = PlausiblePointer(ctrl) && m.Read(static_cast<uintptr_t>(ctrl + way::kLayerCount), &layers) && layers > 0 && layers <= 16 &&
                        m.Read(static_cast<uintptr_t>(ctrl + way::kLayers), &layer) && PlausiblePointer(layer);
    for (int i = 0; i < way::kDecoAnimCount; ++i) {
        a.id[i] = raw[i].id;
        if (raw[i].id == -1 || !clocks) continue;
        const uint32_t index = raw[i].handle & 0xFFFF;
        for (uint32_t l = 0; l < layers && a.time[i] < 0; ++l) {
            uint32_t count = 0;
            const uint64_t at = layer + l * static_cast<uint64_t>(way::kLayerSize);
            if (!m.Read(static_cast<uintptr_t>(at + way::kLayerAnimCount), &count) || index >= count || count > 0x10000) continue;
            const uint64_t list = detail::Pointer(m, at + way::kLayerAnims);
            const uint64_t anim = PlausiblePointer(list) ? detail::Pointer(m, list + index * 8ull) : 0;
            const uint64_t clock = PlausiblePointer(anim) ? detail::Pointer(m, anim + way::kAnimClock) : 0;
            float t = -1;
            if (PlausiblePointer(clock) && m.Read(static_cast<uintptr_t>(clock + way::kClockTime), &t) && std::isfinite(t) && t >= 0 && t < 1000) {
                a.time[i] = t;
                a.at[i] = anim;
            }
        }
    }
    return a;
}

// How the running animation's motion is stored: its Havok class and the words behind its header, for the log. That says whether
// it could be read ahead of a reload (docs/RELOAD-PARTS.md): only an uncompressed one is simply a table.
inline std::string AnimData(Memory& m, uint64_t anim) {
    uint64_t p = anim;
    for (uint32_t off : {way::kAnimFile, way::kFileBinding, way::kBindingData})
        if (p = detail::Pointer(m, p + off); !PlausiblePointer(p)) return "its data is not where it should be";
    std::string s = body::RttiName(m, detail::Pointer(m, p));
    if (s.empty()) s = "a class without a name";
    uint32_t w[8] = {};
    if (!m.ReadBytes(static_cast<uintptr_t>(p + 0x10), w, sizeof(w))) return s;
    char t[128];
    std::snprintf(t, sizeof(t), ", from +0x10: %X %X %X %X %X %X %X %X", w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    return s + t;
}

// ---- Where the weapon's model stands in its weapon bone's frame --------------------------------------------------------------

inline bool ReadPlace(Memory& m, const Vtables& vt, uint64_t modelIns, body::Xf* out) {
    if (!vt.place || !PlausiblePointer(modelIns)) return false;
    const uint64_t place = detail::Pointer(m, modelIns + way::kPlace);
    uint8_t b[body::kMat4Size];
    return m.HasVtable(place, vt.place) && m.ReadBytes(static_cast<uintptr_t>(place + way::kPlaceMatrix), b, sizeof(b)) && body::LoadMat4Xf(b, out);
}

inline float TurnBetween(const body::Xf& a, const body::Xf& b) {
    auto unit = [](V3 v) {
        const float l = camwrite::Len(v);
        return l > 1e-6f ? v * (1 / l) : v;
    };
    const float trace = camwrite::Dot(unit(a.r0), unit(b.r0)) + camwrite::Dot(unit(a.r1), unit(b.r1)) + camwrite::Dot(unit(a.r2), unit(b.r2));
    return std::acos(std::clamp((trace - 1) * 0.5f, -1.0f, 1.0f)) * 57.29578f;
}

// Why it is not known yet how a weapon stands in the hand. The first six: one look could not even be read.
enum class NoMeasure : uint8_t { Body, Pose, Skeleton, Bone, BodyPlace, ModelPlace, Moves, Disagrees, Far };

// Fed with looks some 50 ms apart; twenty at which next to nothing moved (the two are read one after the other: a frame in
// between is an error of the way made in it) and that agree make the answer. Next to nothing is taken for exactly nothing.
class Measure {
public:
    static constexpr int kEnough = 20;
    // `bone`: the AC's weapon bone in the world, `model`: the weapon model there. True once, when it is settled.
    bool Tick(const body::Xf& bone, const body::Xf& model) {
        if (done_) return false;
        const bool still = have_ && camwrite::Len(bone.t - lastBone_.t) < 0.01f && camwrite::Len(model.t - lastModel_.t) < 0.01f &&
                           TurnBetween(bone, lastBone_) < 0.6f && TurnBetween(model, lastModel_) < 0.6f;
        lastBone_ = bone;
        lastModel_ = model;
        have_ = true;
        ++looks_;
        last_ = body::RelTo(model, bone);
        if (!still) return false;
        ++still_;
        if (n_ && (camwrite::Len(last_.t - first_.t) > 0.02f || TurnBetween(last_, first_) > 2)) {
            n_ = 0;
            ++broken_;
        }
        if (!n_) {
            first_ = last_;
            sum_ = V3{};
        }
        sum_ = sum_ + last_.t;
        if (++n_ < kEnough) return false;
        done_ = true;
        result_ = first_;
        result_.t = sum_ * (1.0f / static_cast<float>(n_));
        if (camwrite::Len(result_.t) < 0.015f && TurnBetween(result_, body::Xf{}) < 1.5f) result_ = body::Xf{};
        return true;
    }
    // A weapon metres away from the hand is no weapon in it: not to be used.
    bool Fits() const { return done_ && camwrite::Len(result_.t) < 3 && body::IsRigid(result_, 0.1f); }
    bool Done() const { return done_; }
    const body::Xf& Result() const { return result_; }
    // A look that could not be read, and why.
    void Failed(NoMeasure why) {
        ++failed_[static_cast<int>(why)];
        ++fails_;
    }
    int Tries() const { return looks_ + fails_; }
    // Counts anew what stands in its way; the still looks it has already are kept.
    void CountAnew() {
        looks_ = still_ = broken_ = fails_ = 0;
        std::fill(std::begin(failed_), std::end(failed_), 0);
    }
    // What stands in its way most, for one that is not done or does not fit.
    NoMeasure Why() const {
        if (done_) return NoMeasure::Far;
        if (fails_ > looks_) return static_cast<NoMeasure>(std::max_element(std::begin(failed_), std::end(failed_)) - std::begin(failed_));
        return broken_ ? NoMeasure::Disagrees : NoMeasure::Moves;
    }
    std::string WhyText() const {
        const NoMeasure why = Why();
        const body::Xf& r = done_ ? result_ : last_;
        const float turn = TurnBetween(r, body::Xf{});
        char t[256];
        switch (why) {
            case NoMeasure::Body: return "the AC's own model cannot be read";
            case NoMeasure::Pose: return "the pose of the AC's own bones cannot be read";
            case NoMeasure::Skeleton: return "the AC's own skeleton cannot be read";
            case NoMeasure::Bone: return "the AC's weapon bone cannot be read, or has another name";
            case NoMeasure::BodyPlace: return "where the AC stands cannot be read";
            case NoMeasure::ModelPlace: return "where the weapon's model stands cannot be read";
            case NoMeasure::Moves:
                std::snprintf(t, sizeof(t), "gun and AC were still at only %d of %d looks, it takes %d: hold both still for a second or two", still_, looks_,
                              kEnough);
                return t;
            case NoMeasure::Disagrees:
                std::snprintf(t, sizeof(t), "still looks do not agree (%d times, %d of %d were still); the last: (%.3f, %.3f, %.3f) m and %.1f deg off its weapon bone",
                              broken_, still_, looks_, r.t.x, r.t.y, r.t.z, turn);
                return t;
            default:
                std::snprintf(t, sizeof(t), "it stands (%.3f, %.3f, %.3f) m and %.1f deg off its weapon bone: too far to be true", r.t.x, r.t.y, r.t.z, turn);
                return t;
        }
    }

private:
    bool have_ = false, done_ = false;
    int n_ = 0, broken_ = 0, looks_ = 0, still_ = 0, fails_ = 0;
    int failed_[static_cast<int>(NoMeasure::Moves)] = {};
    body::Xf lastBone_, lastModel_, first_, last_, result_;
    V3 sum_;
};

// ---- When it is not where it should be -----------------------------------------------------------------------------------------

namespace detail {
struct Found {
    uint32_t off;
    uint64_t p;
};
// Every pointer in [object, object + size), with its offset.
inline std::vector<Found> PointersIn(Memory& m, uint64_t object, uint32_t size) {
    std::vector<Found> out;
    uint64_t chunk[32];
    for (uint32_t at = 0; at < size; at += static_cast<uint32_t>(sizeof(chunk))) {
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(sizeof(chunk)), size - at);
        if (!m.ReadBytes(static_cast<uintptr_t>(object + at), chunk, n)) break;
        for (uint32_t i = 0; i < n / 8; ++i)
            if (PlausiblePointer(chunk[i])) out.push_back({at + i * 8, chunk[i]});
    }
    return out;
}
}  // namespace detail

// The offsets of the exe did not lead there: the same classes looked for near by. False: not found either; `said` says what
// was seen. Slow (some ten thousand reads), so once for each kind of failure.
inline bool Search(Memory& m, const Vtables& vt, uint64_t player, int part, Route* out, std::string* said) {
    using detail::Found;
    char t[160];
    auto say = [&](const std::string& s) { *said += (said->empty() ? "" : "; ") + s; };
    Route r;
    uint64_t model = detail::Pointer(m, player + r.model);
    if (!m.HasVtable(model, vt.asmModel)) {
        model = 0;
        for (const Found& f : detail::PointersIn(m, player, 0x6000)) {
            if (!m.HasVtable(f.p, vt.asmModel)) continue;
            std::snprintf(t, sizeof(t), "the AC's model of parts is at the player's +0x%X", f.off);
            say(t);
            r.model = f.off;
            model = f.p;
            break;
        }
        if (!model) {
            say("no model of parts in the player's first 0x6000 bytes");
            return false;
        }
    }
    std::vector<uint64_t> models;
    if (!ModelsOf(m, vt, detail::Pointer(m, model + way::kParts + static_cast<uint64_t>(part) * 8), &models) || models.empty()) {
        std::string where;
        for (const Found& f : detail::PointersIn(m, model, 0xD30)) {
            if (where.size() > 120 || !ModelsOf(m, vt, f.p, &models) || models.empty()) continue;
            std::snprintf(t, sizeof(t), " +0x%X", f.off);
            where += t;
        }
        say("parts with models stand in the AC's model at" + (where.empty() ? std::string(" no place") : where));
        return false;
    }
    std::snprintf(t, sizeof(t), "%d model(s) in this part", static_cast<int>(models.size()));
    say(t);
    int looks = 0;
    auto isPoser = [&](uint64_t p) { return ++looks < 60000 && m.HasVtable(p, vt.poser) && !ModelIn(body::DebugName(m, p)).empty(); };
    auto took = [&](std::initializer_list<uint32_t> steps) {
        r.steps = 0;
        std::string s = "the weapon's poser is at its part's";
        for (uint32_t o : steps) {
            r.poser[r.steps++] = o;
            std::snprintf(t, sizeof(t), " +0x%X", o);
            s += t;
        }
        say(s);
        *out = r;
        return true;
    };
    // First only through the very beginning of a plain block: read further, one runs into the next block on the heap, and a way
    // through that holds for this one weapon at best.
    for (const uint32_t most : {0x18u, 0x80u}) {
        for (const uint64_t weapon : models) {
            const std::vector<Found> first = detail::PointersIn(m, weapon, 0x600);
            for (const Found& a : first)
                if (isPoser(a.p)) return took({a.off});
            std::vector<std::vector<Found>> second;
            for (const Found& a : first) {
                // Not into another object of the game's: those have a class, and lead everywhere.
                uint64_t head = 0;
                const bool plain = m.Read(static_cast<uintptr_t>(a.p), &head) && !m.Image().Inside(static_cast<uintptr_t>(head));
                second.push_back(plain ? detail::PointersIn(m, a.p, most) : std::vector<Found>{});
                for (const Found& b : second.back())
                    if (isPoser(b.p)) return took({a.off, b.off});
            }
            for (size_t i = 0; i < first.size(); ++i)
                for (const Found& b : second[i])
                    for (const Found& c : detail::PointersIn(m, b.p, 0x60))
                        if (isPoser(c.p)) return took({first[i].off, b.off, c.off});
        }
    }
    say("no poser within three steps of the weapon's part");
    return false;
}

// "6 LeftHand0 WP_L_0211 (53 bones), ...": what the AC is put together from, for the log.
inline std::string PartsLine(Memory& m, const Vtables& vt, const Route& r, uint64_t player) {
    std::string s;
    const uint64_t model = detail::Pointer(m, player + r.model);
    if (!m.HasVtable(model, vt.asmModel)) return "no model of parts";
    std::vector<uint64_t> models;
    for (int i = 0; i < way::kPartCount; ++i) {
        const uint64_t p = detail::Pointer(m, model + way::kParts + static_cast<uint64_t>(i) * 8);
        if (!p) continue;
        char t[96];
        std::snprintf(t, sizeof(t), "%s%d %s", s.empty() ? "" : ", ", i, PartName(i));
        s += t;
        if (!ModelsOf(m, vt, p, &models)) s += " (no list of models)";
        for (const uint64_t one : models) {
            Way w;
            FollowModel(m, vt, r, one, &w);
            std::string name = "?";
            for (uint64_t at : {w.poser, detail::Pointer(m, one + way::kPlace), one}) {
                if (!PlausiblePointer(at)) continue;
                const std::string n = body::DebugName(m, at);
                const size_t open = n.find('('), close = n.find(')', open == std::string::npos ? 0 : open);
                if (open == std::string::npos || close == std::string::npos) continue;
                name = n.substr(open + 1, close - open - 1);
                break;
            }
            s += " " + name;
            if (w.ok()) {
                std::snprintf(t, sizeof(t), " (%d bones)", w.bones);
                s += t;
            }
        }
    }
    return s.empty() ? "none" : s;
}

}  // namespace rv::reload::watch
