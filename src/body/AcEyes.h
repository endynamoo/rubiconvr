#pragma once

// M3, the AC's eyes (docs/AC-EYES.md): the head camera at the AC's head. The camera write
// (render/CamWrite.cpp, `anchor ac` in rubiconvr_cam_head.txt) calls Kick() when it sees the game write
// its camera; our anchor thread then reads the AC's anchor bone in the world (body/BodyFind.h: the AC's
// placement, found by watching it move, and the moving pose or the rest pose) and publishes it; the
// watcher only reads the newest published anchor (Latest(): no game memory on its path, run12's
// flicker) and builds the camera the head moves from:
//   eye      = the anchor bone + eye_up (world up) + eye_forward (along the facing, on the floor); on other legs than
//              two, the place body/LegEyes.h finds for this AC instead of the bone (docs/LEGS.md 3)
//   facing   = the AC's own yaw when it is known (default `facing auto`; run27: the game's chase camera
//              picks up our head's turn, so its yaw is not a steady base), else the game camera's yaw;
//              `facing camera` / `facing body` force one
//   then the head on top, as before: position + the head's room-scale movement in the facing's frame
//   (times `scale`, default 1: real metres, so leaning matches what the body feels), orientation =
//   the facing's yaw x the head's rotation.
// Nothing is smoothed. Only in play: with no anchor (not found yet, the garage, a menu, a read that
// failed) or the game camera away from the AC (InPlay), the camera write leaves the game's camera
// alone (the owner, run12: the garage must not be the head's), with one log line each way.
//
// The body probe (rubiconvr_body_probe.txt next to the game; read-only) logs the finding and, each
// second, the bones next to the camera into rubiconvr_body_probe.log (VRIK-BODIES.md 6, V1 steps 1-4b
// and 6). The pure parts here: acEyes_selftest.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "body/LivePlace.h"
#include "camwrite/CamMath.h"

namespace rv::acEyes {

using camwrite::CamPose;
using camwrite::V3;

struct EyeOptions {
    float forward = 0.0f;     // metres in front of the anchor bone, along the facing (0: on the bone)
    float up = 0.0f;          // metres above it
    bool bodyFacing = false;  // the AC body's yaw instead of the game camera's
    bool autoFacing = true;   // the body's yaw when it is known, else the camera's (the default)
    bool own = true;          // the anchor's own place for the eyes, where it has one (off: the bone)
};

// The anchor, as Latest() read it.
struct Anchor {
    V3 bone;                 // the anchor bone's world position
    bool hasBodyFwd = false;
    V3 bodyFwd;              // the AC's forward (+Z of its placement), when its turn is known
    V3 acPos;                // the AC's placement (where it stands)
    V3 vel;                  // its velocity as `step old` took it (body/LivePlace.h OldTravel)
    liveplace::Source live;  // how the camera write takes the place itself, and the velocity for a step ahead
    int64_t qpc = 0;         // QueryPerformanceCounter at the read (0: unknown)
    bool fromPose = false;   // the bone from the moving pose (else from the rest pose)
    int boneIndex = -1;
    char boneName[32] = {};
    // The head's own transform (body/HeadXf.h, docs/HEAD-TRANSFORM.md; the head file's `source` word): what
    // `bone` came from (headxf::Used), and the bone's world orientation when the source has one (its X, Y and
    // Z axes in the world; `source rest` has none).
    uint8_t used = 0;
    bool hasBoneRot = false;
    V3 boneX{1, 0, 0}, boneY{0, 1, 0}, boneZ{0, 0, 1};
    // Not on two legs (body/LegEyes.h): over the axis the chest turns on, as low as this AC stands, and the head's own
    // distance ahead of it the way the player faces.
    bool ownEye = false;
    V3 eyeAxis;              // in the world
    float eyeAhead = 0;
    // Where bodyFwd comes from, for the probes' facing comparison: a constant (BodyTurn.h's TurnText for
    // the turn search, BodyPlace.h's RotText for the placement's own rotation), "" when the turn is not known.
    const char* facingFrom = "";
    uint32_t facingOff = 0;
    // Body lock (body/BodyLock.h): the yaw the view turns from, radians in the game's convention, kept apart
    // from bodyFwd (the mech's front, which still places the eyes): the auto-turn turns the mech, not the view.
    bool hasViewYaw = false;
    float viewYaw = 0;
    int stepped = 0;  // --- Comfort: the snap turns' steps in it so far, degrees (comfort/Turning.h StepLatch) ---
    // --- Cam trace (camtrace/CamTrace.h): what this read was made of, for the per-frame trace. Filled on
    // every read (a few stores); nothing else uses it. ---
    struct Trace {
        int64_t qpc = 0;       // QueryPerformanceCounter at the read
        uint32_t seq = 0;      // the anchor thread's read counter
        uint32_t kick = 0;     // the newest Kick() the read came after
        bool rigOk = false;    // follow +0x160 was read
        V3 rawBone, rawAc;     // the bone and PlayerIns +0x5F0 as read, before the rig's shift
        V3 rig, rigOff;        // follow +0x160, and the averaged offset to +0x5F0 in use
        uint8_t lockState = 0; // body lock (bodylock::State)
        float lockBase = 0, mechYaw = 0, inject = 0, lockHead = 0;  // degrees, degrees, stick, degrees
    } tr;
    // --- end Cam trace ---
};

// In play: the game camera within 100 m of the AC (a scene's camera far away is not). No facing test:
// run27's gate flipped whenever the AC turned and the chase camera swung (the owner: "ping ponged").
// The other guards: the garage's FOV, the anchor (a player object in a sortie), the hysteresis.
inline constexpr float kInPlayRange = 100.0f;
inline bool InPlay(const CamPose& game, const Anchor& a) { return camwrite::Len(a.acPos - game.pos) < kInPlayRange; }

// The garage's camera: its vertical FOV is 0.48869 rad (28 deg) [live, NATIVE-STEREO-RESEARCH 6, run6];
// missions use 0.7854 and the title 0.75049. While the game camera has the garage's FOV the AC is never
// searched for and the head camera never takes over (run17/22d8e1f: a false anchor in the garage).
inline constexpr float kGarageFovY = 0.48869f;
inline bool GarageFov(float fovY) { return std::fabs(fovY - kGarageFovY) < 0.002f; }

// Armed only once the AC has really moved (run30, 2026-12-22: a garage screen's FOV is 0.73837, not the
// garage's 0.48869, and the head took the garage's camera; the owner: "my head still has too much control
// in the garage"). The garage's AC never moves; in a sortie the player boosts. The origin restarts on
// first sight and on a jump (a load or a teleport moves it over kJump in one step), so a load's jump never
// arms; Reset() (no anchor, the garage's FOV) disarms. pure: ac_eyes_selftest.
struct MoveArm {
    static constexpr float kArm = 3.0f;    // metres from the origin that arm it
    static constexpr float kJump = 20.0f;  // metres in one step: a load or a teleport, not a move
    bool armed = false, have = false;
    V3 origin, last;
    void Reset() { *this = MoveArm{}; }
    bool Update(V3 p) {
        if (!have || camwrite::Len(p - last) > kJump) {
            origin = p;
            have = true;
            armed = false;
        }
        last = p;
        if (!armed && camwrite::Len(p - origin) >= kArm) armed = true;
        return armed;
    }
};

// The skeletons named c0000 and c0001 are the base character's rigs (the pilot), not the AC's: never
// the eyes' rest pose (22d8e1f chose c0001).
inline bool BaseCharacterRig(const char* name) {
    return name && (std::strcmp(name, "c0000") == 0 || std::strcmp(name, "c0001") == 0);
}

// On only after `onMs` of passing, off only after `offMs` of failing (22d8e1f's gate flipped every
// 0.3 s, 92 times a minute, in the garage).
struct Hysteresis {
    uint64_t onMs = 1000, offMs = 500;
    bool on = false;
    bool havePending = false;
    uint64_t pendingSince = 0;

    bool Update(bool pass, uint64_t nowMs) {
        if (pass == on) {
            havePending = false;
            return on;
        }
        if (!havePending) {
            havePending = true;
            pendingSince = nowMs;
        }
        if (nowMs - pendingSince >= (pass ? onMs : offMs)) {
            on = pass;
            havePending = false;
        }
        return on;
    }
    void Reset() { *this = Hysteresis{onMs, offMs}; }
};

// `v` on the floor, unit length; false when it points (almost) straight up or down.
inline bool Flat(V3 v, V3* out) {
    V3 f{v.x, 0, v.z};
    const float l = camwrite::Len(f);
    if (l < 1e-3f) return false;
    *out = f * (1.0f / l);
    return true;
}

// The camera the head moves from, at the AC's eyes: upright, facing the chosen yaw. `usedBody` says
// whether the body's yaw was used (asked for and known).
inline CamPose EyeBase(const CamPose& game, const Anchor& a, const EyeOptions& o, bool* usedBody = nullptr) {
    V3 f{0, 0, 1};
    bool body = false;
    if ((o.bodyFacing || o.autoFacing) && a.hasBodyFwd && Flat(a.bodyFwd, &f)) {
        body = true;
    } else if (!Flat(game.fwd, &f) && !Flat(game.up, &f)) {
        // The game camera looking straight down has its up on the floor, pointing where it faced (the
        // top of the image); neither on the floor: +Z.
        f = {0, 0, 1};
    }
    if (usedBody) *usedBody = body;
    CamPose p;
    p.fwd = f;
    p.up = {0, 1, 0};
    p.right = camwrite::Cross(p.up, f);
    p.pos = a.ownEye && o.own ? a.eyeAxis + p.up * o.up + f * (a.eyeAhead + o.forward) : a.bone + p.up * o.up + f * o.forward;
    return p;
}

// ---- The running module (AcEyes.cpp) ----------------------------------------------------------------

inline constexpr const wchar_t* kProbeFile = L"rubiconvr_body_probe.txt";
inline constexpr const wchar_t* kProbeLog = L"rubiconvr_body_probe.log";

// From the loader's thread after bridge::Start: starts the finder now when the probe's file is there.
void Start();

// The game wrote its camera: read the anchor now (on our anchor thread). Never blocks. The first call
// starts the finder and the anchor thread.
void Kick();
bool KickAndWait(uint32_t micros);

// The newest anchor (`bone`: a bone's name; null or "" for Head, else Neck; a change applies from the
// next read). No game memory read, no lock: a copy. False until the AC is found, when the newest read
// failed, or when it is older than 100 ms (`why`: one short phrase, a constant).
bool Latest(Anchor* out, const char* bone, const char** why);

// For the place probes' facing comparison (body/PlaceProbes.cpp), from any thread: the newest anchor as
// it was published. No game memory, no lock; unlike Latest it never starts the AC eyes' threads and never
// changes the bone asked for (the camera watcher owns that). False when the AC eyes are not running,
// nothing valid was published, or it is over 1 s old (`why`, when given: one short phrase, a constant).
bool Peek(Anchor* out, const char** why = nullptr);

// The head file's `source` word (0 rest, 1 pose, 2 draw, 3 body: headxf::Source), from the camera write: what the
// anchor bone is taken from, from the anchor thread's next read. An atomic store.
void SetSource(int source);

// Whether the mech turns after the pilot's head (the body lock), from how many degrees off its front, and to within how many. From any thread.
struct HeadTurn {
    bool on = false;
    float start = 15, done = 3;
};
HeadTurn TurnsAfterHead();

}  // namespace rv::acEyes
