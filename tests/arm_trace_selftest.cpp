// The arm's trace (src/body/ArmTrace.h, docs/ARM-TRUTH.md): its angles against run70's numbers, and its word.
//   build\bin\arm_trace_selftest.exe
#include <cmath>
#include <cstdio>

#include "body/ArmTrace.h"

using namespace rv;
using namespace rv::armtrace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float by) { return std::fabs(a - b) <= by; }

// A frame with the AC turned `acYaw`, the player's reference turned `refYaw` in LOCAL and the hand `off` (AC metres, view
// base) from where it belongs.
Row Frame(float acYaw, float refYaw, float viewYaw, V3 real, V3 off) {
    constexpr float kScale = 8.19f;
    Row r;
    r.ref.p = {-0.489f, 0.011f, 0.067f};
    r.ref.q = {0, std::sin(refYaw / 2), 0, std::cos(refYaw / 2)};
    r.head = r.ref;
    r.head.p = {r.ref.p.x + 0.05f, r.ref.p.y - 0.02f, r.ref.p.z + 0.03f};
    r.head.q = {0.2f, 0, 0, std::sqrt(1 - 0.04f)};  // the head's own turn must not matter
    const stereo::Vec3 local = stereo::Rotate(r.ref.q, {real.x, real.y, -real.z});
    r.acPos = {213.3f, 0, -160.6f};
    r.acTurn = vrik::AxisAngle({0, 1, 0}, acYaw);
    r.eyeWorld = {213.0f, 9.92f, -161.6f};
    r.viewYaw = viewYaw;
    const V3 base = real * kScale + off;
    const V3 world = r.eyeWorld + camwrite::YawVec(base, std::cos(viewYaw), std::sin(viewYaw));
    for (int side = 0; side < 2; ++side) {
        r.arm[side].raw = {r.head.p.x + local.x, r.head.p.y + local.y, r.head.p.z + local.z};
        r.arm[side].hand = vrik::Rot(vrik::QConj(r.acTurn), world - r.acPos);
    }
    return r;
}
}  // namespace

int main() {
    const V3 level{0.195f, -0.05f, 0.255f};  // run70, video second 17: the right hand from the head
    {
        const Seen s = SeenAt({1, 1, 1});
        Check(Near(s.right, 45, 0.01f) && Near(s.up, 35.26f, 0.01f) && Near(s.dist, 1.732f, 0.001f), "a direction: right and up in degrees, and its length");
    }
    for (const float turn : {0.0f, 0.7f, 2.9f, -1.9f}) {
        const Off o = OffOf(Frame(turn, 2.77f, turn + 3.0f, level, {}), 1);
        Check(Near(o.whole, 0, 0.05f), "a hand drawn along the real one's direction is 0 degrees off, whatever way AC and player face");
    }
    {
        // run70 at video second 17: the origin 2.04 m below the camera, 0.22 m right and 0.73 m ahead of it: 27 degrees too low.
        const Off o = OffOf(Frame(0.2f, 2.77f, 3.1f, level, {0.22f, -2.04f, 0.73f}), 1);
        std::printf("      up %.1f right %.1f whole %.1f\n", o.up, o.right, o.whole);
        Check(Near(o.up, -27, 2) && Near(o.right, -4.7f, 1.5f), "run70's origin: about 27 degrees too low, 5 to the left");
    }
    {
        const Off o = OffBy({0.01f, -1, 0.01f}, {-0.01f, -1, 0.01f});
        Check(std::fabs(o.right) < 2 && o.whole < 2, "straight down: 90 degrees round the pole are not 90 degrees off");
    }
    {
        Row r = Frame(0.2f, 0.3f, 1.0f, level, {});
        r.render.looks = 1;
        r.render.hand[1] = r.arm[1].hand - V3{0, 1, 0};
        Check(OffOf(r, 1).up < -5, "what the render thread found is the drawn hand, not what was solved");
        r.render.looks = 0;
        Check(Near(OffOf(r, 1).whole, 0, 0.05f), "nobody looked: the solved hand");
    }
    Check(ParseOn("on") && ParseOn("# off\r\n ON \r\n") && !ParseOn("") && !ParseOn("# on\n") && !ParseOn("on\noff\n") && !ParseOn("only"),
          "the word: on, off, a comment, nothing");
    std::printf(g_failures ? "FAILED: %d\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
