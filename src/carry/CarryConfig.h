#pragma once
// Holsters at the hips, the hands' words (docs/HOLSTERS.md "The words"): rubiconvr_holsters.txt next to the game's exe,
// read again every 250 ms. No file: the feature is off. Distances are the PLAYER's, in centimetres. Other parts may read
// words of their own from the same file: one this part does not know is named in the log.
// Pure (no Windows or game code): carry_flow_selftest.

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "reload/ReloadConfig.h"

namespace rv::carry {

inline constexpr const wchar_t* kFile = L"rubiconvr_holsters.txt";

struct Config {
    bool on = false;
    bool sim = false;             // tried without the picture and the sound: this part vibrates, and says more
    // Where the hips are and how near is there (`height`, `hip`, `zone_*`): the magazines' own (reload/ReloadConfig.h),
    // so both are taken at the same place.
    reload::hands::Config place;
    // A grip squeezed a little too soon, on the way to the hip.
    float band = 8;               // cm around the zone where the grip is watched
    float early = 0.2f;           // s it may wait there for the hand to arrive
    float way = 0.2f;             // s the weapon flies the last bit
    bool cross = true;            // either hip for either hand; else each hand its own
    // Against stowing by accident: the grip fires the shoulder weapon then, as anywhere.
    float guard = 0.3f;           // s after the hand's trigger was last pulled
    float slow = 450;             // cm/s: a hand faster than this swings past
    bool withhold = true;         // the trigger of a weapon that is not in the hand does not reach the game
    bool hint = true;             // Near
    float haptics = 1;            // `sim`'s own vibrations, 0..2
    bool log = true;
};

struct ConfigParse {
    Config config;
    std::string notes;   // what is in force
    std::string errors;  // words of ours that were not understood
    std::string others;  // words this part does not know
};

inline ConfigParse ParseConfig(std::string_view text) {
    using reload::hands::detail::Number;
    using reload::hands::detail::Words;
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    auto add = [](std::string* to, const std::string& what) { *to += (to->empty() ? "" : "; ") + what; };
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {
        {"height", &c.place.height, 100, 230}, {"zone_size", &c.place.zone, 5, 100}, {"zone_front", &c.place.front, -50, 100},
        {"zone_keep", &c.place.keep, 0, 50},   {"band", &c.band, 0, 50},             {"early", &c.early, 0, 1},
        {"way", &c.way, 0, 2},                 {"guard", &c.guard, 0, 3},            {"slow", &c.slow, 20, 2000},
        {"haptics", &c.haptics, 0, 2},
    };
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"sim", &c.sim}, {"withhold", &c.withhold}, {"hint", &c.hint}, {"log", &c.log}};
    int lineNo = 0;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        line = line.substr(0, line.find('#'));
        const std::vector<std::string> w = Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        const std::string arg = w.size() == 2 ? w[1] : "";
        const std::string at = "line " + std::to_string(lineNo) + ": ";
        float v = 0, u = 0, t = 0;
        const bool num = w.size() == 2 && Number(arg, &v);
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
        else if (key == "holsters" && (arg == "on" || arg == "off")) c.on = arg == "on";
        else if (key == "sides" && (arg == "own" || arg == "either")) c.cross = arg == "either";
        else if (key == "sides") add(&r.errors, at + "sides takes own or either");
        else if (key == "hip" && w.size() == 4 && Number(w[1], &v) && Number(w[2], &u) && Number(w[3], &t) && v >= 0 && v <= 60 &&
                 u >= 0 && u <= 120 && t >= -50 && t <= 50) {
            c.place.hipOut = v;
            c.place.hipDown = u;
            c.place.hipBack = t;
        } else if (key == "hip") add(&r.errors, at + "hip takes three distances: out, down (0: from height), back");
        else add(&r.others, key);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[640];
    std::snprintf(s, sizeof(s),
                  "on; the grip stows and draws within %g cm of %s hip, at most %g ahead, height %g (hips %.0f under the neck, %g "
                  "out, %g back), up to %g s too soon within %g cm more; the weapon flies %g s; not within %g s of the trigger, nor "
                  "faster than %g cm/s; a stowed weapon's trigger %s; tick %s%s",
                  c.place.zone, c.cross ? "either" : "the hand's own", c.place.front, c.place.height, reload::hands::HipDown(c.place),
                  c.place.hipOut, c.place.hipBack, c.early, c.band, c.way, c.guard, c.slow, c.withhold ? "withheld" : "passed on",
                  c.hint ? "on" : "off", c.sim ? "; SIM: no picture or sound needed, this part vibrates" : "");
    r.notes = s;
    return r;
}

}  // namespace rv::carry
