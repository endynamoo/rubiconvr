// M2 P2: the camera write's switch files (src/camwrite/CamConfig.h). Run:
//   build\bin\cam_config_selftest.exe
#include <cmath>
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

    // M3, the AC's eyes: the head file's anchor words.
    r = ParseCamConfig("", true);
    Check(!r.config.anchorAc && r.config.bone.empty() && r.config.eyeForward == 0.0f && r.config.eyeUp == 0.0f &&
              !r.config.bodyFacing && r.config.facingAuto && r.config.nearPlane == 0,
          "head file empty: anchor camera, default bone, the eye on the bone (0, 0), facing auto, the game's near plane");
    r = ParseCamConfig("anchor ac\nbone Neck\neye_forward 1.25\neye_up -0.5\nfacing body\nnear 0.5\n", true);
    Check(r.errors.empty() && r.config.anchorAc && r.config.bone == "Neck" && r.config.eyeForward == 1.25f &&
              r.config.eyeUp == -0.5f && r.config.bodyFacing && r.config.nearPlane == 0.5f,
          "anchor ac, bone Neck (case kept), eye_forward, eye_up, facing body, near");
    r = ParseCamConfig("ANCHOR AC\nFacing Camera\nanchor camera", true);
    Check(r.errors.empty() && !r.config.anchorAc && !r.config.bodyFacing && !r.config.facingAuto,
          "the words in any case; the last anchor wins; facing camera turns auto off");
    r = ParseCamConfig("own_eyes off", true);
    Check(r.errors.empty() && !r.config.ownEyes && ParseCamConfig("anchor ac", true).config.ownEyes && ParseCamConfig("own_eyes 2", true).errors.size() == 1,
          "own_eyes: on by itself, off by the word");
    r = ParseCamConfig("facing body\nfacing auto", true);
    Check(r.errors.empty() && r.config.facingAuto && !r.config.bodyFacing, "facing auto after body: auto");
    r = ParseCamConfig("anchor head\nfacing up\nnear 0\nnear 50\neye_up 11\nbone\nbone a b", true);
    Check(r.errors.size() == 7 && !r.config.anchorAc && r.config.nearPlane == 0 && r.config.eyeUp == 0.0f &&
              r.config.bone.empty(),
          "bad anchor, facing, near (0 and 50), eye_up 11, bone with no or two names: refused, defaults kept");
    r = ParseCamConfig("anchor ac\nnear 0.5", false);
    Check(r.errors.size() == 2 && !r.config.anchorAc, "the test file has no anchor words");
    // The head's own transform (docs/HEAD-TRANSFORM.md): the head file's `source` word.
    r = ParseCamConfig("anchor ac", true);
    Check(r.config.headSource == 0, "no source word: rest (as before)");
    r = ParseCamConfig("anchor ac\nsource pose", true);
    Check(r.errors.empty() && r.config.headSource == 1, "source pose");
    r = ParseCamConfig("source POSE\nSource Draw", true);
    Check(r.errors.empty() && r.config.headSource == 2, "source draw, in any case; the last wins");
    r = ParseCamConfig("source draw\nsource rest", true);
    Check(r.errors.empty() && r.config.headSource == 0, "source rest");
    r = ParseCamConfig("source body", true);
    Check(r.errors.empty() && r.config.headSource == 3, "source body");
    r = ParseCamConfig("source pose\nsource head\nsource", true);
    Check(r.errors.size() == 2 && r.config.headSource == 1, "a source that is not one, or none: refused, the one before kept");
    r = ParseCamConfig("source pose", false);
    Check(r.errors.size() == 1 && r.config.headSource == 0, "the test file has no source word");
    // The camera's path (docs/CAMERA-PATH.md): the head file's `step` and `path` words.
    r = ParseCamConfig("anchor ac", true);
    Check(r.config.step == 0 && !r.config.pathCsv, "no step word: live; no path word: no CSV");
    r = ParseCamConfig("step old", true);
    Check(r.errors.empty() && r.config.step == 2, "step old");
    r = ParseCamConfig("step old\nStep Ahead\npath CSV", true);
    Check(r.errors.empty() && r.config.step == 1 && r.config.pathCsv, "step ahead, path csv, in any case; the last wins");
    r = ParseCamConfig("step ahead\nstep live\npath csv\npath off", true);
    Check(r.errors.empty() && r.config.step == 0 && !r.config.pathCsv, "step live, path off");
    r = ParseCamConfig("step old\nstep new\nstep\npath on", true);
    Check(r.errors.size() == 3 && r.config.step == 2 && !r.config.pathCsv, "words that are none: refused, the one before kept");

    // M3, room scale: the head file's roomscale words (roomscale/RoomScale.h).
    r = ParseCamConfig("", true);
    Check(!r.config.room.on && r.config.room.scaleAuto && !r.config.recenter && r.config.room.reach[0] == 0.6f &&
              r.config.room.reach[1] == 0.4f,
          "head file empty: room scale off, scale auto, the 0.6 m radius (0.4 back and up), no recenter");
    r = ParseCamConfig("roomscale on\n", true);
    Check(r.errors.empty() && r.config.room.on && !r.config.room.seated && r.config.room.follow,
          "roomscale on: on, standing (the AC follows a step)");
    r = ParseCamConfig("roomscale seated\n", true);
    Check(r.errors.empty() && r.config.room.on && r.config.room.seated && !r.config.room.follow,
          "roomscale seated: on, lean only (no follow)");
    r = ParseCamConfig("roomscale_follow on\nroomscale seated\n", true);
    Check(r.errors.empty() && r.config.room.seated && r.config.room.follow,
          "roomscale_follow on said first is kept by roomscale seated");
    r = ParseCamConfig("roomscale_scale 2\nroomscale_radius 0.9\nroomscale_bubble 0.4\nroomscale_height -0.1\nrecenter\n",
                       true);
    Check(r.errors.empty() && !r.config.room.on && !r.config.room.scaleAuto && r.config.room.scale == 2.0f &&
              r.config.room.reach[0] == 0.9f && r.config.room.reach[2] == 0.9f && r.config.room.reach[4] == 0.9f &&
              std::fabs(r.config.room.reach[1] - 0.6f) < 1e-6f && std::fabs(r.config.room.reach[3] - 0.6f) < 1e-6f &&
              r.config.room.bubble == 0.4f && r.config.room.height == -0.1f && r.config.recenter,
          "roomscale_scale, _radius (back and up two thirds), _bubble, _height, recenter; still off without roomscale on");
    Check(r.notes.size() == 5 && r.notes[0] == "roomscale_scale 2" && r.notes[1] == "roomscale_radius 0.9 m" &&
              r.notes[4] == "recenter",
          "the notes name the head file's words");
    r = ParseCamConfig("RoomScale ON\nROOMSCALE_SCALE AUTO\nRecentre", true);
    Check(r.errors.empty() && r.config.room.on && r.config.room.scaleAuto && r.config.recenter,
          "the room words in any case; recentre spelled either way");
    r = ParseCamConfig("roomscale on\nroomscale off\n", true);
    Check(r.errors.empty() && !r.config.room.on, "the last roomscale wins (off)");
    r = ParseCamConfig("roomscale maybe\nroomscale_scale 0\nroomscale_wings 2\nroomscale_\nrecenter now\nroomscale\n"
                       "roomscale_radius 9\n",
                       true);
    Check(r.errors.size() == 7 && !r.config.room.on && r.config.room.scaleAuto && r.config.room.reach[0] == 0.6f,
          "bad roomscale, _scale 0, an unknown roomscale_ word, a bare roomscale_, recenter with a value, roomscale "
          "alone, _radius 9: refused, defaults kept");
    Check(r.errors.size() == 7 && r.errors[2] == "line 3: unknown setting 'roomscale_wings'" &&
              r.errors[1] == "line 2: roomscale_scale needs auto or one number, 0.1..20",
          "the errors give the line and the head file's word");
    r = ParseCamConfig("roomscale on\nroomscale_scale 2\nrecenter", false);
    Check(r.errors.size() == 3 && !r.config.room.on, "the test file has no room scale words");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
