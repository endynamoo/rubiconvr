#pragma once
// The game side's words in rubiconvr_reload.txt, next to the game's exe, re-read live (docs/RELOAD.md, the game
// side). The file is shared with the reload's other parts: their words are theirs to judge (one is a `hold` too, with
// two numbers). Pure: weapon_ammo_selftest.
// The file alone, empty or with `on`, is `hold on` and `perfect on`: the game never reloads an arm's weapon by itself (the
// owner, 2026-12-22: "Reloading also can't be automatic if we want to push these reloading changes").
//   hold on               an arm weapon's reload waits for the player's magazine (the default)
//   hold left | right     only that arm
//   hold off              the game reloads by itself, whatever the hands do
//   hold test N           no hands needed: each magazine is taken as put in N seconds after the reload began (1..60)
//   hold test N early     and a reload starts 1.5 s after the last shot out of a part-used magazine
//   hold test N perfect   and each counts as slammed in: with `perfect on`, its extra rounds (both words may follow N)
//   perfect on            a perfect reload's extra rounds are written into the game, out of the reserve (the default; only
//                         where the arm is held): 35 of 30
//   perfect off           they are not: a perfect reload only sounds and feels like one
//   sim                   made-up magazines for the hands: the game's own weapons reload by themselves
//   time now | game       a seated magazine is ready at once (default), or after what the game's reload has left
//   time N                ... or after the last N seconds of it (0.05..1), with the game's own sounds in them (GAME-SOUNDS.md)
//   off                   everything of the reload
// The probe has its own file, rubiconvr_reload_probe.txt: there, it is on.
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "reload/ReloadTypes.h"

namespace rv::weaponammo {

inline constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";
inline constexpr const wchar_t* kProbeFile = L"rubiconvr_reload_probe.txt";

struct Config {
    bool hold[reload::kArms] = {};
    bool gameTime = false;
    float lastSec = 0;       // `time N`
    float testSec = 0;       // 0: the hands' flow decides
    bool testEarly = false;
    bool testPerfect = false;
    bool perfect = false;    // the bonus rounds of a perfect reload go into the game
    bool sim = false;        // the hands' word: they play with made-up magazines, so the game's own are left alone
    bool Holds() const { return !sim && (hold[0] || hold[1]); }
};

struct ConfigParse {
    Config config;
    std::string notes;   // what it asks of this part, one line
    std::string errors;  // of our own words only
};

inline ConfigParse ParseConfig(const std::string& text) {
    ConfigParse r;
    Config& c = r.config;
    c.hold[0] = c.hold[1] = c.perfect = true;  // the file is there; without one Config itself holds nothing
    bool off = false;
    std::istringstream in(text);
    std::string line;
    int no = 0;
    auto error = [&](const char* what) {
        r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(no) + ": " + what);
    };
    while (std::getline(in, line)) {
        ++no;
        if (no == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) {
            for (char& ch : s)
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            w.push_back(s);
        }
        if (w.empty()) continue;
        const std::string arg = w.size() >= 2 ? w[1] : "";
        if ((w[0] == "off" || w[0] == "on") && w.size() == 1) {
            off = w[0] == "off";
        } else if (w[0] == "sim") {
            c.sim = arg != "off";
        } else if (w[0] == "hold" && arg == "test") {
            char* end = nullptr;
            const float v = w.size() >= 3 ? std::strtof(w[2].c_str(), &end) : 0;
            bool early = false, perfect = false, known = true;
            for (size_t i = 3; i < w.size(); ++i) {
                if (w[i] == "early") early = true;
                else if (w[i] == "perfect") perfect = true;
                else known = false;
            }
            if (!end || *end || !(v >= 1 && v <= 60) || !known) {
                error("hold test takes seconds from 1 to 60, then early and perfect");
            } else {
                c.testSec = v;
                c.testEarly = early;
                c.testPerfect = perfect;
            }
        } else if (w[0] == "hold" && w.size() == 3 && arg.find_first_not_of("+-.0123456789") == std::string::npos) {
            continue;  // `hold <up> <ahead>`: the hands' word, where the magazine sits in the fist
        } else if (w[0] == "hold") {
            if (w.size() == 2 && (arg == "on" || arg == "off")) c.hold[0] = c.hold[1] = arg == "on";
            else if (w.size() == 2 && arg == "left") c.hold[0] = true, c.hold[1] = false;
            else if (w.size() == 2 && arg == "right") c.hold[0] = false, c.hold[1] = true;
            else error("hold takes on, left, right, off or test N");
        } else if (w[0] == "perfect") {
            if (w.size() == 1 || (w.size() == 2 && (arg == "on" || arg == "off"))) c.perfect = arg != "off";
            else error("perfect takes on or off");
        } else if (w[0] == "time") {
            char* end = nullptr;
            const float v = std::strtof(arg.c_str(), &end);
            if (w.size() == 2 && (arg == "now" || arg == "game")) c.gameTime = arg == "game", c.lastSec = 0;
            else if (w.size() == 2 && !*end && v >= 0.05f && v <= 1) c.gameTime = false, c.lastSec = v;
            else error("time takes now, game, or seconds from 0.05 to 1");
        }
    }
    if (off) c = Config{};
    if (!c.Holds()) {
        r.notes = c.sim ? "the game reloads by itself (sim)" : "the game reloads by itself (hold off)";
        return r;
    }
    r.notes = std::string("hold ") + (c.hold[0] && c.hold[1] ? "both arms" : c.hold[0] ? "the left arm" : "the right arm") +
              (c.gameTime ? ", then the game's time" : c.lastSec > 0 ? ", then the last " + std::to_string(static_cast<int>(c.lastSec * 1000 + 0.5f)) + " ms of the game's" : std::string(", then ready at once")) +
              (c.perfect ? "; a perfect reload's extra rounds are WRITTEN (perfect on)" : "; a perfect reload brings no extra rounds (perfect off)");
    if (c.testSec > 0)
        r.notes += ", TEST: seated by itself after " + std::to_string(static_cast<int>(c.testSec + 0.5f)) + " s" +
                   (c.testEarly ? ", started early too" : "") + (c.testPerfect ? ", each one perfect" : "");
    return r;
}

}  // namespace rv::weaponammo
