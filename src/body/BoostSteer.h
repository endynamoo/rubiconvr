#pragma once

// The assault boost steered with the head, up and down (docs/BOOST-STEER.md; the owner, 2026-12-22, in the headset: "I'm
// trying to like move my head up to go up and move my head down to go down? That's how that should work").
//
// - The game's own camera never sees the head's pitch: it rests at -1 degree whatever the head does (run66).
// - While the AC is in its assault boost (BoostWatch), the game's camera is tilted to where the head looks, with the right
//   stick's Y through the input hooks (input/PitchInject.h): a closed loop, as the body lock's auto-turn does left and right.
//   Nothing is written into the game. The view is not tilted by it: it takes only the yaw of the game's camera.
// - After the boost the camera is brought back to its resting pitch the same way, then the stick is let go.
// - The player's own stick up or down wins; Target Assist, a pause, a lost head or controller: nothing is added.
//
// Degrees, up positive; seconds; metres a second. Pure (no Windows or game code): boost_steer_selftest. The reads, the
// file and the log are in body/BoostSteerLive.cpp.
//
// rubiconvr_boost_steer.txt next to the game's exe, one setting per line, '#' starts a comment, re-read live; an empty file is
// on, no file is off:
//   on | off
//   always [on|off]     the whole time in play, not only in the assault boost (default off)
//   gain 1.2            how far the camera tilts for each degree of the head past the dead zone (0.1..5)
//   dead 4              degrees up or down that do nothing (0..30)
//   most 60             the camera's tilt never goes over this (5..85)
//   rate 120            the fastest tilt asked for, degrees a second (10..720)
//   invert [on|off]     look up to go down (default off)
//   sign auto|1|-1      which way the stick tilts the camera: measured (auto; a camera turned upside down in the game's options
//                       is found by itself) or given
//   lock assist|any     let go under Target Assist (default), or at any target
//   probe [on|off]      a line of numbers a second, four in a boost (with `off`: only looks, moves nothing)
//   log on|off          a line at the start and the end of each boost (default on)

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "body/BodyLock.h"
#include "input/PitchInject.h"

namespace rv::booststeer {

using bodylock::Clamp;

inline constexpr const wchar_t* kFile = L"rubiconvr_boost_steer.txt";

inline constexpr float kRest = -1.0f;         // where the game's camera rests in play (runs 33, 44, 63 to 66)
inline constexpr float kMaxDt = 0.25f;        // a longer gap is not a step
inline constexpr float kGain = 6.0f;          // deg/s asked per degree off
inline constexpr float kStart = 1.2f;         // degrees off before the stick is used ...
inline constexpr float kStartTime = 0.06f;    // ... or this many seconds of the least stick, on a camera that turns fast ...
inline constexpr float kDone = 0.3f;          // ... until what is on its way brings it within this
inline constexpr float kLeast = 0.25f;        // the least stick (the game's own dead zone; the auto-turn's minstick)
inline constexpr float kSlew = 12.0f;         // full sticks a second: how fast ours may change
inline constexpr float kHeadSmooth = 0.06f;   // seconds
inline constexpr float kLate = 0.08f;         // seconds from a stick to the camera it tilts
inline constexpr float kGameDead = 0.2f;      // a stick under this does nothing in the game (about 0.35 does, run66)
inline constexpr float kPlayerTail = 0.25f;   // seconds after the player's stick is let go that are still theirs
inline constexpr float kReturnMost = 2.0f;    // seconds the way back may take
inline constexpr float kReturnDone = 1.0f;    // degrees from kRest that are back
inline constexpr float kMeasureStick = 0.2f;  // sticks past this are measured against the tilt
inline constexpr float kMeasureKnown = 0.03f, kMeasureMemory = 3.0f, kMinSlope = 10.0f, kAssumedRate = 60.0f;
inline constexpr float kJump = 15.0f;         // degrees in one tick: not a tilt
inline constexpr float kLimitStick = 0.5f, kLimitTime = 0.35f, kLimitTurn = 0.5f, kLimitOff = 3.0f, kLimitRetry = 1.0f;
inline constexpr float kStuckKnows = 0.12f;   // seconds of a stick that moves nothing: no measure of what a stick does

// ---- The switch file --------------------------------------------------------------------------------------------------

struct Config {
    bool on = false;
    bool always = false;
    float gain = 1.2f;
    float dead = 4.0f;
    float most = 60.0f;
    float rate = 120.0f;
    bool invert = false;
    int sign = 0;  // 0: auto
    bool lockAny = false;
    bool probe = false;
    bool log = true;
};

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

// The file's text; a file that is there is on unless it says `off`.
inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;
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
        const std::vector<std::string> w = bodylock::detail::Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        float v = 0;
        const bool num = w.size() == 2 && bodylock::detail::Number(w[1], &v);
        auto ranged = [&](float* out, float lo, float hi) {
            if (!num || v < lo || v > hi) error(key + " takes a number from " + bodylock::detail::Short(lo) + " to " + bodylock::detail::Short(hi));
            else *out = v;
        };
        auto flag = [&](bool* out) {
            if (w.size() == 1 || (w.size() == 2 && w[1] == "on")) *out = true;
            else if (w.size() == 2 && w[1] == "off") *out = false;
            else error(key + " takes on or off");
        };
        if (key == "on" && w.size() == 1) c.on = true;
        else if (key == "off" && w.size() == 1) c.on = false;
        else if (key == "always") flag(&c.always);
        else if (key == "gain") ranged(&c.gain, 0.1f, 5.0f);
        else if (key == "dead") ranged(&c.dead, 0.0f, 30.0f);
        else if (key == "most") ranged(&c.most, 5.0f, 85.0f);
        else if (key == "rate") ranged(&c.rate, 10.0f, 720.0f);
        else if (key == "invert") flag(&c.invert);
        else if (key == "sign" && w.size() == 2 && (w[1] == "auto" || w[1] == "1" || w[1] == "+1" || w[1] == "-1"))
            c.sign = w[1] == "auto" ? 0 : (w[1] == "-1" ? -1 : 1);
        else if (key == "sign") error("sign takes auto, 1 or -1");
        else if (key == "lock" && w.size() == 2 && (w[1] == "assist" || w[1] == "any")) c.lockAny = w[1] == "any";
        else if (key == "lock") error("lock takes assist or any");
        else if (key == "probe") flag(&c.probe);
        else if (key == "log") flag(&c.log);
        else error("'" + key + "' is not a setting");
    }
    char s[320];
    std::snprintf(s, sizeof(s),
                  "%s, %s, gain %g, dead %g deg, most %g deg, rate %g deg/s, invert %s, sign %s, lets go %s%s%s", c.on ? "on" : "off",
                  c.always ? "always" : "in the assault boost", c.gain, c.dead, c.most, c.rate, c.invert ? "on" : "off",
                  c.sign == 0 ? "auto" : (c.sign > 0 ? "+1" : "-1"), c.lockAny ? "at any target" : "under Target Assist",
                  c.probe ? ", PROBE" : "", c.log ? "" : ", no log");
    r.notes = s;
    return r;
}

// Where the head's pitch asks the camera to be.
inline float Wanted(const Config& c, float head) {
    if (!std::isfinite(head)) return 0;
    const float a = std::fabs(head) - c.dead;
    if (a <= 0) return 0;
    return Clamp((head > 0 ? 1.0f : -1.0f) * (c.invert ? -1.0f : 1.0f) * a * c.gain, -c.most, c.most);
}

// ---- Is the AC in its assault boost? ----------------------------------------------------------------------------------

struct BoostIn {
    bool ok = false;      // the movement was read
    bool button = false;  // the assault boost's button (L3)
    bool noFall = false;  // nothing pulls the AC down now (physics +0x273)
    float speed = 0;      // m/s, really travelled
    float side = 0;       // degrees between where it goes and where the game's camera looks, on the floor
    bool hovers = false;  // its legs can hover (four legs, or legs not known: body/Legs.h): then nothing pulls it down after a boost either
    float dt = 0;
};

// Run66 [live]: in an assault boost nothing pulls the AC down (the byte is 1), it goes 145 to 210 m/s where the camera
// looks, for seconds; for about half a second before that it hangs still with the byte already 1. A quick boost is as fast
// for half a second, the sword's lunge for less, plain boosting 90 m/s with the byte 0.
//
// Four legs can hover, and then nothing pulls the AC down for as long as it likes [guess: no log of one yet]. What tells the
// boost from that is its speed: in 26 boosts of runs 67 to 78 [live] it holds one speed (141 m/s on that AC, 136 to 138 climbing at
// 37 to 41 degrees), quick boosts only add to it, and it flies on slower only when it hit something or is over. So the boost's own
// speed is measured, and an AC that can hover and goes on well under it is out of its boost.
class BoostWatch {
public:
    static constexpr float kArmed = 1.5f;     // seconds after the button in which it may begin
    static constexpr float kBegin = 0.05f;    // seconds of nothing pulling it down after the button: it begins
    static constexpr float kReach = 1.5f;     // seconds it has to get fast
    static constexpr float kFast = 100.0f;    // m/s it is then
    static constexpr float kKeep = 45.0f;     // m/s below which it is over (a steep climb may be slow; the lunge hangs at 12)
    static constexpr float kOver = 0.15f;     // seconds of either before it is over
    static constexpr float kAloneFast = 120.0f, kAloneTime = 0.7f, kAloneSide = 35.0f;  // without a button seen
    static constexpr float kEven = 0.03f, kEvenTime = 0.5f;   // a speed held this evenly for so many seconds is the boost's own
    static constexpr float kHover = 0.75f;     // of the boost's own speed: under it the AC hovers ...
    static constexpr float kHoverFirst = 85.0f;  // ... m/s, until that speed is known ...
    static constexpr float kHoverTime = 0.35f;   // ... for this many seconds

    enum class End : uint8_t { None, Falls, Slow, Hovers, Never, Unread };
    static const char* EndText(End e) {
        switch (e) {
            case End::Falls: return "it falls or stands again";
            case End::Slow: return "it stopped";
            case End::Hovers: return "it hovers";
            case End::Never: return "it never got fast";
            case End::Unread: return "not in play, or its movement is not read";
            case End::None: break;
        }
        return "let go";
    }

    void Reset() { *this = BoostWatch{}; }  // (another AC: another speed)

    bool Tick(const BoostIn& in) {
        const float dt = in.dt > 0 && in.dt <= kMaxDt ? in.dt : 0;
        const bool pressed = in.button && !was_;
        was_ = in.button;
        // Pressed in full flight it is no new boost (the kick): on legs that hover the flight goes on after it, and it would be taken for one.
        const bool inFlight = on_ && in.hovers && reached_ && in.speed >= Floor();
        if (pressed && !inFlight) armed_ = kArmed;
        else if (armed_ > 0) armed_ -= dt;
        if (!in.ok || !std::isfinite(in.speed)) {
            bad_ += dt;
            if (bad_ >= kOver) Stop(End::Unread);
            return on_;
        }
        if (on_) {
            for_ += dt;
            if (in.speed >= kFast) reached_ = true;
            Own(in.speed, dt);
            const bool late = !reached_ && for_ > kReach;
            const bool over = !in.noFall || (reached_ && in.speed < kKeep);
            bad_ = over || late ? bad_ + dt : 0;
            slow_ = in.hovers && reached_ && in.speed < Floor() ? slow_ + dt : 0;
            if (bad_ >= kOver) Stop(!in.noFall ? End::Falls : late ? End::Never : End::Slow);
            else if (slow_ >= kHoverTime) Stop(End::Hovers);
            return on_;
        }
        begin_ = armed_ > 0 && in.noFall ? begin_ + dt : 0;
        alone_ = in.noFall && in.speed >= kAloneFast && std::fabs(in.side) <= kAloneSide ? alone_ + dt : 0;
        if (begin_ >= kBegin || alone_ >= kAloneTime) {
            byButton_ = begin_ >= kBegin;
            on_ = true;
            reached_ = in.speed >= kFast;
            if (!byButton_ && in.speed < Floor()) own_ = 0;  // so it was no hover that ended the last one: its speed is measured again
            for_ = bad_ = begin_ = alone_ = armed_ = slow_ = even_ = evenAt_ = 0;
        }
        return on_;
    }

    bool on() const { return on_; }
    bool byButton() const { return byButton_; }
    bool reached() const { return reached_; }  // it really got fast
    float seconds() const { return for_; }
    float own() const { return own_; }         // m/s this AC's boosts hold; 0: not measured yet
    End end() const { return end_; }           // why the last one was over

private:
    float Floor() const { return own_ > 0 ? own_ * kHover : kHoverFirst; }
    // The boost's own speed: the fastest that was held evenly in one. (A quick boost's burst is not even, and a hover is slower.)
    void Own(float speed, float dt) {
        if (!(speed >= kFast) || std::fabs(speed - evenAt_) > evenAt_ * kEven) {
            evenAt_ = speed;
            even_ = 0;
            return;
        }
        even_ += dt;
        if (even_ >= kEvenTime && speed > own_) own_ = speed;
    }
    void Stop(End why) {
        if (on_) end_ = why;
        on_ = false;
        bad_ = begin_ = alone_ = slow_ = 0;
    }
    bool on_ = false, was_ = false, reached_ = false, byButton_ = false;
    float armed_ = 0, begin_ = 0, alone_ = 0, for_ = 0, bad_ = 0;
    float own_ = 0, even_ = 0, evenAt_ = 0, slow_ = 0;
    End end_ = End::None;
};

// ---- The controller ----------------------------------------------------------------------------------------------------

enum class State : uint8_t { Off, Ready, Steering, Player, Locked, Paused, Back };
inline const char* StateText(State s) {
    switch (s) {
        case State::Ready: return "ready";
        case State::Steering: return "steering";
        case State::Player: return "the player's stick";
        case State::Locked: return "locked: the game's";
        case State::Paused: return "paused";
        case State::Back: return "back to level";
        default: return "off";
    }
}

struct Inputs {
    bool active = false;    // the gate: in play, the head camera at the AC's eyes, the rig in Follow, the AC alive
    bool boost = false;     // BoostWatch
    bool locked = false;    // the game holds its camera on a target
    bool pause = false;     // the game stands still, or the head or the controllers are lost: nothing is added, nothing forgotten
    float head = 0;         // the head's pitch against the horizon
    bool haveCam = false;
    float cam = 0;          // the game's own camera's pitch
    float stickX = 0, stickY = 0;  // the player's own right stick
    float dt = 0;
};

class Controller {
public:
    // The stick's Y to add.
    float Tick(const Config& c, const Inputs& in) {
        const float dt = in.dt > 0 && in.dt <= kMaxDt ? in.dt : 0;
        if (!c.on || !in.active) {
            Forget();
            return 0;
        }
        const bool player = pitchinject::PlayerTilts(in.stickX, in.stickY);
        if (!in.haveCam || !std::isfinite(in.cam) || in.pause) {
            state_ = State::Paused;
            haveLast_ = haveHead_ = false;
            camRate_ = 0;
            return inject_ = 0;
        }
        const bool first = !haveLast_;
        const float moved = first ? 0 : in.cam - last_;
        last_ = in.cam;
        haveLast_ = true;
        const bool jump = std::fabs(moved) > kJump;
        if (dt > 0 && !jump) camRate_ += (moved / dt - camRate_) * (1 - std::exp(-dt / 0.04f));
        // The stick as the camera has it by now: late. What it still brings is on its way (Push), and the camera's
        // movement is held against it, not against the stick just sent (Measure).
        const float stick = player ? in.stickY : inject_;
        late_ += ((std::fabs(stick) < kGameDead ? 0 : stick) - late_) * (1 - std::exp(-dt / kLate));
        if (!in.locked) Measure(late_, moved, first || jump ? 0 : dt);

        if (in.locked) {
            // The game turns its camera to the target itself, and may leave it anywhere: not ours to put back.
            state_ = State::Locked;
            owed_ = false;
            LetGo();
            return inject_;
        }
        tail_ = player ? kPlayerTail : tail_ - dt;
        const bool drive = in.boost || c.always;
        if (player || (tail_ > 0 && (drive || owed_))) {
            state_ = State::Player;
            owed_ = false;
            LetGo();
            return inject_;
        }
        if (!drive && !owed_) {
            state_ = State::Ready;
            LetGo();
            return inject_;
        }

        const State now = drive ? State::Steering : State::Back;
        if (state_ != now) {
            // From where the camera is, not from where the last boost left it.
            aim_ = in.cam;
            back_ = 0;
            limit_ = 0;
            stuck_ = stuckTurn_ = 0;
            pushing_ = false;
            state_ = now;
        }
        float target = kRest;
        if (drive) {
            const float head = std::isfinite(in.head) ? in.head : 0;
            head_ = haveHead_ ? head_ + (head - head_) * (1 - std::exp(-dt / kHeadSmooth)) : head;
            haveHead_ = true;
            target = Wanted(c, head_);
        } else {
            haveHead_ = false;
            back_ += dt;
            if (std::fabs(in.cam - kRest) <= kReturnDone || back_ >= kReturnMost) {
                owed_ = false;
                state_ = State::Ready;
                LetGo();
                return inject_;
            }
        }
        target_ = target;
        const float before = aim_;
        aim_ += Clamp(target - aim_, -c.rate * dt, c.rate * dt);
        const float carry = dt > 0 ? (aim_ - before) / dt : 0;  // how fast it is asked to tilt already
        float ahead = carry * kLate;  // the head moves on while the stick is on its way; a target that is reached does not
        const float left = target - aim_;
        if (left != 0) ahead = left > 0 ? Clamp(ahead, 0.0f, left) : Clamp(ahead, left, 0.0f);
        Push(c, aim_ - in.cam, carry, ahead, moved, dt);
        if (inject_ != 0) owed_ = true;
        return inject_;
    }

    State state() const { return state_; }
    float inject() const { return inject_; }
    float target() const { return target_; }
    float camRate() const { return camRate_; }
    int limit() const { return limit_; }        // +1 or -1: the game's camera goes no further that way
    float limitAt() const { return limitAt_; }
    bool owed() const { return owed_; }         // the camera is where we put it: it still has to go back
    bool measured() const { return known_ && std::fabs(slope_) >= kMinSlope; }
    float slope() const { return slope_; }      // deg/s for a full stick up, signed
    float FullRate() const { return measured() ? Clamp(std::fabs(slope_), 20.0f, 720.0f) : kAssumedRate; }
    int Sign(const Config& c) const { return c.sign ? c.sign : (measured() && slope_ < 0 ? -1 : 1); }

private:
    // Everything but what a stick does to the camera: that is the game's.
    void Forget() {
        const bool known = known_;
        const float slope = slope_, sxr = sxr_, sxx = sxx_;
        *this = Controller{};
        known_ = known;
        slope_ = slope;
        sxr_ = sxr;
        sxx_ = sxx;
    }
    void LetGo() {
        inject_ = 0;
        pushing_ = false;
        haveHead_ = false;
        limit_ = 0;
        stuck_ = stuckTurn_ = 0;
    }
    void Measure(float stick, float moved, float dt) {
        if (!(dt > 0) || limit_ || stuck_ > kStuckKnows || std::fabs(stick) < kMeasureStick) return;
        const float keep = std::exp(-dt / kMeasureMemory);
        sxr_ = sxr_ * keep + stick * moved;
        sxx_ = sxx_ * keep + stick * stick * dt;
        if (sxx_ >= kMeasureKnown) {
            slope_ = sxr_ / sxx_;
            known_ = true;
        }
    }
    void Push(const Config& c, float off, float carry, float ahead, float moved, float dt) {
        const float full = FullRate(), least = kLeast * full;
        const float coming = static_cast<float>(Sign(c)) * full * late_ * kLate;  // degrees already on their way
        const float soon = off + ahead - coming;
        if (!pushing_) {
            const float seen = off - camRate_ * kLate, start = Clamp(least * kStartTime, kStart, 4.0f);
            if (std::fabs(off) > start && soon * off > 0 && std::fabs(soon) > start && seen * off > 0 && std::fabs(seen) > start) {
                pushing_ = true;
                way_ = off > 0 ? 1.0f : -1.0f;
            }
        } else if (way_ * (kGain * soon + carry) <= kGain * kDone) {
            pushing_ = false;
        }
        // The camera goes no further: a full stick against the stop does nothing but wait for the head to come back.
        if (limit_) {
            limitFor_ += dt;
            if (off * static_cast<float>(limit_) < kDone || limitFor_ >= kLimitRetry) limit_ = 0, stuck_ = stuckTurn_ = 0;
        } else if (pushing_ && std::fabs(inject_) >= kLimitStick && std::fabs(off) > kLimitOff) {
            stuck_ += dt;
            stuckTurn_ += moved;
            if (std::fabs(stuckTurn_) >= kLimitTurn) stuck_ = stuckTurn_ = 0;
            else if (stuck_ >= kLimitTime) {
                limit_ = off > 0 ? 1 : -1;
                limitAt_ = last_;
                limitFor_ = 0;
            }
        } else {
            stuck_ = stuckTurn_ = 0;
        }
        float want = 0;
        if (pushing_ && !limit_) {
            const float speed = Clamp(way_ * (kGain * soon + carry), 0.0f, c.rate);
            want = way_ * Clamp(speed / full, kLeast, 1.0f) * static_cast<float>(Sign(c));
        }
        inject_ = want == 0 || want * inject_ < 0 ? 0 : inject_;  // it stops and turns round at once
        const float step = kSlew * dt;
        inject_ = Clamp(want, inject_ - step, inject_ + step);
    }

    State state_ = State::Off;
    bool haveLast_ = false, haveHead_ = false, owed_ = false, pushing_ = false, known_ = false;
    float last_ = 0, head_ = 0, aim_ = 0, target_ = 0, inject_ = 0, camRate_ = 0;
    float tail_ = 0, back_ = 0, late_ = 0, way_ = 1;
    float slope_ = 0, sxr_ = 0, sxx_ = 0;
    int limit_ = 0;
    float limitFor_ = 0, limitAt_ = 0, stuck_ = 0, stuckTurn_ = 0;
};

// ---- Does the AC go where the camera is tilted? ---------------------------------------------------------------------------

// Over one boost: the way it really went up against the camera's pitch. The answer to the one guess all of this
// rests on; one line in the log at the end of each boost.
class Climb {
public:
    static constexpr float kTilted = 8.0f;  // degrees: only a tilted camera says something
    void Reset() { *this = Climb{}; }
    void Step(float cam, float climb, float up, float dt) {
        if (!(dt > 0) || dt > kMaxDt || !std::isfinite(cam) || !std::isfinite(climb)) return;
        time_ += dt;
        rose_ += up * dt;
        if (cam > camMost_) camMost_ = cam;
        if (cam < camLeast_) camLeast_ = cam;
        if (climb > most_) most_ = climb;
        if (climb < least_) least_ = climb;
        if (std::fabs(cam) < kTilted) return;
        tilted_ += dt;
        sxy_ += cam * climb * dt;
        sxx_ += cam * cam * dt;
    }
    float seconds() const { return time_; }
    float tilted() const { return tilted_; }
    float rose() const { return rose_; }
    float camMost() const { return camMost_; }
    float camLeast() const { return camLeast_; }
    float most() const { return most_; }
    float least() const { return least_; }
    // Degrees it climbed for each degree of the camera; 0 when it was never tilted long enough.
    float share() const { return tilted_ > 0.2f ? sxy_ / sxx_ : 0; }

private:
    float time_ = 0, tilted_ = 0, rose_ = 0, camMost_ = -90, camLeast_ = 90, most_ = -90, least_ = 90, sxy_ = 0, sxx_ = 0;
};

}  // namespace rv::booststeer
