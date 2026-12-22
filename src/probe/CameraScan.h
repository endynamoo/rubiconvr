#pragma once

// M2 step P1: the game's camera objects, read as data (docs/NATIVE-STEREO-RESEARCH.md section 2).
// [0x144E09E80] -> CSCamera (0x40 bytes, vtable 0x1437D4200) -> four perspective cameras at
// +0x08/+0x10/+0x18/+0x20 (0x130 bytes, vtable 0x1438D7050), each with a 4x4 at +0x10 (identity
// from the base constructor). Their other fields (FOV, aspect, near, far) are not known yet: this
// file lists the floats that could be one of them, for the probe log to narrow down live. Pure (no
// Windows or game code): ns_camera_selftest.
//
// The addresses and the layout now live in the game bridge (bridge/Addresses.h, bridge/Objects.h);
// the names below stay for camwrite until it moves onto the bridge (docs/GAME-BRIDGE.md, phase 2).
// The NS probe reads the cameras through the bridge.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bridge/Addresses.h"
#include "bridge/Objects.h"
#include "probe/MatrixScan.h"

namespace rv::nsprobe {

// 1.9.0.0's, from the bridge's registry (image base 0x140000000, no ASLR). New code asks the bridge
// (bridge::Address), which checks them at start.
inline constexpr uint64_t kCameraSlot = bridge::kImageBase + bridge::rva1900::kCSCamera;  // CSCamera* (.data)
inline constexpr uint64_t kCSCameraVtable = bridge::kImageBase + bridge::rva1900::kCSCameraVtable;
inline constexpr uint64_t kPerspVtable = bridge::kImageBase + bridge::rva1900::kPerspCameraVtable;
inline constexpr size_t kCSCameraSize = bridge::layout::kCSCameraSize;
inline constexpr size_t kPerspSize = bridge::layout::kPerspSize;
inline constexpr size_t kCameraCount = bridge::layout::kCameraCount;
inline constexpr const size_t (&kCameraPtrOffset)[kCameraCount] = bridge::layout::kCameraPtrOffset;
inline constexpr size_t kCameraMatrixOffset = bridge::layout::kWorldMatrix;  // 4x4 floats, to +0x50

// What a float could be, as bits.
enum FloatKind : uint8_t {
    kMaybeFov = 1,     // a vertical FOV in radians, 0.5..2.5
    kMaybeAspect = 2,  // 1.0..3.0
    kMaybeNear = 4,    // 0.01..1
    kMaybeFar = 8,     // over 100 (and finite, under 1e7)
};

struct FloatCandidate {
    uint32_t offset = 0;
    float value = 0;
    uint8_t kinds = 0;
};

inline uint8_t KindsOf(float v) {
    if (!std::isfinite(v)) return 0;
    uint8_t k = 0;
    if (v >= 0.5f && v <= 2.5f) k |= kMaybeFov;
    if (v >= 1.0f && v <= 3.0f) k |= kMaybeAspect;
    if (v >= 0.01f && v <= 1.0f) k |= kMaybeNear;
    if (v > 100.0f && v < 1e7f) k |= kMaybeFar;
    return k;
}

// The floats of one perspective camera that fit a lens field, outside the matrix at +0x10..+0x50
// (its terms fit everything) and skipping 8-byte-aligned pointers (a canonical user-mode address
// read as two floats).
inline std::vector<FloatCandidate> ScanCameraFloats(const uint8_t* obj, size_t size) {
    std::vector<FloatCandidate> out;
    if (!obj) return out;
    for (size_t off = 0; off + 4 <= size; off += 4) {
        if (off >= kCameraMatrixOffset && off < kCameraMatrixOffset + 64) continue;
        if (off % 8 == 0 && off + 8 <= size) {
            uint64_t q = 0;
            std::memcpy(&q, obj + off, 8);
            if (q >= 0x10000ull && q < 0x00007FFFFFFFFFFFull && (q & 7) == 0) {
                off += 4;  // the pointer's high half too
                continue;
            }
        }
        float v = 0;
        std::memcpy(&v, obj + off, 4);
        const uint8_t k = KindsOf(v);
        if (k) out.push_back({static_cast<uint32_t>(off), v, k});
    }
    return out;
}

inline std::string KindsText(uint8_t k) {
    std::string s;
    if (k & kMaybeFov) s += "fov/";
    if (k & kMaybeAspect) s += "aspect/";
    if (k & kMaybeNear) s += "near/";
    if (k & kMaybeFar) s += "far/";
    if (!s.empty()) s.pop_back();
    return s;
}

// The camera's matrix at +0x10 (row-vector: rows 0-2 axes, row 3 the position).
inline Mat4 CameraMatrix(const uint8_t* obj) { return LoadMat4(obj + kCameraMatrixOffset); }

// Whether a camera moved between two reads (any term by more than eps).
inline bool Moved(const Mat4& before, const Mat4& after, float eps = 1e-4f) {
    return MaxAbsDiff(before, after) > eps;
}

// " pos=(x,y,z) fwd=(x,y,z)": row 3 and row 2 as stored.
inline std::string CompactPose(const Mat4& m) {
    char text[128];
    std::snprintf(text, sizeof(text), "pos=(%.2f,%.2f,%.2f) fwd=(%.3f,%.3f,%.3f)", m.m[3][0], m.m[3][1], m.m[3][2],
                  m.m[2][0], m.m[2][1], m.m[2][2]);
    return text;
}

// How well a CB matrix matches a camera's world matrix, as a view (its inverse) or as itself.
struct CameraMatch {
    bool asView = false;     // the CB holds the camera's inverse (a view matrix)
    float error = 1e30f;     // the worst term, all 16
    float rotError = 1e30f;  // the 3x3 only (a camera-relative view has no translation)
};

inline CameraMatch MatchCamera(const Mat4& cameraWorld, const Rigid& cb) {
    CameraMatch best;
    if (!cb.ok || !ClassifyRigid(cameraWorld).ok) return best;
    const Mat4 view = RigidInverse(cameraWorld);
    const float viewErr = MaxAbsDiff(view, cb.rows), worldErr = MaxAbsDiff(cameraWorld, cb.rows);
    const float viewRot = MaxAbsDiff3(view, cb.rows), worldRot = MaxAbsDiff3(cameraWorld, cb.rows);
    if (viewRot <= worldRot) {
        best.asView = true;
        best.error = viewErr;
        best.rotError = viewRot;
    } else {
        best.error = worldErr;
        best.rotError = worldRot;
    }
    return best;
}

// The camera's float that equals a CB projection's vertical FOV (radians or degrees), if any.
inline bool FindFov(const std::vector<FloatCandidate>& floats, const uint8_t* obj, size_t size, float fovY,
                    uint32_t* offset, bool* degrees) {
    if (std::fabs(fovY) < 1e-6f) return false;
    for (const auto& c : floats) {
        if ((c.kinds & kMaybeFov) && std::fabs(c.value - fovY) < 1e-3f) {
            *offset = c.offset;
            *degrees = false;
            return true;
        }
    }
    const float deg = fovY * 57.29577951f;
    for (size_t off = 0; obj && off + 4 <= size; off += 4) {
        if (off >= kCameraMatrixOffset && off < kCameraMatrixOffset + 64) continue;
        float v = 0;
        std::memcpy(&v, obj + off, 4);
        if (std::isfinite(v) && std::fabs(v - deg) < 0.05f) {
            *offset = static_cast<uint32_t>(off);
            *degrees = true;
            return true;
        }
    }
    return false;
}

}  // namespace rv::nsprobe
