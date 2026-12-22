// The face-look probe's scorer (src/probe/FieldScan.h, docs/FACE-LOOK.md 5): fields that follow the camera's
// yaw or pitch are found in radians or degrees, either sign, across the +-180 seam; fields that do not
// (constants, positions, noise, NaN) are not. Run:
//   build\bin\field_scan_selftest.exe
#include <cmath>
#include <cstdio>
#include <vector>

#include "probe/FieldScan.h"

using rv::probe::FieldCandidate;
using rv::probe::FieldScan;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = kPi / 180;

float WrapRad(float a) { return FieldScan::WrapTo(a, 2 * kPi); }
float WrapDeg(float a) { return FieldScan::WrapTo(a, 360.0f); }

bool Has(const std::vector<FieldCandidate>& v, size_t index, int unit) {
    for (const auto& c : v)
        if (c.index == index && c.unit == unit) return true;
    return false;
}
bool HasIndex(const std::vector<FieldCandidate>& v, size_t index) {
    for (const auto& c : v)
        if (c.index == index) return true;
    return false;
}
}  // namespace

int main() {
    // The seam helper.
    Check(std::fabs(WrapDeg(-359.0f) - 1.0f) < 1e-4f && std::fabs(WrapDeg(181.0f) + 179.0f) < 1e-4f &&
              std::fabs(WrapRad(2 * kPi - 0.1f) + 0.1f) < 1e-4f,
          "wrap: -359 deg is +1, 181 is -179, 2 pi - 0.1 is -0.1");

    // Eight fields:
    //  0: the yaw in radians (as m_camRot.y: wrapped to +-pi)    1: minus the yaw in degrees (+-180)
    //  2: a constant                                              3: a position drifting forward
    //  4: minus the pitch in radians                              5: the yaw + pi (the backward convention)
    //  6: noise                                                   7: NaN
    constexpr size_t kN = 8;
    FieldScan s;
    float yaw = 170 * kDeg, pitch = -5 * kDeg, pos = 0;  // starts by the seam
    unsigned seed = 12345;
    auto noise = [&] {
        seed = seed * 1103515245u + 12345u;
        return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f - 0.5f;
    };
    float v[kN];
    auto fill = [&] {
        v[0] = WrapRad(yaw);
        v[1] = WrapDeg(-yaw / kDeg);
        v[2] = 4.25f;
        v[3] = pos;
        v[4] = -pitch;
        v[5] = WrapRad(yaw + kPi);
        v[6] = noise() * 3;
        v[7] = NAN;
    };
    // Six seconds of 60 samples: turning right, then left, then still, then pitch down, right, pitch up.
    const float yawRate[6] = {40 * kDeg, -60 * kDeg, 0, 0, 25 * kDeg, 0};
    const float pitchRate[6] = {0, 0, 0, -15 * kDeg, 0, 20 * kDeg};
    int yawTurns = 0, pitchTurns = 0;
    bool crossed = false;
    for (int sec = 0; sec < 6; ++sec) {
        for (int i = 0; i < 60; ++i) {
            yaw += yawRate[sec] / 60;
            pitch += pitchRate[sec] / 60;
            pos += 0.05f;
            crossed |= std::fabs(WrapRad(yaw)) > 179 * kDeg;
            fill();
            s.Sample(v, kN, WrapRad(yaw), pitch);
        }
        const FieldScan::SecondSummary sum = s.EndSecond();
        yawTurns += sum.yawTurn ? 1 : 0;
        pitchTurns += sum.pitchTurn ? 1 : 0;
        if (sec == 0)
            Check(std::fabs(sum.dYaw - 40 * kDeg * 59 / 60) < 1e-3f && sum.yawTurn && !sum.pitchTurn && sum.samples == 60,
                  "second 1: the camera's turn (across the seam), a yaw second");
        if (sec == 2) Check(!sum.yawTurn && !sum.pitchTurn && sum.changed == 2, "second 3: still: no turn, only the noise and the drift change");
    }
    Check(crossed, "the yaw crossed the +-180 seam during the test");
    Check(yawTurns == 3 && pitchTurns == 2, "three yaw seconds, two pitch seconds");

    const auto yawBest = s.Best(false, 10);
    Check(Has(yawBest, 0, rv::probe::kRadSame), "yaw: the radian field, same sign (m_camRot.y's way)");
    Check(Has(yawBest, 1, rv::probe::kDegNegated), "yaw: the negated degree field");
    Check(Has(yawBest, 5, rv::probe::kRadSame), "yaw: the backward-yaw field too (an offset does not matter, a change does)");
    Check(!HasIndex(yawBest, 2) && !HasIndex(yawBest, 3) && !HasIndex(yawBest, 6) && !HasIndex(yawBest, 7) &&
              !HasIndex(yawBest, 4),
          "yaw: not the constant, the drifting position, the noise, the NaN, or the pitch");
    bool full = true;
    for (const auto& c : yawBest) full &= (c.index == 0 || c.index == 1 || c.index == 5) ? c.hits == 3 && c.turns == 3 : true;
    Check(full, "yaw: each matched in all three turning seconds");
    const auto pitchBest = s.Best(true, 10);
    Check(Has(pitchBest, 4, rv::probe::kRadNegated) && pitchBest.size() >= 1 && pitchBest[0].index == 4,
          "pitch: the negated radian field first");
    Check(!HasIndex(pitchBest, 0) && !HasIndex(pitchBest, 2), "pitch: not the yaw, not the constant");
    Check(s.Best(false, 1).size() == 1, "best: at most the number asked");
    Check(s.Best(false, 10, 4).empty(), "best: none watched in four turning seconds yet");

    // A different count of floats starts again.
    float w[3] = {1, 2, 3};
    s.Sample(w, 3, 0, 0);
    Check(s.Size() == 3 && s.Best(false, 10, 1).empty(), "resize: a new block set starts the scores again");

    // A small camera turn is no evidence.
    FieldScan t;
    float a = 0;
    for (int i = 0; i < 60; ++i) {
        a += 5 * kDeg / 60;
        float x = a;
        t.Sample(&x, 1, a, 0);
    }
    const auto sum = t.EndSecond();
    Check(!sum.yawTurn && t.Best(false, 5, 1).empty(), "a 5 deg turn does not count");

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
