// M3, the AC's eyes: which way the AC faces, found beside its position by watching it move
// (src/body/BodyTurn.h). A simulated PlayerIns: the position at +0x5F0, the facing stored as a
// quaternion, as a 3x3 basis or as an angle (one per run), plus decoys: a constant quaternion, a basis
// that spins on its own, a counter. The AC boosts along a winding path, facing mostly where it goes
// (some strafing). The stored facing is found each way; nothing is found while the AC stands. Run:
//   build\bin\body_turn_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "body/BodyTurn.h"

using namespace rv::body;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void PutF(std::vector<uint8_t>& b, uint32_t off, float v) { std::memcpy(b.data() + off, &v, 4); }
void PutV(std::vector<uint8_t>& b, uint32_t off, V3 v) { std::memcpy(b.data() + off, &v, 12); }
void PutQ(std::vector<uint8_t>& b, uint32_t off, Quat q) {
    const float f[4] = {q.x, q.y, q.z, q.w};
    std::memcpy(b.data() + off, f, 16);
}
void PutRows(std::vector<uint8_t>& b, uint32_t off, const Xf& x) {
    PutV(b, off, x.r0);
    PutV(b, off + 16, x.r1);
    PutV(b, off + 32, x.r2);
}
Quat Yaw(float rad) { return {0, std::sin(rad / 2), 0, std::cos(rad / 2)}; }

enum class Store { Quat, Rows, Angle };

// The AC at look k: it faces yaw(k) (0 = +Z, positive toward +X) and moves 4 m a look that way, with a
// strafe of 20 deg every third look.
struct AcAt {
    V3 pos;
    float yaw;
};
std::vector<AcAt> Path(int looks) {
    std::vector<AcAt> p;
    V3 pos{-166, 6, 240};
    for (int k = 0; k < looks; ++k) {
        const float yaw = 0.9f * std::sin(k * 0.25f) + k * 0.12f;
        const float moveYaw = yaw + (k % 3 == 0 ? 0.35f : 0.0f);
        pos = pos + V3{std::sin(moveYaw), 0, std::cos(moveYaw)} * 4.0f;
        p.push_back({pos, yaw});
    }
    return p;
}

void Fill(std::vector<uint8_t>& b, const AcAt& a, Store store, int k) {
    std::fill(b.begin(), b.end(), 0);
    PutV(b, 0x5F0, a.pos);
    if (store == Store::Quat) PutQ(b, 0x600, Yaw(a.yaw));
    if (store == Store::Rows) PutRows(b, 0x5C0, YawRows({std::sin(a.yaw), 0, std::cos(a.yaw)}));
    if (store == Store::Angle) PutF(b, 0x58C, a.yaw);
    // Decoys.
    PutQ(b, 0x620, Yaw(0.4f));                                                 // constant
    PutRows(b, 0x640, YawRows({std::sin(k * 1.3f), 0, std::cos(k * 1.3f)}));  // spins on its own
    PutF(b, 0x680, static_cast<float>(k) * 0.05f);                            // a counter
}

TurnChoice Run(Store store, bool* found) {
    std::vector<uint8_t> b(0x800);
    TurnSearch t;
    t.Start(0x4F0, 0x6F0);
    const std::vector<AcAt> path = Path(20);
    PutV(b, 0x5F0, {-166, 6, 240});
    for (int k = 0; k < 20; ++k) {
        Fill(b, path[k], store, k);
        t.Sample(b.data(), b.size(), path[k].pos);
    }
    TurnChoice c;
    *found = t.Best(&c);
    return c;
}
}  // namespace

int main() {
    bool found = false;
    TurnChoice c = Run(Store::Quat, &found);
    Check(found && c.src.kind == TurnKind::Quat && c.src.off == 0x600 && c.src.axis == 2 && !c.src.negate,
          "a yaw quaternion at +0x600: found, its z axis forward");
    Check(c.meanErrDeg < 15 && c.turnedDeg > 45 && c.samples >= 8, "it followed the heading (strafing aside) and turned");

    c = Run(Store::Rows, &found);
    Check(found && c.src.kind == TurnKind::Rows && c.src.off == 0x5C0 && c.src.axis == 2 && !c.src.negate,
          "a 3x3 basis at +0x5C0 (rows ending before the position): found, its third row forward");

    c = Run(Store::Angle, &found);
    Check(found && c.src.kind == TurnKind::Angle && c.src.off == 0x58C && !c.src.swap && !c.src.negX && !c.src.negate,
          "an angle at +0x58C: found, as (sin a, 0, cos a)");

    // Nothing moves (the garage): nothing.
    std::vector<uint8_t> b(0x800);
    TurnSearch still;
    still.Start(0x4F0, 0x6F0);
    const AcAt here{{-166, 6, 240}, 0.3f};
    for (int k = 0; k < 40; ++k) {
        Fill(b, here, Store::Quat, k);
        still.Sample(b.data(), b.size(), here.pos);
    }
    TurnChoice none;
    Check(!still.Best(&none) && still.Looks() == 0, "the AC standing still: no heading, nothing chosen");

    // Reading a facing, and the yaw rows built from it.
    Fill(b, {{0, 0, 0}, 1.5707963f}, Store::Quat, 0);
    V3 f;
    TurnSource q{TurnKind::Quat, 0x600, 2, false, false, false};
    Check(TurnForward(b.data(), b.size(), q, &f) && std::fabs(f.x - 1) < 1e-4f && std::fabs(f.z) < 1e-4f,
          "the quaternion turned 90 deg: forward +X");
    const Xf r = YawRows(f);
    Check(std::fabs(r.r0.z + 1) < 1e-4f && std::fabs(r.r1.y - 1) < 1e-4f, "its rows: right -Z, up +Y (right x up = forward)");
    TurnSource past{TurnKind::Rows, 0x7E0, 0, false, false, false};
    Check(!TurnForward(b.data(), b.size(), past, &f), "a basis past the object's end: refused");
    Check(std::fabs(FloorAngleDeg({1, 0, 0}, {0, 0, 1}) - 90) < 1e-3f && FloorAngleDeg({1, 0, 0}, {1, 0, 0}) < 1e-2f,
          "angles on the floor");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
