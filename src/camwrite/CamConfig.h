#pragma once

// M2 step P2: the camera write's switch files (render/CamWrite.h), parsed. Pure: cam_config_selftest.
//
// rubiconvr_cam_test.txt, one setting per line, '#' starts a comment, any order:
//   offset 0.5 0 0        metres in the camera's own frame: right, up, forward
//   yaw 15                degrees about the world's up axis, positive turns right
//   fov 1.2               radians, written into the FOV fields (below); the game's comes back when removed
//   fovfields 54 58 5c 6c 70   which FOV fields (hex offsets in the camera; default all five)
//   cams 0 1 3            which of CSCamera's four cameras (default: every live one, i.e. rigid and not
//                         identity: cam2 sits at identity)
//   timing thread         when we write: thread | present | main | gx | both (= thread present); several
//                         words combine. Default thread.
//   window 0              the watcher: 0 spins the whole frame (one core); N > 0 sleeps after each game
//                         write until N ms before the next one is due, then spins (saves CPU)
// rubiconvr_cam_head.txt: the head-tracked camera; the same words (timing, cams, window) plus
//   scale 1               the head's movement in metres times this, in game units
//   position on|off       whether the head's movement moves the camera (default on)
//   --- AC eyes (M3, docs/AC-EYES.md) ---
//   anchor camera|ac      where the head camera sits: the game camera (default) or the AC's eyes
//   bone NAME             the AC's bone the eyes hang on (default Head, else Neck; case as in the log)
//   eye_forward 0         metres in front of that bone, along the facing (on the floor); default 0:
//                         the camera centred on the head bone (the owner, 2026-12-22)
//   eye_up 0              metres above it
//   own_eyes on|off       on legs that are not two, with `source body`: as high over the head as it stands, and as far ahead
//                         of the chest, as on two (default on; docs/LEGS.md 3)
//   facing auto|camera|body  the yaw the head turns from: the AC's when known, else the camera's (auto,
//                         the default), or always the game camera's, or always the AC's
//   near 0.5              the near plane in metres, written into the camera (default: the game's)
//   source rest|body|pose|draw  what the anchor bone is taken from (docs/HEAD-TRANSFORM.md): the rest pose on
//                         PlayerIns +0x5F0 (rest: the default, as before: 6 m high, taken back with eye_up -6);
//                         the rest pose's head on the character's own matrix (body: the real place, steady;
//                         eye_up and eye_forward 0); the moving pose's head on it (pose: animated); or the head
//                         as it was drawn (draw; falling back to pose, then body)
//   step live|ahead|old   which moment's place of the AC the eyes take (docs/CAMERA-PATH.md): the one in the
//                         game's memory as the camera is written (live, the default); the last read moved on by
//                         the AC's velocity (ahead); or as it was until 2026-12-22 (old: a frame behind now and then)
//   path csv|off          every frame's path of the camera and the AC into rubiconvr_ac_path.csv (default off;
//                         the `path:` line in the log is always there)
//   --- end AC eyes ---
//   --- Room scale (docs/ROOM-SCALE.md, roomscale/RoomScale.h) ---
//   roomscale off         off (the default) | on (= standing) | standing | seated: your head moves the view
//                         inside the AC's head from a recentred room origin; standing, a real step makes
//                         the AC take one of its own; seated, it never walks (lean only)
//   roomscale_step 8.19   AC metres to walk for each metre you do (its size over yours); 1: only as far as you
//   roomscale_scale auto  AC metres of view per metre of your head: auto (the default) = the eyes' own scale
//                         (the stereo file's `scale`, else this file's `scale`: 1 unless set), or 0.1..20
//   roomscale_radius 0.6  AC metres the view may leave the AC's eyes forward, sideways and down (back and up
//                         two thirds of it); the last 15 % slows to a stop, past it the view stays at the edge
//                         and stepping back moves it at once
//   roomscale_<word>      room scale's other words (RoomScale.h): bubble, hold, stop, follow, ground, stick,
//                         brake, reach, height
//   recenter              (or recentre) the head and the room recentred now: any edit of this file does it;
//                         the word just names it in the log
//   --- end Room scale ---
// An empty file is all defaults.

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "roomscale/RoomScale.h"  // --- Room scale: the settings and their words ---

namespace rv::camwrite {

enum Timing : uint32_t {
    kTimingThread = 1,   // our watcher thread, right after it sees the game's write
    kTimingPresent = 2,  // our Present hook
    kTimingMain = 4,     // the game thread's first ExecuteCommandLists on the present queue in a frame
    kTimingGx = 8,       // GXRenderThread's first ExecuteCommandLists in a frame (expected too late)
};

// The perspective camera's FOV block (run6: 0.48869 garage, 0.7854 missions, 0.75049 title, five
// copies in an interpolator block at +0x50).
inline constexpr uint32_t kFovFields[] = {0x54, 0x58, 0x5C, 0x6C, 0x70};
inline constexpr size_t kFovFieldCount = sizeof(kFovFields) / sizeof(kFovFields[0]);
inline constexpr size_t kCameraCount = 4;

struct CamConfig {
    // The test file.
    bool hasOffset = false;
    float offset[3] = {0, 0, 0};
    bool hasYaw = false;
    float yawDeg = 0;
    bool hasFov = false;
    float fov = 0;
    uint32_t fovMask = (1u << kFovFieldCount) - 1;  // bit i: kFovFields[i]
    // Both files.
    uint32_t camMask = 0;  // 0: every live camera
    uint32_t timing = kTimingThread;
    float windowMs = 0;
    // The watcher rests after each game write (CamTiming.h WriteRest). Only with the stereo files (`rest`), which write only over a game
    // write; with the others ours follows the head between two of them.
    bool rest = false;
    bool ownCores = true;  // the watcher keeps to processors no thread of the game's is tied to (OwnCores.h)
    // The head file.
    float scale = 1.0f;
    bool position = true;
    // --- AC eyes (the head file) ---
    bool anchorAc = false;
    std::string bone;  // "" = the default
    float eyeForward = 0.0f;
    float eyeUp = 0.0f;
    bool ownEyes = true;
    bool bodyFacing = false;
    bool facingAuto = true;  // the body's yaw when known, else the camera's
    float nearPlane = 0;  // 0: the game's
    int headSource = 0;   // 0 rest (the default), 1 pose, 2 draw, 3 body (body/HeadXf.h Source)
    int step = 0;         // 0 live (the default), 1 ahead, 2 old (body/LivePlace.h Step)
    bool pathCsv = false;
    // --- end AC eyes ---
    // --- Room scale (the head file): room.on false = off ---
    roomscale::Settings room;
    bool recenter = false;
    // --- end Room scale ---

    bool Any() const { return hasOffset || hasYaw || hasFov; }
};

struct ParseResult {
    CamConfig config;
    std::vector<std::string> errors;  // "line 3: ..." for the log
    std::vector<std::string> notes;   // what was understood, for the log
};

namespace detail {

inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        size_t j = i;
        while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

inline std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool Number(const std::string& s, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !(v == v) || v > 1e6 || v < -1e6) return false;
    *out = static_cast<float>(v);
    return true;
}

inline bool Hex(std::string s, uint32_t* out) {
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    if (s.empty() || s.size() > 4) return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (!end || *end != '\0') return false;
    *out = static_cast<uint32_t>(v);
    return true;
}

}  // namespace detail

// `head`: the head file (scale and position are its words; offset/yaw/fov belong to the test file).
inline ParseResult ParseCamConfig(std::string_view text, bool head) {
    using namespace detail;
    ParseResult r;
    CamConfig& c = r.config;
    bool roomFollowSaid = false;  // Room scale: an explicit roomscale_follow wins over seated/standing
    int lineNo = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        std::vector<std::string> w = Words(line);
        if (w.empty()) {
            if (end == text.size()) break;
            continue;
        }
        const std::string key = Lower(w[0]);
        auto error = [&](const std::string& what) {
            r.errors.push_back("line " + std::to_string(lineNo) + ": " + what);
        };
        if (!head && key == "offset") {
            float v[3];
            if (w.size() == 4 && Number(w[1], &v[0]) && Number(w[2], &v[1]) && Number(w[3], &v[2])) {
                c.hasOffset = true;
                c.offset[0] = v[0];
                c.offset[1] = v[1];
                c.offset[2] = v[2];
                r.notes.push_back("offset " + w[1] + " " + w[2] + " " + w[3] + " m (right up forward)");
            } else {
                error("offset needs three numbers (metres: right up forward)");
            }
        } else if (!head && key == "yaw") {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= -180 && v <= 180) {
                c.hasYaw = true;
                c.yawDeg = v;
                r.notes.push_back("yaw " + w[1] + " deg");
            } else {
                error("yaw needs one number of degrees, -180..180");
            }
        } else if (!head && key == "fov") {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= 0.1f && v <= 2.8f) {
                c.hasFov = true;
                c.fov = v;
                r.notes.push_back("fov " + w[1] + " rad");
            } else {
                error("fov needs one number of radians, 0.1..2.8");
            }
        } else if (!head && key == "fovfields") {
            uint32_t mask = 0;
            bool ok = w.size() >= 2;
            for (size_t i = 1; ok && i < w.size(); ++i) {
                uint32_t off = 0;
                ok = Hex(w[i], &off);
                bool known = false;
                for (size_t k = 0; ok && k < kFovFieldCount; ++k) {
                    if (kFovFields[k] == off) {
                        mask |= 1u << k;
                        known = true;
                    }
                }
                ok = ok && known;
            }
            if (ok) {
                c.fovMask = mask;
                r.notes.push_back("fovfields mask " + std::to_string(mask));
            } else {
                error("fovfields takes hex offsets from 54 58 5c 6c 70");
            }
        } else if (key == "cams") {
            uint32_t mask = 0;
            bool ok = w.size() >= 2;
            for (size_t i = 1; ok && i < w.size(); ++i) {
                float v;
                ok = Number(w[i], &v) && v >= 0 && v < kCameraCount && v == static_cast<float>(static_cast<int>(v));
                if (ok) mask |= 1u << static_cast<int>(v);
            }
            if (ok) {
                c.camMask = mask;
                r.notes.push_back("cams mask " + std::to_string(mask));
            } else {
                error("cams takes camera numbers 0..3");
            }
        } else if (key == "timing") {
            uint32_t t = 0;
            bool ok = w.size() >= 2;
            for (size_t i = 1; ok && i < w.size(); ++i) {
                const std::string v = Lower(w[i]);
                if (v == "thread") t |= kTimingThread;
                else if (v == "present") t |= kTimingPresent;
                else if (v == "main") t |= kTimingMain;
                else if (v == "gx") t |= kTimingGx;
                else if (v == "both") t |= kTimingThread | kTimingPresent;
                else ok = false;
            }
            if (ok) {
                c.timing = t;
                r.notes.push_back("timing mask " + std::to_string(t));
            } else {
                error("timing takes thread, present, main, gx or both");
            }
        } else if (key == "window") {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= 0 && v <= 50) {
                c.windowMs = v;
                r.notes.push_back("window " + w[1] + " ms");
            } else {
                error("window needs milliseconds, 0..50 (0: spin all the time)");
            }
        } else if (head && key == "scale") {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= 0 && v <= 100) {
                c.scale = v;
                r.notes.push_back("scale " + w[1]);
            } else {
                error("scale needs one number, 0..100");
            }
        } else if (head && key == "position") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "on" || v == "off") {
                c.position = v == "on";
                r.notes.push_back("position " + v);
            } else {
                error("position takes on or off");
            }
        } else if (head && key == "anchor") {  // --- AC eyes: anchor, bone, eye_forward, eye_up, facing, near ---
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "camera" || v == "ac") {
                c.anchorAc = v == "ac";
                r.notes.push_back("anchor " + v);
            } else {
                error("anchor takes camera or ac");
            }
        } else if (head && key == "bone") {
            if (w.size() == 2 && w[1].size() < 32) {
                c.bone = w[1];
                r.notes.push_back("bone " + w[1]);
            } else {
                error("bone takes one bone name (as the body probe's log spells it)");
            }
        } else if (head && (key == "eye_forward" || key == "eye_up")) {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= -10 && v <= 10) {
                (key == "eye_up" ? c.eyeUp : c.eyeForward) = v;
                r.notes.push_back(key + " " + w[1] + " m");
            } else {
                error(key + " needs metres, -10..10");
            }
        } else if (head && key == "own_eyes") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "on" || v == "off") {
                c.ownEyes = v == "on";
                r.notes.push_back("own_eyes " + v);
            } else {
                error("own_eyes takes on or off");
            }
        } else if (head && key == "facing") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "camera" || v == "body" || v == "auto") {
                c.bodyFacing = v == "body";
                c.facingAuto = v == "auto";
                r.notes.push_back("facing " + v);
            } else {
                error("facing takes auto, camera or body");
            }
        } else if (head && key == "source") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "rest" || v == "pose" || v == "draw" || v == "body") {
                c.headSource = v == "pose" ? 1 : v == "draw" ? 2 : v == "body" ? 3 : 0;
                r.notes.push_back("source " + v);
            } else {
                error("source takes rest, body, pose or draw");
            }
        } else if (head && key == "step") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "live" || v == "ahead" || v == "old") {
                c.step = v == "ahead" ? 1 : v == "old" ? 2 : 0;
                r.notes.push_back("step " + v);
            } else {
                error("step takes live, ahead or old");
            }
        } else if (head && key == "path") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "csv" || v == "off") {
                c.pathCsv = v == "csv";
                r.notes.push_back("path " + v);
            } else {
                error("path takes csv or off");
            }
        } else if (head && key == "near") {
            float v;
            if (w.size() == 2 && Number(w[1], &v) && v >= 0.01f && v <= 20) {
                c.nearPlane = v;
                r.notes.push_back("near " + w[1] + " m");
            } else {
                error("near needs metres, 0.01..20");
            }  // --- end AC eyes ---
        } else if (head && key == "roomscale") {  // --- Room scale: roomscale, roomscale_<word>, recenter ---
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "on" || v == "off" || v == "standing" || v == "seated") {
                c.room.on = v != "off";
                std::string note, err;
                if (v == "standing" || v == "seated") roomscale::ParseWord({v}, "", c.room, roomFollowSaid, &note, &err);
                r.notes.push_back("roomscale " + v);
            } else {
                error("roomscale takes on, off, standing or seated");
            }
        } else if (head && key.size() > 10 && key.compare(0, 10, "roomscale_") == 0) {
            std::vector<std::string> rw = w;
            rw[0] = w[0].substr(10);
            std::string note, err;
            if (!roomscale::ParseWord(rw, "roomscale_", c.room, roomFollowSaid, &note, &err)) {
                error("unknown setting '" + w[0] + "'");
            } else if (!err.empty()) {
                error(err);
            } else {
                r.notes.push_back(note);
            }
        } else if (head && (key == "recenter" || key == "recentre")) {
            if (w.size() == 1) {
                c.recenter = true;
                r.notes.push_back(key);
            } else {
                error(key + " takes no value");
            }  // --- end Room scale ---
        } else {
            error("unknown setting '" + w[0] + "'");
        }
        if (end == text.size()) break;
    }
    return r;
}

}  // namespace rv::camwrite
