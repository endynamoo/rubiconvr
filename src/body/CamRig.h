#pragma once

// Where the player's AC is, read the way the game's own chase camera reads it (docs/AC-PLACE-CAMRIG.md).
// The camera rig (ChrCam, [WorldChrMan] + 0xA790) is updated each frame with the PlayerIns it follows;
// its follow camera reads that character's position through the physics module:
//   pos = [[[[chr + 0x80] + 0x10] + 0x320] + 0x68] + 0x60   (+ a height offset in one state)
// and its facing from the quaternion at the module's +0x50. The probe (CamRig.cpp, behind
// rubiconvr_place_camrig.txt) reads it, publishes it (CamRig::Latest), and logs the rig's own copies
// (chrOrgPos, fulcrumPos, targetPos) and whether the result behaves like a chase camera's target.
// Read-only: every access through the bridge's guarded memory. Pure: cam_rig_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "body/PlaceMath.h"
#include "bridge/Memory.h"
#include "camwrite/CamMath.h"

namespace rv::acplace {

using camwrite::CamPose;
using camwrite::V3;

// ---- 1.9.0.0's layout, our own read of the exe (AC-PLACE-CAMRIG.md 1-2) -------------------------------

namespace rig {
inline constexpr uint32_t kWcmPlayer = 0xA5A0;      // WorldChrMan -> the PlayerIns (VRIK-BODIES 2.3)
inline constexpr uint32_t kWcmChrCam = 0xA790;      // WorldChrMan -> ChrCam (stored at +0x1269DB3)
inline constexpr uint32_t kChrToCtrl = 0x80;        // the followed character -> X (+0x73CA10)
inline constexpr uint32_t kCtrlToChr = 0x10;        // X -> the character whose position is read (+0x7030C0)
inline constexpr uint32_t kModules = 0x320;         // -> the module table
inline constexpr uint32_t kPhysicsModule = 0x68;    // module table -> the physics module
// The physics module's fields (+0x8C8470, +0x8C8630, +0x6C06EC).
inline constexpr uint32_t kPhysRot = 0x50;          // quaternion x, y, z, w
inline constexpr uint32_t kPhysPos = 0x60;          // x, y, z, w
inline constexpr uint32_t kPhysVel = 0x210;         // [guess] the velocity (16 bytes to the follow camera)
inline constexpr uint32_t kPhysState = 0x310;       // (+0x2A0)'s +0x70
inline constexpr uint32_t kPhysStateMatch = 0x6EC;  // when equal to it ...
inline constexpr uint32_t kPhysYOffset = 0x6F0;     // ... the position's height gets this added
inline constexpr size_t kPhysRead = 0x6F4;          // the module's bytes the probe reads
// ChrCam (0x1190 bytes, a perspective camera: its own camera-to-world matrix at +0x10).
inline constexpr size_t kChrCamSize = 0x1190;
inline constexpr uint32_t kChrCamMatrix = 0x10;
inline constexpr uint32_t kChrCamSub[5] = {0x130, 0x138, 0x140, 0x148, 0x150};  // its sub-cameras
inline constexpr uint32_t kChrCamFollow = 0x130;    // the follow camera
inline constexpr uint32_t kChrCamMode = 0x15C;      // int 0..8
inline constexpr uint32_t kChrCamBlendLeft = 0x160;
inline constexpr uint32_t kChrCamBlendTime = 0x164;
// The follow camera at ChrCam +0x130 (vtable +0x37D0320, 0xAD0 bytes): its m_worldPositions.
inline constexpr size_t kFollowSize = 0xAD0;
inline constexpr uint32_t kFollowChrOrg = 0x170;
inline constexpr uint32_t kFollowFulcrum = 0x180;
inline constexpr uint32_t kFollowTarget = 0x190;
// Follow-camera classes by their vtable's RVA, for the log.
inline const char* FollowClass(uint32_t vtRva) {
    switch (vtRva) {
        case 0x37D0320: return "follow camera 2 (+0x37D0320, the fields above)";
        case 0x37D3100: return "ACV follow camera (+0x37D3100)";
        case 0x37C9938: return "ex follow camera (+0x37C9938)";
        case 0x37C6260: return "aim camera (+0x37C6260)";
        case 0x37C7470: return "ChrCam";
        case 0x38D7050: return "plain perspective camera";
        default: return "unknown class";
    }
}
}  // namespace rig

// ---- The physics module's place --------------------------------------------------------------------------

inline float F32(const uint8_t* p) {
    float f;
    std::memcpy(&f, p, 4);
    return f;
}
inline uint32_t U32At(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
inline bool Finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// YawOf, YawDiff, QuatForward: body/PlaceMath.h.

struct PhysPlace {
    V3 pos;               // where the camera sees the AC (the height offset added when its state says so)
    V3 raw;               // +0x60 as stored
    float yOffset = 0;    // +0x6F0
    bool offsetOn = false;
    float rot[4] = {0, 0, 0, 1};
    bool hasRot = false;  // a unit quaternion
    V3 fwd{0, 0, 1};      // its +Z
    float yawDeg = 0;     // of fwd on the floor
    V3 vel;               // +0x210 [guess]
};

// From the physics module's first `n` bytes (rig::kPhysRead wanted). False when they cannot be a
// position: too short, not finite, or beyond 100 km.
inline bool FromPhysics(const uint8_t* b, size_t n, PhysPlace* out) {
    if (!b || n < rig::kPhysRead) return false;
    PhysPlace p;
    p.raw = {F32(b + rig::kPhysPos), F32(b + rig::kPhysPos + 4), F32(b + rig::kPhysPos + 8)};
    if (!Finite(p.raw) || camwrite::Len(p.raw) > 1e5f) return false;
    p.yOffset = F32(b + rig::kPhysYOffset);
    p.offsetOn = U32At(b + rig::kPhysState) == U32At(b + rig::kPhysStateMatch) && std::isfinite(p.yOffset);
    p.pos = p.raw;
    if (p.offsetOn) p.pos.y += p.yOffset;
    float norm = 0;
    for (int i = 0; i < 4; ++i) {
        p.rot[i] = F32(b + rig::kPhysRot + 4 * i);
        norm += p.rot[i] * p.rot[i];
    }
    p.hasRot = std::isfinite(norm) && std::fabs(norm - 1.0f) < 0.02f;
    if (p.hasRot) {
        p.fwd = QuatForward(p.rot);
        const float flat = std::sqrt(p.fwd.x * p.fwd.x + p.fwd.z * p.fwd.z);
        p.hasRot = flat > 1e-3f;
        if (p.hasRot) p.yawDeg = YawOf(p.fwd);
    }
    p.vel = {F32(b + rig::kPhysVel), F32(b + rig::kPhysVel + 4), F32(b + rig::kPhysVel + 8)};
    if (!Finite(p.vel)) p.vel = {};
    *out = p;
    return true;
}

// ---- The chain, through the bridge's guarded memory ---------------------------------------------------------

enum class RigFail : uint8_t { None, NoWorldChrMan, NoPlayer, NoChr, NoModules, NoPhysics, PhysicsUnreadable, NotAPlace };

inline const char* RigFailText(RigFail f) {
    switch (f) {
        case RigFail::None: return "ok";
        case RigFail::NoWorldChrMan: return "no WorldChrMan";
        case RigFail::NoPlayer: return "no player (WorldChrMan +0xA5A0 is not a PlayerIns)";
        case RigFail::NoChr: return "the player's +0x80 +0x10 is not a pointer";
        case RigFail::NoModules: return "the character's modules (+0x320) are not a pointer";
        case RigFail::NoPhysics: return "the physics module (+0x320 +0x68) is not a pointer";
        case RigFail::PhysicsUnreadable: return "the physics module is unreadable";
        case RigFail::NotAPlace: return "the physics module's +0x60 is not a position";
    }
    return "?";
}

struct RigRead {
    uint64_t wcm = 0, player = 0;
    uint64_t chr = 0;           // [[player + 0x80] + 0x10]: the character the camera reads
    bool chrIsPlayer = false;
    bool chrIsPlayerClass = false;  // has the PlayerIns vtable
    uint64_t modules = 0, physics = 0, physicsVt = 0;
    PhysPlace place;
    uint64_t chrCam = 0;        // [wcm + 0xA790] when it has ChrCam's vtable, else 0
    uint64_t chrCamRaw = 0;     // the pointer as read
};

// The rig's chain from WorldChrMan's slot. `chrCamVt` 0: ChrCam is not checked (left 0).
inline RigFail ReadRig(bridge::Memory& m, uintptr_t wcmSlot, uint64_t wcmVt, uint64_t playerVt, uint64_t chrCamVt,
                       RigRead* out) {
    RigRead r;
    if (!m.Read(wcmSlot, &r.wcm) || !m.HasVtable(r.wcm, wcmVt)) {
        *out = r;
        return RigFail::NoWorldChrMan;
    }
    if (m.Read(static_cast<uintptr_t>(r.wcm + rig::kWcmChrCam), &r.chrCamRaw) && chrCamVt && m.HasVtable(r.chrCamRaw, chrCamVt))
        r.chrCam = r.chrCamRaw;
    if (!m.Read(static_cast<uintptr_t>(r.wcm + rig::kWcmPlayer), &r.player) || !m.HasVtable(r.player, playerVt)) {
        *out = r;
        return RigFail::NoPlayer;
    }
    uint64_t ctrl = 0;
    if (!m.Read(static_cast<uintptr_t>(r.player + rig::kChrToCtrl), &ctrl) || !bridge::PlausiblePointer(ctrl) ||
        !m.Read(static_cast<uintptr_t>(ctrl + rig::kCtrlToChr), &r.chr) || !bridge::PlausiblePointer(r.chr)) {
        *out = r;
        return RigFail::NoChr;
    }
    r.chrIsPlayer = r.chr == r.player;
    r.chrIsPlayerClass = m.HasVtable(r.chr, playerVt);
    if (!m.Read(static_cast<uintptr_t>(r.chr + rig::kModules), &r.modules) || !bridge::PlausiblePointer(r.modules)) {
        *out = r;
        return RigFail::NoModules;
    }
    if (!m.Read(static_cast<uintptr_t>(r.modules + rig::kPhysicsModule), &r.physics) || !bridge::PlausiblePointer(r.physics)) {
        *out = r;
        return RigFail::NoPhysics;
    }
    uint8_t b[rig::kPhysRead];
    if (!m.ReadBytes(static_cast<uintptr_t>(r.physics), b, sizeof(b))) {
        *out = r;
        return RigFail::PhysicsUnreadable;
    }
    std::memcpy(&r.physicsVt, b, 8);
    if (!FromPhysics(b, sizeof(b), &r.place)) {
        *out = r;
        return RigFail::NotAPlace;
    }
    *out = r;
    return RigFail::None;
}

// ---- In the camera's frame --------------------------------------------------------------------------------

// `p` as (right, up, forward) metres from the camera.
inline V3 CamLocal(const CamPose& cam, V3 p) {
    const V3 d = p - cam.pos;
    return {camwrite::Dot(d, cam.right), camwrite::Dot(d, cam.up), camwrite::Dot(d, cam.fwd)};
}

// Where a chase camera has the AC: 5-40 m ahead, within 8 m up or down and 10 m aside (AC-EYES.md 1b).
inline bool ChaseSpot(V3 local) {
    return local.z >= 5.0f && local.z <= 40.0f && std::fabs(local.y) <= 8.0f && std::fabs(local.x) <= 10.0f;
}

// Over the last `kWindow` looks: did the AC move, and did it stay put in the camera's frame, ahead of it?
// The chase camera keeps its target at nearly one place in its frame while the target moves through the
// world and the camera orbits it (the right stick); a world fixture drifts through the frame instead.
class ChaseCheck {
public:
    static constexpr int kWindow = 40;  // 10 s at four looks a second

    void Reset() {
        n_ = 0;
        head_ = 0;
    }
    void Add(const CamPose& cam, V3 ac) {
        Look& l = looks_[head_];
        l.ac = ac;
        l.local = CamLocal(cam, ac);
        l.camYaw = YawOf(cam.fwd);
        head_ = (head_ + 1) % kWindow;
        if (n_ < kWindow) ++n_;
    }
    int Looks() const { return n_; }

    struct Stats {
        int looks = 0;
        float travelled = 0;  // the farthest the AC got from the window's first look
        V3 meanLocal;         // its mean place in the camera's frame
        float spread = 0;     // RMS distance from that mean
        float aheadFrac = 0;  // looks with it where a chase camera has it
        float camTurn = 0;    // the largest camera yaw change from the first look (an orbit), degrees
        bool moved = false, steady = false, ahead = false, consistent = false;
    };
    Stats Get() const {
        Stats s;
        s.looks = n_;
        if (!n_) return s;
        const Look& first = At(0);
        V3 sum;
        int ahead = 0;
        for (int i = 0; i < n_; ++i) {
            const Look& l = At(i);
            const float d = camwrite::Len(l.ac - first.ac);
            if (d > s.travelled) s.travelled = d;
            sum = sum + l.local;
            if (ChaseSpot(l.local)) ++ahead;
            const float turn = std::fabs(YawDiff(l.camYaw, first.camYaw));
            if (turn > s.camTurn) s.camTurn = turn;
        }
        s.meanLocal = sum * (1.0f / n_);
        float sq = 0;
        for (int i = 0; i < n_; ++i) {
            const V3 d = At(i).local - s.meanLocal;
            sq += camwrite::Dot(d, d);
        }
        s.spread = std::sqrt(sq / n_);
        s.aheadFrac = static_cast<float>(ahead) / n_;
        const float dist = camwrite::Len(s.meanLocal);
        s.moved = s.travelled >= 15.0f;
        s.steady = s.spread <= (dist * 0.2f > 2.0f ? dist * 0.2f : 2.0f);
        s.ahead = s.aheadFrac >= 0.8f;
        s.consistent = n_ >= 8 && s.moved && s.steady && s.ahead;
        return s;
    }

private:
    struct Look {
        V3 ac, local;
        float camYaw = 0;
    };
    const Look& At(int i) const { return looks_[(head_ - n_ + i + kWindow * 2) % kWindow]; }
    Look looks_[kWindow];
    int n_ = 0, head_ = 0;
};

// ---- The rig's own copies of its target -----------------------------------------------------------------

// Float triples (16-byte aligned) in an object that stay near the AC while it moves: the camera's own
// target, pivot and character positions. Each look adds every slot's offset from the AC; a slot that is
// not finite, a splat (x = y = z, not zero) or more than 15 m from the AC in a look is out for good.
class FollowScan {
public:
    void Reset() {
        slots_.clear();
        looks_ = 0;
        start_ = {};
        travelled_ = 0;
    }
    void Add(const uint8_t* obj, size_t n, V3 ac) {
        const size_t count = n / 16;
        if (slots_.size() != count) {
            Reset();
            slots_.resize(count);
            start_ = ac;
        }
        const float d = camwrite::Len(ac - start_);
        if (d > travelled_) travelled_ = d;
        ++looks_;
        for (size_t i = 0; i < count; ++i) {
            Slot& s = slots_[i];
            if (s.out) continue;
            const uint8_t* p = obj + i * 16;
            const V3 v{F32(p), F32(p + 4), F32(p + 8)};
            const V3 rel = v - ac;
            const bool splat = v.x == v.y && v.y == v.z && v.x != 0.0f;
            if (!Finite(v) || splat || camwrite::Len(rel) > 15.0f || (v.x == 0 && v.y == 0 && v.z == 0)) {
                s.out = true;
                continue;
            }
            s.sum = s.sum + rel;
            s.sq += camwrite::Dot(rel, rel);
            ++s.n;
        }
    }
    int Looks() const { return looks_; }
    float Travelled() const { return travelled_; }

    struct Hit {
        uint32_t off = 0;
        V3 meanRel;    // its mean offset from the AC (world axes)
        float spread = 0;
    };
    // The slots in every look, steadiest first (at most `k`).
    std::vector<Hit> Top(size_t k) const {
        std::vector<Hit> hits;
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& s = slots_[i];
            if (s.out || s.n != looks_ || !looks_) continue;
            Hit h;
            h.off = static_cast<uint32_t>(i * 16);
            h.meanRel = s.sum * (1.0f / s.n);
            const float var = s.sq / s.n - camwrite::Dot(h.meanRel, h.meanRel);
            h.spread = std::sqrt(var > 0 ? var : 0);
            hits.push_back(h);
        }
        for (size_t i = 1; i < hits.size(); ++i)  // a small insertion sort: steadiest first
            for (size_t j = i; j > 0 && hits[j].spread < hits[j - 1].spread; --j) std::swap(hits[j], hits[j - 1]);
        if (hits.size() > k) hits.resize(k);
        return hits;
    }

private:
    struct Slot {
        V3 sum;
        float sq = 0;
        int n = 0;
        bool out = false;
    };
    std::vector<Slot> slots_;
    int looks_ = 0;
    V3 start_;
    float travelled_ = 0;
};

// The camera the game draws is the chase camera's own result: ChrCam's matrix and the game camera agree
// (ChrCam's update ends by aiming the character with its own forward row, +0x6C0D21). In the garage, a
// menu with its own camera or a cutscene, another camera writes the game camera and they part.
inline bool SameCamera(const CamPose& a, const CamPose& b, float posEps = 0.05f, float dotMin = 0.999f) {
    return camwrite::Len(a.pos - b.pos) <= posEps && camwrite::Dot(a.fwd, b.fwd) >= dotMin &&
           camwrite::Dot(a.up, b.up) >= dotMin;
}

// PlayerIns +0x5F0 (kPlayerPos, body/PlaceMath.h): logged against the physics module's.

// Where an object holds `value` (8-byte aligned): the followed-character field.
inline std::vector<uint32_t> FindQword(const uint8_t* obj, size_t n, uint64_t value) {
    std::vector<uint32_t> at;
    for (size_t i = 0; i + 8 <= n; i += 8) {
        uint64_t v;
        std::memcpy(&v, obj + i, 8);
        if (v == value) at.push_back(static_cast<uint32_t>(i));
    }
    return at;
}

// ---- The published place (CamRig.cpp) ---------------------------------------------------------------------------

// RigPlace, not Place: body/HavokWorld.h has its own (HavokPlace), and both are built into one DLL.
struct RigPlace {
    V3 pos;                  // the AC's position, as the chase camera reads it (world, metres)
    bool hasYaw = false;
    float yawDeg = 0;        // its facing on the floor (0 = +Z, positive toward +X)
    V3 fwd{0, 0, 1};         // its +Z
    bool chase = false;      // the last 10 s looked like a chase camera's target (ChaseCheck)
    bool chaseCamDrawn = false;  // the game camera is ChrCam's result now (SameCamera; not the garage,
                                 // a menu's camera or a cutscene), from the newest look (4 a second)
    int chrCamMode = -1;     // ChrCam +0x15C
    // From the newest look (4 a second), for the facing comparison (PlaceProbes.cpp):
    bool hasStick = false;
    float stickYawDeg = 0;   // ChrCam's own camera (+0x10): the chase camera the right stick orbits
    bool hasView = false;
    float viewYawDeg = 0;    // the game camera as drawn (cam 1, else 0, 3: the camera write's when it owns it)
    uint64_t tick = 0;       // GetTickCount64 of the read
};

// The newest place is fresh for this long.
inline constexpr uint64_t kFreshMs = 100;
inline bool Fresh(const RigPlace& p, uint64_t nowMs) { return p.tick && nowMs >= p.tick && nowMs - p.tick <= kFreshMs; }

struct CamRig {
    // From the place probes' switch thread (body/PlaceProbes.h) when rubiconvr_place_camrig.txt appears
    // next to the game's exe (true) or goes (false). The first `true` opens the log and starts the probe's
    // thread; while off, that thread reads nothing of the game's and publishes nothing.
    static void Switch(bool on);
    // The newest place: a copy, no game memory, no lock. False before the first read, when the newest
    // read failed, when it is older than 100 ms, or while the probe is off. `yawDeg` may be null; it is
    // left alone when the facing is not known.
    static bool Latest(V3* pos, float* yawDeg);
    static bool Latest(RigPlace* out);
};

inline constexpr const wchar_t* kSwitchFile = L"rubiconvr_place_camrig.txt";
inline constexpr const wchar_t* kLogFile = L"rubiconvr_place_camrig.log";

}  // namespace rv::acplace
