#pragma once

// Body lock and auto-rotate (docs/BODY-LOCK.md; the owner, 2026-12-22, in the headset: "let's make it lock
// to body so our controllers control where the front of the mech is and we can start auto rotating at 15deg
// like we did in genko").
//
// - The mech's front M is the game's own heading (the follow camera's m_camRot.y, flipped: the verified
//   live facing). The right stick turns it, as before.
// - The view keeps its own yaw base B (face-look's design, camwrite/FaceLook.h): the view = B + the head's
//   yaw. B follows the game's turns (the stick, lock-on) but NOT the turns the auto-turn causes, so the
//   head's direction in the world stays what the head physically does.
// - When the head is more than `threshold` degrees off the mech's front, the mech turns toward the head
//   until it is within `release` degrees (hysteresis). The turn is a right-stick X value handed to the
//   input hooks (input/TurnInject.h): the game turns the AC itself, nothing is written into its memory
//   (face-look's writes to m_camRot were put back by the game whenever the AC moved, 2026-12-22).
// - While the player's own stick is off centre the player wins: nothing is injected, B follows the turn.
//
// The shape is carried over from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/game/NativeTurn.h BodyHeading at commit 6608e3f73: a start angle and a smaller done angle (kStart
// 50 deg after kWait 0.5 s, kDone 3 deg), an eased approach (time constant 0.25 s, i.e. a gain of 4 per
// second) under a speed cap (kFastest 720 deg/s). Here: start 15 deg (the owner's number), no wait, done
// 3 deg, gain 4 per second, cap 180 deg/s (a stick turns the AC, not a drawn pose: the game's own turn rate
// is the real limit).
//
// Degrees throughout; the game's yaw convention (0 = +Z, positive toward +X). Pure (no Windows or game
// code): body_lock_selftest. The thread, the reads and the log are in body/AcEyes.cpp.
//
// rubiconvr_body_lock.txt next to the game's exe, one setting per line, '#' starts a comment, re-read live:
//   on | off              (default off; no file: off)
//   threshold 15          degrees the head may leave the mech's front before the mech turns (1..90)
//   release 3             the turn stops within this many degrees (0..threshold)
//   speed 180             the fastest turn asked for, degrees per second (5..720)
//   gain 4                degrees per second asked per degree off (0.1..50)
//   maxstick 1            the most stick injected (0.05..1)
//   minstick 0.25         the least stick injected while turning (the game's own dead zone; 0..maxstick)
//   rate auto|<deg/s>     what a full stick turns: measured live (auto, 120 until known) or given (10..1000)
//   sign auto|1|-1        the stick's direction against the yaw: measured live (auto, +1 until known)
//   follow all|stick      the view's base follows every game turn outside an auto-turn (all, the default:
//                         lock-on turns the view as before) or only the player's stick (stick)

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::bodylock {

inline constexpr const wchar_t* kFile = L"rubiconvr_body_lock.txt";

inline constexpr float kPlayerStick = 0.1f;    // the player's stick past this: the player's turn
inline constexpr float kPlayerTail = 0.2f;     // seconds after the stick is let go that still count as theirs
inline constexpr float kCoast = 0.25f;         // seconds after an auto-turn whose turning is still ours
inline constexpr float kJump = 45.0f;          // degrees in one tick: a reset or a teleport, the view goes along
inline constexpr float kMeasureStick = 0.2f;   // sticks past this are measured against the turn rate
inline constexpr float kMeasureKnown = 0.03f;  // stick^2 x seconds before the measurement counts
inline constexpr float kMeasureMemory = 3.0f;  // seconds the measurement remembers
inline constexpr float kMinSlope = 10.0f;      // deg/s per full stick below which the stick is not turning it
inline constexpr float kAssumedRate = 120.0f;  // deg/s per full stick until measured
inline constexpr float kMaxDt = 0.25f;         // a longer gap is not a step

// To (-180, 180]. Not finite: 0.
inline float Wrap(float deg) {
    if (!std::isfinite(deg)) return 0;
    deg = std::fmod(deg, 360.0f);
    if (deg > 180.0f) deg -= 360.0f;
    else if (deg <= -180.0f) deg += 360.0f;
    return deg;
}

inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---- The switch file -------------------------------------------------------------------------------------

struct Config {
    bool on = false;
    float threshold = 15.0f;
    float release = 3.0f;
    float speed = 180.0f;
    float gain = 4.0f;
    float maxStick = 1.0f;
    float minStick = 0.25f;
    float rate = 0;         // 0: auto
    int sign = 0;           // 0: auto
    bool followAll = true;
};

struct ConfigParse {
    Config config;
    std::string notes;   // what was understood, for the log
    std::string errors;  // "line 3: ..."
};

namespace detail {
inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    std::string w;
    for (char c : line) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!w.empty()) out.push_back(w);
            w.clear();
        } else {
            w += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    if (!w.empty()) out.push_back(w);
    return out;
}
inline bool Number(const std::string& s, float* out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (!end || *end || !std::isfinite(v)) return false;
    *out = v;
    return true;
}
inline std::string Short(float v) {
    char s[32];
    std::snprintf(s, sizeof(s), "%g", v);
    return s;
}
}  // namespace detail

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
        float v = 0;
        const bool num = w.size() == 2 && detail::Number(w[1], &v);
        auto ranged = [&](float* out, float lo, float hi) {
            if (!num || v < lo || v > hi) {
                error(key + " takes a number from " + detail::Short(lo) + " to " + detail::Short(hi));
                return;
            }
            *out = v;
        };
        if (key == "on" && w.size() == 1) c.on = true;
        else if (key == "off" && w.size() == 1) c.on = false;
        else if (key == "threshold") ranged(&c.threshold, 1.0f, 90.0f);
        else if (key == "release") ranged(&c.release, 0.0f, 90.0f);
        else if (key == "speed") ranged(&c.speed, 5.0f, 720.0f);
        else if (key == "gain") ranged(&c.gain, 0.1f, 50.0f);
        else if (key == "maxstick") ranged(&c.maxStick, 0.05f, 1.0f);
        else if (key == "minstick") ranged(&c.minStick, 0.0f, 1.0f);
        else if (key == "rate" && w.size() == 2 && w[1] == "auto") c.rate = 0;
        else if (key == "rate") ranged(&c.rate, 10.0f, 1000.0f);
        else if (key == "sign" && w.size() == 2 && (w[1] == "auto" || w[1] == "1" || w[1] == "+1" || w[1] == "-1"))
            c.sign = w[1] == "auto" ? 0 : (w[1] == "-1" ? -1 : 1);
        else if (key == "sign") error("sign takes auto, 1 or -1");
        else if (key == "follow" && w.size() == 2 && (w[1] == "all" || w[1] == "stick")) c.followAll = w[1] == "all";
        else if (key == "follow") error("follow takes all or stick");
        else error("'" + key + "' is not a setting");
    }
    if (c.release >= c.threshold) {
        c.release = c.threshold * 0.5f;
        r.errors += (r.errors.empty() ? "" : "; ") + std::string("release must be under threshold: half of it is used");
    }
    if (c.minStick > c.maxStick) c.minStick = c.maxStick;
    char s[256];
    std::snprintf(s, sizeof(s),
                  "%s, threshold %g, release %g deg, speed %g deg/s, gain %g, maxstick %g, minstick %g, rate %s, sign %s, "
                  "follow %s",
                  c.on ? "on" : "off", c.threshold, c.release, c.speed, c.gain, c.maxStick, c.minStick,
                  c.rate > 0 ? detail::Short(c.rate).c_str() : "auto", c.sign == 0 ? "auto" : (c.sign > 0 ? "+1" : "-1"),
                  c.followAll ? "all" : "stick");
    r.notes = s;
    return r;
}

// ---- The controller ----------------------------------------------------------------------------------------

enum class State : uint8_t { Waiting, Idle, Turning };
inline const char* StateText(State s) {
    switch (s) {
        case State::Idle: return "idle";
        case State::Turning: return "turning";
        default: return "waiting";
    }
}

struct Inputs {
    bool active = false;    // the gate: the head camera at the AC's eyes in play, the rig in Follow, the yaw read
    float mech = 0;         // M: the mech's front, the game's heading
    bool haveHead = false;
    float head = 0;         // the head's yaw from the reference (the room's forward)
    float stick = 0;        // the player's own right stick X, -1..1
    float dt = 0;           // seconds since the last tick
};

struct Outputs {
    bool view = false;  // the view turns from viewYaw (else from the mech's front, as without the lock)
    float viewYaw = 0;  // B
    float inject = 0;   // the right stick X to add, -1..1
};

// A second's numbers, for the log.
struct Second {
    float turned = 0;  // degrees M turned
    float time = 0;    // seconds measured
    float Rate() const { return time > 0 ? turned / time : 0; }
};

class Controller {
public:
    void Reset() { *this = Controller{}; }

    Outputs Tick(const Config& c, const Inputs& in) {
        if (!c.on || !in.active || !std::isfinite(in.mech)) {
            // The measurement is the game's, not the gate's: kept across a menu.
            const bool known = known_;
            const float slope = slope_, sxr = sxr_, sxx = sxx_;
            Reset();
            known_ = known;
            slope_ = slope;
            sxr_ = sxr;
            sxx_ = sxx;
            return {};
        }
        const float mech = Wrap(in.mech);
        if (state_ == State::Waiting) {
            // Engage without a jump: the view was turning from the mech's front.
            base_ = mech;
            lastMech_ = mech;
            state_ = State::Idle;
        }
        const float dt = in.dt > 0 && in.dt <= kMaxDt ? in.dt : 0;
        const float turned = Wrap(mech - lastMech_);
        lastMech_ = mech;
        const float stick = std::isfinite(in.stick) ? Clamp(in.stick, -1.0f, 1.0f) : 0;
        const bool player = std::fabs(stick) > kPlayerStick;
        const bool jump = std::fabs(turned) > kJump;

        // What a stick turns, measured: the stick in effect since the last tick against M's rate.
        if (dt > 0 && !jump) {
            second_.turned += turned;
            second_.time += dt;
            const float eff = player ? stick : inject_;
            if (std::fabs(eff) >= kMeasureStick) {
                const float keep = std::exp(-dt / kMeasureMemory);
                sxr_ = sxr_ * keep + eff * (turned / dt) * dt;
                sxx_ = sxx_ * keep + eff * eff * dt;
                if (sxx_ >= kMeasureKnown) {
                    slope_ = sxr_ / sxx_;
                    known_ = true;
                }
            }
        }

        // The view's base: with the game's turns, never with ours.
        if (tail_ > 0) tail_ -= dt;
        if (coast_ > 0) coast_ -= dt;
        if (player) tail_ = kPlayerTail;
        const bool theirs = player || tail_ > 0;
        if (jump || theirs || (c.followAll && state_ == State::Idle && coast_ <= 0)) base_ = Wrap(base_ + turned);

        haveHead_ = in.haveHead && std::isfinite(in.head);
        if (haveHead_) head_ = Wrap(in.head);
        off_ = Wrap(base_ + head_ - mech);

        if (!haveHead_ || player) {
            if (state_ == State::Turning) {
                state_ = State::Idle;
                coast_ = player ? 0 : kCoast;
            }
        } else if (state_ == State::Idle) {
            if (std::fabs(off_) > c.threshold && tail_ <= 0) state_ = State::Turning;
        } else if (std::fabs(off_) < c.release) {
            state_ = State::Idle;
            coast_ = kCoast;
        }

        inject_ = 0;
        if (state_ == State::Turning) {
            const float want = Clamp(c.gain * std::fabs(off_), 0.0f, c.speed);  // deg/s
            const float mag = Clamp(want / FullRate(c), c.minStick, c.maxStick);
            inject_ = (off_ > 0 ? 1.0f : -1.0f) * static_cast<float>(Sign(c)) * mag;
        }
        Outputs o;
        o.view = true;
        o.viewYaw = base_;
        o.inject = inject_;
        return o;
    }

    State state() const { return state_; }
    float base() const { return base_; }
    float off() const { return off_; }      // the head against the mech's front (+: toward a larger yaw)
    float head() const { return head_; }
    float inject() const { return inject_; }
    bool haveHead() const { return haveHead_; }
    bool measured() const { return known_ && std::fabs(slope_) >= kMinSlope; }
    float slope() const { return slope_; }  // deg/s per full stick, signed (0 until known)
    // What a full stick turns, deg/s: given, measured, or assumed.
    float FullRate(const Config& c) const {
        if (c.rate > 0) return c.rate;
        return measured() ? Clamp(std::fabs(slope_), 30.0f, 720.0f) : kAssumedRate;
    }
    int Sign(const Config& c) const {
        if (c.sign) return c.sign;
        return measured() && slope_ < 0 ? -1 : 1;
    }
    Second EndSecond() {
        const Second s = second_;
        second_ = Second{};
        return s;
    }

private:
    State state_ = State::Waiting;
    float base_ = 0, lastMech_ = 0, head_ = 0, off_ = 0, inject_ = 0;
    bool haveHead_ = false;
    float tail_ = 0, coast_ = 0;
    bool known_ = false;
    float slope_ = 0, sxr_ = 0, sxx_ = 0;
    Second second_;
};

}  // namespace rv::bodylock
