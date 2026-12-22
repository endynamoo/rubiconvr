#pragma once
// Manual reloads, the hands' words (docs/RELOAD.md "The words"): rubiconvr_reload.txt next to the game's exe, read
// again every 250 ms. No file: the feature is off. Distances are the PLAYER's, in centimetres. The other parts read
// their own words from the same file: `sound` is ReloadSound's, any other unknown word is named in the log.
// Pure (no Windows or game code): reload_flow_selftest.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::reload::hands {

inline constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";

struct Config {
    bool on = false;
    // Where a magazine is taken: at either hip, or anywhere.
    bool anywhere = false;
    float height = 175;              // the player's, for how far the hips are under the eyes
    float hipOut = 20, hipBack = 5;  // each hip from the neck: sideways, behind it
    float hipDown = 0;               // the hips under the neck; 0: from `height` (HipDown)
    float zone = 26;                 // this near the hip takes
    float front = 10;                // no further ahead of the body than this
    float keep = 6;                  // past both by this the hand has left
    // The thumb, seconds.
    float touch = 0.05f;             // a new touch counts after this
    float early = 1.0f;              // a touch this fresh still counts when the hand gets to the hip
    float lift = 0.17f;              // the thumb was off at least this long before a new touch
    float grace = 0.25f;             // the thumb may read off this long and still hold the magazine
    float arrive = 0.5f;             // a RESTING thumb takes one when the hand arrives and the weapon has this share or less; <0: never
    float arriveTime = 0.12f;
    // The magazine in the hand, from the grip: up out of the fist, ahead.
    float holdUp = 8, holdAhead = 3;
    // The magnet.
    float reach = 20;                // from the well's line
    float span = 15;                 // how long that line is, before the well
    float leave = 8;                 // past the reach by this lets go
    float angle = 180;               // degrees: the magazine's most turn from the well's line (180: any)
    float lock = 0.16f;              // s onto the line
    float pullIn = 30;               // cm/s: drawn in by itself
    float back = 0.2f;               // s for the hand to be the player's again
    bool arm = true;                 // the AC's hand goes along (off: only the magazine)
    float turn = 0;                  // degrees that hand turns with it, at most (it holds a gun: 0 keeps the gun's line)
    // The rest.
    bool withhold = true;            // an empty weapon's trigger does not reach the game
    bool keepWalk = false;           // the walk goes on as it was while the left thumb is off the stick
    bool hint = true;                // a tick when an empty hand comes to the hip and a magazine is wanted
    float haptics = 1;               // 0..2
    bool log = true;                 // the line a second
    // The stand-ins: a made-up magazine in each arm, wells at the arms' ends.
    bool sim = false;
    int simRounds = 30, simReserve = 150;
    float simRate = 8;               // rounds a second while the trigger is held
};

// The hips under the neck's pivot, cm. A standing person's eyes are at 0.936 and the hip joints at 0.530 of the body's
// height (Drillis and Contini's segment lengths), sitting or standing the same distance apart; the neck's pivot is 14.7
// under the eyes (Genkō's neck model, docs/ROOM-SCALE.md), and a hand at the hip is some 5 over the joint.
inline float HipDown(const Config& c) { return c.hipDown > 0 ? c.hipDown : c.height * (0.936f - 0.530f) - 14.7f - 5.0f; }

struct ConfigParse {
    Config config;
    std::string notes;    // what is in force
    std::string errors;   // words of ours that were not understood
    std::string others;   // words this part does not know
};

namespace detail {
inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out(1);
    for (char ch : line) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '=' || ch == ',') {
            if (!out.back().empty()) out.emplace_back();
        } else {
            out.back() += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
    }
    if (out.back().empty()) out.pop_back();
    return out;
}
inline bool Number(const std::string& s, float* out) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (s.empty() || *end != '\0' || !std::isfinite(v)) return false;
    *out = v;
    return true;
}
}  // namespace detail

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    int lineNo = 0;
    auto add = [](std::string* to, const std::string& what) { *to += (to->empty() ? "" : "; ") + what; };
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {
        {"height", &c.height, 100, 230},     {"zone_size", &c.zone, 5, 100},   {"zone_front", &c.front, -50, 100},
        {"zone_keep", &c.keep, 0, 50},       {"touch", &c.touch, 0, 1},        {"early", &c.early, 0, 10},
        {"lift", &c.lift, 0, 1},             {"grace", &c.grace, 0, 2},        {"arrive_time", &c.arriveTime, 0, 2},
        {"reach", &c.reach, 2, 100},         {"span", &c.span, 0, 100},        {"leave", &c.leave, 0, 100},
        {"angle", &c.angle, 0, 180},         {"lock", &c.lock, 0, 2},          {"pull_in", &c.pullIn, 0, 500},
        {"back", &c.back, 0, 3},             {"turn", &c.turn, 0, 180},        {"haptics", &c.haptics, 0, 2},    {"sim_rate", &c.simRate, 0.1f, 100},
    };
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"arm", &c.arm}, {"withhold", &c.withhold}, {"keep_walk", &c.keepWalk},
                               {"hint", &c.hint}, {"log", &c.log}, {"sim", &c.sim}};
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        line = line.substr(0, line.find('#'));
        const std::vector<std::string> w = detail::Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        const std::string arg = w.size() == 2 ? w[1] : "";
        const std::string at = "line " + std::to_string(lineNo) + ": ";
        float v = 0, u = 0, t = 0;
        const bool num = w.size() == 2 && detail::Number(arg, &v);
        bool known = false;
        for (const Ranged& n : numbers) {
            if (key != n.word) continue;
            known = true;
            char s[96];
            std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
            if (num && v >= n.lo && v <= n.hi) *n.to = v;
            else add(&r.errors, at + s);
        }
        for (const Switch& s : switches) {
            if (key != s.word) continue;
            known = true;
            if (w.size() == 1 || arg == "on") *s.to = true;
            else if (arg == "off") *s.to = false;
            else add(&r.errors, at + key + " takes on or off");
        }
        if (known) continue;
        if ((key == "on" || key == "off") && w.size() == 1) c.on = key == "on";
        else if (key == "reload" && (arg == "on" || arg == "off")) c.on = arg == "on";
        else if (key == "zone" && (arg == "hip" || arg == "any")) c.anywhere = arg == "any";
        else if (key == "zone") add(&r.errors, at + "zone takes hip or any");
        else if (key == "arrive" && arg == "off") c.arrive = -1;
        else if (key == "arrive" && num && v >= 0 && v <= 1) c.arrive = v;
        else if (key == "arrive") add(&r.errors, at + "arrive takes off, or a share of the magazine from 0 to 1");
        else if (key == "hip" && w.size() == 4 && detail::Number(w[1], &v) && detail::Number(w[2], &u) && detail::Number(w[3], &t) &&
                 v >= 0 && v <= 60 && u >= 0 && u <= 120 && std::fabs(t) <= 50) {
            c.hipOut = v;
            c.hipDown = u;
            c.hipBack = t;
        } else if (key == "hip") add(&r.errors, at + "hip takes three distances: out, down (0: from height), back");
        else if (key == "hold" && w.size() == 3 && detail::Number(w[1], &v) && detail::Number(w[2], &u) && std::fabs(v) <= 50 &&
                 std::fabs(u) <= 50) {
            c.holdUp = v;
            c.holdAhead = u;
        } else if (key == "hold" && w.size() >= 2 && w[1].find_first_not_of("+-.0123456789") != std::string::npos) {
            add(&r.others, key + " " + w[1]);  // the game side's (AmmoConfig.h)
        } else if (key == "hold") add(&r.errors, at + "hold takes two distances, each -50 to 50: up, ahead");
        else if (key == "sim_rounds" && num && v >= 1 && v <= 10000) c.simRounds = static_cast<int>(v);
        else if (key == "sim_reserve" && num && v >= 0 && v <= 100000) c.simReserve = static_cast<int>(v);
        else if (key == "sim_rounds" || key == "sim_reserve") add(&r.errors, at + key + " takes a number of rounds");
        else if (key != "sound") add(&r.others, key);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[1024], arrive[48];
    std::snprintf(arrive, sizeof(arrive), "a resting thumb at %.0f %% or less", c.arrive * 100);
    std::snprintf(s, sizeof(s),
                  "on; magazines %s (%s), within %g cm, at most %g ahead, height %g (hips %.0f under the neck, %g out, %g back); in the "
                  "hand %g up %g ahead; magnet %g cm round %g cm of the well's line, let go %g past it, any turn to %g deg, on in "
                  "%g s, in at %g cm/s, back in %g s, the arm %s; dry trigger %s; walk %s; haptics %g%s",
                  c.anywhere ? "ANYWHERE" : "at the hips", c.arrive < 0 || c.anywhere ? "a new touch only" : arrive, c.zone, c.front,
                  c.height, HipDown(c), c.hipOut, c.hipBack, c.holdUp, c.holdAhead, c.reach, c.span, c.leave, c.angle, c.lock,
                  c.pullIn, c.back, c.arm ? "goes along" : "stays", c.withhold ? "withheld" : "passed on",
                  c.keepWalk ? "kept while the left hand reloads" : "stops with the thumb", c.haptics,
                  c.sim ? "; SIM: made-up magazines and wells" : "");
    r.notes = s;
    if (c.sim) {
        std::snprintf(s, sizeof(s), " (%d rounds, %d in reserve, %g a second)", c.simRounds, c.simReserve, c.simRate);
        r.notes += s;
    }
    return r;
}

}  // namespace rv::reload::hands
