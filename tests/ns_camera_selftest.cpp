// M2 P1: the camera objects' scan (src/probe/CameraScan.h). Run:
//   build\bin\ns_camera_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "probe/CameraScan.h"

using namespace rv::nsprobe;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void PutF(uint8_t* obj, size_t off, float v) { std::memcpy(obj + off, &v, 4); }
const FloatCandidate* At(const std::vector<FloatCandidate>& c, uint32_t off) {
    for (const auto& x : c)
        if (x.offset == off) return &x;
    return nullptr;
}
}  // namespace

int main() {
    Check(kCameraSlot == 0x144E09E80ull && kPerspSize == 0x130 && kCameraPtrOffset[3] == 0x20,
          "the static reading's addresses");

    uint8_t obj[kPerspSize]{};
    const uint64_t vt = kPerspVtable;
    std::memcpy(obj, &vt, 8);
    const Mat4 id = Identity();
    std::memcpy(obj + kCameraMatrixOffset, &id, 64);
    PutF(obj, 0x60, 1.0471976f);   // FOV, radians
    PutF(obj, 0x64, 1.7777778f);   // aspect
    PutF(obj, 0x68, 0.1f);         // near
    PutF(obj, 0x6C, 5000.0f);      // far
    PutF(obj, 0x70, -3.0f);        // nothing
    const uint64_t heap = 0x000001A2B3C4D5E0ull;  // a pointer
    std::memcpy(obj + 0x78, &heap, 8);

    const auto c = ScanCameraFloats(obj, sizeof(obj));
    Check(At(c, 0x60) && (At(c, 0x60)->kinds & kMaybeFov), "the FOV is a candidate");
    Check(At(c, 0x64) && (At(c, 0x64)->kinds & kMaybeAspect), "the aspect");
    Check(At(c, 0x68) && (At(c, 0x68)->kinds & kMaybeNear), "the near plane");
    Check(At(c, 0x6C) && At(c, 0x6C)->kinds == kMaybeFar, "the far plane");
    Check(!At(c, 0x70), "a negative float is not");
    Check(!At(c, 0x00) && !At(c, 0x04) && !At(c, 0x78) && !At(c, 0x7C), "pointers are skipped");
    bool inMatrix = false;
    for (const auto& x : c) inMatrix |= x.offset >= 0x10 && x.offset < 0x50;
    Check(!inMatrix, "the matrix at +0x10 is skipped");
    Check(KindsText(kMaybeFov | kMaybeNear) == "fov/near", "kinds as text");

    uint32_t off = 0;
    bool deg = true;
    Check(FindFov(c, obj, sizeof(obj), 1.0471976f, &off, &deg) && off == 0x60 && !deg, "a CB FOV found in radians");
    PutF(obj, 0x60, 60.0f);
    const auto c2 = ScanCameraFloats(obj, sizeof(obj));
    Check(FindFov(c2, obj, sizeof(obj), 1.0471976f, &off, &deg) && off == 0x60 && deg, "or in degrees");
    Check(!FindFov(c2, obj, sizeof(obj), 0.3f, &off, &deg), "not when absent");

    Mat4 moved = id;
    moved.m[3][0] = 0.5f;
    Check(Moved(id, moved) && !Moved(id, id), "a move is seen");
    Check(CompactPose(moved) == "pos=(0.50,0.00,0.00) fwd=(0.000,0.000,1.000)", "the compact pose");

    std::printf("ns_camera_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
