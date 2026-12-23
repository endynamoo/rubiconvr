#pragma once

// Slow motion when the sword kills (docs/KILL-SLOWMO.md): the owner, 2026-12-22, "if you kill an enemy with the sword it does
// slowmo", "for 1.5 secs". The world alone is slowed, by the speed the game's own clock has for that (bridge/ClockObjects.h). The
// headset's pictures, the head, the hands, the arms and the sword do not go by that clock: they stay as they are.
//
// Words in the sword's file (the parts of the blade share it):
//   slowmo on | off     off without a word, until a run in the headset has shown it
//   slowmo_time N       seconds from the kill until the world comes back (0.3 to 2); it takes 0.3 s more to be there
//   slowmo_speed N      how fast the world runs meanwhile (0.1 to 0.9)
//   slowmo probe        reads the clock and says so once a second; writes nothing
//   slowmo test N       a trial without a kill: every N seconds of play (5 to 60)
//
// IT ALWAYS ENDS. Four nets, each good for itself: the time is up; anything that is not play ends it at once; a step of ours that
// comes late ends it; and the game's own countdown, which we only ever set a quarter of a second ahead, puts the speed back to 1
// when nothing of ours runs any more.
//
// Pure (no Windows or game code): kill_slowmo_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "blade/Sword.h"
#include "bridge/ClockObjects.h"

namespace rv::blade::slow {

inline constexpr float kIn = 0.1f, kOut = 0.3f;   // s: to the slow speed, and back to 1
inline constexpr float kAhead = 0.25f;            // s of the game's countdown each step leaves: so long the world stays slow without us
inline constexpr double kLate = 0.2;              // s between two steps: after a longer gap it is over
inline constexpr double kMost = 2.5;              // s after the newest kill nothing of it is left, whatever the words say
inline constexpr int kAgain = 5;                  // so often a write may be lost to the game's own in one stretch

struct Config {
    bool on = false;
    bool probe = false;
    float test = 0;        // s; 0: no trial
    float seconds = 1.5f;
    float speed = 0.3f;
    bool Any() const { return on || probe || test > 0; }
};

struct Parse {
    Config config;
    std::string errors;
};

inline Parse ParseWords(std::string_view text) {
    Parse r;
    Config& c = r.config;
    const int before = sword::LinesBefore(text);
    bool on = true, sim = false;
    sword::detail::Lines(text, [&](int n, const std::string& a, const std::string& b, const std::string& extra) {
        char* end = nullptr;
        const std::string& last = a == "slowmo" ? extra : b;
        const float v = std::strtof(last.c_str(), &end);
        const bool num = !last.empty() && !*end && std::isfinite(v);
        auto wrong = [&](const char* what) { r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(n - before) + ": " + what; };
        if (a == "slowmo") {
            if (extra.empty() && (b == "on" || b == "off")) c.on = b == "on";
            else if (extra.empty() && b == "probe") c.probe = true;
            else if (b == "test" && num && v >= 5 && v <= 60) c.test = v;
            else wrong("slowmo takes on, off, probe, or test and 5 to 60 seconds");
        } else if (a == "slowmo_time") {
            if (num && extra.empty() && v >= 0.3f && v <= 2) c.seconds = v;
            else wrong("slowmo_time takes 0.3 to 2 seconds");
        } else if (a == "slowmo_speed") {
            if (num && extra.empty() && v >= bridge::GameClock::kSlowest && v <= 0.9f) c.speed = v;
            else wrong("slowmo_speed takes 0.1 to 0.9");
        } else if ((a == "on" || a == "off") && b.empty()) {
            on = a == "on";
        } else if (a == "sim") {
            sim = b != "off";
        }
    });
    if (!on) c.on = c.probe = false, c.test = 0;
    if (sim) c.on = false, c.test = 0;  // `sim`: nothing of the game's is touched
    return r;
}

inline std::string Notes(const Config& c) {
    if (!c.Any()) return "off";
    char s[240];
    std::snprintf(s, sizeof(s), "%s: the world at %g of its speed for %g s", c.on ? "at each of the sword's kills" : "NOT at a kill", static_cast<double>(c.speed),
                  static_cast<double>(c.seconds));
    std::string all = s;
    if (c.test > 0) std::snprintf(s, sizeof(s), "; TEST: every %g s of play", static_cast<double>(c.test)), all += s;
    return all + (c.probe ? "; the clock is logged" : "");
}

inline float Smooth(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct In {
    double now = 0;            // s, the real clock
    bool kill = false;         // since the last step
    const char* stop = "";     // why there is no slow motion now ("": play)
    bool read = false;         // the clock below is the game's
    bridge::ClockState clock;
};
struct Out {
    enum class Do : uint8_t { Nothing, Slow, Restore };
    Do act = Do::Nothing;
    float was = 1;             // Slow, Restore: the speed that must be there
    float speed = 1;           // Slow: the new one
    const char* news = "";     // for the log
    const char* why = "";
};

class Flow {
public:
    Out Step(const In& in, const Config& c) {
        Out o;
        const double gap = in.now - last_;
        last_ = in.now;
        if (!runs_) {
            if (!in.kill) return o;
            o.news = "no slow motion";
            if (*in.stop) o.why = in.stop;
            else if (!in.read) o.why = "the game's clock is not read";
            else if (!Same(in.clock.speed, 1)) o.why = "the game has a speed of its own now";
            else Begin(in.now, 1), lost_ = 0, o.news = "slow motion", o.why = "";
            if (!runs_) return o;
        } else {
            if (!in.read) return End(o, false, "the game's clock is not read any more");
            if (!Same(in.clock.speed, ours_)) {
                // 1 with our countdown still running: the game was putting it back in the moment we wrote. Any other: its own.
                const bool lost = Same(in.clock.speed, 1) && in.clock.left > 0 && lost_ < kAgain;
                if (!lost) return End(o, false, Same(in.clock.speed, 1) ? "the game has put its speed back" : "the game has set a speed of its own");
                ++lost_;
                ours_ = 1;
            }
            if (*in.stop) return End(o, true, in.stop);
            if (!(gap >= 0) || gap > kLate) return End(o, true, "our own step came late");
            if (in.kill) {
                Begin(in.now, now_);
                o.news = "slow motion again";
            }
        }
        const float t = static_cast<float>(in.now - from_);
        if (t >= c.seconds + kOut || in.now - from_ >= kMost) return End(o, true, "the time is up");
        // Never slower than asked for, and never slower for a second kill: from where it is to the slow speed, and back to 1.
        const float slow = std::clamp(c.speed, bridge::GameClock::kSlowest, 1.0f);
        now_ = t < c.seconds ? start_ + (slow - start_) * Smooth(t / kIn) : slow + (1 - slow) * Smooth((t - c.seconds) / kOut);
        o.act = Out::Do::Slow;
        o.was = ours_;
        o.speed = now_ = std::clamp(now_, slow, 1.0f);
        return o;
    }
    // What came of the act of the last step.
    void Done(const Out& o, bridge::SpeedNo no) {
        if (o.act == Out::Do::Slow && no == bridge::SpeedNo::None) ours_ = o.speed, slowest_ = std::min(slowest_, o.speed);
        else if (o.act == Out::Do::Slow && no != bridge::SpeedNo::Others) runs_ = false;  // gone or refused: the countdown does the rest
    }
    bool Runs() const { return runs_; }
    float Speed() const { return runs_ ? ours_ : 1; }
    double Began() const { return began_; }
    float Slowest() const { return slowest_; }
    int Lost() const { return lost_; }

private:
    static bool Same(float a, float b) { return bridge::GameClock::Same(a, b); }
    void Begin(double now, float at) {
        if (!runs_) began_ = now, ours_ = 1, slowest_ = 1;
        runs_ = true;
        from_ = now;
        start_ = now_ = at;
    }
    Out End(Out o, bool restore, const char* why) {
        runs_ = false;
        o.act = restore ? Out::Do::Restore : Out::Do::Nothing;  // also from 1: our countdown goes with it
        o.was = ours_;
        o.news = "the world's own speed again";
        o.why = why;
        return o;
    }

    bool runs_ = false;
    double from_ = 0, began_ = 0, last_ = 0;  // the newest kill, the first, the last step
    float start_ = 1, now_ = 1;               // the speed at the newest kill, and by our reckoning now
    float ours_ = 1;                          // what we wrote last
    float slowest_ = 1;
    int lost_ = 0;
};

}  // namespace rv::blade::slow
