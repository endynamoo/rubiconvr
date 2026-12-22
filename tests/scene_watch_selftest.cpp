// The VR UI's safety net (src/ui/SceneWatch.h). Run:
//   build\bin\scene_watch_selftest.exe
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>

#include "ui/SceneWatch.h"

using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// 15 looks a second for `seconds`, each made by `at` (the time in seconds). The time it tripped (-1: never).
double Run(double seconds, const std::function<Look(double)>& at) {
    SceneWatch w;
    for (int i = 0; i / 15.0 < seconds; ++i) {
        const double t = i / 15.0;
        Look l = at(t);
        l.ms = 1000 + static_cast<uint64_t>(t * 1000.0);
        if (w.Feed(l)) return t;
    }
    return -1.0;
}

Look Turning(double t, double amplitudeDeg) {  // the head from side to side, 4 s a turn
    Look l;
    l.split = l.scene = l.camera = true;
    l.hash = 42;
    const double yaw = amplitudeDeg * std::sin(t * 6.2831853 / 4.0) / 57.29578;
    l.forward[0] = static_cast<float>(std::sin(yaw));
    l.forward[2] = static_cast<float>(std::cos(yaw));
    return l;
}
}  // namespace

int main() {
    // Run 55, 10:44:52 to 10:45:00: every image the same, the head turning +-30 degrees.
    const double run55 = Run(8.0, [](double t) { return Turning(t, 30.0); });
    std::printf("      run 55 as recorded: tripped at %.2f s\n", run55);
    Check(run55 >= 1.4 && run55 <= 2.0, "run 55 (the picture frozen, the head turning): off within 2 s");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 30.0); l.hash = static_cast<uint64_t>(t * 15.0 + 0.5); return l; }) < 0,
          "a picture that changes: never");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 30.0); l.hash = static_cast<uint64_t>(t); return l; }) < 0,
          "one that changes once a second: never");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 30.0); l.scene = false; return l; }) < 0,
          "the pause menu (no scene drawn, a still picture on purpose): never");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 30.0); l.split = false; return l; }) < 0, "the split off: never");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 30.0); l.camera = false; return l; }) < 0,
          "no camera of ours for the image (a menu, a cutscene): never");
    Check(Run(60.0, [](double t) { return Turning(t, 0.3); }) < 0, "the head all but still: never (a still scene is no proof)");
    Check(Run(60.0, [](double t) { Look l = Turning(t, 0.0); l.pos[0] = static_cast<float>(t); return l; }) >= 1.4,
          "the camera moving without turning counts too");
    const double black = Run(20.0, [](double t) { Look l = Turning(t, 30.0); l.flat = true; return l; });
    Check(black >= 5.9 && black <= 6.5, "one single colour (a fade to black): only after 6 s");
    Check(Run(60.0, [](double t) {
              Look l = Turning(t, 30.0);
              l.scene = static_cast<int>(t * 15.0 + 0.5) % 20 != 0;  // no scene at one look in 20 (every 1.3 s)
              return l;
          }) < 0,
          "each break starts it over");
    // The tolerant way: a picture that is frozen under noise (every hash new, the patches' means all but the same).
    const auto noisy = [](double t, double turnDeg, float noise, float contrast) {
        Look l = Turning(t, turnDeg);
        const int look = static_cast<int>(t * 15.0 + 0.5);
        l.hash = static_cast<uint64_t>(look) + 1;
        for (int i = 0; i < 9; ++i)
            l.mean[i] = 60.0f + contrast * static_cast<float>(i) / 8.0f + noise * static_cast<float>((look * 7 + i * 3) % 5 - 2) / 2.0f;
        return l;
    };
    const double grain = Run(20.0, [&](double t) { return noisy(t, 30.0, 0.2f, 60.0f); });
    std::printf("      frozen under noise: tripped at %.2f s\n", grain);
    Check(grain >= 3.9 && grain <= 4.5, "frozen under a dither or a grain, the head turning: off within 4.5 s");
    Check(Run(60.0, [&](double t) { return noisy(t, 30.0, 0.2f, 3.0f); }) < 0, "no contrast (fog, a dark room): never");
    Check(Run(60.0, [&](double t) { return noisy(t, 4.0, 0.2f, 60.0f); }) < 0, "the head turning a little: never");
    Check(Run(60.0, [&](double t) { return noisy(t, 30.0, 3.0f, 60.0f); }) < 0, "means that move by 3 of 255: a live picture, never");
    Check(Run(60.0, [&](double t) {  // eight patches of sky, one with something that moves in it
              Look l = noisy(t, 30.0, 0.0f, 60.0f);
              l.mean[4] += static_cast<float>(2.0 * std::sin(t * 3.0));
              return l;
          }) < 0,
          "one patch of nine alive: never");
    {
        SceneWatch w;
        for (int i = 0; i < 5; ++i) {
            Look l = Turning(i * 0.5, 30.0);
            l.ms = 1000 + static_cast<uint64_t>(i) * 500;
            Check(!w.Feed(l), "fewer than 8 looks prove nothing, however far apart");
        }
        Check(w.Looks() == 5 && w.SameMs() == 2000 && w.TurnDeg() > 20.0f, "its figures for the log");
    }
    std::printf("scene_watch_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
