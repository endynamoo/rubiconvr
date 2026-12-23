#pragma once

// M3, the VRIK body (docs/VRIK-V1-BUILD.md): the switch file's words, the list of bone writes a new pose
// makes, and the book-keeping that answers the open question: does a value we wrote into the game's pose
// hold, and when does the game write it? Pure (no Windows or game code): vrik_plan_selftest.
//
// rubiconvr_vrik.txt, next to the game's exe, re-read live. No file, or none of the three words: nothing.
//   probe                    log the arm chains and the pose's two arrays once a second (read-only)
//   test raise               write one fixed, plain-to-see pose each frame: `bone` turned `deg` about `axis`
//   arms on                  the real thing: both arms follow the controllers by two-bone IK
//   at camera|present|render|pose|none   where in the frame the write lands (HookText); none: solved and
//                            published (vrik::LatestSolution), written nowhere
//   space local|model|both   which of the pose's arrays is written
//   bone R_UpperArm, axis x|y|z, deg 60, subtree on|off      (test raise)
//   left on|off, right on|off, weight 0..1, smooth <seconds>
//   eye camera|bone          the hands are measured from the camera's own eye of the frame (bone: from the animated Head
//                            bone, evened out, as until run70)
//   reach free|eased         free: the hand is on the player's, always; the shoulder reaches, the chest leans and the arm grows
//                            for it. eased (until run70): it slows down before the arm's end and stops at arm_stretch
//   shoulder_give <0..1>     free: how far the shoulder joint goes along, metres
//   chest_lean <0..30>       free: how far the chest leans and turns after the hands, degrees
//   hand palm|wrist          what goes to the player's hand: the gun's grip in the AC's (palm), or the wrist bone (until run70)
//   scale auto|<n>, human_arm <metres>, origin head|shoulder
//   arm_length <0.8..1.5>    the AC's upper arm and forearm this many times as long
//   arm_stretch <0..0.5>     how much longer still they may grow toward a hand out of reach (0.1: a tenth)
//   yaw view|mech, yaw_offset <deg>, flip_x on|off
//   upper still|game         still: the chest upright and the shoulders at rest on it, nothing of the game's animation (needs torso on)
//   torso on|off, torso_limit <deg>, torso_smooth <seconds>, torso_slack <deg>    the chest under the head
//   aim on|off               each gun's barrel along its controller's aim ray (off: the hand as the grip is held)
//   aim_offset [left|right] <pitch up> <yaw right> <roll clockwise>   degrees on top of the controller's ray
//   aim_steady off | <Hz> <Hz per deg/s>     the One-Euro filter on the aim (docs/HAND-RAY.md: what it costs)
//   wrist_limit <deg>        the barrel's most angle from the forearm (180: none; `reach free`: none unless this word is there)
//   elbow_aim <0..1>         how far the elbow goes behind the gun to spare the wrist
//   barrel <axis> <axis>     the barrel and its upper side in the right weapon bone's frame (the left: Y turned round)
//   muzzle <ahead> <up> <right>              metres from the weapon bone: the barrel's end
//   shot_start <ahead>       metres from the weapon bone: where on the barrel's line the bullet starts (never past the muzzle)
//   wrist on|off, wrist_offset <pitch> <yaw> <roll> (with aim off), elbow <out> <down> <back>, hinge auto|x|y|z|-x|-y|-z
//   limit <elbow min deg> <elbow max deg> <shoulder cone deg>, joint_speed <deg per second> (0: no limit)
//   bare_hands on|off        a hand without a weapon follows the grip and has no ray (off: as if it held a gun)
//   footing on|off           legs that the game sets on uneven ground in the model array alone are no torn look (off: until run81,
//                            the arms went to the game's and back)
//   any_parts on|off         an arm part that is not as long as the skeleton says is learned, what is no arm is left to the game
//                            (off: both are refused as torn looks); docs/BODY-PARTS.md
//   grip fixed|game          fixed: the hand holds its weapon one way, learned once for each weapon, and the arm's bones keep their
//                            places (body/ArmGrip.h). game (until run89): as the game's arrays have it in every frame
//   waist drawn|solved       drawn: the chest's turn in the local array is made for the hips the game has just written (body/WaistNow.h).
//                            solved (until run93): for the hips of the frame it was solved from
//   facing drawn|solved      drawn: an AC whose body the game has turned since the solve gets the arms for its new facing before it is
//                            drawn. solved (until run89): the last answer, turned with the body for one picture
//   fingers on|off, finger_deg <deg>, finger_flip on|off

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "body/VrikMath.h"

namespace rv::vrik {

inline constexpr const wchar_t* kFile = L"rubiconvr_vrik.txt";

// Where a visit (a look at the pose, and the write when this is the chosen one) happens.
enum class Hook : uint8_t {
    Camera,   // our thread, woken when the camera watcher sees the game write its camera (after CameraStep)
    Present,  // inside the game's Present, on the thread that calls it (dxgi.dll's hook)
    Render,   // GXRenderThread's first ExecuteCommandLists of the frame (D3D12Core.dll's hook)
    Pose,     // our own thread, polling: the moment the pose's bytes stop being ours (the game wrote it)
    Count
};
inline constexpr int kHooks = static_cast<int>(Hook::Count);
inline const char* HookText(Hook h) {
    switch (h) {
        case Hook::Camera: return "camera";
        case Hook::Present: return "present";
        case Hook::Render: return "render";
        case Hook::Pose: return "pose";
        case Hook::Count: break;
    }
    return "?";
}

enum class Space : uint8_t { Local, Model, Both };
inline const char* SpaceWord(Space s) { return s == Space::Local ? "local" : s == Space::Model ? "model" : "both"; }

struct Config {
    bool probe = false, test = false, arms = false;
    Hook at = Hook::Pose;
    bool write = true;  // `at none`: solve and publish, write nothing
    Space space = Space::Both;
    // test raise
    std::string bone = "R_UpperArm";
    int axis = 2;  // 0 x, 1 y, 2 z (model space)
    float deg = 60.0f;
    bool subtree = true;
    // arms
    bool left = true, right = true;
    float weight = 1.0f;
    float smooth = 0.0f;
    bool autoScale = true;
    float scale = 6.0f;
    float humanArm = 0.60f;  // the player's shoulder to grip, metres
    float armLength = 1.1f;   // the AC's arm against the game's [the owner's, run 63 on]
    float armStretch = 0.4f;  // and what it may add to that when the hand is out of reach (`reach eased` only)
    bool freeReach = true;    // the hand on its goal, the body gives way (`reach`)
    float shoulderGive = 0.45f;  // metres
    float chestLeanDeg = 10;
    bool handPalm = true;     // the gun's grip on the player's hand, else the wrist bone (`hand`)
    bool eyeCamera = true;    // the hands' origin: the camera's own eye, else the Head bone's guess at it
    bool fromShoulder = false;
    bool yawFromView = true;  // the view's base yaw less the model's; else the model's front is the view's base
    float yawOffsetDeg = 0;
    bool flipX = false;
    bool wrist = true;
    float elbowOut = 0.5f, elbowDown = 0.8f, elbowBack = 0.35f;
    int hinge = 0;  // 0 auto (the skeleton's: +y of the upper arm [live, run51]), +-1 x, +-2 y, +-3 z of its frame
    ArmLimits limits;
    bool torso = true;            // the chest turns under the head
    // The owner, run74: "we need to remove any influence to the top half for now so VRIK can completely control it first". So the
    // chest stands upright and the shoulders rest on it, whatever the game's animation does with them. `upper game`: as it was,
    // the game's lean and the shoulders' own movement in it.
    bool upperStill = true;
    float torsoLimitDeg = 180;    // from the body's front; all the way round: walking backwards the top half looks ahead (run 66)
    float torsoSmooth = 0.15f;    // seconds
    float torsoSlackDeg = 20;     // the head turns this far before the chest follows at once
    float wristOffset[3] = {};    // pitch, yaw, roll of the hand on the grip, degrees (the left hand mirrored)
    bool aim = true;              // the barrel along the controller's aim ray (needs wrist on)
    // By hand: pitch up, yaw right, roll clockwise, degrees. Between the controller's aim pose and how a hand holds a gun, so the
    // same for every weapon [the owner's, run63].
    float aimOffset[2][3] = {{-22, 0, 0}, {-22, 0, 0}};
    float steadyHz = 10.0f;       // the aim's One-Euro filter: the cutoff at rest (0: off) ...
    float steadyBeta = 2.0f;      // ... and what each degree per second adds to it (docs/HAND-RAY.md 3: why so little)
    float wristLimitDeg = 125.0f;  // the barrel's most angle from the forearm
    bool wristLimitSet = false;    // the file says so (`reach free` has no limit otherwise)
    float elbowAim = 1.0f;        // the elbow behind the gun when the wrist would bend far
    int barrel = 1, barrelUp = 2;  // +x and +y of the right weapon bone [live, run51]
    // Ahead, up, right of the weapon bone, metres: rifle 10020100's own [the game's six shots of runs 63 to 65, and the
    // drawn muzzle in run70's picture]. Another weapon's end lies elsewhere on (nearly) the same line [guess].
    float muzzle[3] = {3.6f, 0.37f, 0.0f};
    float shotStart = 1.3f;  // where the bullet starts on that line: inside the gun (aim/BarrelAim.h ShotStart)
    float jointSpeed = 900;       // a bone's fastest turn as the player sees it, deg/s (0: no limit)
    bool bareHands = true;        // a hand without a weapon follows the grip and points nowhere (off: as if it held a gun)
    bool footing = true;          // the legs are no witness for a torn look, and the hips are where the model array has them
    bool anyParts = true;         // other lengths than the rest pose's are learned, an arm that is none is left to the game
    bool gripFixed = true;        // `grip`
    bool waistDrawn = true;       // `waist`
    bool facingDrawn = true;      // `facing`
    bool fingers = false;
    float fingerDeg = 60.0f;
    bool fingerFlip = false;

    bool Writes() const { return test || arms; }
    bool Any() const { return probe || test || arms; }
};

struct ConfigParse {
    Config config;
    std::string notes;   // what is in force
    std::string errors;  // lines that were not understood ("" when none)
};

namespace detail {
inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == '=' || line[i] == ','))
            ++i;
        size_t j = i;
        while (j < line.size() && !(line[j] == ' ' || line[j] == '\t' || line[j] == '\r' || line[j] == '=' || line[j] == ','))
            ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}
inline bool Number(const std::string& s, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    *out = v;
    return true;
}
}  // namespace detail

// x, y, z, -x, -y or -z as +-1, +-2, +-3.
inline bool AxisNumber(const std::string& s, int* out) {
    const bool neg = s.size() == 2 && s[0] == '-';
    if ((s.size() != 1 && !neg) || s.back() < 'x' || s.back() > 'z') return false;
    *out = (s.back() - 'x' + 1) * (neg ? -1 : 1);
    return true;
}
inline std::string AxisText(int a) {
    std::string s = a < 0 ? "-" : "+";
    s += static_cast<char>('x' + std::abs(a) - 1);
    return s;
}

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    int lineNo = 0;
    size_t start = 0;
    auto error = [&](const std::string& what) {
        r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(lineNo) + ": " + what);
    };
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        const std::vector<std::string> w = detail::Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        const std::string arg = w.size() >= 2 ? w[1] : "";
        float v = 0;
        const bool num = w.size() == 2 && detail::Number(arg, &v);
        auto ranged = [&](float* out, float lo, float hi) {
            if (!num || v < lo || v > hi) {
                char s[96];
                std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", key.c_str(), lo, hi);
                error(s);
                return;
            }
            *out = v;
        };
        auto onOff = [&](bool* out) {
            if (w.size() == 1 || arg == "on") *out = true;
            else if (arg == "off") *out = false;
            else error(key + " takes on or off");
        };
        if (key == "probe") onOff(&c.probe);
        else if (key == "test" && (arg == "raise" || arg == "off") && w.size() == 2) c.test = arg == "raise";
        else if (key == "test") error("test takes raise or off");
        else if (key == "arms") onOff(&c.arms);
        else if (key == "at" && w.size() == 2) {
            bool found = false;
            for (int h = 0; h < kHooks; ++h) {
                if (arg == HookText(static_cast<Hook>(h))) {
                    c.at = static_cast<Hook>(h);
                    found = true;
                }
            }
            c.write = arg != "none";
            if (!found && c.write) error("at takes camera, present, render, pose or none");
        } else if (key == "space" && (arg == "local" || arg == "model" || arg == "both") && w.size() == 2)
            c.space = arg == "local" ? Space::Local : arg == "model" ? Space::Model : Space::Both;
        else if (key == "space") error("space takes local, model or both");
        else if (key == "bone" && w.size() == 2 && arg.size() < 32) c.bone = arg;
        else if (key == "bone") error("bone takes one bone's name");
        else if (key == "axis" && w.size() == 2 && arg.size() == 1 && arg[0] >= 'x' && arg[0] <= 'z') c.axis = arg[0] - 'x';
        else if (key == "axis") error("axis takes x, y or z");
        else if (key == "deg") ranged(&c.deg, -180.0f, 180.0f);
        else if (key == "subtree") onOff(&c.subtree);
        else if (key == "left") onOff(&c.left);
        else if (key == "right") onOff(&c.right);
        else if (key == "weight") ranged(&c.weight, 0.0f, 1.0f);
        else if (key == "smooth") ranged(&c.smooth, 0.0f, 1.0f);
        else if (key == "scale" && w.size() == 2 && arg == "auto") c.autoScale = true;
        else if (key == "scale") {
            const float before = c.scale;
            ranged(&c.scale, 0.1f, 100.0f);
            if (num && c.scale == v) c.autoScale = false;
            else c.scale = before;
        } else if (key == "human_arm") ranged(&c.humanArm, 0.2f, 1.5f);
        else if (key == "arm_length") ranged(&c.armLength, 0.8f, 1.5f);
        else if (key == "arm_stretch") ranged(&c.armStretch, 0.0f, 0.5f);
        else if (key == "eye" && w.size() == 2 && (arg == "camera" || arg == "bone")) c.eyeCamera = arg == "camera";
        else if (key == "eye") error("eye takes camera or bone");
        else if (key == "reach" && w.size() == 2 && (arg == "free" || arg == "eased")) c.freeReach = arg == "free";
        else if (key == "reach") error("reach takes free or eased");
        else if (key == "shoulder_give") ranged(&c.shoulderGive, 0.0f, 1.0f);
        else if (key == "chest_lean") ranged(&c.chestLeanDeg, 0.0f, 30.0f);
        else if (key == "hand" && w.size() == 2 && (arg == "palm" || arg == "wrist")) c.handPalm = arg == "palm";
        else if (key == "hand") error("hand takes palm or wrist");
        else if (key == "origin" && w.size() == 2 && (arg == "head" || arg == "shoulder")) c.fromShoulder = arg == "shoulder";
        else if (key == "origin") error("origin takes head or shoulder");
        else if (key == "yaw" && w.size() == 2 && (arg == "view" || arg == "mech")) c.yawFromView = arg == "view";
        else if (key == "yaw") error("yaw takes view or mech");
        else if (key == "yaw_offset") ranged(&c.yawOffsetDeg, -360.0f, 360.0f);
        else if (key == "flip_x") onOff(&c.flipX);
        else if (key == "wrist") onOff(&c.wrist);
        else if (key == "elbow") {
            float e[3];
            if (w.size() == 4 && detail::Number(w[1], &e[0]) && detail::Number(w[2], &e[1]) && detail::Number(w[3], &e[2]) &&
                std::fabs(e[0]) <= 10 && std::fabs(e[1]) <= 10 && std::fabs(e[2]) <= 10 &&
                std::fabs(e[0]) + std::fabs(e[1]) + std::fabs(e[2]) > 1e-3f) {
                c.elbowOut = e[0];
                c.elbowDown = e[1];
                c.elbowBack = e[2];
            } else {
                error("elbow takes three numbers (out, down, back), not all zero");
            }
        } else if (key == "hinge" && w.size() == 2) {
            const bool neg = arg.size() == 2 && arg[0] == '-';
            const char a = arg.empty() ? '?' : arg.back();
            if (arg == "auto") c.hinge = 0;
            else if ((arg.size() == 1 || neg) && a >= 'x' && a <= 'z') c.hinge = (a - 'x' + 1) * (neg ? -1 : 1);
            else error("hinge takes auto, x, y, z, -x, -y or -z");
        } else if (key == "hinge") error("hinge takes auto, x, y, z, -x, -y or -z");
        else if (key == "limit") {
            float l[3];
            if (w.size() == 4 && detail::Number(w[1], &l[0]) && detail::Number(w[2], &l[1]) && detail::Number(w[3], &l[2]) &&
                l[0] >= 1 && l[0] < l[1] && l[1] <= 179 && l[2] >= 10 && l[2] <= 180) {
                c.limits.elbowMinDeg = l[0];
                c.limits.elbowMaxDeg = l[1];
                c.limits.shoulderDeg = l[2];
            } else {
                error("limit takes the elbow's least and most angle (1..179, least first) and the shoulder cone (10..180)");
            }
        } else if (key == "torso") onOff(&c.torso);
        else if (key == "upper" && w.size() == 2 && (w[1] == "still" || w[1] == "game")) c.upperStill = w[1] == "still";
        else if (key == "upper") error("upper takes still or game");
        else if (key == "torso_limit") ranged(&c.torsoLimitDeg, 0.0f, 180.0f);
        else if (key == "torso_smooth") ranged(&c.torsoSmooth, 0.0f, 2.0f);
        else if (key == "torso_slack") ranged(&c.torsoSlackDeg, 0.0f, 90.0f);
        else if (key == "joint_speed") ranged(&c.jointSpeed, 0.0f, 10000.0f);
        else if (key == "wrist_offset") {
            float o[3];
            if (w.size() == 4 && detail::Number(w[1], &o[0]) && detail::Number(w[2], &o[1]) && detail::Number(w[3], &o[2]) &&
                std::fabs(o[0]) <= 180 && std::fabs(o[1]) <= 180 && std::fabs(o[2]) <= 180) {
                for (int i = 0; i < 3; ++i) c.wristOffset[i] = o[i];
            } else {
                error("wrist_offset takes three angles (pitch, yaw, roll), each -180 to 180");
            }
        } else if (key == "aim") onOff(&c.aim);
        else if (key == "aim_offset") {
            const size_t at = arg == "left" || arg == "right" ? 2 : 1;
            float o[3];
            bool good = w.size() == at + 3;
            for (size_t i = 0; good && i < 3; ++i) good = detail::Number(w[at + i], &o[i]) && std::fabs(o[i]) <= 180;
            if (good) {
                for (int side = 0; side < 2; ++side)
                    for (int i = 0; i < 3; ++i)
                        if (at == 1 || side == (arg == "left" ? 0 : 1)) c.aimOffset[side][i] = o[i];
            } else {
                error("aim_offset takes three angles (pitch up, yaw right, roll clockwise), each -180 to 180, after left or right for one hand");
            }
        } else if (key == "aim_steady") {
            float hz = 0, beta = 0;
            if (w.size() == 2 && arg == "off") c.steadyHz = 0;
            else if (w.size() == 3 && detail::Number(w[1], &hz) && detail::Number(w[2], &beta) && hz >= 0.1f && hz <= 100 && beta >= 0 && beta <= 100) {
                c.steadyHz = hz;
                c.steadyBeta = beta;
            } else {
                error("aim_steady takes off, or a cutoff (0.1 to 100 Hz) and what each degree per second adds to it (0 to 100)");
            }
        } else if (key == "wrist_limit") {
            ranged(&c.wristLimitDeg, 10.0f, 180.0f);
            c.wristLimitSet = c.wristLimitSet || (num && c.wristLimitDeg == v);
        }
        else if (key == "elbow_aim") ranged(&c.elbowAim, 0.0f, 1.0f);
        else if (key == "barrel") {
            int b = 0, u = 0;
            if (w.size() == 3 && AxisNumber(w[1], &b) && AxisNumber(w[2], &u) && std::abs(b) != std::abs(u)) {
                c.barrel = b;
                c.barrelUp = u;
            } else {
                error("barrel takes two different axes (x, y, z, -x, -y or -z): along the barrel, and its upper side");
            }
        } else if (key == "muzzle") {
            float o[3];
            if (w.size() == 4 && detail::Number(w[1], &o[0]) && detail::Number(w[2], &o[1]) && detail::Number(w[3], &o[2]) &&
                std::fabs(o[0]) <= 20 && std::fabs(o[1]) <= 20 && std::fabs(o[2]) <= 20) {
                for (int i = 0; i < 3; ++i) c.muzzle[i] = o[i];
            } else {
                error("muzzle takes three distances in metres (ahead, up, right), each -20 to 20");
            }
        } else if (key == "shot_start") ranged(&c.shotStart, -5.0f, 20.0f);
        else if (key == "bare_hands") onOff(&c.bareHands);
        else if (key == "footing") onOff(&c.footing);
        else if (key == "any_parts") onOff(&c.anyParts);
        else if (key == "grip" && w.size() == 2 && (arg == "fixed" || arg == "game")) c.gripFixed = arg == "fixed";
        else if (key == "grip") error("grip takes fixed or game");
        else if (key == "waist" && w.size() == 2 && (arg == "drawn" || arg == "solved")) c.waistDrawn = arg == "drawn";
        else if (key == "waist") error("waist takes drawn or solved");
        else if (key == "facing" && w.size() == 2 && (arg == "drawn" || arg == "solved")) c.facingDrawn = arg == "drawn";
        else if (key == "facing") error("facing takes drawn or solved");
        else if (key == "fingers") onOff(&c.fingers);
        else if (key == "finger_deg") ranged(&c.fingerDeg, 0.0f, 120.0f);
        else if (key == "finger_flip") onOff(&c.fingerFlip);
        else error("'" + key + "' is not a setting");
    }
    if (c.test && c.arms) {
        c.test = false;
        r.errors += (r.errors.empty() ? "" : "; ") + std::string("test raise and arms on together: arms on is used");
    }
    char s[768];
    if (!c.Any()) {
        r.notes = "off (none of: probe, test raise, arms on)";
    } else if (c.test) {
        std::snprintf(s, sizeof(s), "%stest raise: %s turned %g deg about the model's %c%s, written at %s into %s",
                      c.probe ? "probe + " : "", c.bone.c_str(), c.deg, 'x' + c.axis, c.subtree ? " with every bone below it" : " alone",
                      c.write ? HookText(c.at) : "none (not written)", SpaceWord(c.space));
        r.notes = s;
    } else if (c.arms) {
        char scale[32], torso[128];
        std::snprintf(scale, sizeof(scale), "%g", c.scale);
        std::snprintf(torso, sizeof(torso), "on (limit %g deg, smooth %g s, slack %g deg, %s)", c.torsoLimitDeg, c.torsoSmooth,
                      c.torsoSlackDeg, c.upperStill ? "upright, shoulders still" : "the game's lean");
        std::snprintf(s, sizeof(s),
                      "%sarms on (%s%s%s), written at %s into %s; torso %s; scale %s (human arm %g m, the AC's x%g, stretching %g), origin %s (the eye: %s), yaw %s %+g deg%s, "
                      "wrist %s, offset %g %g %g deg, elbow out %g down %g back %g, hinge %d, limits elbow %g..%g shoulder %g deg, "
                      "joint speed %g deg/s, weight %g, smooth %g s, fingers %s",
                      c.probe ? "probe + " : "", c.left ? "left" : "", c.left && c.right ? " and " : "", c.right ? "right" : "",
                      c.write ? HookText(c.at) : "none (only published)", SpaceWord(c.space), c.torso ? torso : "off",
                      c.autoScale ? "auto" : scale, c.humanArm, c.armLength, c.armStretch,
                      c.fromShoulder ? "shoulder" : "head", c.eyeCamera ? "the camera's" : "the Head bone's", c.yawFromView ? "view" : "mech", c.yawOffsetDeg, c.flipX ? ", x flipped" : "",
                      c.wrist ? "on" : "off", c.wristOffset[0], c.wristOffset[1], c.wristOffset[2], c.elbowOut, c.elbowDown,
                      c.elbowBack, c.hinge, c.limits.elbowMinDeg, c.limits.elbowMaxDeg, c.limits.shoulderDeg, c.jointSpeed, c.weight,
                      c.smooth, c.fingers ? "on" : "off");
        r.notes = s;
        if (c.freeReach)
            std::snprintf(s, sizeof(s), "; reach free (the shoulder gives %g m, the chest leans %g deg, the arm grows for the rest)", c.shoulderGive, c.chestLeanDeg);
        else std::snprintf(s, sizeof(s), "; reach eased");
        r.notes += s;
        r.notes += c.handPalm ? "; the gun's grip on the player's hand" : "; the wrist bone on the player's hand";
        if (c.aim && c.wrist) {
            char steady[48];
            std::snprintf(steady, sizeof(steady), "%g Hz + %g per deg/s", c.steadyHz, c.steadyBeta);
            std::snprintf(s, sizeof(s),
                          "; AIM: each barrel (%s of its weapon bone, up %s; the left mirrored) along its controller's ray, offset "
                          "(up, right, roll) L %g %g %g R %g %g %g deg, steady %s, wrist limit %g deg, elbow behind the gun %g, muzzle %g ahead %g up %g right m, the shot starts %g ahead",
                          AxisText(c.barrel).c_str(), AxisText(c.barrelUp).c_str(), c.aimOffset[0][0], c.aimOffset[0][1],
                          c.aimOffset[0][2], c.aimOffset[1][0], c.aimOffset[1][1], c.aimOffset[1][2], c.steadyHz > 0 ? steady : "off",
                          c.wristLimitDeg, c.elbowAim, c.muzzle[0], c.muzzle[1], c.muzzle[2], c.shotStart);
            r.notes += s;
        } else {
            r.notes += "; aim off: the hands lie as the grips are held";
        }
        r.notes += c.bareHands ? "; a hand without a weapon follows the grip" : "; bare_hands off: an empty hand points like a gun";
        if (!c.footing) r.notes += "; footing off";
        if (!c.anyParts) r.notes += "; any_parts off";
        r.notes += c.gripFixed ? "; the hold of each weapon fixed" : "; grip game: the hold as the game's arrays have it";
        if (!c.facingDrawn) r.notes += "; facing solved";
        if (!c.waistDrawn) r.notes += "; waist solved";
        if (c.yawFromView && std::fabs(c.yawOffsetDeg) > 90 && std::fabs(c.yawOffsetDeg) < 270)
            r.notes += "; NOTE: that yaw_offset puts the hands behind the AC (0 is right: the body's yaw is its back's)";
    } else {
        r.notes = "probe only (read-only)";
    }
    return r;
}

// The hinge setting as a unit axis of the upper arm's own frame; false for auto.
inline bool HingeAxis(int hinge, V3* out) {
    if (hinge == 0 || hinge < -3 || hinge > 3) return false;
    const float s = hinge < 0 ? -1.0f : 1.0f;
    const int a = (hinge < 0 ? -hinge : hinge) - 1;
    *out = {a == 0 ? s : 0.0f, a == 1 ? s : 0.0f, a == 2 ? s : 0.0f};
    return true;
}

// ---- The writes a new pose makes --------------------------------------------------------------------------

inline constexpr size_t kQs = body::kQsSize;  // 0x30

enum class Array : uint8_t { Local, Model };
inline constexpr int kArrays = 2;
inline const char* ArrayText(Array a) { return a == Array::Local ? "local" : "model"; }

struct BoneWrite {
    Array array = Array::Model;
    int bone = -1;
    Qs value;
};

inline constexpr const char* kSamePose = "the new pose is the game's";
inline constexpr float kLongerM = 0.005f;  // a bone moved this far in its parent was moved on purpose

struct Plan {
    bool ok = false;
    const char* why = "";  // when not ok (a constant)
    std::vector<BoneWrite> writes;
    int localBones = 0, modelBones = 0;
    int bone = -1;  // the one `why` is about
};

// How far from 1 the scale of a bone that is moved may be. With 0.1 the arms stood still in up to 97 frames of a second. The log
// named 1.100 to 1.111 then (runs 76 to 82), but only the first bone past the limit, and each adds a hundredth at most (WholeQs):
// further down it may be more, 1.22 at a hand (20 bones) and 1.26 at a finger's end at the very most. Where it comes from is not
// settled: in runs 58 to 63 no arm bone was scaled in 3534 looks; since then it is on the bones we write, and stays for seconds.
inline constexpr float kScaleOff = 0.2f;

// The bone writes that turn the game's pose (`baseModel`, and `baseLocal` when the local array is there)
// into `newModel`: for the model array, every bone that moved; for the local array, every moved bone whose
// place in its parent changed (a rigid piece's inner bones keep theirs). Refused, with nothing to write,
// when a moved bone or its parent is not near scale 1, or a value is not finite and sane.
inline Plan PlanWrites(const std::vector<Qs>& baseModel, const std::vector<Qs>* baseLocal, const std::vector<Qs>& newModel,
                       const std::vector<int16_t>& parents, Space space) {
    Plan p;
    const size_t n = std::min({baseModel.size(), newModel.size(), parents.size()});
    if (baseLocal && baseLocal->size() < n) {
        p.why = "the local array is shorter than the model's";
        return p;
    }
    const bool wantLocal = space != Space::Model, wantModel = space != Space::Local;
    if (wantLocal && !baseLocal) {
        p.why = "no local array to write";
        return p;
    }
    for (size_t i = 0; i < n; ++i) {
        const QsDiff d = Diff(baseModel[i], newModel[i]);
        if (d.metres < 1e-6f && d.radians < 1e-5f) continue;
        const int par = parents[i];
        if (!Writable(newModel[i])) {
            p.why = "a new bone value is not finite or not sane";
            p.bone = static_cast<int>(i);
            p.writes.clear();
            return p;
        }
        // The maths carries a scale; a little one is not worth an arm that stands still.
        if (!UnitScale(baseModel[i], kScaleOff) || (par >= 0 && static_cast<size_t>(par) < n && !UnitScale(baseModel[par], kScaleOff))) {
            p.why = "a bone of the arm (or its parent) is not near scale 1";
            p.bone = static_cast<int>(i);
            p.writes.clear();
            return p;
        }
        if (wantModel) {
            p.writes.push_back({Array::Model, static_cast<int>(i), newModel[i]});
            ++p.modelBones;
        }
        if (wantLocal) {
            Qs local = newModel[i];
            if (par >= 0 && static_cast<size_t>(par) < n) local = LocalFromModel(newModel[par], newModel[i]);
            const QsDiff ld = Diff((*baseLocal)[i], local);
            if (ld.metres < 1e-4f && ld.radians < 1e-4f) continue;  // carried by its parent: its own place is the same
            // The bone keeps the offset and scale the game gave it, and only its turn is new; but an arm made longer
            // (arm_length, arm_stretch) moves it in its parent. Against the model array's own offset, so two arrays that
            // are not of one frame do not read as a longer arm.
            V3 moved = local.t;
            if (par >= 0 && static_cast<size_t>(par) < n) moved = local.t - LocalFromModel(baseModel[par], baseModel[i]).t;
            else moved = local.t - baseModel[i].t;
            local.t = (*baseLocal)[i].t;
            if (Len(moved) > kLongerM) local.t = local.t + moved;
            local.s = (*baseLocal)[i].s;
            if (!Writable(local)) {
                p.why = "a new local value is not finite or not sane";
                p.bone = static_cast<int>(i);
                p.writes.clear();
                return p;
            }
            p.writes.push_back({Array::Local, static_cast<int>(i), local});
            ++p.localBones;
        }
    }
    if (p.writes.empty()) {
        p.why = kSamePose;
        return p;
    }
    p.ok = true;
    return p;
}

// How well a local array and a model array are one pose: for every bone with a parent, the model value
// against its parent's model value composed with its local one.
struct PoseSync {
    int checked = 0, agree = 0;  // within 2 mm and 0.2 degrees
    float worstM = 0, worstDeg = 0;
    int worstBone = -1;
};
inline PoseSync CheckSync(const std::vector<Qs>& local, const std::vector<Qs>& model, const std::vector<int16_t>& parents) {
    PoseSync s;
    const size_t n = std::min({local.size(), model.size(), parents.size()});
    for (size_t i = 0; i < n; ++i) {
        const int par = parents[i];
        const Qs want = par >= 0 && static_cast<size_t>(par) < n ? Mul(model[par], local[i]) : local[i];
        const QsDiff d = Diff(want, model[i]);
        ++s.checked;
        if (d.metres < 0.002f && d.radians < 0.2f * kRad) ++s.agree;
        if (d.metres > s.worstM || (s.worstBone < 0)) {
            s.worstM = d.metres;
            s.worstBone = static_cast<int>(i);
        }
        s.worstDeg = std::max(s.worstDeg, d.radians / kRad);
    }
    return s;
}

// A transform the game finished: finite, a quaternion of length 1 (to half a percent), a sane scale. The game
// blends its animations in these same arrays: between its first sample and its last step every number is a
// weighted sum (run51 10:12:36: quaternions of length 0.022 at scale 0.022). The quaternions are made unit length
// before the rest is divided by the weights, so the scale tells as well (run58: arms measured 1.5 to 11.8 times too
// long in 8 of 10 looks while the AC moved; none of its bones is scaled when the game is done).
inline bool WholeQs(const Qs& x) {
    if (!body::PlausibleQs(x) || !UnitScale(x, 0.01f)) return false;
    const float n = std::sqrt(x.q.x * x.q.x + x.q.y * x.q.y + x.q.z * x.q.z + x.q.w * x.q.w);
    return std::fabs(n - 1.0f) < 0.005f;
}

// ---- Did it hold? ---------------------------------------------------------------------------------------------

// What we last wrote into the pose, bone by bone, and what the game had there: the answer to "is the pose
// array the final one, and where must the write land" in numbers. At every visit (a hook point), each
// written bone's bytes are compared with ours:
//   held      still ours: nothing has written that bone since
//   reverted  not ours: the game (its animation, or a copy from the other array) wrote it again
// counted per array and per hook point, once per write (the first visit to each hook point after it), so
// "written at camera 120, held at render 120, at present 120, at the next camera 0" reads as: the write
// stays through the frame's drawing and the next frame's animation replaces it.
struct Kept {
    Array array = Array::Model;
    int bone = -1;
    uint8_t ours[kQs] = {};
    uint8_t game[kQs] = {};  // the bytes ours replaced: the base for the next pose while ours holds, and the restore
    bool sane = false;       // ... and they are a whole transform (not one the game was still blending)
    uint32_t took = 0;       // how often the game had written the bone again when ours went over it: `game` is that old
    bool live = false;       // ours was there at the last look
    uint32_t stamp = 0;      // the write (Ledger::Batch's count for its array) that last set it
};

struct HookCount {
    uint32_t held = 0, reverted = 0, partly = 0;
};

class Ledger {
public:
    // A write of `ours` over `game` (the bone's bytes just before). A bone already kept keeps its `game`
    // bytes when ours was still there (what we replaced then is still the game's newest).
    void Wrote(Array a, int bone, const uint8_t* ours, const uint8_t* current) {
        Kept* k = Find(a, bone);
        // The game's bytes may be half way through its own blend (run51: every value times 0.022): such a value
        // never takes the place of a whole one, neither as the next pose's base nor for the restore.
        const bool sane = WholeQs(body::LoadQs(current));
        if (!k) {
            kept_.push_back({});
            k = &kept_.back();
            k->array = a;
            k->bone = bone;
            std::vector<int>& at = at_[static_cast<int>(a)];
            if (bone >= 0 && static_cast<size_t>(bone) >= at.size()) at.resize(static_cast<size_t>(bone) + 1, -1);
            if (bone >= 0) at[bone] = static_cast<int>(kept_.size()) - 1;
            std::memcpy(k->game, current, kQs);
            k->sane = sane;
            k->took = 1;
        } else if (!(k->live && std::memcmp(k->ours, current, kQs) == 0) && (sane || !k->sane)) {
            std::memcpy(k->game, current, kQs);
            k->sane = sane;
            ++k->took;
        }
        std::memcpy(k->ours, ours, kQs);
        k->live = true;
        k->stamp = stamp_[static_cast<int>(a)] + 1;
    }
    // A bone whose bytes already are the ones to write: part of this write without being written.
    void Same(Array a, int bone) {
        if (Kept* k = Find(a, bone)) k->stamp = stamp_[static_cast<int>(a)] + 1;
    }
    // Once per write of an array (all its bones), after its Wrote calls: the hook points count this write
    // afresh. `stale` (when given) gets every bone of the array that still holds an EARLIER write of ours and
    // was not written this time (the new pose leaves it to the game): the caller puts the game's bytes back;
    // they are no longer kept as live.
    void Batch(Array a, std::vector<Kept>* stale = nullptr) {
        for (auto& s : seen_[static_cast<int>(a)]) s = false;
        ++writes_[static_cast<int>(a)];
        const uint32_t stamp = ++stamp_[static_cast<int>(a)];
        for (Kept& k : kept_) {
            if (k.array != a || !k.live || k.stamp == stamp) continue;
            if (stale) stale->push_back(k);
            k.live = false;
        }
    }
    // A look at one array (`bytes`: all its bones) from `hook`. Counts once per write per hook point, and
    // marks the bones that are no longer ours. Returns the bones still ours.
    int Look(Array a, Hook hook, const uint8_t* bytes, size_t bones) {
        int held = 0, total = 0;
        for (Kept& k : kept_) {
            if (k.array != a || !k.live) continue;
            ++total;
            if (static_cast<size_t>(k.bone) < bones && std::memcmp(bytes + k.bone * kQs, k.ours, kQs) == 0) ++held;
            else k.live = false;
        }
        bool& seen = seen_[static_cast<int>(a)][static_cast<int>(hook)];
        if (total && !seen) {
            seen = true;
            HookCount& c = count_[static_cast<int>(a)][static_cast<int>(hook)];
            if (held == total) ++c.held;
            else if (held == 0) ++c.reverted;
            else ++c.partly;
        }
        return held;
    }
    // The game's own value of a bone we wrote and that still holds ours (the base the next pose starts
    // from, so a held write is not turned again on top of itself); null when the array's bytes are the game's.
    const uint8_t* GameBytes(Array a, int bone) const {
        const Kept* k = Live(a, bone);
        return k ? k->game : nullptr;
    }
    // What is kept of a bone that still holds ours; null when the array's bytes are the game's.
    const Kept* Live(Array a, int bone) const {
        const std::vector<int>& at = at_[static_cast<int>(a)];
        if (bone < 0 || static_cast<size_t>(bone) >= at.size() || at[bone] < 0) return nullptr;
        const Kept& k = kept_[static_cast<size_t>(at[bone])];
        return k.live ? &k : nullptr;
    }
    const std::vector<Kept>& All() const { return kept_; }
    bool AnyLive(Array a) const {
        for (const Kept& k : kept_)
            if (k.array == a && k.live) return true;
        return false;
    }
    bool AnyLive() const { return AnyLive(Array::Local) || AnyLive(Array::Model); }
    void Clear() {
        kept_.clear();
        at_[0].clear();
        at_[1].clear();
    }
    const HookCount& Count(Array a, Hook h) const { return count_[static_cast<int>(a)][static_cast<int>(h)]; }
    uint32_t Writes(Array a) const { return writes_[static_cast<int>(a)]; }
    // A new second: the counts start again (what is kept stays).
    void EndSecond() {
        for (auto& a : count_)
            for (auto& c : a) c = HookCount{};
        writes_[0] = writes_[1] = 0;
    }

private:
    Kept* Find(Array a, int bone) {
        const std::vector<int>& at = at_[static_cast<int>(a)];
        return bone >= 0 && static_cast<size_t>(bone) < at.size() && at[bone] >= 0 ? &kept_[static_cast<size_t>(at[bone])] : nullptr;
    }
    std::vector<Kept> kept_;
    std::vector<int> at_[kArrays];  // by bone: its place in kept_, -1 none
    uint32_t stamp_[kArrays] = {};
    bool seen_[kArrays][kHooks] = {};
    HookCount count_[kArrays][kHooks];
    uint32_t writes_[kArrays] = {};
};

// When the game writes the pose, in terms of our hook points: at each visit the watched bones' bytes are
// hashed; a hash that differs from the one left at the last visit (after our own write there, if any) is a
// write by the game between that hook point and this one.
inline uint64_t HashBytes(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

class PoseClock {
public:
    // `hash`: the array's watched bytes as found at this visit. True when they changed since the last visit.
    bool Visit(Array a, Hook hook, uint64_t hash) {
        State& s = s_[static_cast<int>(a)];
        const bool changed = s.have && hash != s.last;
        if (changed) ++count_[static_cast<int>(a)][static_cast<int>(s.hook)][static_cast<int>(hook)];
        s.have = true;
        s.last = hash;
        s.hook = hook;
        return changed;
    }
    // After our own write at the same visit: the bytes as we left them.
    void Left(Array a, uint64_t hash) { s_[static_cast<int>(a)].last = hash; }
    uint32_t Changed(Array a, Hook from, Hook to) const {
        return count_[static_cast<int>(a)][static_cast<int>(from)][static_cast<int>(to)];
    }
    void EndSecond() { std::memset(count_, 0, sizeof(count_)); }
    void Reset() { *this = PoseClock{}; }

private:
    struct State {
        bool have = false;
        uint64_t last = 0;
        Hook hook = Hook::Camera;
    };
    State s_[kArrays];
    uint32_t count_[kArrays][kHooks][kHooks] = {};
};

}  // namespace rv::vrik
