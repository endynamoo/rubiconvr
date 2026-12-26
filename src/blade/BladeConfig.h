#pragma once
// The energy blade's words (docs/BLADE.md "The words"): rubiconvr_blade.txt next to the game's exe, read again every
// 250 ms. No file: the feature is off and the trigger does the game's own slash. All parts of the blade share the file;
// words this part does not know are named in the log, as somebody else's.
// Pure (no Windows or game code): blade_flow_selftest.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "blade/BladeTypes.h"
#include "blade/Sword.h"
#include "input/PadMap.h"

namespace rv::blade {

inline constexpr const wchar_t* kFile = L"rubiconvr_blade.txt";  // read through BladeFile.h: rubiconvr_sword.txt goes before it

struct Config {
    bool on = false;
    bool sim = false;     // no energy asked, nothing hit: the hand, the picture and the log only
    bool always = false;  // the blade stays lit while its weapon is in the hand, for judging the picture
    // Which weapon is a blade: the game's melee weapons (BladeWeapon.h), and ...
    bool any = false;     // ... whatever is in the arm
    int type = -1;        // ... any weapon whose row has this type byte (the log says each weapon's)
    int arm = -1;         // only this arm's; -1: either
    Tuning tuning;
    // Its line. Directions are the barrel's own: ahead along it, up its upper side, to its right.
    float axis[3] = {1, 0, 0};
    float root[3] = {0, 0, 0};  // where it leaves the weapon, metres from the weapon bone [guess]
    float outTime = 0.12f, inTime = 0.2f;  // seconds: all the way out, all the way in
    // The trigger, 0..1 and seconds.
    float press = padmap::kPressAt, release = padmap::kReleaseAt;
    float slashHold = 0.4f;     // a pull held this long is the game's own slash; <0: never
    float lost = 1.5f;          // a controller gone this long puts it out
    // The swing: the tip against the AC's body, the game's metres a second.
    float swingFrom = 30, swingEnd = 14;  // starts, ends
    float swingFull = 120;                // a full swing: Blade::swing is 1
    float swingSweep = 3;                 // metres the tip goes before it counts as a swing
    float swingRest = 0;                  // s after a swing: a stroke that starts sooner is part of it (0: each counts)
    float swingMost = 0.9f;               // s: ... for so long after it was counted, and no longer
    float swingWait = 0;                  // s after the sword's last swing: it waits for a cut that belongs to it
    // The stab: the hand against the AC's eyes, along the blade, the game's metres (8.19 of them are one of the player's).
    bool stab = false;
    float stabFrom = 10, stabEnd = 4;     // m/s: starts, ends
    float stabFull = 25;                  // m/s: a full one, 3 m/s of the player's hand
    float stabReach = 1.5f;               // metres the hand goes that way before it counts, 18 cm of the player's
    float stabStray = 0.6f;               // of its way ahead: so much may go aside (31 degrees)
    float handMost = 15;                  // the PLAYER's hand, m/s: faster is the tracking, not an arm
    float enough = 0;                     // of the whole energy: with less than this the sword does not come out (`rules contact`)
    bool log = true;                      // the line a second
    sword::Config sword;                  // the game's sword: its own rules over all this (blade/Sword.h)
};

struct ConfigParse {
    Config config;
    std::string notes;   // what is in force
    std::string errors;  // words of ours that were not understood
    std::string others;  // words this part does not know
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
    int lineNo = -sword::LinesBefore(text);  // errors name the line of the file
    const sword::Parse mine = sword::ParseWords(text);
    c.sword = mine.config;
    r.errors = mine.errors;
    auto add = [](std::string* to, const std::string& what) { *to += (to->empty() ? "" : "; ") + what; };
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {
        {"drain", &c.tuning.drainShare, 0, 1},      {"ignite", &c.tuning.igniteShare, 0, 1},
        {"length", &c.tuning.length, 0.5f, 60},     {"width", &c.tuning.width, 0.01f, 10},
        {"damage", &c.tuning.damage, 0, 1000},      {"out_time", &c.outTime, 0, 5},
        {"in_time", &c.inTime, 0, 5},               {"press", &c.press, 0.1f, 1},
        {"release", &c.release, 0.05f, 0.95f},      {"lost", &c.lost, 0.1f, 60},
        {"swing_from", &c.swingFrom, 1, 1000},      {"swing_end", &c.swingEnd, 0, 1000},
        {"swing_full", &c.swingFull, 1, 2000},      {"swing_sweep", &c.swingSweep, 0, 100},
        {"swing_rest", &c.swingRest, 0, 3},         {"swing_most", &c.swingMost, 0.1f, 5},
        {"swing_wait", &c.swingWait, 0, 3},
        {"stab_from", &c.stabFrom, 1, 200},         {"stab_end", &c.stabEnd, 0, 200},
        {"stab_full", &c.stabFull, 2, 400},         {"stab_reach", &c.stabReach, 0, 20},
        {"stab_stray", &c.stabStray, 0.05f, 3},
        {"hand_most", &c.handMost, 1, 100},
        {"drain_burn", &c.tuning.burnDrain, 0, 1},  {"enough", &c.enough, 0, 0.9f},
        {"lunge", &c.tuning.lunge, 0, 3000},
    };
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"sim", &c.sim}, {"always", &c.always}, {"any", &c.any}, {"log", &c.log}, {"stab", &c.stab}};
    struct Way {
        const char* word;
        float v[3];
    };
    static constexpr Way ways[] = {{"barrel", {1, 0, 0}}, {"back", {-1, 0, 0}},  {"up", {0, 1, 0}},
                                   {"down", {0, -1, 0}},  {"right", {0, 0, 1}}, {"left", {0, 0, -1}}};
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
        float v[3] = {};
        const bool num = w.size() == 2 && detail::Number(arg, &v[0]);
        const bool three = w.size() == 4 && detail::Number(w[1], &v[0]) && detail::Number(w[2], &v[1]) && detail::Number(w[3], &v[2]);
        bool known = false;
        for (const Ranged& n : numbers) {
            if (key != n.word) continue;
            known = true;
            char s[96];
            std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
            if (num && v[0] >= n.lo && v[0] <= n.hi) *n.to = v[0];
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
        else if (key == "blade" && (arg == "on" || arg == "off")) c.on = arg == "on";
        else if (key == "arm" && (arg == "left" || arg == "right" || arg == "either")) c.arm = arg == "left" ? 0 : arg == "right" ? 1 : -1;
        else if (key == "arm") add(&r.errors, at + "arm takes left, right or either");
        else if (key == "type" && arg == "off") c.type = -1;
        else if (key == "type" && num && v[0] >= 0 && v[0] <= 255 && v[0] == std::floor(v[0])) c.type = static_cast<int>(v[0]);
        else if (key == "type") add(&r.errors, at + "type takes off, or a weapon's type byte from 0 to 255");
        else if (key == "slash_hold" && arg == "off") c.slashHold = -1;
        else if (key == "slash_hold" && num && v[0] >= 0.1f && v[0] <= 5) c.slashHold = v[0];
        else if (key == "slash_hold") add(&r.errors, at + "slash_hold takes off, or 0.1 to 5 seconds");
        else if (key == "axis") {
            const Way* way = nullptr;
            for (const Way& x : ways)
                if (arg == x.word) way = &x;
            const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (way) std::copy(way->v, way->v + 3, c.axis);
            else if (three && n > 0.01f && n < 1000) for (int i = 0; i < 3; ++i) c.axis[i] = v[i] / n;
            else add(&r.errors, at + "axis takes barrel, back, up, down, left, right, or three numbers: ahead, up, right");
        } else if (key == "root") {
            const bool close = std::fabs(v[0]) <= 20 && std::fabs(v[1]) <= 20 && std::fabs(v[2]) <= 20;
            if ((num || three) && close) std::copy(v, v + 3, c.root);
            else add(&r.errors, at + "root takes metres from the weapon bone: ahead, or ahead, up and right, each -20 to 20");
        } else if (!sword::Owns(key)) {
            if (lineNo > 0) add(&r.others, key);  // the preset's words are nobody's mistake
        }
    }
    // A trigger that lets go above where it presses would switch by itself.
    if (c.release > c.press - 0.05f) {
        c.release = std::max(0.05f, c.press - 0.05f);
        add(&r.errors, "release is at least 0.05 under press: " + std::to_string(c.release).substr(0, 4));
    }
    if (c.swingEnd > c.swingFrom) c.swingEnd = c.swingFrom;
    if (c.swingFull < c.swingFrom + 1) c.swingFull = c.swingFrom + 1;
    if (c.stabEnd > c.stabFrom) c.stabEnd = c.stabFrom;
    if (c.stabFull < c.stabFrom + 1) c.stabFull = c.stabFrom + 1;
    c.tuning.contact = c.sword.on && c.sword.contact;
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[1300], hold[64], type[48] = "", stab[160] = "no stabs", more[160] = "";
    if (c.sword.on && c.sword.contact)
        std::snprintf(more, sizeof(more), ", %g %% more while it burns in an enemy, %g units for a lunge; it comes out from %g %% on", c.tuning.burnDrain * 100, c.tuning.lunge,
                      c.enough * 100);
    if (c.stab)
        std::snprintf(stab, sizeof(stab), "a stab from %g m/s of the hand along the blade, over under %g, full at %g, counted after %g m", c.stabFrom,
                      c.stabEnd, c.stabFull, c.stabReach);
    if (c.slashHold < 0) std::snprintf(hold, sizeof(hold), "no hold reaches the game");
    else std::snprintf(hold, sizeof(hold), "held %g s is the game's own slash", c.slashHold);
    if (c.type >= 0) std::snprintf(type, sizeof(type), " and type %d", c.type);
    const char* which = c.arm < 0 ? "either arm's" : c.arm == 0 ? "the left arm's" : "the right arm's";
    std::snprintf(s, sizeof(s),
                  "on; %s %s%s; a pull (past %.2f, back under %.2f) switches it, %s; %g m long, %g wide, out along (%.2f ahead, %.2f up, "
                  "%.2f right) from (%.2f, %.2f, %.2f) of the weapon bone, out in %g s, in in %g s; costs %g %% of the energy a second and "
                  "%g %% to light%s; damage x%g; a swing from %g m/s, over under %g, full at %g, counted after %g m, the next one %g s after its end; %s; a hand over %g m/s is the "
                  "tracking; a controller gone %g s puts it out%s%s",
                  which, c.any ? "weapon, ANY weapon" : "melee weapon", type, c.press, c.release, hold, c.tuning.length, c.tuning.width,
                  c.axis[0], c.axis[1], c.axis[2], c.root[0], c.root[1], c.root[2], c.outTime, c.inTime, c.tuning.drainShare * 100,
                  c.tuning.igniteShare * 100, more, c.tuning.damage, c.swingFrom, c.swingEnd, c.swingFull, c.swingSweep, c.swingRest, stab, c.handMost, c.lost,
                  c.sim ? "; SIM: no energy taken, nothing hit" : "", c.always ? "; ALWAYS lit" : "");
    r.notes = c.sword.on ? "the GAME'S SWORD: " + sword::Notes(c.sword) + "; " + s : s;
    return r;
}

}  // namespace rv::blade
