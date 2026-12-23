#pragma once

// Room scale for the head camera (docs/DESIGN.md 2 and M3, docs/ROOM-SCALE.md): you sit or stand in
// your room, your head moves the view inside the AC's head (lean, crouch, look around), and when you take
// a real step the AC takes one of its own (a left-stick push): as far for its size as yours was for you
// (`step`), and the view is back at its eyes when it arrives. A recentre puts you back there at once. Which
// movement is a step: StepWatch.h. Pure (no Windows or game code): tests/room_scale_selftest.cpp.
//
// Carried over from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), branch test/beta at
// commit 088f0ed6b (rewritten for an AC, not copied): the neck model and "the bubble holds the neck, not
// the eye" (docs/CAMERA-ANCHOR.md 5, src/game/AnchorBubble.h), the soft edge (the same 3-cm-style
// cushion, an exponential approach with no step in speed), what walks past the edge is dropped from the
// room so stepping back moves the view at once (CAMERA-ANCHOR.md 8.1, RoomFollow.h LeadExcess), and the
// room's origin moving with the body (CAMERA-ANCHOR.md 8.1).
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

#include "roomscale/StepWatch.h"
#include "xr/StereoMath.h"

namespace rv::roomscale {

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

// The AC on the ground (docs/ROOM-SCALE.md 2, measured in runs 63 to 79): any stick we saw makes it walk at one speed, 28.7 m/s,
// 17.6 while it fires and 14 with both arms at it; 91 with the boost on. From standing it takes 0.2 to 0.5 s to get there (its
// first stride at 4 to 8 m/s); let go, it stands within 0.1 s, now and then with a last stride of 1 to 2 m. Whether a stick
// pushed halfway walks slower is not known: the push asks for the speed wanted, and more when too little comes.
inline constexpr float kWalkFull = 28.7f;     // m/s at a full stick
inline constexpr float kLeastPush = 0.35f;    // of the stick, while it pushes: past the game's own dead zone
inline constexpr float kPull = 2.5f;          // 1/s: of the way still to walk, on top of your own speed
inline constexpr float kRise = 12.0f;         // the push rises at most this much a second
inline constexpr float kFall = 25.0f;         // and falls at most this much
inline constexpr float kLazyAfter = 0.15f;    // s of less than kLazyShare of the speed wanted: push harder...
inline constexpr float kLazyShare = 0.3f;
inline constexpr float kHarder = 2.0f;        // ...by this much a second
inline constexpr float kClosingTime = 0.03f;  // s: the AC's speed, smoothed
inline constexpr float kAgain = 0.12f;        // m (room) short of you, after the brake: pushed again only for more than this
inline constexpr float kCloseEnough = 0.15f;  // m (room): with you and the AC standing, that near is there
inline constexpr float kStandingAc = 1.5f;    // m/s: the AC stands
inline constexpr float kBusyAc = 12.0f;       // m/s: it moves by itself (its own coast): no step is begun
inline constexpr float kStall = 0.7f;         // s of pushing without kStallProgress: a wall
inline constexpr float kStallProgress = 0.25f;  // m, the AC's
inline constexpr float kAstrayPath = 3.0f;    // m the AC went, of which less than...
inline constexpr float kAstrayShare = 0.3f;   // ...this much toward you: along a wall, or not where we push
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
//   step 8.19          AC metres the AC walks for each metre you do: its size over yours, the arms' own
//                      scale (docs/VRIK-V1-BUILD.md). 1: only as far as you went
//   bubble 0.30        m: from where you last stood, level: a movement this long may be a step (StepWatch.h)
//   hold 0.05          s it has to last out there
//   stop 0.06          m: the AC has arrived this near
//   follow on|off      whether the AC walks after you (default on standing, off seated)
//   seated / standing  seated: no follow unless "follow on" is said too
//   stick 1            the most the follow pushes the left stick (0.35..1)
//   brake 0.1          s: the push stops when the AC would be there within this long (its coast)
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
    float step = 8.19f;
    float bubble = 0.30f;
    float hold = 0.05f;
    float stop = 0.06f;
    bool follow = true;
    bool ground = true;  // walk only on the ground, in no animation (WalkGate.h); off: not asked, for trying
    bool seated = false;
    float stick = 1.0f;
    float brake = 0.1f;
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

// AC metres to walk for each metre of yours: `step`, and never less than the view's own scale.
inline float StepRatio(const Settings& s) {
    const float scale = std::isfinite(s.scale) && s.scale > 0.0f ? s.scale : 1.0f;
    return std::isfinite(s.step) && s.step > scale ? s.step : scale;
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
    } else if (key == "step") {
        one(1.0f, 20.0f, &s.step, "needs AC metres for each of yours, 1..20");
    } else if (key == "stick") {
        one(kLeastPush, 1.0f, &s.stick, "needs a push, 0.35..1");
    } else if (key == "brake") {
        one(0.0f, 2.0f, &s.brake, "needs seconds, 0..2");
    } else if (key == "height") {
        one(-2.0f, 2.0f, &s.height, "needs metres, -2..2");
    } else if (key == "follow" || key == "ground") {
        const std::string v = w.size() == 2 ? Lower(w[1]) : "";
        if (v == "on" || v == "off") {
            (key == "follow" ? s.follow : s.ground) = v == "on";
            if (key == "follow") followSaid = true;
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

inline float EffectiveStop(const Settings& s) {
    const float half = 0.5f * s.bubble;
    return s.stop < half ? s.stop : half;
}

// ---- Small math ----------------------------------------------------------------------------------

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
    bool mayWalk = true;   // the AC is in play, on the ground, in no animation: a step may move it
    float dt = 0;          // s since the last step
    bool recentre = false;
};

// Why the AC stopped walking after you.
enum class End : unsigned char { Arrived, Near, Back, Wall, Astray, Stick, NotNow, Lost, Recentred };
inline const char* EndText(End e) {
    switch (e) {
        case End::Arrived: return "it is with you";
        case End::Near: return "near enough, you both stand";
        case End::Back: return "you came back to it";
        case End::Wall: return "it came no further: a wall";
        case End::Astray: return "it went another way: along a wall";
        case End::Stick: return "your own stick";
        case End::NotNow: return "it may not walk now";
        case End::Lost: return "no head or no AC";
        case End::Recentred: return "recentred";
    }
    return "?";
}

// One walk after a step, for the log.
struct Walk {
    float wayDeg = 0;       // the step in the frame: 0 ahead, + right
    float level = 0, rose = 0, peak = 0;  // the step as it was seen: m, m up, m/s
    float viewOut = 0;      // m the view was off the AC's eyes then
    // At the end:
    End end = End::Arrived;
    float seconds = 0;
    float walked = 0;       // m you went, from where you stood
    float ac = 0;           // m the AC came your way
    float path = 0;         // m it went in all
    float left = 0;         // m (yours) it stayed short of you
    float moveAfter = -1;   // s until it moved (1 m/s); -1: never
    float fastest = 0;      // m/s, the AC
    float stick = 0;        // the most pushed
};

struct Output {
    bool valid = false;
    V3 view;              // AC metres in the frame: add at the AC's eyes (in place of head.pos * scale)
    bool following = false;
    float stick[2] = {0, 0};  // x right, y forward, in the stick's frame; length 0..stick
    V3 room;              // the neck from the origin, room metres in the frame (after the reach)
    float slid = 0;       // m the origin moved with the AC this step
    float dropped = 0;    // m dropped at the reach this step
    bool recentred = false;
    bool started = false, ended = false;  // a walk, this step: RoomScale::walk()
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
            Finish(End::Lost, o);
            Release();
            haveNeck_ = false;
            watch_.Forget();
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
            Finish(End::Recentred, o);
            Release();
            origin_ = neck;
            lever0_ = lever;
            haveOrigin_ = true;
            wantRecentre_ = false;
            watch_.Stand(neck);
            ++recentres_;
            o.recentred = true;
        } else if (gap) {
            watch_.Stand(neck);  // you may have gone anywhere meanwhile
        }
        lastNeck_ = neck;
        haveNeck_ = true;

        const float scale = std::isfinite(s.scale) && s.scale > 0.0f ? s.scale : 1.0f;
        const float ratio = StepRatio(s);

        // The AC's move since the last step, in the frame, its own metres.
        V3 move;
        bool moved = false;
        const bool acOk = in.acValid && Finite(in.acPos) && std::isfinite(in.frameYaw);
        if (acOk) {
            if (haveAc_ && !gap) {
                const V3 d = in.acPos - lastAc_;
                if (Len(d) <= std::fmax(kTeleportLeast, kTeleportSpeed * dt)) {
                    move = ToFrame(d, in.frameYaw);
                    moved = true;
                }
            }
            lastAc_ = in.acPos;
            haveAc_ = true;
        } else {
            haveAc_ = false;
        }
        move.y = 0;
        if (moved && dt > 0.0f) {
            acSpeed_ = acSpeed_ + (move * (1.0f / dt) - acSpeed_) * (1.0f - std::exp(-dt / kClosingTime));
        } else if (!acOk || gap) {
            acSpeed_ = {};
        }

        // The AC walks after you: `walked_` is where in your room it has come to, and goes with it, `ratio` of its metres
        // for one of yours. The view's origin goes along by the same share of its own way, so the view is back at the AC's
        // eyes when the AC is there. Your own stick moves neither: the view rides along as always.
        const bool may = s.follow && acOk && in.mayWalk;
        if (following_) {
            now_.seconds += dt;
            V3 left = neck - walked_;
            left.y = 0;
            float d = Level(left);
            const float along = d > 1e-4f ? (move.x * left.x + move.z * left.z) / d : 0.0f;
            now_.path += Level(move);
            now_.ac += along;
            if (along > 0.0f && d > 1e-4f) {
                const float f = std::fmin(1.0f, along / (ratio * d));
                const V3 r = neck - origin_;
                walked_ = walked_ + left * f;
                const V3 slide{r.x * f, 0, r.z * f};
                origin_ = origin_ + slide;
                o.slid = Level(slide);
                slid_ += o.slid;
                left = left * (1.0f - f);
                d *= 1.0f - f;
            }
            const float speed = Level(acSpeed_);
            if (speed > now_.fastest) now_.fastest = speed;
            if (now_.moveAfter < 0 && speed > 1.0f) now_.moveAfter = now_.seconds;
            progress_ += along;
            stall_ = braking_ || push_ < 0.5f * kLeastPush ? 0.0f : stall_ + dt;
            if (progress_ > kStallProgress) progress_ = stall_ = 0.0f;
            const bool flipped = d > 1e-4f && (left.x * dir_.x + left.z * dir_.z) / d < 0.0f;

            if (!may) Finish(End::NotNow, o, neck);
            else if (share < 0.5f) Finish(End::Stick, o, neck);
            else if (d <= EffectiveStop(s)) Finish(End::Arrived, o, neck);
            else if (flipped) Finish(End::Back, o, neck);
            else if (d < kCloseEnough && watch_.speed() < 0.2f && speed < kStandingAc && now_.moveAfter >= 0) Finish(End::Near, o, neck);
            else if (stall_ > kStall) Finish(End::Wall, o, neck);
            else if (now_.path > kAstrayPath && now_.ac < kAstrayShare * now_.path) Finish(End::Astray, o, neck);
            else Drive(s, left, d, ratio, dt);
        }

        // The reach: what is past it is dropped from the room, so the view stops there and stepping
        // back moves it at once.
        V3 r = neck - origin_;
        const float k = ReachNorm(r * scale, s.reach);
        if (k > 1.0f && std::isfinite(k)) {
            const V3 cut = r * (1.0f - 1.0f / k);
            origin_ = origin_ + cut;
            o.dropped = Len(cut);
            dropped_ += o.dropped;
            r = neck - origin_;
        }

        // A real step? Not while your stick has the AC, or it may not walk: what you do then is not walked later.
        if (!following_ && (!may || share < 0.9f)) watch_.Stand(neck);
        const bool step = watch_.Look(neck, dt, s.bubble, s.hold, !following_ && Level(acSpeed_) < kBusyAc);
        if (step && !following_ && may) {
            following_ = true;
            walked_ = watch_.from();
            walked_.y = 0;
            V3 left = neck - watch_.from();
            left.y = 0;
            const float d = Level(left);
            dir_ = left * (1.0f / std::fmax(d, 1e-4f));
            now_ = Walk{};
            now_.wayDeg = std::atan2(dir_.x, dir_.z) * 57.29578f;
            now_.level = d;
            now_.rose = watch_.rose();
            now_.peak = watch_.peak();
            now_.viewOut = Level(r) * scale;
            startNeck_ = watch_.from();
            progress_ = stall_ = lazy_ = harder_ = 0.0f;
            braking_ = false;
            ++starts_;
            o.started = true;
            Drive(s, left, d, ratio, dt);
        }
        if (!following_) push_ = 0.0f;  // let go at once, as a thumb does

        if (push_ > 0.0f) {
            if (push_ > now_.stick) now_.stick = push_;
            const float stickYaw = std::isfinite(in.stickYaw) ? in.stickYaw : in.frameYaw;
            const V3 st = ToFrame(FromFrame(dir_, in.frameYaw), stickYaw);
            o.stick[0] = st.x * push_;
            o.stick[1] = st.z * push_;
        }

        // The view: the neck inside the soft reach, the eye swung about it as the head turns (never
        // held: turning and nodding are not steps), back at the eyes at the recentre.
        o.view = SoftReach(r * scale, s.reach, kCushion) + (lever - lever0_) + V3{0.0f, s.height, 0.0f};
        o.room = r;
        o.following = following_;
        o.valid = Finite(o.view);
        if (!o.valid) o.view = {};
        return o;
    }

    // For the log.
    int starts() const { return starts_; }
    int walls() const { return walls_; }
    int recentres() const { return recentres_; }
    float slidTotal() const { return slid_; }
    float droppedTotal() const { return dropped_; }
    float push() const { return push_; }
    const Walk& walk() const { return now_; }  // the one under way, or the last
    StepWatch& watch() { return watch_; }
    // How far (level, room metres) the view is off the AC's eyes by where you stand.
    float Off() const { return haveOrigin_ && haveNeck_ ? Level(lastNeck_ - origin_) : 0.0f; }

private:
    // The push for `d` metres (yours) still to walk along `left`.
    void Drive(const Settings& s, V3 left, float d, float ratio, float dt) {
        if (d > 0.05f) dir_ = left * (1.0f / d);
        const float closing = acSpeed_.x * dir_.x + acSpeed_.z * dir_.z;
        const V3 v = watch_.velocity();
        const float yours = std::fmax(0.0f, v.x * dir_.x + v.z * dir_.z);
        const float want = ratio * (yours + kPull * d);  // m/s, the AC's
        // The brake: it would be with you by its coast alone. Held until it is slow, or you have gone on.
        const float coast = std::fmax(0.0f, closing) * s.brake;
        const float togo = ratio * std::fmax(0.0f, d - EffectiveStop(s));
        if (!braking_ && coast >= togo) braking_ = true;
        else if (braking_ && ((closing < 0.15f * kWalkFull && d > kAgain) || coast < 0.4f * togo)) braking_ = false;
        float target = 0.0f;
        if (!braking_) {
            lazy_ = closing < kLazyShare * want ? lazy_ + dt : 0.0f;
            harder_ = lazy_ > kLazyAfter ? harder_ + kHarder * dt : std::fmax(0.0f, harder_ - kHarder * dt);
            if (harder_ > 1.0f) harder_ = 1.0f;
            target = kLeastPush + (1.0f - kLeastPush) * std::fmin(1.0f, want / kWalkFull) + harder_;
            if (target > s.stick) target = s.stick;
        }
        push_ = target > push_ ? std::fmin(target, push_ + kRise * dt) : std::fmax(target, push_ - kFall * dt);
    }

    // The walk is over (nothing when there is none).
    void Finish(End why, Output& o, V3 neck = {}) {
        if (!following_) return;
        following_ = false;
        now_.end = why;
        if (why == End::Wall) ++walls_;
        if (why != End::Lost && why != End::Recentred) {
            now_.walked = Level(neck - startNeck_);
            now_.left = Level(neck - walked_);
            if (why == End::Arrived || why == End::Near) watch_.After(neck, dir_);
            else watch_.Stand(neck);
        }
        o.ended = true;
    }

    // No push, no follow (a lost head or AC).
    void Release() {
        following_ = false;
        push_ = 0.0f;
        acSpeed_ = {};
        haveAc_ = false;
    }

    bool haveOrigin_ = false;
    bool wantRecentre_ = false;
    V3 origin_, lever0_;
    bool haveNeck_ = false;
    V3 lastNeck_;
    bool haveAc_ = false;
    V3 lastAc_, acSpeed_;
    StepWatch watch_;
    // The walk.
    bool following_ = false, braking_ = false;
    V3 walked_, startNeck_, dir_{0.0f, 0.0f, 1.0f};
    float push_ = 0.0f, harder_ = 0.0f, lazy_ = 0.0f, progress_ = 0.0f, stall_ = 0.0f;
    Walk now_;
    int starts_ = 0, walls_ = 0, recentres_ = 0;
    float slid_ = 0.0f, dropped_ = 0.0f;
};

}  // namespace rv::roomscale
