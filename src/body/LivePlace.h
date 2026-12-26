#pragma once

// The AC's place at the moment the camera is written (docs/CAMERA-PATH.md; the head file's `step` word).
//
// The anchor thread (body/AcEyes.cpp) reads the AC AFTER a camera write woke it. The game writes its three cameras
// 37 microseconds apart, the read takes 20 to 60: mostly the drawn camera (slot 0, the last) finds this frame's
// read, but in 5 to 10 % of the frames it does not, and then it stood where the AC was in the frame BEFORE: a
// whole frame of travel (0.8 m at 90 m/s, 1.9 m at 229) behind the body, which is drawn at this frame's place.
//
//   step live   (the default) the camera write reads the place itself: one guarded copy of 0x70 bytes, at an
//               address the anchor thread has just checked. The anchor is carried there as one rigid piece.
//               Nothing is predicted, nothing is smoothed. When the place cannot be read: as `step ahead`.
//   step ahead  the last read moved on by the AC's velocity times the time between the two camera writes. Off by
//               v x (that time - the time the game moved the AC by), and by the whole change of speed in a boost.
//   step old    as it was until 2026-12-22: the velocity was taken from ANY two reads, and the second read of a
//               frame, 40 microseconds after the first, set it to 0: nothing was stepped at all.
//
// Pure (no Windows, no game code): ac_path_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "body/BodyPose.h"

namespace rv::liveplace {

using body::Xf;
using camwrite::V3;

enum class Step : int { Live = 0, Ahead = 1, Old = 2 };
inline const char* StepText(Step s) { return s == Step::Live ? "live" : s == Step::Ahead ? "ahead" : "old"; }

// The physics module's first bytes: its vtable at +0, the quaternion at +0x50, the position at +0x60
// (body/CamRig.h rig::kPhysRot, kPhysPos; AcEyes.cpp asserts they are the same).
inline constexpr uint32_t kRotAt = 0x50, kPosAt = 0x60;
inline constexpr size_t kBlock = 0x70;
// The most the AC goes between a read and the write after it: more is a load or a teleport, and the next read
// places the anchor (229 m/s for a hitch of 0.2 s is 46 m).
inline constexpr float kMost = 50.0f;
// The writes and reads of one game frame lie within this; the next frame's are 4 ms or more away (240 a second).
inline constexpr double kOneFrame = 0.002;
inline constexpr double kLongest = 0.2;  // seconds: no velocity over a longer gap
inline constexpr double kMostAge = 0.1;  // seconds: no step over an older read (acEyes::Latest refuses those too)

// Where the yaw the eyes face comes from, when it can be read at the write too.
enum class YawFrom : uint8_t { None, Physics, Address };

// Filled by the anchor thread with every good read; published with the anchor.
struct Source {
    uint64_t physics = 0, physicsVt = 0;  // the physics module and its vtable (0: nothing to read)
    float up = 0;                         // the height its state adds to the position (+0x6F0), as of the read
    Xf at;                                // the character's matrix the anchor stands on
    bool turns = false;                   // the bone turns with that matrix (else it only moves with it: `source rest`)
    YawFrom yawFrom = YawFrom::None;
    uint64_t yawObject = 0, yawVt = 0;    // Address: the object holding the yaw (radians), its vtable,
    uint32_t yawAt = 0;                   // ... and where in it
    float yawOffset = 0;                  // degrees added to it (the facing file's offset and flip)
    float yawDeg = 0;                     // that yaw as this read had it, the offset in it (BaseNow)
    bool baseFollows = false;             // the body lock's view base goes with that yaw (the player's stick turns both) ...
    float baseShare = 1;                  // ... times this (comfort/Turning.h `turnspeed` over 1) ...
    float baseTurn = 0;                   // ... or turns by itself, degrees a second (under Target Assist)
    V3 vel;                               // the AC's velocity by Travel, m/s
    int64_t qpc = 0;                      // the camera write this read came after (0: unknown)
};

// The place in a block of the module's bytes; false when it is not the module any more, or not a place.
inline bool FromBlock(const uint8_t* b, size_t n, const Source& s, Xf* out) {
    if (!b || n < kBlock || !s.physics) return false;
    uint64_t vt = 0;
    std::memcpy(&vt, b, 8);
    if (vt != s.physicsVt) return false;
    float q[4], p[3];
    std::memcpy(q, b + kRotAt, sizeof(q));
    std::memcpy(p, b + kPosAt, sizeof(p));
    const float norm = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!std::isfinite(norm) || std::fabs(norm - 1.0f) > 0.02f) return false;
    const V3 pos{p[0], p[1] + s.up, p[2]};
    if (!body::Finite(pos) || camwrite::Len(pos) > 1e5f) return false;
    *out = body::PlaceXf(pos, q);
    return true;
}

inline bool Reachable(const Source& s, const Xf& to) { return camwrite::Len(to.t - s.at.t) <= kMost; }

// The anchor (its place, its bone and the bone's axes) carried from the matrix it stands on to `to`, as one rigid
// piece.
inline void Carry(Source* s, const Xf& to, V3* place, V3* bone, V3* axisX, V3* axisY, V3* axisZ) {
    const Xf from = s->at;
    *place = *place + (to.t - from.t);
    if (s->turns) {
        *bone = body::Apply(to, body::ToLocalDir(from, *bone - from.t));
        for (V3* a : {axisX, axisY, axisZ}) *a = body::ApplyDir(to, body::ToLocalDir(from, *a));
    } else {
        *bone = *bone + (to.t - from.t);
    }
    s->at = to;
}

// One more point of the AC's, read with the anchor, brought along the same way. `s`: as read, before Carry.
inline V3 CarryPoint(const Source& s, const Xf& to, V3 p) { return body::Apply(to, body::ToLocalDir(s.at, p - s.at.t)); }

// The yaw in degrees (0 = +Z, 90 = +X): from the matrix's own +Z, or from the radians read at the address. False:
// none, or not an angle.
inline bool YawOf(const Source& s, const Xf& at, bool haveRadians, float radians, float* deg) {
    if (s.yawFrom == YawFrom::Physics) {
        if (std::fabs(at.r2.x) + std::fabs(at.r2.z) < 1e-3f) return false;
        *deg = std::atan2(at.r2.x, at.r2.z) * 57.29578f + s.yawOffset;
        return true;
    }
    if (s.yawFrom == YawFrom::Address && haveRadians && std::isfinite(radians) && std::fabs(radians) < 10.0f) {
        *deg = radians * 57.29578f + s.yawOffset;
        return true;
    }
    return false;
}

// The body lock's view base (radians) at the camera write. The base is the anchor thread's, and in some frames the write gets the one of
// the frame before: four a second while that thread asked the disk for its switch files first (runs 85 to 88). With the player turning at
// 80 degrees a second the whole world then stood 1.1 degrees back for one frame, in both eyes, and no pose the headset has says so
// (run86, 2026-12-23: 10:42:52.15, .40, .65, :55.15 and .40). So what the mech turned between that read and now is added here, the way the
// lock's next tick will. `haveNow`, `nowDeg`: the yaw read at the write (YawOf). `ageS`: from the write the read came after to this one.
inline constexpr float kMostTurn = 45.0f;  // degrees: a reset or a teleport, for the lock to judge (bodylock::kJump)
inline float BaseNow(const Source& s, float baseRad, bool haveNow, float nowDeg, double ageS) {
    float turned = 0;
    if (s.baseFollows) {
        if (haveNow && std::isfinite(nowDeg)) turned = std::remainder(nowDeg - s.yawDeg, 360.0f) * s.baseShare;
    } else if (ageS >= kOneFrame && ageS <= kMostAge) {
        turned = s.baseTurn * static_cast<float>(ageS);
    }
    if (!(std::fabs(turned) <= kMostTurn)) return baseRad;
    return turned == 0 ? baseRad : std::remainder(baseRad + turned / 57.29578f, 6.2831853f);
}

// ---- The velocity from the reads (`step ahead`, and `step live` when the place cannot be read) ------------------
//
// The physics module's +0x210 is not it: 0.0 in every one of run33's lines, also at 40 to 52 m/s.
// Timed by the camera writes the reads came after, not by when our thread got to run. A read in the same frame
// changes nothing; a missed read changes nothing (the next one spans both frames).
struct Travel {
    bool have = false;
    V3 pos, vel;
    int64_t qpc = 0;

    V3 Read(V3 p, int64_t write, double perSec) {
        const double dt = have ? static_cast<double>(write - qpc) / perSec : 0.0;
        const V3 d = p - pos;
        const float dist = camwrite::Len(d);
        if (!have || dt < 0 || dt > kLongest || dist > kMost) {
            have = true;
            vel = {};
            pos = p;
            qpc = write;
        } else if (dt >= kOneFrame) {  // the next frame's (or a later one's): standing still is a velocity too
            vel = d * static_cast<float>(1.0 / dt);
            pos = p;
            qpc = write;
        } else if (dist > 0) {
            pos = p;  // moved between two writes of one frame: its time stays the frame's first write
        }
        return vel;
    }
};

// How far to step a read that came after the camera write at `read` for a camera written at `now`: nothing in the
// frame it was read in (it IS this frame's place), its velocity times the time between the writes after that.
inline V3 AheadBy(const Source& s, int64_t now, double perSec) {
    if (!s.qpc) return {};
    const double age = static_cast<double>(now - s.qpc) / perSec;
    if (age < kOneFrame || age > kMostAge) return {};
    return s.vel * static_cast<float>(age);
}

// ---- `step old`: the velocity as AcEyes.cpp took it until 2026-12-22, kept for the comparison -------------------
struct OldTravel {
    bool have = false;
    V3 lastPos, lastVel;
    int64_t lastQ = 0;

    V3 Read(V3 p, int64_t q, double perSec) {
        V3 vel{};
        const double dt = have ? static_cast<double>(q - lastQ) / perSec : 0.0;
        const V3 d = p - lastPos;
        const float dist = camwrite::Len(d);
        if (have && dt > 0.002 && dt < 0.1 && dist < 20.0f) {
            if (dist > 1e-5f) {
                vel = d * static_cast<float>(1.0 / dt);
                lastPos = p;
                lastQ = q;
                lastVel = vel;
            } else {
                vel = dt < 0.05 ? lastVel : V3{};
                if (dt >= 0.05) lastVel = V3{};
            }
        } else {
            lastPos = p;
            lastQ = q;
            lastVel = V3{};
            have = true;
        }
        return vel;
    }
    void Missed() { have = false; }
};
inline V3 OldAheadBy(V3 vel, int64_t read, int64_t now, double perSec) {
    const double age = read ? static_cast<double>(now - read) / perSec : 0.0;
    return age > 0 && age < 0.05 ? vel * static_cast<float>(age) : V3{};
}

}  // namespace rv::liveplace
