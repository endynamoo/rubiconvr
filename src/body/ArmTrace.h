#pragma once

// A line for every game frame: where the player's hand is, where the arm was put, and what the arm's bones hold when the
// render thread starts to draw (docs/ARM-TRUTH.md). It judges the arm from outside the solve: the eye is the camera
// matrix as written, the hand is the bone as found. Read only, off without rubiconvr_arm_trace.txt (`on`), and written to
// rubiconvr_arm_trace.csv by a thread of its own, so no thread of the game waits for a disk. The words and the angles
// here are pure (arm_trace_selftest); tools/arm_truth/arm_truth.py reads the file.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include "body/VrikMath.h"
#include "camwrite/CamMath.h"
#include "xr/StereoPose.h"

namespace rv::armtrace {

using camwrite::V3;
using stereo::Quat;

inline constexpr wchar_t kFile[] = L"rubiconvr_arm_trace.txt";
inline constexpr wchar_t kCsv[] = L"rubiconvr_arm_trace.csv";

// ---- The angles --------------------------------------------------------------------------------------------------

// A direction as the player sees it, in the view base's frame (x right, y up, z ahead).
struct Seen {
    float up = 0, right = 0;  // degrees: above the horizon, and to the right of straight ahead
    float dist = 0;           // metres
};
inline Seen SeenAt(V3 v) {
    const float flat = std::hypot(v.x, v.z);
    return {std::atan2(v.y, flat) / vrik::kRad, std::atan2(v.x, v.z) / vrik::kRad, std::hypot(flat, v.y)};
}

// How far the drawn hand is off the real one, degrees on the sphere: up and right of it, and the whole angle. `right` is
// counted along the circle at the real hand's height, so a hand near straight down does not blow it up.
struct Off {
    float up = 0, right = 0, whole = 0;
};
inline Off OffBy(V3 real, V3 drawn) {
    const Seen a = SeenAt(real), b = SeenAt(drawn);
    Off o;
    if (!(a.dist > 1e-4f) || !(b.dist > 1e-4f)) return o;
    o.up = b.up - a.up;
    o.right = vrik::WrapPi((b.right - a.right) * vrik::kRad) / vrik::kRad * std::cos(a.up * vrik::kRad);
    o.whole = vrik::AngleBetween(real, drawn) / vrik::kRad;
    return o;
}

// The real hand from the head, in the view base's frame, the player's metres.
inline V3 RealHand(const stereo::Pose& ref, const stereo::Pose& head, stereo::Vec3 grip) {
    return camwrite::InStartFrame(ref, stereo::Sub(grip, head.p));
}
// A place in the AC's model from the camera, in the view base's frame, AC metres. `acPos`, `acTurn`: the AC's matrix
// (world = acPos + acTurn * model); `viewYaw`: the view base's yaw in the world.
inline V3 DrawnHand(V3 model, V3 acPos, Quat acTurn, V3 eyeWorld, float viewYaw) {
    const V3 w = acPos + vrik::Rot(acTurn, model) - eyeWorld;
    return camwrite::YawVec(w, std::cos(viewYaw), -std::sin(viewYaw));
}

// ---- A frame ------------------------------------------------------------------------------------------------------

enum : uint32_t {
    kHand = 1,      // the controller's pose was valid
    kTracked = 2,   // ... and a camera of the headset saw it
    kPosed = 4,     // the arm is the player's
    kAimed = 8,     // the barrel follows the aim ray
    kLimited = 16,  // the wrist limit held the barrel short of it
    kEmpty = 32,    // no weapon in that hand
};
struct Arm {
    uint32_t flags = 0;
    stereo::Vec3 raw, used;  // the grip's place in LOCAL: the runtime's, and the one the arm took
    Quat aim;                // the controller's aim in LOCAL, unfiltered
    V3 goal, shoulder, hand, muzzle, barrel;  // model space, as solved (`hand`: the point on the player's hand: Vrik.cpp)
    float longer = 0, offDeg = 0, fade = 0, trigger = 0;
};
// What the arms' bones held when a thread of the game looked.
struct Look {
    uint32_t looks = 0;  // since the solve; the last one's values stand
    float afterMs = 0;   // milliseconds after the solve
    uint32_t ours[2] = {};
    V3 hand[2];          // the same point as found there, model space
};
struct Row {
    uint64_t frame = 0, tickMs = 0;
    int64_t qpc = 0;
    int64_t headNs = 0, handsNs = 0;  // XrTime the camera's head pose and the hands are predicted for
    uint64_t handsTickMs = 0;         // GetTickCount64 when the hands were located
    stereo::Pose ref, head;           // the reference, and the head the camera was written from
    uint32_t eyeCamera = 0;           // the arm's origin is the camera's eye
    V3 origin, bone;                  // that origin, and what the Head bone makes of it (model space, without the head's movement)
    V3 eyeWorld;                      // between the eyes, as the camera's maker noted it
    uint32_t haveWritten = 0;         // the newest camera matrix written into the game was found:
    V3 written, writtenFwd;           // ... its place (one eye's) and forward
    V3 acPos;
    Quat acTurn;
    float viewYaw = 0;                // radians, the world's
    Arm arm[2];
    Look present, render;
    // The bone the chest hangs from in the game's own pose, as the solve took it, model space.
    V3 hips;
    Quat hipsTurn;
    Quat chestTurn;  // ... and the game's own turn of the chest
    // Between this solve and the next: the point on the player's hand as the game would make it from the LOCAL array, after our last write there
    // (body/WaistNow.h), and those hips' turn; `made`: in how many looks.
    uint32_t made = 0;
    V3 madeHand[2];
    Quat madeHips;
};

// The hand as drawn: the bone the render thread found, else (nobody looked) the solved one.
inline V3 HandDrawn(const Row& r, int side) { return r.render.looks ? r.render.hand[side] : r.arm[side].hand; }
inline Off OffOf(const Row& r, int side) {
    return OffBy(RealHand(r.ref, r.head, r.arm[side].raw), DrawnHand(HandDrawn(r, side), r.acPos, r.acTurn, r.eyeWorld, r.viewYaw));
}

// ---- The word -----------------------------------------------------------------------------------------------------

// `on` anywhere in the file as a word of its own; # starts a comment.
inline bool ParseOn(std::string_view text) {
    bool on = false;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        line = line.substr(0, line.find('#'));
        std::string word;
        for (const char c : std::string(line) + ' ') {
            if (std::isalpha(static_cast<unsigned char>(c))) {
                word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                continue;
            }
            if (word == "on") on = true;
            if (word == "off") on = false;
            word.clear();
        }
    }
    return on;
}

// ---- The live part (ArmTrace.cpp) ------------------------------------------------------------------------------------

void Start();  // once: the thread that reads the word and writes the file
bool On();     // any thread, one load
// One caller at a time (the VRIK body's lock). Solved: a frame's row; it goes out when the next one comes, with the looks
// taken in between.
void Solved(const Row& r);
void Looked(bool render, int64_t qpc, const bool ours[2], const V3 hand[2]);
void Made(const V3 hand[2], Quat hips);

}  // namespace rv::armtrace
