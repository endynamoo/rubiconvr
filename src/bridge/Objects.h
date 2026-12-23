#pragma once

// The game bridge's third layer (docs/GAME-BRIDGE.md): typed views of the game's objects. A view holds
// an object's address and the vtable it must have; every accessor checks that vtable first and goes
// through Memory (guarded reads, the write policy), so a freed or swapped object is refused, never read
// as the wrong thing. The layouts are 1.9.0.0's (NATIVE-STEREO-RESEARCH.md 2 and 6, VRIK-BODIES.md 2.3);
// on another build the write features stay off (Status.h). Pure: bridge_objects_selftest.

#include <cstddef>
#include <cstdint>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"

namespace rv::bridge {

namespace layout {
// CSCamera (0x40 bytes): four perspective cameras (0x130 bytes each) at +0x08..+0x20.
inline constexpr size_t kCSCameraSize = 0x40;
inline constexpr size_t kCameraCount = 4;
inline constexpr size_t kCameraPtrOffset[kCameraCount] = {0x08, 0x10, 0x18, 0x20};
inline constexpr size_t kPerspSize = 0x130;
// The camera-to-world matrix: row-vector, rows right / up / forward / position (live, NS-RESEARCH 6).
inline constexpr size_t kWorldMatrix = 0x10;
// Each lens value has copies in an interpolator block; which one the renderer reads is not known, so
// a write sets them all (as camwrite does).
inline constexpr uint32_t kFov[] = {0x54, 0x58, 0x5C, 0x6C, 0x70};     // vertical FOV, radians
inline constexpr uint32_t kAspect[] = {0x78, 0x7C, 0x80, 0x90, 0x94};
inline constexpr uint32_t kNear[] = {0x9C, 0xA0, 0xA4, 0xB4, 0xB8};
inline constexpr uint32_t kFar[] = {0xC0, 0xC4, 0xD8, 0xDC};
// The lens shift, right and up, as a share of the image's height [static: the constructor sets 0, the projection's builder moves
// its window by it; read as 0 in run92] (docs/EYE-TEMPORAL.md "The jitter").
inline constexpr uint32_t kShiftX[] = {0xE4, 0xE8, 0xEC, 0xFC, 0x100};
inline constexpr uint32_t kShiftY[] = {0x108, 0x10C, 0x110, 0x120, 0x124};
inline constexpr size_t kShiftCopies = sizeof(kShiftX) / sizeof(kShiftX[0]);
// WorldChrMan's most-read field: [guess] the player (VRIK-BODIES.md 2.3), checked by PlayerIns' vtable.
inline constexpr uint32_t kWorldChrManPlayer = 0xA5A0;
// PlayerIns: where the AC stands in the world, three floats (metres) [live, run27: found by watching it
// move with the chase camera, docs/AC-EYES.md 1b; y 6.0 on the AC test's floor]. With a target it is the
// TARGET's point instead [live, run56: LOCK-ON.md 1.1]: the AC's place is the physics module's (body/LockOn.h).
inline constexpr uint32_t kPlayerPosition = 0x5F0;
// --- Face-look (FACE-LOOK.md 2) ---
// ChrCam, the player's camera rig: [WorldChrMan] + 0xA790 (AC-PLACE-CAMRIG.md 1), 0x1190 bytes, a camera
// of its own (its camera-to-world matrix at +0x10 like CSCamera's cameras: rows right, up, forward, position).
inline constexpr uint32_t kWorldChrManChrCam = 0xA790;
inline constexpr size_t kChrCamSize = 0x1190;
inline constexpr uint32_t kChrCamMatrix = 0x10;
inline constexpr uint32_t kChrCamFollow = 0x130;     // its follow camera, ChrFollowCam2
inline constexpr uint32_t kChrCamMode = 0x15C;       // int: 0 Follow ... 7 Garage, 8 FallDie (FACE-LOOK.md 2.3)
inline constexpr uint32_t kChrCamBlendLeft = 0x160;  // seconds left of a mode blend
inline constexpr uint32_t kChrCamBlendTime = 0x164;  // its length
inline constexpr int32_t kChrCamModeFollow = 0;
// ChrFollowCam2 (0xAD0 bytes): m_camRot, four floats (pitch, yaw, 0, 0) in radians (FACE-LOOK.md 2.2).
inline constexpr size_t kFollowCamSize = 0xAD0;
inline constexpr uint32_t kFollowCamRot = 0x1E0;        // x: pitch
inline constexpr uint32_t kFollowCamYaw = 0x1E4;        // y: yaw, atan2(dir.x, dir.z)
inline constexpr uint32_t kFollowCamPitchPrev = 0x210;  // the pitch its smoothing starts from
// Lock-on (LOCK-ON.md 1.2, static read, not yet seen live): the target's id (-1: none), and whether the last update
// turned m_camRot to it (Target Assist). The flag the update itself tests, +0x5A8, is cleared at its end.
inline constexpr uint32_t kFollowCamTargetId = 0x5A0;
inline constexpr uint32_t kFollowCamLocked = 0x5AA;
// --- end Face-look ---
}  // namespace layout

// An object of a known class: its address and the vtable it must still have.
class ObjectView {
public:
    ObjectView() = default;
    ObjectView(Memory* m, uint64_t object, uint64_t vtable) : m_(m), obj_(object), vt_(vtable) {}
    uint64_t Address() const { return obj_; }
    // The object is there and still of its class (checked on every call).
    bool Valid() const { return m_ && m_->HasVtable(obj_, vt_); }

protected:
    template <class T>
    bool Get(uint32_t off, T* out) const {
        return Valid() && m_->Read(static_cast<uintptr_t>(obj_ + off), out);
    }
    template <class T>
    bool Set(uint32_t off, const T& v) const {
        return Valid() && m_->Write(static_cast<uintptr_t>(obj_ + off), v);
    }
    bool GetBytes(uint32_t off, void* dst, size_t n) const {
        return Valid() && m_->ReadBytes(static_cast<uintptr_t>(obj_ + off), dst, n);
    }
    bool SetBytes(uint32_t off, const void* src, size_t n) const {
        return Valid() && m_->WriteBytes(static_cast<uintptr_t>(obj_ + off), src, n);
    }
    Memory* m_ = nullptr;
    uint64_t obj_ = 0;
    uint64_t vt_ = 0;
};

// One of CSCamera's perspective cameras.
class Camera : public ObjectView {
public:
    using ObjectView::ObjectView;
    // The 4x4 camera-to-world matrix, 16 floats row by row.
    bool World(float out[16]) const { return GetBytes(layout::kWorldMatrix, out, 64); }
    bool SetWorld(const float m[16]) const { return SetBytes(layout::kWorldMatrix, m, 64); }
    bool FovY(float* out) const { return Get(layout::kFov[0], out); }
    bool Aspect(float* out) const { return Get(layout::kAspect[0], out); }
    bool Near(float* out) const { return Get(layout::kNear[0], out); }
    bool Far(float* out) const { return Get(layout::kFar[0], out); }
    // All five FOV copies.
    bool SetFovY(float radians) const {
        for (uint32_t off : layout::kFov) {
            if (!Set(off, radians)) return false;
        }
        return true;
    }
    // The near plane's five copies (which one the renderer reads is not known), read and written.
    static constexpr size_t kNearCopies = sizeof(layout::kNear) / sizeof(layout::kNear[0]);
    bool NearCopies(float out[kNearCopies]) const {
        for (size_t i = 0; i < kNearCopies; ++i) {
            if (!Get(layout::kNear[i], &out[i])) return false;
        }
        return true;
    }
    bool SetNearCopies(const float v[kNearCopies]) const {
        for (size_t i = 0; i < kNearCopies; ++i) {
            if (!Set(layout::kNear[i], v[i])) return false;
        }
        return true;
    }
    // The whole object, for the probe's scan of its fields.
    bool Bytes(uint8_t out[layout::kPerspSize]) const { return GetBytes(0, out, layout::kPerspSize); }
};

// The CSCamera singleton: [CSCamera] -> the object, then its four cameras.
class CameraManager : public ObjectView {
public:
    using ObjectView::ObjectView;
    static CameraManager Find(Memory& m, const AddressTable& t) {
        const uintptr_t slot = t.Get(Addr::CSCamera);
        const uint64_t vt = t.Get(Addr::CSCameraVtable);
        uint64_t p = 0;
        if (!slot || !vt || !m.Read(slot, &p) || !PlausiblePointer(p)) return {};
        CameraManager c(&m, p, vt);
        c.perspVt_ = t.Get(Addr::PerspCameraVtable);
        return c;
    }
    // Camera i (0..3); not Valid() when its pointer is null or its vtable is not the perspective one.
    Camera At(size_t i) const {
        uint64_t p = 0;
        if (i >= layout::kCameraCount || !perspVt_ || !Get(static_cast<uint32_t>(layout::kCameraPtrOffset[i]), &p) ||
            !PlausiblePointer(p))
            return {};
        return Camera(m_, p, perspVt_);
    }
    bool Bytes(uint8_t out[layout::kCSCameraSize]) const { return GetBytes(0, out, layout::kCSCameraSize); }

private:
    uint64_t perspVt_ = 0;
};

// The player's PlayerIns: [WorldChrMan] -> +0xA5A0, checked by PlayerIns' vtable. Read-only for now.
class Player : public ObjectView {
public:
    using ObjectView::ObjectView;
    static Player Find(Memory& m, const AddressTable& t) {
        const uintptr_t slot = t.Get(Addr::WorldChrMan);
        const uint64_t wcmVt = t.Get(Addr::WorldChrManVtable);
        const uint64_t vt = t.Get(Addr::PlayerInsVtable);
        if (!slot || !wcmVt || !vt) return {};
        uint64_t wcm = 0;
        if (!m.Read(slot, &wcm) || !m.HasVtable(wcm, wcmVt)) return {};
        Chain c;
        c.start = slot;
        c.off[0] = layout::kWorldChrManPlayer;
        c.steps = 1;
        const ChainResult r = m.Walk(c);
        if (!r.ok()) return {};
        return Player(&m, r.value, vt);
    }
    // Where the AC stands: finite, under 100 km from the origin, not one value in all three lanes.
    bool Position(float out[3]) const {
        float v[3];
        if (!GetBytes(layout::kPlayerPosition, v, sizeof(v))) return false;
        for (float f : v)
            if (!(f == f) || f > 1e5f || f < -1e5f) return false;
        const bool splat = v[0] == v[1] && v[1] == v[2] && v[0] != 0.0f;
        if (splat) return false;
        out[0] = v[0];
        out[1] = v[1];
        out[2] = v[2];
        return true;
    }
};

// --- Face-look (FACE-LOOK.md 2) ---

// A float the game keeps as an angle in radians: finite and within two turns.
inline bool PlausibleAngle(float v) { return v == v && v <= 12.6f && v >= -12.6f; }

// ChrCam's follow camera, ChrFollowCam2 (vtable checked on every call). Its orientation, m_camRot, read
// and written as two floats; any other float of the object only by an explicit offset (the switch file's
// escape hatch), 4-aligned and inside the object, and only over a value that is already a plausible angle.
class FollowCam : public ObjectView {
public:
    using ObjectView::ObjectView;
    // m_camRot's pitch (x) and yaw (y), radians.
    bool CamRot(float* pitch, float* yaw) const {
        float v[2];
        if (!GetBytes(layout::kFollowCamRot, v, sizeof(v)) || !PlausibleAngle(v[0]) || !PlausibleAngle(v[1])) return false;
        *pitch = v[0];
        *yaw = v[1];
        return true;
    }
    static bool FieldOk(uint32_t off) { return (off & 3) == 0 && off >= 8 && off + 4 <= layout::kFollowCamSize; }
    bool Float(uint32_t off, float* out) const { return FieldOk(off) && Get(off, out); }
    // Writes `v` at `off` when the float there now is a plausible angle (never over a pointer or a flag).
    bool SetAngle(uint32_t off, float v) const {
        float now = 0;
        if (!PlausibleAngle(v) || !Float(off, &now) || !PlausibleAngle(now)) return false;
        return Set(off, v);
    }
    bool Bytes(uint8_t out[layout::kFollowCamSize]) const { return GetBytes(0, out, layout::kFollowCamSize); }
};

// ChrCam, the player's camera rig: [WorldChrMan] + 0xA790, checked by its vtable.
class ChrCam : public ObjectView {
public:
    using ObjectView::ObjectView;
    static ChrCam Find(Memory& m, const AddressTable& t) {
        const uintptr_t slot = t.Get(Addr::WorldChrMan);
        const uint64_t wcmVt = t.Get(Addr::WorldChrManVtable);
        const uint64_t vt = t.Get(Addr::ChrCamVtable);
        if (!slot || !wcmVt || !vt) return {};
        uint64_t wcm = 0;
        if (!m.Read(slot, &wcm) || !m.HasVtable(wcm, wcmVt)) return {};
        Chain c;
        c.start = slot;
        c.off[0] = layout::kWorldChrManChrCam;
        c.steps = 1;
        const ChainResult r = m.Walk(c);
        if (!r.ok()) return {};
        ChrCam cam(&m, r.value, vt);
        cam.followVt_ = t.Get(Addr::FollowCam2Vtable);
        return cam;
    }
    // Its camera-to-world matrix, 16 floats.
    bool World(float out[16]) const { return GetBytes(layout::kChrCamMatrix, out, 64); }
    bool Mode(int32_t* out) const { return Get(layout::kChrCamMode, out); }
    bool Blend(float* left, float* length) const {
        return Get(layout::kChrCamBlendLeft, left) && Get(layout::kChrCamBlendTime, length);
    }
    // The follow camera's pointer as stored (0 when unreadable), and its view: not Valid() when it is not
    // a ChrFollowCam2.
    uint64_t FollowPointer() const {
        uint64_t p = 0;
        return Get(layout::kChrCamFollow, &p) && PlausiblePointer(p) ? p : 0;
    }
    FollowCam Follow() const {
        const uint64_t p = FollowPointer();
        if (!p || !followVt_) return {};
        return FollowCam(m_, p, followVt_);
    }
    bool Bytes(uint8_t out[layout::kChrCamSize]) const { return GetBytes(0, out, layout::kChrCamSize); }

private:
    uint64_t followVt_ = 0;
};
// --- end Face-look ---

}  // namespace rv::bridge
