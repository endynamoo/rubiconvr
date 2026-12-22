#pragma once

// rubiconvr_aim.txt, next to the game's exe, re-read live (docs/HAND-AIM.md 4). Pure: hand_aim_selftest.
//   probe                 read-only: one line per shot of the player's, where it went and why
//   aim slots | aim off   the arm weapons' shots along the hands' rays, through the game's per-slot shot matrix
//   hands both|left|right which arms
//   test N                the writer's own proof, no hands needed: the arm weapons fire N degrees up, ahead of
//                         the AC, wherever the guns point (1..80; 0: off)
// `#` starts a comment. Default: nothing.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace rv::aim {

inline constexpr const wchar_t* kFile = L"rubiconvr_aim.txt";

struct Config {
    bool probe = false;
    bool slots = false;
    bool hand[2] = {true, true};
    float testDeg = 0;
    bool Any() const { return probe || slots; }
};

struct ConfigParse {
    Config config;
    std::string notes;   // what it asks for, one line
    std::string errors;  // what was not understood
};

inline ConfigParse ParseConfig(const std::string& text) {
    ConfigParse r;
    Config& c = r.config;
    std::istringstream in(text);
    std::string line;
    int no = 0;
    auto error = [&](const std::string& what) {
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
        if (w[0] == "probe" && w.size() == 1) {
            c.probe = true;
        } else if (w[0] == "off" && w.size() == 1) {
            c = Config{};
        } else if (w[0] == "aim" && w.size() == 2 && (w[1] == "slots" || w[1] == "off")) {
            c.slots = w[1] == "slots";
        } else if (w[0] == "aim" && w.size() == 2 && (w[1] == "point" || w[1] == "bullet")) {
            error("aim " + w[1] + " is not built (docs/HAND-AIM.md 1): aim slots");
        } else if (w[0] == "aim") {
            error("aim takes slots or off");
        } else if (w[0] == "hands" && w.size() == 2 && (w[1] == "both" || w[1] == "left" || w[1] == "right")) {
            c.hand[0] = w[1] != "right";
            c.hand[1] = w[1] != "left";
        } else if (w[0] == "hands") {
            error("hands takes both, left or right");
        } else if (w[0] == "test") {
            char* end = nullptr;
            const float v = w.size() == 2 ? std::strtof(w[1].c_str(), &end) : -1;
            if (!end || *end || !(v >= 0 && v <= 80)) error("test takes degrees from 0 to 80");
            else c.testDeg = v;
        } else {
            error("'" + w[0] + "' is not a setting");
        }
    }
    if (c.probe) r.notes = "probe";
    if (c.slots) {
        char s[96];
        const char* who = c.hand[0] && c.hand[1] ? "both arms" : c.hand[0] ? "the left arm" : "the right arm";
        if (c.testDeg > 0) std::snprintf(s, sizeof(s), "aim slots, %s, TEST: %.0f deg up", who, c.testDeg);
        else std::snprintf(s, sizeof(s), "aim slots, %s, along the hands' rays", who);
        r.notes += (r.notes.empty() ? "" : " + ") + std::string(s);
    }
    if (r.notes.empty()) r.notes = "nothing (off)";
    return r;
}

}  // namespace rv::aim
