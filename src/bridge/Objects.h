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
// WorldChrMan's most-read field: [guess] the player (VRIK-BODIES.md 2.3), checked by PlayerIns' vtable.
inline constexpr uint32_t kWorldChrManPlayer = 0xA5A0;
// PlayerIns: where the AC stands in the world, three floats (metres) [live, run27: found by watching it
// move with the chase camera, docs/AC-EYES.md 1b; y 6.0 on the AC test's floor].
inline constexpr uint32_t kPlayerPosition = 0x5F0;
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

}  // namespace rv::bridge
