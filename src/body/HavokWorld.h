#pragma once

// The AC's place from the game's physics world (docs/PLACE-HAVOK.md): Havok Physics 2019.1 (hknp), read
// only, through the bridge's guarded memory. The pure parts: where things are in the world, the views
// of a body, a motion and a character proxy, and the chase-offset classifier. Pure (no Windows or game
// code): havok_place_selftest.
//
// Every offset below is from our own read of armoredcore6.exe 1.9.0.0 (no ASLR, `+X` = 0x140000000 + X;
// pefile + capstone over the plain first .text, .rdata and .data, the game not run):
// - CSHavokMan's instance pointer +0x4E210F8, its vtable +0x3AC2FA8 (PHYSICAL-WORLD.md 1.3). Its +0x78
//   is the game's physics-world wrapper: the wrapper's constructor +0x14A8E70 stores vtable +0x3ACDDA8,
//   allocates 0xBB0 bytes, runs hknpWorld's constructor +0x2102E90 on them and keeps the result at
//   wrapper +0x10 (`mov [rbx+0x10], rax` at +0x14A8EE2).
// - hknpWorld (vtable +0x3E16828): its constructor builds the body manager at +0x28 (+0x2129900, then
//   +0x212BDB0 / +0x212C310 size it) and the motion manager at +0x158 (+0x214B530). Each manager keeps
//   an hkArray {data, int32 size, int32 capacity} at its +0x10, so the bodies are at world +0x38 (size
//   +0x40) and the motions at world +0x168 (size +0x170). +0x212C380 sizes the body array to the
//   capacity and marks each unused body's id 0x00FFFFFF; readers index with `id & 0xFFFFFF` and a
//   stride of 0xA0 (`lea rcx, [rax+rax*4]; shl rcx, 5`), and a body's motion with `motionId << 7`
//   (+0x2197C30, +0x2106490: `mov edx, [body+0x40]; shl rdx, 7; add [world+0x168]`).
// - The field layouts are the exe's own Havok reflection (hkReflect field records in .rdata: {flags,
//   field type, name, offset | flags << 16, declaring type}; the types in .data at +0x4D59090
//   hknpBody, +0x4D56120 hknpMotion, +0x4D52F70 hknpCharacterProxy):
//     hknpBody (0xA0): transform +0x00 (hkTransform), motionId +0x40, flags +0x44, collisionFilterInfo
//       +0x6C, id +0x70, userData +0x90;
//     hknpMotion (0x80): centerOfMass +0x00, orientation +0x10, firstAttachedBodyId +0x28,
//       linearVelocityAndSpeedLimit +0x40;
//     hknpCharacterProxy: shape +0x28, userData +0x30, bodyId +0x38, collisionFilterInfo +0x3C,
//       transform +0x50, velocity +0xB0.
// - hkTransform (Havok's public API): the rotation's three columns (each an hkVector4: the local x, y, z
//   axes in the world), then the translation. In memory that is the same 16 floats as the game camera's
//   row-vector matrix: x axis, y axis, z axis, position.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "camwrite/CamMath.h"

namespace rv::acplace {

using camwrite::CamPose;
using camwrite::V3;

namespace rva1900 {
inline constexpr uint32_t kCSHavokMan = 0x4E210F8;         // the instance pointer (.data)
inline constexpr uint32_t kCSHavokManVtable = 0x3AC2FA8;
inline constexpr uint32_t kPhysWorldVtable = 0x3ACDDA8;    // the game's wrapper at CSHavokMan +0x78
inline constexpr uint32_t kHknpWorldVtable = 0x3E16828;
}  // namespace rva1900

inline constexpr uint32_t kHavokManWorld = 0x78;     // CSHavokMan -> the game's world wrapper
inline constexpr uint32_t kWrapperHknp = 0x10;       // the wrapper -> hknpWorld
inline constexpr uint32_t kWorldBodies = 0x38;       // hknpWorld: the body array {data, size, capacity}
inline constexpr uint32_t kWorldMotions = 0x168;     // hknpWorld: the motion array
inline constexpr uint32_t kWorldReadSize = 0xBB0;    // the wrapper's allocation for it

inline constexpr uint32_t kBodySize = 0xA0;
inline constexpr uint32_t kBodyMotionId = 0x40, kBodyFlags = 0x44, kBodyFilter = 0x6C, kBodyId = 0x70, kBodyUserData = 0x90;
inline constexpr uint32_t kMotionSize = 0x80;
inline constexpr uint32_t kMotionFirstBody = 0x28, kMotionLinVel = 0x40;
inline constexpr uint32_t kProxyReadSize = 0x160;
inline constexpr uint32_t kProxyUserData = 0x30, kProxyBodyId = 0x38, kProxyTransform = 0x50, kProxyVelocity = 0xB0;
inline constexpr uint32_t kIdMask = 0x00FFFFFF;      // a body id's index bits; 0x00FFFFFF: unused

inline constexpr int kMostBodies = 65536;            // read at most this many

// ---- hkTransform -------------------------------------------------------------------------------------

struct HkXf {
    V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};  // the rotation's columns: the local axes in the world
    V3 t;                                   // the translation
};

// 64 bytes at `p`. False when not finite, not a rotation (unit, orthogonal axes, right-handed, to 1e-2),
// or the translation is beyond 100 km.
inline bool ParseHkTransform(const uint8_t* p, HkXf* out) {
    float f[16];
    std::memcpy(f, p, sizeof(f));
    for (int i : {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14})
        if (!std::isfinite(f[i])) return false;
    HkXf x;
    x.x = {f[0], f[1], f[2]};
    x.y = {f[4], f[5], f[6]};
    x.z = {f[8], f[9], f[10]};
    x.t = {f[12], f[13], f[14]};
    constexpr float e = 1e-2f;
    using camwrite::Dot;
    using camwrite::Len;
    if (std::fabs(Len(x.x) - 1) > e || std::fabs(Len(x.y) - 1) > e || std::fabs(Len(x.z) - 1) > e) return false;
    if (std::fabs(Dot(x.x, x.y)) > e || std::fabs(Dot(x.x, x.z)) > e || std::fabs(Dot(x.y, x.z)) > e) return false;
    if (Len(camwrite::Cross(x.x, x.y) - x.z) > 4 * e) return false;
    if (std::fabs(x.t.x) > 1e5f || std::fabs(x.t.y) > 1e5f || std::fabs(x.t.z) > 1e5f) return false;
    *out = x;
    return true;
}

inline bool IdentityRotation(const HkXf& x, float eps = 1e-4f) {
    return std::fabs(x.x.x - 1) < eps && std::fabs(x.y.y - 1) < eps && std::fabs(x.z.z - 1) < eps;
}

// Degrees about +Y of a direction on the floor (0: +Z, 90: +X), as BodyPose.h's YawDeg.
inline float YawOf(V3 d) { return std::atan2(d.x, d.z) * 57.29578f; }

// The yaw of the local +Z axis (the body's forward), and whether there is one: a rotation that is the
// identity (a character proxy's upright capsule) or a +Z pointing straight up or down has no yaw.
inline bool BodyYaw(const HkXf& x, float* deg) {
    if (IdentityRotation(x)) return false;
    if (std::fabs(x.z.x) + std::fabs(x.z.z) < 1e-3f) return false;
    *deg = YawOf(x.z);
    return true;
}

// ---- hknpBody, hknpMotion, hknpCharacterProxy -------------------------------------------------------

struct BodyView {
    HkXf xf;
    bool rigid = false;     // its transform parsed
    uint32_t motionId = 0;  // 0: the static motion (map collision)
    uint32_t flags = 0;
    uint32_t filter = 0;
    uint32_t id = 0;        // raw: the low 24 bits are its index
    uint64_t userData = 0;
};

inline void ParseBody(const uint8_t* p, BodyView* out) {
    BodyView b;
    b.rigid = ParseHkTransform(p, &b.xf);
    std::memcpy(&b.motionId, p + kBodyMotionId, 4);
    std::memcpy(&b.flags, p + kBodyFlags, 4);
    std::memcpy(&b.filter, p + kBodyFilter, 4);
    std::memcpy(&b.id, p + kBodyId, 4);
    std::memcpy(&b.userData, p + kBodyUserData, 8);
    *out = b;
}

// A body in use at array index `index`: its id names that index (unused ones say 0x00FFFFFF).
inline bool BodyInUse(const BodyView& b, int index) {
    return (b.id & kIdMask) != kIdMask && static_cast<int>(b.id & kIdMask) == index && b.rigid;
}
inline bool BodyMoves(const BodyView& b) { return b.motionId != 0; }

struct MotionView {
    V3 com;
    V3 vel;
    uint32_t firstBody = 0;
};

inline bool ParseMotion(const uint8_t* p, MotionView* out) {
    float f[4];
    std::memcpy(f, p, 12);
    out->com = {f[0], f[1], f[2]};
    std::memcpy(f, p + kMotionLinVel, 12);
    out->vel = {f[0], f[1], f[2]};
    std::memcpy(&out->firstBody, p + kMotionFirstBody, 4);
    for (float v : {out->com.x, out->com.y, out->com.z, out->vel.x, out->vel.y, out->vel.z})
        if (!std::isfinite(v) || std::fabs(v) > 1e5f) return false;
    return true;
}

struct ProxyView {
    HkXf xf;
    bool rigid = false;
    V3 vel;
    uint32_t bodyId = 0;
    uint64_t userData = 0;
};

inline bool ParseProxy(const uint8_t* p, ProxyView* out) {
    ProxyView v;
    v.rigid = ParseHkTransform(p + kProxyTransform, &v.xf);
    float f[3];
    std::memcpy(f, p + kProxyVelocity, 12);
    v.vel = {f[0], f[1], f[2]};
    std::memcpy(&v.bodyId, p + kProxyBodyId, 4);
    std::memcpy(&v.userData, p + kProxyUserData, 8);
    *out = v;
    return v.rigid;
}

// ---- The chase-offset classifier ---------------------------------------------------------------------

// A point's place in the camera's frame: (right, up, forward), metres.
inline V3 CameraLocal(const CamPose& cam, V3 world) {
    const V3 d = world - cam.pos;
    return {camwrite::Dot(d, cam.right), camwrite::Dot(d, cam.up), camwrite::Dot(d, cam.fwd)};
}

// Where a chase camera has the AC (AC-EYES.md 1b, run22): 5-40 m ahead, within 8 m up or down, 10 m aside.
inline constexpr float kChaseMinFwd = 5.0f, kChaseMaxFwd = 40.0f, kChaseMaxUp = 8.0f, kChaseMaxRight = 10.0f;
inline bool InChaseBox(V3 local) {
    return local.z >= kChaseMinFwd && local.z <= kChaseMaxFwd && std::fabs(local.y) <= kChaseMaxUp &&
           std::fabs(local.x) <= kChaseMaxRight;
}

// One body watched at a few looks a second: over the last kWindow looks, did it stay where a chase camera
// has the AC while it travelled? Qualifies with kMinLooks or more looks, all of: 80 % of them in the
// chase box (and the mean too); its camera-frame place wandering (RMS) no more than 2 m or a fifth of its
// mean distance; and kMinTravel metres or more between its places in the window (it moved: a boost).
// `Holds` is the weaker test that keeps a chosen body while the AC stands still: the same without the
// travel.
class ChaseTrack {
public:
    static constexpr int kWindow = 40;       // 10 s at four looks a second
    static constexpr int kMinLooks = 12;     // 3 s
    static constexpr float kMinTravel = 15.0f;
    static constexpr float kInBoxShare = 0.8f;

    void Reset() { *this = ChaseTrack{}; }

    void Add(const CamPose& cam, V3 world) {
        Look& l = looks_[next_ % kWindow];
        l.world = world;
        l.local = CameraLocal(cam, world);
        ++next_;
    }

    int Looks() const { return next_ < kWindow ? next_ : kWindow; }

    struct Stats {
        int looks = 0;
        V3 meanLocal;
        float spread = 0;    // RMS of the camera-frame place about its mean
        float meanDist = 0;
        float travel = 0;    // the most distance between two of the window's world places (from its first)
        float inBox = 0;     // share of looks in the chase box
    };

    Stats Get() const {
        Stats s;
        s.looks = Looks();
        if (!s.looks) return s;
        const int first = next_ - s.looks;
        V3 sum;
        float dist = 0;
        int box = 0;
        for (int i = first; i < next_; ++i) {
            const Look& l = looks_[i % kWindow];
            sum = sum + l.local;
            dist += camwrite::Len(l.local);
            if (InChaseBox(l.local)) ++box;
        }
        const float n = static_cast<float>(s.looks);
        s.meanLocal = sum * (1.0f / n);
        s.meanDist = dist / n;
        s.inBox = box / n;
        float var = 0;
        const V3 start = looks_[first % kWindow].world;
        for (int i = first; i < next_; ++i) {
            const Look& l = looks_[i % kWindow];
            const V3 d = l.local - s.meanLocal;
            var += camwrite::Dot(d, d);
            const float t = camwrite::Len(l.world - start);
            if (t > s.travel) s.travel = t;
        }
        s.spread = std::sqrt(var / n);
        return s;
    }

    static bool Steady(const Stats& s) {
        const float allowed = s.meanDist / 5 > 2.0f ? s.meanDist / 5 : 2.0f;
        return s.looks >= kMinLooks && s.inBox >= kInBoxShare && InChaseBox(s.meanLocal) && s.spread <= allowed;
    }
    static bool Qualifies(const Stats& s) { return Steady(s) && s.travel >= kMinTravel; }
    static bool Holds(const Stats& s) { return Steady(s); }

private:
    struct Look {
        V3 world, local;
    };
    Look looks_[kWindow];
    int next_ = 0;
};

// A camera jump this far between two looks is a cut or a load: every track starts again.
inline constexpr float kCutJump = 25.0f;

// ---- The ground truth: PlayerIns +0x5F0 (live, run27) --------------------------------------------------

// The AC-eyes motion search found the AC's world position at PlayerIns +0x5F0 in run27 (steady at (0, -5.5,
// 26.2) in the chase camera's frame, 0.3 m wander). The player's Havok body is the one whose translation
// is within kTruthMatch of it; its rotation is the AC's facing.
inline constexpr uint32_t kPlayerPos = 0x5F0;
inline constexpr float kTruthMatch = 3.0f;

// Around kPlayerPos, the PlayerIns's own turn, if it keeps one: the bytes [kTurnScanFrom, kTurnScanTo).
inline constexpr uint32_t kTurnScanFrom = 0x500, kTurnScanTo = 0x700;

// The +Z axis turned by the unit quaternion (x, y, z, w).
inline V3 QuatForward(const float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return {2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)};
}

enum class TurnKind : uint8_t { Quat, Rows };
struct TurnCandidate {
    uint32_t off = 0;   // in the scanned object
    TurnKind kind = TurnKind::Quat;
    float yawDeg = 0;   // of the turned +Z (a quaternion) or of the third row (three rows)
};

// Every 16-byte-aligned unit quaternion that is not the identity and turns +Z off the vertical, and every
// three consecutive 16-byte rows that form a right-handed rotation (not the identity), in `n` bytes at
// `p`; `base` is p's offset in its object.
inline int TurnCandidates(const uint8_t* p, size_t n, uint32_t base, TurnCandidate* out, int most) {
    int count = 0;
    for (size_t off = 0; off + 16 <= n && count < most; off += 16) {
        float q[4];
        std::memcpy(q, p + off, 16);
        bool finite = true;
        for (float v : q) finite &= std::isfinite(v);
        if (!finite) continue;
        const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (std::fabs(len - 1) < 1e-3f && std::fabs(std::fabs(q[3]) - 1) > 1e-4f) {
            const V3 f = QuatForward(q);
            if (std::fabs(f.x) + std::fabs(f.z) > 0.2f) out[count++] = {base + static_cast<uint32_t>(off), TurnKind::Quat, YawOf(f)};
        }
        if (off + 48 <= n && count < most) {
            HkXf x;
            uint8_t rows[64] = {};
            std::memcpy(rows, p + off, 48);
            if (ParseHkTransform(rows, &x) && !IdentityRotation(x)) {
                float yaw = 0;
                if (BodyYaw(x, &yaw)) out[count++] = {base + static_cast<uint32_t>(off), TurnKind::Rows, yaw};
            }
        }
    }
    return count;
}

// ---- The published place ---------------------------------------------------------------------------------

enum class How : uint8_t { None, Owner, Chase, Truth };
inline const char* HowText(How h) {
    switch (h) {
        case How::Truth: return "the body at PlayerIns +0x5F0 (run27's AC position)";
        case How::Owner: return "the player's own (linked from PlayerIns)";
        case How::Chase: return "the chase camera's (stays 5-40 m ahead while it travels)";
        case How::None: return "none";
    }
    return "?";
}

struct Place {
    uint64_t tick = 0;      // GetTickCount64 of the read
    How how = How::None;
    int body = -1;          // the body's index in the world's array (-1: a proxy without a body)
    uint32_t bodyId = 0;    // its raw id (checked on every read)
    uint64_t proxy = 0;     // the character proxy it is, when it is one
    uint64_t world = 0;     // the hknpWorld its body is in
    V3 pos;                 // its transform's translation (world metres)
    bool hasYaw = false;
    float yawDeg = 0;       // its +Z's yaw
    V3 fwd{0, 0, 1};        // its +Z
    V3 vel;                 // its motion's linear velocity (m/s)
};

}  // namespace rv::acplace
