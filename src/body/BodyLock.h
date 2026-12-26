#pragma once

// Body lock and auto-rotate (docs/BODY-LOCK.md; the owner, 2026-12-22, in the headset: "let's make it lock
// to body so our controllers control where the front of the mech is and we can start auto rotating at 15deg
// like we did in genko").
//
// - The mech's front M is the game's own heading (the follow camera's m_camRot.y, flipped: the verified
//   live facing). The right stick turns it, as before.
// - The view keeps its own yaw base B (face-look's design, camwrite/FaceLook.h): the view = B + the head's
//   yaw. B follows the turns the player's stick makes, NOT the auto-turn's and not the game's own (lock-on,
//   docs/LOCK-ON.md), so the head's direction in the world stays what the head physically does.
// - When the head is more than `threshold` degrees off the mech's front, the mech turns toward the head
//   until it is within `release` degrees (hysteresis). The turn is a right-stick X value handed to the
//   input hooks (input/TurnInject.h): the game turns the AC itself, nothing is written into its memory
//   (face-look's writes to m_camRot were put back by the game whenever the AC moved, 2026-12-22).
// - While the player's own stick is off centre the player wins: nothing is injected, B follows the turn.
// - Under the game's lock-on (Target Assist) M is the game's: nothing is injected, the player's stick turns B
//   itself and is withheld from the game but for a flick (docs/LOCK-ON.md 3.3).
// - The left stick is turned by (view yaw - M), so walking goes where the player looks (LOCK-ON.md 3.4).
// - While the game stands still (its pause menu) nothing is injected or measured and B stays; after that and
//   after a lock the auto-turn starts gently (LOCK-ON.md 3.5).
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
//   wait 0                seconds the head has to stay past the threshold before the mech turns (0..2): a glance turns nothing
//   speed 180             the fastest turn asked for, degrees per second (5..720)
//   gain 4                degrees per second asked per degree off (0.1..50)
//   maxstick 1            the most stick injected (0.05..1)
//   minstick 0.25         the least stick injected while turning (the game's own dead zone; 0..maxstick)
//   rate auto|<deg/s>     what a full stick turns: measured live (auto, 120 until known) or given (10..1000)
//   sign auto|1|-1        the stick's direction against the yaw: measured live (auto, +1 until known)
//   follow stick|all      the view's base follows only the player's stick (stick, the default) or every game turn
//                         outside an auto-turn and a lock (all)
//   lock on|off           the lock state under Target Assist (default on)
//   turnrate 120          under lock: what the player's full stick turns the view, degrees per second (5..360)
//   flick on|off          under lock: a flick of the right stick is passed on to the game (default on)
//   gentle 1              seconds the auto-turn takes to its full stick after a lock or a pause (0..5)
//   move head|body        the left stick walks along the view (default) or along the mech's front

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
inline constexpr float kTurnRamp = 0.2f;       // seconds the view takes to its full turn under lock
inline constexpr float kMoveFade = 0.15f;      // seconds the left stick's turning fades in over
inline constexpr float kSettle = 0.25f;        // seconds after a lock or a pause before the auto-turn starts
inline constexpr float kStallTime = 0.6f;      // seconds of injected stick ...
inline constexpr float kStallTurn = 1.0f;      // ... that turned M less than this: it is not turning it (a menu)
inline constexpr float kStallWait = 4.0f;      // seconds until it is tried again (or something moves)
// The game's own camera (run53's trace picture by picture, the logs of runs 63 to 96; one pilot's settings): a stick up to kGameDead turns nothing, from
// there on it is in proportion, 4 deg/s at 0.51, 17 at 0.57, 42 at 0.66, and about kGameFull at 1.
inline constexpr float kGameDead = 0.49f, kGameFull = 117.0f;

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
    float wait = 0;         // 0: at once
    float speed = 180.0f;
    float gain = 4.0f;
    float maxStick = 1.0f;
    float minStick = 0.25f;
    float rate = 0;         // 0: auto
    int sign = 0;           // 0: auto
    bool followAll = false;
    bool lock = true;
    float turnRate = 120.0f;
    bool flick = true;
    float gentle = 1.0f;
    bool moveHead = true;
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
        else if (key == "wait") ranged(&c.wait, 0.0f, 2.0f);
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
        else if (key == "lock" && w.size() == 2 && (w[1] == "on" || w[1] == "off")) c.lock = w[1] == "on";
        else if (key == "lock") error("lock takes on or off");
        else if (key == "turnrate") ranged(&c.turnRate, 5.0f, 360.0f);
        else if (key == "flick" && w.size() == 2 && (w[1] == "on" || w[1] == "off")) c.flick = w[1] == "on";
        else if (key == "flick") error("flick takes on or off");
        else if (key == "gentle") ranged(&c.gentle, 0.0f, 5.0f);
        else if (key == "move" && w.size() == 2 && (w[1] == "head" || w[1] == "body")) c.moveHead = w[1] == "head";
        else if (key == "move") error("move takes head or body");
        else error("'" + key + "' is not a setting");
    }
    if (c.release >= c.threshold) {
        c.release = c.threshold * 0.5f;
        r.errors += (r.errors.empty() ? "" : "; ") + std::string("release must be under threshold: half of it is used");
    }
    if (c.minStick > c.maxStick) c.minStick = c.maxStick;
    char s[384];
    std::snprintf(s, sizeof(s),
                  "%s, threshold %g, release %g deg, wait %g s, speed %g deg/s, gain %g, maxstick %g, minstick %g, rate %s, sign %s, "
                  "follow %s, lock %s, turnrate %g deg/s, flick %s, gentle %g s, move %s",
                  c.on ? "on" : "off", c.threshold, c.release, c.wait, c.speed, c.gain, c.maxStick, c.minStick,
                  c.rate > 0 ? detail::Short(c.rate).c_str() : "auto", c.sign == 0 ? "auto" : (c.sign > 0 ? "+1" : "-1"),
                  c.followAll ? "all" : "stick", c.lock ? "on" : "off", c.turnRate, c.flick ? "on" : "off", c.gentle,
                  c.moveHead ? "head" : "body");
    r.notes = s;
    return r;
}

// ---- The flick -----------------------------------------------------------------------------------------------

// A flick of the right stick under lock: from rest to over kOut and back under kBack within kTime. It is known only
// as it ends, so it is replayed: a full stick that way for kPulse.
class Flick {
public:
    static constexpr float kRest = 0.2f, kOut = 0.85f, kBack = 0.3f;
    static constexpr float kTime = 0.25f, kPulse = 0.12f;

    // The stick X the game gets now: 0, or the flick's.
    float Tick(float stick, float dt) {
        const float a = std::fabs(stick);
        if (pulse_ > 0) pulse_ -= dt;
        if (a <= kRest && !out_) {
            time_ = 0;
        } else {
            time_ += dt;
            if (a >= kOut && time_ <= kTime) {
                out_ = true;
                sign_ = stick > 0 ? 1.0f : -1.0f;
            }
            if (out_ && a <= kBack) {
                if (time_ <= kTime) pulse_ = kPulse;
                out_ = false;
                time_ = a <= kRest ? 0 : kTime * 2;  // not at rest: no new flick from here
            } else if (out_ && time_ > kTime) {
                out_ = false;  // held: a turn
            }
        }
        return pulse_ > 0 ? sign_ : 0;
    }

private:
    bool out_ = false;
    float time_ = 0, pulse_ = 0, sign_ = 0;
};

// A view that turns faster than the mech (Inputs::share) goes ahead of it, but not out of its reach: from 80 degrees on less and less, at 110 no
// farther. A half turn at twice the speed is just within that.
inline constexpr float kLeadFrom = 80.0f, kLeadMost = 110.0f;
inline float LeadShare(float share, float off, float turned) {
    if (!(share > 1.0f) || off * turned <= 0) return share;
    return 1.0f + (share - 1.0f) * Clamp((kLeadMost - std::fabs(off)) / (kLeadMost - kLeadFrom), 0.0f, 1.0f);
}

// ---- The controller ----------------------------------------------------------------------------------------

enum class State : uint8_t { Waiting, Idle, Turning, Locked, Still };
inline const char* StateText(State s) {
    switch (s) {
        case State::Idle: return "idle";
        case State::Turning: return "turning";
        case State::Locked: return "locked";
        case State::Still: return "still";
        default: return "waiting";
    }
}

// Who turned M, for the log.
enum class By : uint8_t { Player, Auto, Game, Still, Count };

struct Inputs {
    bool active = false;    // the gate: the head camera at the AC's eyes in play, the rig in Follow, the yaw read
    float mech = 0;         // M: the mech's front, the game's heading
    bool haveFrame = false; // `frame` is given (else it is `mech`)
    float frame = 0;        // the yaw the game's left stick moves along: m_camRot.y as read (M without the facing
                            // file's offset and flip)
    bool haveHead = false;
    float head = 0;         // the head's yaw from the reference (the room's forward)
    float stick = 0;        // the player's own right stick X, -1..1
    float dt = 0;           // seconds since the last tick
    bool locked = false;    // the game turns M to its target (Target Assist)
    bool turning = false;   // M turns by itself: the auto-turn waits
    bool still = false;     // the game stands still (its pause menu)
    bool moving = true;     // the AC moved since the last tick
    bool align = false;     // the assault boost's button: it flies along M, so M comes to the head now
    // --- Comfort (comfort/Turning.h, docs/COMFORT.md): as they stand here nothing is changed. ---
    float snap = 0;         // degrees the base steps now; M comes after it as it does after the head
    float share = 1;        // the view turns this much for each degree the player's stick turns M (under lock: times `turnrate`)
    bool mine = false;      // the right stick is withheld from the game, which gets ...
    float pass = 0;         // ... this for X
};

struct Outputs {
    bool view = false;  // the view turns from viewYaw (else from the mech's front, as without the lock)
    float viewYaw = 0;  // B
    float inject = 0;   // the right stick X to add, -1..1
    bool hold = false;  // the player's right stick is withheld from the game ...
    float pass = 0;     // ... which gets this for X
    float move = 0;     // degrees the left stick is turned by (input/StickFrame.h)
};

// The AC is destroyed: the sticks are the failed mission's menu's, as the player pushes them; the view stays as it is.
// (run84: the view was 180 degrees off the wreck, and the menu's up and down were the wrong way round.)
inline Outputs LetGo(Outputs o) {
    o.inject = o.pass = o.move = 0;
    o.hold = false;
    return o;
}

// A second's numbers, for the log.
struct Second {
    float turned = 0;  // degrees M turned
    float time = 0;    // seconds measured
    float by[static_cast<int>(By::Count)] = {};  // degrees M turned, by whom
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
        const bool still = in.still;
        const bool locked = c.lock && in.locked && !still;

        // What a stick turns, measured: the stick in effect since the last tick against M's rate. Not while the
        // game stands still or turns M itself: that says nothing about the stick.
        const bool measure = !still && !in.locked && !in.turning && state_ != State::Still && state_ != State::Locked;
        if (dt > 0 && !jump) {
            second_.turned += turned;
            second_.time += dt;
            const float eff = player ? stick : inject_;
            if (measure && std::fabs(eff) >= kMeasureStick) {
                const float keep = std::exp(-dt / kMeasureMemory);
                sxr_ = sxr_ * keep + eff * (turned / dt) * dt;
                sxx_ = sxx_ * keep + eff * eff * dt;
                if (sxx_ >= kMeasureKnown) {
                    slope_ = sxr_ / sxx_;
                    known_ = true;
                }
            }
        }

        // The view's base: with the player's turns, never with ours; with the game's only as asked (`follow all`).
        if (tail_ > 0) tail_ -= dt;
        if (coast_ > 0) coast_ -= dt;
        if (player && !locked) tail_ = kPlayerTail;
        const bool theirs = !locked && (player || tail_ > 0);
        follows_ = theirs;
        share_ = theirs && !jump ? LeadShare(in.share, off_, turned) : 1.0f;  // (off_: the last tick's)
        const By who = theirs                                      ? By::Player
                       : still                                     ? By::Still
                       : state_ == State::Turning || coast_ > 0    ? By::Auto
                                                                   : By::Game;
        second_.by[static_cast<int>(who)] += turned;
        if (locked) {
            // The player turns the view itself: the game's stick does not turn its camera under Target Assist.
            const float want = player ? (stick > 0 ? 1.0f : -1.0f) * (std::fabs(stick) - kPlayerStick) / (1.0f - kPlayerStick) *
                                            c.turnRate * in.share * static_cast<float>(Sign(c))
                                      : 0.0f;
            const float step = c.turnRate / kTurnRamp * dt;
            turnVel_ = want == 0.0f || want * turnVel_ < 0 ? 0.0f : turnVel_;
            turnVel_ = Clamp(want, turnVel_ - step, turnVel_ + step);
            base_ = Wrap(base_ + turnVel_ * dt);
        } else {
            turnVel_ = 0;
            const bool resumed = still || state_ == State::Still || state_ == State::Locked || sinceQuiet_ < kPlayerTail;
            const bool all = c.followAll && state_ == State::Idle && coast_ <= 0 && !resumed;
            follows_ = theirs || all;
            if (follows_ || (jump && !resumed)) base_ = Wrap(base_ + turned * share_);
            if (share_ != 1.0f) chase_ = true;
        }
        if (in.snap != 0 && std::isfinite(in.snap)) {
            base_ = Wrap(base_ + in.snap);
            chase_ = true;
            stalled_ = 0;
        }

        haveHead_ = in.haveHead && std::isfinite(in.head);
        if (haveHead_) head_ = Wrap(in.head);
        off_ = Wrap(base_ + head_ - mech);

        // The auto-turn waits while the game stands still, holds M on its target, or turns M by itself; then it
        // starts gently.
        const bool quiet = still || locked || in.turning;
        sinceQuiet_ = quiet ? 0 : sinceQuiet_ + dt;
        if (still || locked) {
            state_ = still ? State::Still : State::Locked;
            coast_ = 0;
        } else if (state_ == State::Still || state_ == State::Locked) {
            state_ = State::Idle;
        }
        if (stalled_ > 0) stalled_ = in.moving || std::fabs(turned) > 0.05f || player ? 0 : stalled_ - dt;
        if (quiet || !haveHead_ || player) {
            past_ = 0;
            if (state_ == State::Turning) {
                state_ = State::Idle;
                coast_ = player ? 0 : kCoast;
            }
        } else if (state_ == State::Idle) {
            if (std::fabs(off_) <= c.release) chase_ = false;
            const bool now = in.align || chase_;
            const float from = now ? c.release : c.threshold;
            // How long the head has been past the threshold on this side, signed; the assault boost does not wait.
            if (std::fabs(off_) <= from) past_ = 0;
            else past_ = (off_ > 0) == (past_ > 0) ? past_ + (off_ > 0 ? dt : -dt) : (off_ > 0 ? 1e-6f : -1e-6f);
            if (std::fabs(off_) > from && (now || std::fabs(past_) >= c.wait || c.wait <= 0) && tail_ <= 0 && stalled_ <= 0 && sinceQuiet_ >= kSettle) {
                state_ = State::Turning;
                past_ = 0;
                pushTime_ = pushTurn_ = 0;
            }
        } else if (std::fabs(off_) < c.release) {
            state_ = State::Idle;
            coast_ = kCoast;
            chase_ = false;
        } else if (std::fabs(inject_) >= kMeasureStick) {
            // The stick turns nothing: a menu nobody told us of. It lets go until something moves.
            pushTime_ += dt;
            pushTurn_ += std::fabs(turned);
            if (in.moving || pushTurn_ >= kStallTurn) pushTime_ = pushTurn_ = 0;
            else if (pushTime_ >= kStallTime) {
                state_ = State::Idle;
                stalled_ = kStallWait;
            }
        }

        inject_ = 0;
        if (state_ == State::Turning) {
            const float want = Clamp(c.gain * std::fabs(off_), 0.0f, c.speed);  // deg/s
            const float ramp = c.gentle > 0 ? Clamp((sinceQuiet_ - kSettle) / c.gentle, 0.0f, 1.0f) : 1.0f;
            const float most = c.minStick + (c.maxStick - c.minStick) * ramp;
            float mag = want / FullRate(c);
            // After a step of the view the mech is to be there soon: past the dead zone, where the line above lets it hang some 8 degrees off.
            if (chase_) mag = std::fmax(mag, kGameDead + want * (1.0f - kGameDead) / (c.rate > 0 ? c.rate : kGameFull));
            mag = Clamp(mag, c.minStick, most);
            inject_ = (off_ > 0 ? 1.0f : -1.0f) * static_cast<float>(Sign(c)) * mag;
        }

        // The left stick: from along the view to along M (as the game has it).
        moveShare_ = !c.moveHead || still ? 0 : Clamp(moveShare_ + dt / kMoveFade, 0.0f, 1.0f);
        const float frame = in.haveFrame && std::isfinite(in.frame) ? Wrap(in.frame) : mech;

        Outputs o;
        o.view = true;
        o.viewYaw = base_;
        o.inject = inject_;
        o.hold = locked || in.mine;
        const float flick = flick_.Tick(locked ? stick : 0.0f, dt);
        o.pass = locked ? (c.flick ? flick : 0.0f) : in.pass;
        o.move = moveShare_ * Wrap(base_ + head_ - frame);
        move_ = o.move;
        pass_ = o.pass;
        return o;
    }

    State state() const { return state_; }
    float base() const { return base_; }
    bool follows() const { return follows_; }   // the base goes with what the mech turns (liveplace::BaseNow) ...
    float share() const { return share_; }      // ... times this
    bool chasing() const { return chase_; }     // the mech is to come after a step or a faster turn of the view
    float turning() const { return turnVel_; }  // deg/s it turns by itself (under lock)
    float off() const { return off_; }      // the head against the mech's front (+: toward a larger yaw)
    float head() const { return head_; }
    float inject() const { return inject_; }
    float move() const { return move_; }
    float pass() const { return pass_; }
    bool stalled() const { return stalled_ > 0; }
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
    bool haveHead_ = false, follows_ = false, chase_ = false;
    float share_ = 1;
    float tail_ = 0, coast_ = 0;
    bool known_ = false;
    float slope_ = 0, sxr_ = 0, sxx_ = 0;
    float turnVel_ = 0;           // deg/s the view turns under lock
    float sinceQuiet_ = 1000.0f;  // seconds since the auto-turn last had to wait
    float past_ = 0;              // seconds past the threshold, + to the one side, - to the other
    float stalled_ = 0, pushTime_ = 0, pushTurn_ = 0;
    float moveShare_ = 0, move_ = 0, pass_ = 0;
    Flick flick_;
    Second second_;
};

}  // namespace rv::bodylock
