#pragma once

// The game bridge's view of how the player's AC moves (docs/SWORD-PUSH.md "How the game moves the AC"): its physics
// module (where it stands, whether it stands on anything) and its movement module (its velocity). Read from the exe on
// disk (1.9.0.0), not yet seen live: Proof (push/PushMath.h) compares the velocity with what the AC really travels, and
// nothing is written before the two agree.
//
// Nothing of the AC's own state is written. Each frame the game's step (+0x84E4E0) works out the AC's own velocity, then
// takes in what others ask for, moves the AC through the world (walls and floors stop it) and forgets it (+0x84FCB0):
//   Channel::Add    a velocity to add this frame. +0x83E7A0 fills it for one of the AC's own actions: the vector at
//                   +0x6C0, then the byte +0x6D1. The step copies it to +0x6B0 and adds that; one more frame without a new
//                   ask and it is 0. What it moved the AC is taken out of the AC's own velocity again.
//   Channel::Carry  be at least this fast that way. The game's answer to being rammed (+0x742550 hands the other's
//                   velocity to +0x84A430): the vector at +0x460, then the byte +0x454. The step raises the AC's speed along it
//                   and clears the byte; the speed is the AC's own from then on, and the game slows it down.
// Ask() does the same two steps. Pure: sword_push_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"
#include "bridge/TargetObjects.h"
#include "camwrite/CamMath.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kModuleMove = 0x118;           // in the module table: -> the movement module
// The physics module (0x720 bytes).
inline constexpr uint32_t kPhysicsStands = 0x82;         // byte: something carries it (also set while nothing pulls it down)
inline constexpr uint32_t kPhysicsStep = 0x1D0;          // int: counts the frames, at the very end of each step
inline constexpr uint32_t kPhysicsAirTime = 0x248;       // float: seconds since it stood on the ground (stands and touches)
inline constexpr uint32_t kPhysicsTouches = 0x271;       // byte: it touches the ground
inline constexpr uint32_t kPhysicsNoFall = 0x273;        // byte: nothing pulls it down now
// The movement module (0x11A0 bytes). Vectors are 4 floats, metres a second in the world.
inline constexpr uint32_t kMoveOwn = 0x1A0;              // its velocity without what was added to it
inline constexpr uint32_t kMoveReal = 0x1B0;             // what it really travelled last frame, a second
inline constexpr uint32_t kMoveFrameTime = 0x248;        // float: that frame's seconds
inline constexpr uint32_t kMoveState = 0x3ED;            // byte: what kind of movement it is in
// Three ways in which the step throws its sum away, the asks with it, and sets the velocity itself (+0x84FA6E to +0x84FAC9)
// [static]: by an action's animation [guess], for so many frames, and a fixed one.
inline constexpr uint32_t kMoveSetByAct = 0x3DD, kMoveSetFrames = 0x3E8, kMoveSetFixed = 0x470;
inline constexpr uint32_t kMoveCarryAsk = 0x454, kMoveCarry = 0x460;
inline constexpr uint32_t kMoveAdded = 0x6B0;            // what Channel::Add gave the last step
inline constexpr uint32_t kMoveAddNext = 0x6C0, kMoveAddOn = 0x6D0, kMoveAddAsk = 0x6D1;
}  // namespace layout

inline constexpr float kFastestAsk = 300;  // m/s: no ask is faster (assault boosts were seen at 253 to 313)

enum class Channel : uint8_t { Add, Carry };

// One step of the game's, whole: read between two steps.
struct MoveFrame {
    uint32_t step = 0;
    float dt = 0;                // seconds
    camwrite::V3 at;             // where the AC stands
    camwrite::V3 own, real;      // m/s
    camwrite::V3 added;          // what Channel::Add gave this step
    float airTime = 0;
    bool stands = false, touches = false, noFall = false;
    uint8_t state = 0;
    uint8_t set = 0;             // the game sets the velocity itself, whatever is asked: 1 by an action, 2 for some frames, 4 fixed
};

enum class AskNo : uint8_t { None, Gone, NotAFlag, NotTaken, Others, Vector, Refused };
inline const char* AskNoText(AskNo n) {
    switch (n) {
        case AskNo::None: return "ok";
        case AskNo::Gone: return "the movement module is gone";
        case AskNo::NotAFlag: return "the game's flag is not 0 or 1";
        case AskNo::NotTaken: return "the game has not taken the last one yet";
        case AskNo::Others: return "the game uses it itself now";
        case AskNo::Vector: return "no velocity to ask for";
        case AskNo::Refused: return "the write was refused";
    }
    return "?";
}

// The player's two modules: class table and owner checked on every call.
class Mover : public ObjectView {
public:
    using ObjectView::ObjectView;
    static Mover Find(Memory& m, const AddressTable& t, uint64_t player, const char** why) {
        uint64_t table = 0, physics = 0, move = 0;
        const uint64_t vt = t.Get(Addr::MoveModuleVtable), pvt = t.Get(Addr::PhysicsModuleVtable);
        *why = "no player";
        if (!player || !vt || !pvt || !m.HasVtable(player, t.Get(Addr::PlayerInsVtable)) ||
            !detail::PointerAt(m, player, layout::kChrModules, &table))
            return {};
        *why = "the player has no physics module of the known class";
        if (!detail::ModuleOf(m, table, layout::kModulePhysics, player, &physics) || !m.HasVtable(physics, pvt)) return {};
        *why = "the player has no movement module of the known class";
        if (!detail::ModuleOf(m, table, layout::kModuleMove, player, &move) || !m.HasVtable(move, vt)) return {};
        *why = "";
        Mover v(&m, move, vt);
        v.player_ = player;
        v.physics_ = physics;
        v.pvt_ = pvt;
        return v;
    }
    uint64_t player() const { return player_; }
    bool Owned() const {
        uint64_t a = 0, b = 0;
        return player_ && Get(layout::kModuleChr, &a) && a == player_ && m_->HasVtable(physics_, pvt_) &&
               detail::At(*m_, physics_, layout::kModuleChr, &b) && b == player_;
    }
    // The game's count of steps, one small read: a new number, a new frame.
    bool Step(uint32_t* out) const { return player_ && m_->HasVtable(physics_, pvt_) && detail::At(*m_, physics_, layout::kPhysicsStep, out); }

    // False when it cannot be read, a number makes no sense, or the game was in the middle of its step (read again).
    bool Read(MoveFrame* out) const {
        using namespace layout;
        MoveFrame f;
        uint32_t after = 0;
        float v[8], a[4], p[3];
        uint8_t stands = 0, touches = 0, noFall = 0, act = 0, fixed = 0;
        int32_t frames = 0;
        if (!Owned() || !detail::At(*m_, physics_, kPhysicsStep, &f.step) ||
            !m_->ReadBytes(static_cast<uintptr_t>(physics_ + kPhysicsPos), p, sizeof(p)) || !detail::At(*m_, physics_, kPhysicsAirTime, &f.airTime) ||
            !detail::At(*m_, physics_, kPhysicsStands, &stands) || !detail::At(*m_, physics_, kPhysicsTouches, &touches) ||
            !detail::At(*m_, physics_, kPhysicsNoFall, &noFall) || !GetBytes(kMoveOwn, v, sizeof(v)) || !GetBytes(kMoveAdded, a, sizeof(a)) ||
            !Get(kMoveFrameTime, &f.dt) || !Get(kMoveState, &f.state) || !Get(kMoveSetByAct, &act) || !Get(kMoveSetFrames, &frames) ||
            !Get(kMoveSetFixed, &fixed) || !detail::At(*m_, physics_, kPhysicsStep, &after) || after != f.step)
            return false;
        static_assert(kMoveReal == kMoveOwn + 16);
        f.at = {p[0], p[1], p[2]};
        f.own = {v[0], v[1], v[2]};
        f.real = {v[4], v[5], v[6]};
        f.added = {a[0], a[1], a[2]};
        for (float x : {f.at.x, f.at.y, f.at.z})
            if (!std::isfinite(x) || std::fabs(x) > 1e5f) return false;
        for (float x : {f.own.x, f.own.y, f.own.z, f.real.x, f.real.y, f.real.z, f.added.x, f.added.y, f.added.z})
            if (!std::isfinite(x) || std::fabs(x) > 1e4f) return false;
        if (!std::isfinite(f.airTime) || f.airTime < 0 || !std::isfinite(f.dt) || f.dt < 0 || f.dt > 1 || stands > 1 || touches > 1 || noFall > 1)
            return false;
        f.stands = stands != 0;
        f.touches = touches != 0;
        f.noFall = noFall != 0;
        f.set = static_cast<uint8_t>((act != 0) | (frames > 0) << 1 | (fixed != 0) << 2);
        *out = f;
        return true;
    }

    // The one write: `v` for the game's next step. Nothing is written over an ask that still waits: ours was not taken yet,
    // or it is the game's own.
    AskNo Ask(Channel c, camwrite::V3 v) {
        using namespace layout;
        const uint32_t at = c == Channel::Add ? kMoveAddNext : kMoveCarry, ask = c == Channel::Add ? kMoveAddAsk : kMoveCarryAsk;
        const float len = camwrite::Len(v);
        if (!std::isfinite(len) || len > kFastestAsk || !(len > 0)) return AskNo::Vector;
        uint8_t waits = 0;
        float next[4];
        if (!Owned() || !Get(ask, &waits) || !GetBytes(at, next, sizeof(next))) return AskNo::Gone;
        if (waits > 1) return AskNo::NotAFlag;
        const float mine[4] = {v.x, v.y, v.z, 0};
        if (waits) return asked_ && channel_ == c && !std::memcmp(next, last_, sizeof(next)) ? AskNo::NotTaken : AskNo::Others;
        // The vector first: the game looks at the byte, then at the vector.
        if (!SetBytes(at, mine, sizeof(mine)) || !Set(ask, uint8_t{1})) return AskNo::Refused;
        std::memcpy(last_, mine, sizeof(mine));
        asked_ = true;
        channel_ = c;
        return AskNo::None;
    }
    // Takes back an ask of ours that the game has not taken (it stands still: a menu, a pause). True when there was one.
    bool Withdraw() {
        using namespace layout;
        if (!asked_) return false;
        asked_ = false;
        const uint32_t at = channel_ == Channel::Add ? kMoveAddNext : kMoveCarry, ask = channel_ == Channel::Add ? kMoveAddAsk : kMoveCarryAsk;
        uint8_t waits = 0;
        float next[4];
        return Owned() && Get(ask, &waits) && waits == 1 && GetBytes(at, next, sizeof(next)) && !std::memcmp(next, last_, sizeof(next)) &&
               Set(ask, uint8_t{0});
    }
    // The end of a row of asks by Channel::Add: the game gives the last one for one frame more, unless the next is none.
    bool Rest() {
        using namespace layout;
        const float none[4] = {};
        uint8_t waits = 1;
        if (!Owned() || !Get(kMoveAddAsk, &waits) || waits || !SetBytes(kMoveAddNext, none, sizeof(none)) || !Set(kMoveAddAsk, uint8_t{1})) return false;
        std::memcpy(last_, none, sizeof(none));  // it is ours as well, for an Ask that comes before the game took it
        asked_ = true;
        channel_ = Channel::Add;
        return true;
    }

private:
    uint64_t player_ = 0, physics_ = 0, pvt_ = 0;
    bool asked_ = false;
    Channel channel_ = Channel::Add;
    float last_[4] = {};
};

}  // namespace rv::bridge
