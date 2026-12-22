// M2 P2: the camera write's switch files (src/camwrite/CamConfig.h). Run:
//   build\bin\cam_config_selftest.exe
#include <cstdio>

#include "camwrite/CamConfig.h"

using namespace rv::camwrite;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    ParseResult r = ParseCamConfig("", false);
    Check(!r.config.Any() && r.errors.empty() && r.config.timing == kTimingThread && r.config.camMask == 0,
          "empty: defaults (thread timing, every live camera, no edit)");

    r = ParseCamConfig("offset 0.5 0 0\n", false);
    Check(r.config.hasOffset && r.config.offset[0] == 0.5f && r.config.offset[2] == 0 && r.config.Any(),
          "offset 0.5 0 0");
    Check(!r.config.hasYaw && !r.config.hasFov, "only the offset");

    r = ParseCamConfig("# a test\r\nyaw 15   # turn\r\n\r\ntiming present\r\n", false);
    Check(r.config.hasYaw && r.config.yawDeg == 15 && r.errors.empty(), "yaw 15 with CRLF and comments");
    Check(r.config.timing == kTimingPresent, "timing present");

    r = ParseCamConfig("timing both", false);
    Check(r.config.timing == (kTimingThread | kTimingPresent), "timing both = thread + present (no newline at the end)");
    r = ParseCamConfig("timing thread main gx", false);
    Check(r.config.timing == (kTimingThread | kTimingMain | kTimingGx), "timing words combine");
    r = ParseCamConfig("timing later", false);
    Check(r.errors.size() == 1 && r.config.timing == kTimingThread, "an unknown timing is an error and keeps the default");

    r = ParseCamConfig("fov 1.2\nfovfields 54 0x6C", false);
    Check(r.config.hasFov && r.config.fov == 1.2f, "fov 1.2");
    Check(r.config.fovMask == ((1u << 0) | (1u << 3)), "fovfields 54 0x6C: the first and fourth fields");
    Check(r.config.fovMask != 0 && ParseCamConfig("fov 1.2", false).config.fovMask == 0x1F, "fov alone: all five fields");
    r = ParseCamConfig("fovfields 60", false);
    Check(r.errors.size() == 1 && r.config.fovMask == 0x1F, "an unknown FOV field is refused");
    r = ParseCamConfig("fov 9", false);
    Check(!r.config.hasFov && r.errors.size() == 1, "fov outside 0.1..2.8 is refused");

    r = ParseCamConfig("cams 0 1 3", false);
    Check(r.config.camMask == 0xB, "cams 0 1 3");
    r = ParseCamConfig("cams 4", false);
    Check(r.config.camMask == 0 && r.errors.size() == 1, "cams 4 is refused");
    r = ParseCamConfig("cams 1.5", false);
    Check(r.errors.size() == 1, "cams 1.5 is refused");

    r = ParseCamConfig("window 2", false);
    Check(r.config.windowMs == 2 && r.errors.empty(), "window 2");

    r = ParseCamConfig("offset 1 2", false);
    Check(!r.config.hasOffset && r.errors.size() == 1, "offset with two numbers is refused");
    r = ParseCamConfig("offset 1 2 x", false);
    Check(!r.config.hasOffset && r.errors.size() == 1, "offset with a word is refused");
    r = ParseCamConfig("yaw 500", false);
    Check(!r.config.hasYaw && r.errors.size() == 1, "yaw 500 is refused");
    r = ParseCamConfig("OFFSET 0 0 1\nYaw -10", false);
    Check(r.config.hasOffset && r.config.offset[2] == 1 && r.config.yawDeg == -10, "keywords in any case");
    r = ParseCamConfig("zoom 2", false);
    Check(r.errors.size() == 1 && r.errors[0].find("line 1") == 0, "an unknown word, with its line");

    // The head file: scale and position are its words; the test's edits are not.
    r = ParseCamConfig("", true);
    Check(r.config.scale == 1 && r.config.position && r.errors.empty(), "head file empty: scale 1, position on");
    r = ParseCamConfig("scale 2.5\nposition off\ntiming present", true);
    Check(r.config.scale == 2.5f && !r.config.position && r.config.timing == kTimingPresent, "head: scale, position, timing");
    r = ParseCamConfig("offset 1 0 0", true);
    Check(!r.config.hasOffset && r.errors.size() == 1, "the head file has no offset");
    r = ParseCamConfig("scale 1", false);
    Check(r.errors.size() == 1, "the test file has no scale");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
