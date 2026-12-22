// The AC-place probes' shared maths (src/body/PlaceMath.h): yaws and their wrap, a quaternion's yaw, the
// heading of travel (its window, its speed, a jump or a gap starting it again) and the facing score (the
// plain error, the fixed offset of a source that is right up to a turn, and the pick of the best). Also
// that CamRig.h and HavokPlace.h build in one translation unit (they once each had their own Place). Run:
//   build\bin\place_math_selftest.exe
#include <cmath>
#include <cstdio>

#include "body/CamRig.h"
#include "body/HavokPlace.h"
#include "body/PlaceMath.h"

using namespace rv::acplace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Close(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) < eps; }

// A yaw-only quaternion (about +Y), x y z w.
void YawQuat(float deg, float q[4]) {
    const float h = deg * 0.017453292f * 0.5f;
    q[0] = 0;
    q[1] = std::sin(h);
    q[2] = 0;
    q[3] = std::cos(h);
}
}  // namespace

int main() {
    // ---- Yaws.
    Check(Close(YawOf({0, 0, 1}), 0) && Close(YawOf({1, 0, 0}), 90) && Close(YawOf({-1, 0, 0}), -90) &&
              Close(std::fabs(YawOf({0, 0, -1})), 180),
          "yaw: +Z 0, +X 90, -X -90, -Z 180");
    Check(Close(YawDiff(170, -170), -20) && Close(YawDiff(-170, 170), 20) && Close(YawDiff(10, 350), 20) &&
              Close(YawDiff(720 + 5, 0), 5) && Close(YawDiff(-725, 0), -5),
          "yaw diff: wraps both ways, any input");
    Check(Close(YawDiff(180, 0), -180) && Close(YawDiff(0, 180), -180), "yaw diff: half a turn is -180 (in [-180, 180))");
    Check(Close(YawDiff(30, 30), 0), "yaw diff: equal is 0");

    // ---- Quaternions.
    {
        float q[4];
        float deg = 0;
        for (float want : {0.0f, 45.0f, 90.0f, -135.0f, 179.0f}) {
            YawQuat(want, q);
            const bool ok = QuatYaw(q, &deg) && Close(YawDiff(deg, want), 0, 1e-2f);
            char what[64];
            std::snprintf(what, sizeof(what), "quat yaw: %.0f deg about +Y reads %.0f", want, want);
            Check(ok, what);
        }
        YawQuat(90, q);
        const V3 f = QuatForward(q);
        Check(Close(f.x, 1) && Close(f.y, 0) && Close(f.z, 0), "quat forward: 90 deg turns +Z to +X");
        const float notUnit[4] = {0, 0.5f, 0, 0.5f};
        Check(!QuatYaw(notUnit, &deg), "quat yaw: not a unit quaternion: none");
        const float s = std::sqrt(0.5f);
        const float pitchDown[4] = {s, 0, 0, s};  // 90 deg about +X: +Z points straight down
        Check(!QuatYaw(pitchDown, &deg), "quat yaw: +Z straight down: none");
        const float nan[4] = {NAN, 0, 0, 1};
        Check(!QuatYaw(nan, &deg), "quat yaw: NaN: none");
        // A yaw then a small pitch keeps the yaw.
        const float h = 30 * 0.017453292f * 0.5f, p = 10 * 0.017453292f * 0.5f;
        const float qy[4] = {0, std::sin(h), 0, std::cos(h)}, qx[4] = {std::sin(p), 0, 0, std::cos(p)};
        // qy * qx (Hamilton): x y z w.
        const float qq[4] = {qy[3] * qx[0] + qy[0] * qx[3] + qy[1] * qx[2] - qy[2] * qx[1],
                             qy[3] * qx[1] - qy[0] * qx[2] + qy[1] * qx[3] + qy[2] * qx[0],
                             qy[3] * qx[2] + qy[0] * qx[1] - qy[1] * qx[0] + qy[2] * qx[3],
                             qy[3] * qx[3] - qy[0] * qx[0] - qy[1] * qx[1] - qy[2] * qx[2]};
        Check(QuatYaw(qq, &deg) && Close(deg, 30, 0.05f), "quat yaw: 30 deg yaw with 10 deg pitch reads 30");
    }

    // ---- The heading of travel.
    {
        HeadingTrack t;
        float heading = 0, speed = 0;
        Check(!t.Get(1000, 5, &heading, &speed), "heading: nothing yet");
        // 20 m/s toward +X, a look every 250 ms.
        for (int i = 0; i <= 4; ++i) t.Add(1000 + i * 250, {i * 5.0f, 0, 0});
        Check(t.Get(1000, 5, &heading, &speed) && Close(heading, 90) && Close(speed, 20, 1e-2f), "heading: 20 m/s toward +X");
        // Up and down do not count: a climb straight up is no heading.
        HeadingTrack up;
        for (int i = 0; i <= 4; ++i) up.Add(1000 + i * 250, {0, i * 5.0f, 0});
        Check(!up.Get(1000, 5, &heading, &speed) && Close(speed, 0), "heading: straight up is none (floor speed 0)");
        // Slow: speed set, no heading.
        HeadingTrack slow;
        for (int i = 0; i <= 4; ++i) slow.Add(1000 + i * 250, {0, 0, i * 0.5f});
        Check(!slow.Get(1000, 5, &heading, &speed) && Close(speed, 2, 1e-2f), "heading: 2 m/s is under 5: none, speed 2");
        // Only the newest second counts: 3 s toward +Z, then a second toward -X.
        HeadingTrack turn;
        uint64_t ms = 1000;
        V3 p{0, 0, 0};
        for (int i = 0; i < 12; ++i, ms += 250) {
            turn.Add(ms, p);
            p.z += 5;
        }
        for (int i = 0; i < 5; ++i, ms += 250) {
            p.x -= 5;
            turn.Add(ms, p);
        }
        Check(turn.Get(1000, 5, &heading, &speed) && Close(heading, -90, 0.5f), "heading: the newest second only (now -X)");
        // A jump (a load) starts again: one sample after it is not enough.
        turn.Add(ms, {p.x + 500, p.y, p.z});
        Check(turn.Samples() == 1 && !turn.Get(1000, 5, &heading, &speed), "heading: a 500 m jump starts again");
        // A gap starts again.
        HeadingTrack gap;
        gap.Add(1000, {0, 0, 0});
        gap.Add(1250, {0, 0, 5});
        gap.Add(5000, {0, 0, 10});
        Check(gap.Samples() == 1, "heading: a 3.75 s gap starts again");
        // Too short a span (under half the window) is not a heading yet.
        HeadingTrack shortSpan;
        shortSpan.Add(1000, {0, 0, 0});
        shortSpan.Add(1250, {0, 0, 10});
        Check(!shortSpan.Get(1000, 5, &heading, &speed) && Close(speed, 40, 1e-2f), "heading: 250 ms of a 1 s window: not yet");
        // Old or repeated times are ignored; the ring keeps going past its size.
        HeadingTrack ring;
        for (int i = 0; i < 100; ++i) ring.Add(1000 + i * 100, {0, 0, i * 1.0f});
        ring.Add(1000, {0, 0, -50});
        Check(ring.Samples() == HeadingTrack::kMost && ring.Get(1000, 5, &heading, &speed) && Close(heading, 0) &&
                  Close(speed, 10, 1e-2f),
              "heading: the ring wraps, an older time is ignored");
    }

    // ---- The facing score.
    {
        FacingScore right, offset90, noise, empty;
        for (int i = 0; i < 20; ++i) {
            const float heading = -170.0f + i * 17.0f;
            right.Add(heading + ((i % 2) ? 3.0f : -3.0f), heading);
            offset90.Add(heading + 90.0f, heading);
            noise.Add(static_cast<float>((i * 137) % 360), heading);
        }
        Check(right.n == 20 && Close(right.MeanAbs(), 3, 1e-3f) && Close(right.Offset(), 0, 0.01f) && right.Consistency() > 0.99f &&
                  Close(right.Within20(), 1),
              "score: a right source: 3 deg mean, no offset, steady, all within 20");
        Check(Close(offset90.MeanAbs(), 90, 1e-2f) && Close(offset90.Offset(), 90, 0.01f) && offset90.Consistency() > 0.999f &&
                  Close(offset90.Within20(), 0),
              "score: a source off by a fixed 90 deg shows offset 90, steady 1");
        Check(noise.Consistency() < 0.5f, "score: an unrelated source is not steady");
        Check(empty.n == 0 && Close(empty.MeanAbs(), 0) && Close(empty.Consistency(), 0), "score: empty is zero");
        // Across the wrap: yaw 179, heading -179 is 2 deg off, not 358.
        FacingScore wrap;
        wrap.Add(179, -179);
        Check(Close(wrap.MeanAbs(), 2, 1e-3f) && Close(wrap.Offset(), -2, 0.01f), "score: across +-180 is 2 deg");
        wrap.Add(NAN, 0);
        Check(wrap.n == 1, "score: NaN is not counted");
        FacingScore all[4] = {offset90, right, noise, empty};
        Check(BestFacing(all, 4) == 1, "best: the right source");
        FacingScore few[2];
        for (int i = 0; i < 5; ++i) few[0].Add(0, 0);
        Check(BestFacing(few, 2) == -1, "best: none under 12 looks");
        FacingScore wrongOnly[1] = {offset90};
        Check(BestFacing(wrongOnly, 1) == -1, "best: none under 30 deg");
        right.Reset();
        Check(right.n == 0, "score: reset");
    }

    // ---- Both probes' headers in one unit: their places are distinct types.
    {
        RigPlace r;
        HavokPlace h;
        Check(!Fresh(r, 1000) && h.how == How::None && kPlayerPos == 0x5F0, "headers: RigPlace and HavokPlace side by side");
    }

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
