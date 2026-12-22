#pragma once

// Room scale for the head camera (docs/DESIGN.md 2 and M3, docs/ROOM-SCALE.md): you sit or stand in
// your room, your head moves the view inside the AC's head (lean, crouch, look around), and when you
// walk away from the AC's centre the AC walks after you (a left-stick push) so the view never leaves
// its body. A recentre puts you back at the AC's eyes. Pure (no Windows or game code):
// tests/room_scale_selftest.cpp.
//
// Carried over from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), branch test/beta at
// commit 088f0ed6b (rewritten for an AC, not copied): the neck model and "the bubble holds the neck, not
// the eye" (docs/CAMERA-ANCHOR.md 5, src/game/AnchorBubble.h), the soft edge (the same 3-cm-style
// cushion, an exponential approach with no step in speed), what walks past the edge is dropped from the
// room so stepping back moves the view at once (CAMERA-ANCHOR.md 8.1, RoomFollow.h LeadExcess), the
// follow's start/stop hysteresis (RoomFollow.h Follow: 8 cm / 35 cm for a lean, stop 0.5 cm) and the
// room's origin moving with the body so the view stays where the head is (CAMERA-ANCHOR.md 8.1, "the
// camera does not move when he does"), and the wall's let-go (RoomFollow.h UpdateStrict).
//
// Frames. Everything here is in the game's handedness (camwrite/CamMath.h): x right, y up, z forward,
// metres. The head comes as CamWrite has it (HeadDelta: its position and rotation since CamWrite's
// reference pose, in that pose's yaw frame). "The frame" is the yaw the view offset is placed in (the
// game camera's, or the AC's from the eye anchor): yaw 0 looks along +Z, positive turns right, so
// forward = (sin a, 0, cos a) and right = (cos a, 0, -sin a), as CamMath's YawWorld and YawFrame.

#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "xr/StereoMath.h"

namespace rv::roomscale {

struct V3 {
    float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Len(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline float Level(V3 a) { return std::sqrt(a.x * a.x + a.z * a.z); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline bool Finite(stereo::Quat q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

// ---- The numbers ---------------------------------------------------------------------------------

// The eye from the neck pivot, in the head's own axes (Genkō's neck_offset.txt: the eye 10.5 cm in
// front of and 14.7 cm over the neck; the Oculus SDK's model is 8.05 and 7.5). The neck is what moves
// the AC: turning or nodding swings the eye about it and never counts as a step.
inline constexpr float kNeckForward = 0.105f;
inline constexpr float kNeckUp = 0.147f;

inline constexpr float kCushion = 0.15f;      // of the reach: the soft edge (Genkō: 3 cm of 15-20)
inline constexpr float kRamp = 0.35f;         // m (room) past `stop` to the follow's full push
inline constexpr float kLeastPush = 0.2f;     // of `stick`: never less while following (the last cm get walked)
inline constexpr float kRise = 2.5f;          // the follow's push rises at most this much a second
inline constexpr float kFall = 6.0f;          // and falls at most this much
inline constexpr float kClosingTime = 0.05f;  // s: the AC's closing speed, smoothed
inline constexpr float kCoast = 0.6f;         // s after the follow's push ends: the AC still coasting
inline constexpr float kStall = 1.2f;         // s of pushing without 3 cm of progress: a wall
inline constexpr float kStallProgress = 0.03f;
inline constexpr float kRetry = 3.0f;         // s: a wall is tried again
inline constexpr float kWallLetGo = 0.10f;    // m back toward the AC lets a wall go
inline constexpr float kWallTurn = 0.7071f;   // or turning more than 45 degrees from it
inline constexpr float kGap = 0.25f;          // s: a longer gap (a load, a menu) starts the AC's motion afresh
inline constexpr float kMostDt = 0.1f;        // s: one step counts at most this long
inline constexpr float kJumpLeast = 0.25f;    // m: the neck jumping this far in a step is a recentre
inline constexpr float kJumpSpeed = 6.0f;     // m/s: (or faster than a head can move)
inline constexpr float kTeleportLeast = 5.0f;   // m: the AC moving this far in a step is not a walk
inline constexpr float kTeleportSpeed = 150.0f; // m/s

// ---- Settings: the head file's `roomscale` words ------------------------------------------------
//
// Off by default. rubiconvr_cam_head.txt turns it on (camwrite/CamConfig.h: `roomscale on|standing|seated`)
// and carries every word below with a `roomscale_` in front (`roomscale_scale 2`, `roomscale_radius 0.8`);
// Parse below reads the bare words (the self-tests, and a text of them). One setting a line, '#' comments:
//   scale auto         AC metres of view per metre of your head's movement: auto (the default) is the
//                      eyes' own scale (ResolveScale), or a number 0.1..20
//   radius 0.6         AC metres the view may leave the AC's eyes forward, sideways and down; back and up
//                      two thirds of it (the reach's shape, below). The last 15 % is a soft edge
//   bubble 0.30        m: your neck may leave the AC's centre this far (level) before the AC follows
//   hold 0.25          s outside the bubble before the follow starts
//   stop 0.06          m: the follow ends this near
//   follow on|off      whether the AC walks after you (default on standing, off seated)
//   seated / standing  seated: no follow unless "follow on" is said too
//   stick 0.5          the most the follow pushes the left stick (0.05..1)
//   brake 0.3          s: the push stops when the AC would close the gap within this long (its coast)
//   reach 0.6 0.4 0.6 0.4 0.6   AC metres the view may leave the eyes: forward back side up down
//                      (one number: all five). Past it the view stops and the rest is dropped.
//   height 0           AC metres added to the view's height
//
// Why scale auto (= 1 unless the eyes are scaled): the two eyes are drawn the headset's IPD apart times
// the stereo file's `scale`. If a lean moved the view by any other factor, the parallax from moving and the
// parallax between the eyes would disagree, and the world would seem to slide as you lean (Genkō: "a VR
// view must be raw"; docs/AC-EYES.md 2: "the inner ear and the eye distance agree"). At 1, a 30 cm lean
// moves 30 cm inside the AC's head: its rest head is 9.61 m up (AC-EYES.md 1), so the AC is about six
// people tall and its head 1.5 to 2 m across, roomy for a 0.6 m reach. To feel the AC's size instead (the
// world small, your lean as big as its head), raise the stereo file's `scale`: the eyes and the lean grow
// together and auto follows. A number here moves only the lean, for trying.
inline constexpr float kReachShape[5] = {1.0f, 2.0f / 3.0f, 1.0f, 2.0f / 3.0f, 1.0f};  // of `radius`
inline constexpr float kDefaultRadius = 0.6f;

struct Settings {
    bool on = false;  // the head file's `roomscale on|standing|seated` (Parse: on)
    bool scaleAuto = true;  // the eyes' scale (ResolveScale); false: `scale`
    float scale = 1.0f;
    float bubble = 0.30f;
    float hold = 0.25f;
    float stop = 0.06f;
    bool follow = true;
    bool seated = false;
    float stick = 0.5f;
    float brake = 0.3f;
    float reach[5] = {0.6f, 0.4f, 0.6f, 0.4f, 0.6f};  // forward, back, side, up, down
    float height = 0.0f;
};

enum Reach { kForward = 0, kBack, kSide, kUp, kDown };

// `radius`: the reach in the default's shape (forward, side and down `radius`; back and up two thirds).
inline void SetRadius(Settings& s, float radius) {
    for (int i = 0; i < 5; ++i) s.reach[i] = radius * kReachShape[i];
}

// The scale in use: `scale` when set, else the eyes' (`eyeScale`: the stereo file's `scale`, or the head
// file's without stereo), kept within 0.1..20 (1 when it is not a number).
inline float ResolveScale(const Settings& s, float eyeScale) {
    float v = s.scaleAuto ? eyeScale : s.scale;
    if (!std::isfinite(v)) return 1.0f;
    return v < 0.1f ? 0.1f : (v > 20.0f ? 20.0f : v);
}

struct ParseResult {
    Settings settings;
    std::vector<std::string> errors;  // "line 3: ..." for the log
    std::vector<std::string> notes;   // what was understood
};

namespace detail {

inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == ',')) ++i;
        size_t j = i;
        while (j < line.size() && !(line[j] == ' ' || line[j] == '\t' || line[j] == '\r' || line[j] == ',')) ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

inline std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

inline bool Number(const std::string& s, float lo, float hi, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v) || v < lo || v > hi) return false;
    *out = static_cast<float>(v);
    return true;
}

}  // namespace detail

// One setting: `w[0]` the word (without any prefix), the rest its values, into `s`. `prefix` goes in front
// of the word in the note and the error (the head file's "roomscale_"). `followSaid` carries between the
// lines of one text (an explicit `follow` wins over seated/standing, in either order). False: not a room
// scale word (nothing changed); true with `error` set: the word with bad values (the setting kept).
inline bool ParseWord(const std::vector<std::string>& w, std::string_view prefix, Settings& s, bool& followSaid,
                      std::string* note, std::string* error) {
    using namespace detail;
    if (w.empty()) return false;
    const std::string key = Lower(w[0]);
    const std::string name = std::string(prefix) + key;
    note->clear();
    error->clear();
    auto one = [&](float lo, float hi, float* out, const char* what) {
        float v = 0;
        if (w.size() == 2 && Number(w[1], lo, hi, &v)) {
            *out = v;
            *note = name + " " + w[1];
        } else {
            *error = name + " " + what;
        }
    };
    if (key == "scale") {
        float v = 0;
        if (w.size() == 2 && Lower(w[1]) == "auto") {
            s.scaleAuto = true;
            *note = name + " auto";
        } else if (w.size() == 2 && Number(w[1], 0.1f, 20.0f, &v)) {
            s.scale = v;
            s.scaleAuto = false;
            *note = name + " " + w[1];
        } else {
            *error = name + " needs auto or one number, 0.1..20";
        }
    } else if (key == "radius") {
        float v = 0;
        if (w.size() == 2 && Number(w[1], 0.05f, 5.0f, &v)) {
            SetRadius(s, v);
            *note = name + " " + w[1] + " m";
        } else {
            *error = name + " needs metres, 0.05..5";
        }
    } else if (key == "bubble") {
        one(0.05f, 2.0f, &s.bubble, "needs metres, 0.05..2");
    } else if (key == "hold") {
        one(0.0f, 2.0f, &s.hold, "needs seconds, 0..2");
    } else if (key == "stop") {
        one(0.01f, 0.5f, &s.stop, "needs metres, 0.01..0.5");
    } else if (key == "stick") {
        one(0.05f, 1.0f, &s.stick, "needs a push, 0.05..1");
    } else if (key == "brake") {
        one(0.0f, 2.0f, &s.brake, "needs seconds, 0..2");
    } else if (key == "height") {
        one(-2.0f, 2.0f, &s.height, "needs metres, -2..2");
    } else if (key == "follow") {
        const std::string v = w.size() == 2 ? Lower(w[1]) : "";
        if (v == "on" || v == "off") {
            s.follow = v == "on";
            followSaid = true;
            *note = name + " " + v;
        } else {
            *error = name + " takes on or off";
        }
    } else if (key == "seated" || key == "standing") {
        if (w.size() == 1) {
            s.seated = key == "seated";
            if (!followSaid) s.follow = !s.seated;
            *note = name;
        } else {
            *error = name + " takes no value";
        }
    } else if (key == "reach") {
        float v[5] = {};
        bool ok = w.size() == 2 || w.size() == 6;
        for (size_t i = 1; ok && i < w.size(); ++i) ok = Number(w[i], 0.05f, 5.0f, &v[i - 1]);
        if (ok) {
            for (int i = 0; i < 5; ++i) s.reach[i] = w.size() == 2 ? v[0] : v[i];
            *note = name + " set";
        } else {
            *error = name + " needs one or five numbers of metres (forward back side up down), 0.05..5";
        }
    } else {
        return false;
    }
    return true;
}

// A text of the bare words (the self-tests): on, with every word it gives.
inline ParseResult Parse(std::string_view text) {
    using namespace detail;
    ParseResult r;
    Settings& s = r.settings;
    s.on = true;
    bool followSaid = false;
    int lineNo = 0;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        const std::vector<std::string> w = Words(line);
        if (w.empty()) continue;
        std::string note, error;
        if (!ParseWord(w, "", s, followSaid, &note, &error)) error = "unknown setting '" + w[0] + "'";
        if (!error.empty()) {
            r.errors.push_back("line " + std::to_string(lineNo) + ": " + error);
        } else {
            r.notes.push_back(note);
        }
    }
    return r;
}

// The bubble the follow starts outside of, in room metres: never wider than 80 % of the reach's level
// half axes (taken back to room metres), or the reach would hold the view before the follow could start.
inline float EffectiveBubble(const Settings& s) {
    const float scale = s.scale > 0.0f ? s.scale : 1.0f;
    float level = s.reach[kForward];
    if (s.reach[kBack] < level) level = s.reach[kBack];
    if (s.reach[kSide] < level) level = s.reach[kSide];
    const float most = 0.8f * level / scale;
    return s.bubble < most ? s.bubble : most;
}

inline float EffectiveStop(const Settings& s) {
    const float half = 0.5f * EffectiveBubble(s);
    return s.stop < half ? s.stop : half;
}

// ---- Small math ----------------------------------------------------------------------------------

inline float Smoothstep(float e0, float e1, float x) {
    if (!(e1 > e0)) return x >= e1 ? 1.0f : 0.0f;
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

inline V3 Forward(float yaw) { return {std::sin(yaw), 0.0f, std::cos(yaw)}; }
inline V3 Right(float yaw) { return {std::cos(yaw), 0.0f, -std::sin(yaw)}; }

// The yaw of a forward direction (a camera's third row), NaN when it looks straight up or down.
inline float YawFromForward(float fx, float fz) {
    if (!std::isfinite(fx) || !std::isfinite(fz) || fx * fx + fz * fz < 1e-8f) return NAN;
    return std::atan2(fx, fz);
}

// A world vector into the frame (x right, y up, z forward), and back.
inline V3 ToFrame(V3 w, float yaw) {
    const V3 r = Right(yaw), f = Forward(yaw);
    return {w.x * r.x + w.z * r.z, w.y, w.x * f.x + w.z * f.z};
}
inline V3 FromFrame(V3 v, float yaw) { return Right(yaw) * v.x + V3{0, v.y, 0} + Forward(yaw) * v.z; }

// How far out `v` is on the reach's ellipsoid (1 on its surface): each half axis by v's side.
inline float ReachNorm(V3 v, const float reach[5]) {
    const float ax = v.z >= 0.0f ? reach[kForward] : reach[kBack];
    const float ay = v.y >= 0.0f ? reach[kUp] : reach[kDown];
    const float az = reach[kSide];
    const float x = v.z / ax, y = v.y / ay, z = v.x / az;
    return std::sqrt(x * x + y * y + z * z);
}

// The soft edge: unchanged inside (1 - cushion) of the reach, then an exponential approach that starts
// at the same speed (no step) and never reaches the edge.
inline V3 SoftReach(V3 v, const float reach[5], float cushion) {
    const float k = ReachNorm(v, reach);
    const float knee = 1.0f - cushion;
    if (!(k > knee) || !(cushion > 0.0f)) return v;
    const float soft = knee + cushion * (1.0f - std::exp(-(k - knee) / cushion));
    return v * (soft / k);
}

// ---- The room ------------------------------------------------------------------------------------

struct Input {
    bool headValid = false;
    V3 headPos;          // m, game handedness, CamWrite's reference yaw frame (HeadDelta.pos)
    stereo::Quat headQ;  // game handedness (HeadDelta.q)
    bool acValid = false;
    V3 acPos;            // the AC (or the game camera that follows it): world, game axes, metres
    float frameYaw = 0;  // the yaw the view offset is placed in (radians, see above)
    float stickYaw = NAN;  // the yaw the game's left stick moves along; NaN: frameYaw
    float followShare = 1; // how much of the follow reached the game (the player's stick wins: 0)
    float dt = 0;          // s since the last step
    bool recentre = false;
};

struct Output {
    bool valid = false;
    V3 view;              // AC metres in the frame: add at the AC's eyes (in place of head.pos * scale)
    bool following = false;
    bool blocked = false;
    float stick[2] = {0, 0};  // x right, y forward, in the stick's frame; length 0..stick
    V3 room;              // the neck from the origin, room metres in the frame (after the reach)
    float slid = 0;       // m the origin moved with the AC this step
    float dropped = 0;    // m dropped at the reach this step
    bool recentred = false;
};

class RoomScale {
public:
    void Recentre() { wantRecentre_ = true; }

    Output Step(const Input& in, const Settings& s) {
        Output o;
        float dt = std::isfinite(in.dt) && in.dt > 0.0f ? in.dt : 0.0f;
        const bool gap = dt > kGap;
        if (dt > kMostDt) dt = kMostDt;
        const float share = std::isfinite(in.followShare)
                                ? (in.followShare < 0.0f ? 0.0f : (in.followShare > 1.0f ? 1.0f : in.followShare))
                                : 0.0f;

        // The head. Without one: nothing to place, and no push.
        stereo::Quat q = in.headQ;
        const float qn = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        if (!in.headValid || !Finite(in.headPos) || !Finite(q) || !(qn > 0.5f) || !(qn < 2.0f)) {
            Release();
            haveNeck_ = false;
            return o;
        }
        q = {q.x / qn, q.y / qn, q.z / qn, q.w / qn};
        const stereo::Vec3 l = stereo::Rotate(q, {0.0f, kNeckUp, kNeckForward});
        const V3 lever{l.x, l.y, l.z};
        const V3 neck = in.headPos - lever;

        // The recentre: asked for, the first pose, or the neck jumping further than a head can move
        // (the runtime's recentre, or CamWrite taking a new reference).
        const float jumpAt = std::fmax(kJumpLeast, kJumpSpeed * std::fmax(dt, 0.011f));
        const bool jump = haveNeck_ && Len(neck - lastNeck_) > jumpAt;
        if (!haveOrigin_ || wantRecentre_ || in.recentre || jump) {
            origin_ = neck;
            lever0_ = lever;
            haveOrigin_ = true;
            wantRecentre_ = false;
            Release();
            blocked_ = false;
            originAtRecentre_ = origin_;
            ++recentres_;
            o.recentred = true;
        }
        lastNeck_ = neck;
        haveNeck_ = true;

        const float scale = std::isfinite(s.scale) && s.scale > 0.0f ? s.scale : 1.0f;

        // The AC's move since the last step, in the frame, room metres.
        V3 move;
        bool moved = false;
        const bool acOk = in.acValid && Finite(in.acPos) && std::isfinite(in.frameYaw);
        if (acOk) {
            if (haveAc_ && !gap) {
                const V3 d = in.acPos - lastAc_;
                if (Len(d) <= std::fmax(kTeleportLeast, kTeleportSpeed * dt)) {
                    move = ToFrame(d, in.frameYaw) * (1.0f / scale);
                    moved = true;
                }
            }
            lastAc_ = in.acPos;
            haveAc_ = true;
        } else {
            haveAc_ = false;
        }

        // The origin moves with the AC as it closes on you (only toward you, never past you, and only
        // what our push or its coast did: the player's own stick moves the view as usual).
        V3 r = neck - origin_;
        float d = Level(r);
        float along = 0.0f;
        if (moved && d > 1e-4f) along = (move.x * r.x + move.z * r.z) / d;
        if (moved && dt > 0.0f) {
            const float k = 1.0f - std::exp(-dt / kClosingTime);
            closing_ += (along / dt - closing_) * k;
        } else if (!acOk || gap) {
            closing_ = 0.0f;
        }
        const bool ours = following_ || push_ > 0.0f || coast_ < kCoast;
        if (ours && along > 0.0f && share > 0.0f && d > 1e-4f) {
            float slide = along * share;
            if (slide > d) slide = d;
            origin_.x += r.x / d * slide;
            origin_.z += r.z / d * slide;
            o.slid = slide;
            slid_ += slide;
            r = neck - origin_;
        }

        // The reach: what is past it is dropped from the room, so the view stops there and stepping
        // back moves it at once.
        const float k = ReachNorm(r * scale, s.reach);
        if (k > 1.0f && std::isfinite(k)) {
            const V3 cut = r * (1.0f - 1.0f / k);
            origin_ = origin_ + cut;
            o.dropped = Len(cut);
            dropped_ += o.dropped;
            r = neck - origin_;
        }
        d = Level(r);

        // The follow.
        const float bubble = EffectiveBubble(s);
        const float stop = EffectiveStop(s);
        const V3 dir = d > 1e-4f ? V3{r.x / d, 0.0f, r.z / d} : lastDir_;
        if (!(s.follow && acOk)) {
            following_ = false;
            outside_ = 0.0f;
            blocked_ = false;
        } else if (!following_) {
            if (blocked_) {
                blockTime_ += dt;
                const float same = dir.x * blockedDir_.x + dir.z * blockedDir_.z;
                if (same < kWallTurn || d < blockedD_ - kWallLetGo || blockTime_ >= kRetry) blocked_ = false;
            }
            if (!blocked_ && d > bubble) {
                outside_ += dt;
                if (outside_ >= s.hold) {
                    following_ = true;
                    ++starts_;
                    progressD_ = d;
                    progressTime_ = 0.0f;
                }
            } else {
                outside_ = 0.0f;
            }
        } else if (d < stop) {
            following_ = false;
            outside_ = 0.0f;
        } else {
            if (d < progressD_ - kStallProgress) {
                progressD_ = d;
                progressTime_ = 0.0f;
            } else if (push_ * share > 0.1f) {
                progressTime_ += dt;
            }
            if (progressTime_ > kStall) {
                following_ = false;
                blocked_ = true;
                blockedDir_ = dir;
                blockedD_ = d;
                blockTime_ = 0.0f;
                ++blocks_;
            }
        }

        // The push: from the distance, cut while the AC's own speed will close the gap (its coast),
        // ramped both ways.
        float target = 0.0f;
        if (following_) {
            target = s.stick * (kLeastPush + (1.0f - kLeastPush) * Smoothstep(stop, stop + kRamp, d));
            // The AC's coast once we let go: its own (`brake`), plus our push's fall and the speed's smoothing.
            const float coast = s.brake + push_ / kFall + kClosingTime;
            if (closing_ > 0.0f && closing_ * coast >= d - stop) target = 0.0f;
        }
        if (target > push_) {
            push_ = std::fmin(target, push_ + kRise * dt);
        } else {
            push_ = std::fmax(target, push_ - kFall * dt);
        }
        if (push_ > 0.0f) {
            coast_ = 0.0f;
        } else if (coast_ < kCoast) {
            coast_ += dt;
        }
        if (d > 1e-4f) lastDir_ = dir;
        if (push_ > 0.0f) {
            const float stickYaw = std::isfinite(in.stickYaw) ? in.stickYaw : in.frameYaw;
            const V3 w = FromFrame(lastDir_, in.frameYaw);
            const V3 st = ToFrame(w, stickYaw);
            o.stick[0] = st.x * push_;
            o.stick[1] = st.z * push_;
        }

        // The view: the neck inside the soft reach, the eye swung about it as the head turns (never
        // held: turning and nodding are not steps), back at the eyes at the recentre.
        o.view = SoftReach(r * scale, s.reach, kCushion) + (lever - lever0_) + V3{0.0f, s.height, 0.0f};
        o.room = r;
        o.following = following_;
        o.blocked = blocked_;
        o.valid = Finite(o.view);
        if (!o.valid) o.view = {};
        return o;
    }

    // For the log.
    int starts() const { return starts_; }
    int blocks() const { return blocks_; }
    int recentres() const { return recentres_; }
    float slidTotal() const { return slid_; }
    float droppedTotal() const { return dropped_; }
    float push() const { return push_; }
    // How far (level, room metres) the origin has moved since the recentre: the AC's follows and the
    // reach's drops. It should equal how far you walked, not grow while you stand.
    float OriginDrift() const { return haveOrigin_ ? Level(origin_ - originAtRecentre_) : 0.0f; }

private:
    // No push, no follow (a lost head or AC).
    void Release() {
        following_ = false;
        outside_ = 0.0f;
        push_ = 0.0f;
        coast_ = kCoast;
        closing_ = 0.0f;
        haveAc_ = false;
    }

    bool haveOrigin_ = false;
    bool wantRecentre_ = false;
    V3 origin_, originAtRecentre_, lever0_;
    bool haveNeck_ = false;
    V3 lastNeck_;
    bool haveAc_ = false;
    V3 lastAc_;
    float closing_ = 0.0f;
    bool following_ = false;
    float outside_ = 0.0f;
    float push_ = 0.0f;
    float coast_ = kCoast;
    V3 lastDir_{0.0f, 0.0f, 1.0f};
    float progressD_ = 0.0f, progressTime_ = 0.0f;
    bool blocked_ = false;
    V3 blockedDir_;
    float blockedD_ = 0.0f, blockTime_ = 0.0f;
    int starts_ = 0, blocks_ = 0, recentres_ = 0;
    float slid_ = 0.0f, dropped_ = 0.0f;
};

}  // namespace rv::roomscale
