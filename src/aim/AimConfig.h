#pragma once

// rubiconvr_aim.txt, next to the game's exe, re-read live (docs/SHOT-AIM.md 4). Pure: shot_aim_selftest.
//   probe                 read-only: one line per shot of the player's, where it went and why
//   aim slots | aim off   the arm weapons' shots along the hands' rays, through the game's per-slot shot matrix
//   aim slots <which ...> only these: left-arm right-arm left-shoulder right-shoulder (the shoulders have no aim of
//                         ours yet but `test`: without one they keep the game's)
//   test N                the writer's own proof, no hands needed: those weapons fire N degrees up, ahead of the
//                         AC, wherever they point (1..80; 0: off)
// `#` starts a comment. Default: nothing.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace rv::shots {

inline constexpr const wchar_t* kFile = L"rubiconvr_aim.txt";

struct Config {
    bool probe = false;
    bool slot[4] = {};  // which slots we aim, in the game's order (bridge/AimObjects.h)
    float testDeg = 0;
    bool Slots() const { return slot[0] || slot[1] || slot[2] || slot[3]; }
    bool Any() const { return probe || Slots(); }
};

inline constexpr const char* kSlotWords[4] = {"left-arm", "right-arm", "left-shoulder", "right-shoulder"};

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
        } else if (w[0] == "aim" && w.size() == 2 && w[1] == "off") {
            for (bool& s : c.slot) s = false;
        } else if (w[0] == "aim" && w.size() >= 2 && w[1] == "slots") {
            bool want[4] = {w.size() == 2, w.size() == 2, false, false}, known = true;
            for (size_t i = 2; i < w.size(); ++i) {
                int at = -1;
                for (int s = 0; s < 4; ++s)
                    if (w[i] == kSlotWords[s]) at = s;
                if (at < 0) {
                    error("'" + w[i] + "' is no slot: left-arm right-arm left-shoulder right-shoulder");
                    known = false;
                    break;
                }
                want[at] = true;
            }
            if (known)
                for (int s = 0; s < 4; ++s) c.slot[s] = want[s];
        } else if (w[0] == "aim" && w.size() == 2 && (w[1] == "point" || w[1] == "bullet")) {
            error("aim " + w[1] + " is not built (docs/SHOT-AIM.md 1): aim slots");
        } else if (w[0] == "aim") {
            error("aim takes slots or off");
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
    if (c.Slots()) {
        std::string who;
        for (int s = 0; s < 4; ++s)
            if (c.slot[s]) who += std::string(" ") + kSlotWords[s];
        char s[160];
        if (c.testDeg > 0) std::snprintf(s, sizeof(s), "aim slots%s, TEST: %.0f deg up", who.c_str(), c.testDeg);
        else std::snprintf(s, sizeof(s), "aim slots%s, the arms along the hands' rays", who.c_str());
        r.notes += (r.notes.empty() ? "" : " + ") + std::string(s);
    }
    if (r.notes.empty()) r.notes = "nothing (off)";
    return r;
}

}  // namespace rv::shots
