#pragma once
// Holsters behind the shoulders, the hands' words (docs/HOLSTERS.md "The words"): rubiconvr_holsters.txt next to the game's
// exe, read again every 250 ms. No file: the feature is off. Distances are the PLAYER's, in centimetres. Other parts may read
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
    bool sim = false;             // tried without the picture: this part says more in the log
    bool stows = true;            // no word: false when only the reloads are on, and need their grips kept (ForReloads)
    // The holsters, one over each shoulder, from the neck (reload::hands::BodyFrame): sideways, above it, behind it. Where the
    // pilot reached in run69: six times, 12 to 18 out, 10 to 19 above, 10 behind to 5 ahead.
    float out = 17, up = 14, back = 4;
    float zone = 24;              // this near one of them the grip is the holster's
    float front = 10;             // and no further ahead of the neck than this: a gun raised to aim is
    float keep = 4;               // past both by this the hand has left: arms at rest came to 28 cm of it (run69)
    float lost = 3;               // s a hand the headset lost there still counts as there
    float across = 10;            // cm past the body's middle: from there on a hand is behind the other shoulder
    // A grip squeezed a little too soon, on the way there. Off: only an open hand takes a holster.
    float early = 0;              // s it may wait for the hand to arrive
    float band = 8;               // cm around the zone where it may
    float way = 0.2f;             // s the weapon flies the last bit
    bool cross = false;           // either shoulder for either hand; else each hand its own
    // Against stowing by accident: the grip fires the shoulder weapon then, as anywhere.
    float guard = 0.3f;           // s after the hand's trigger was last pulled
    float slow = 450;             // cm/s: a hand faster than this swings past
    bool withhold = true;         // the trigger of a weapon that is not in the hand does not reach the game
    bool hint = true;             // Near
    bool log = true;
    // Where the magazines are: the reload's own words (reload/ReloadConfig.h), handed in with its state. No word here.
    reload::hands::Config hips;

    // Without the holsters' file: every weapon stays in its hand, and only a grip that takes a magazine is kept from the
    // game (CarryFlow.h "AT THE HIPS").
    static Config ForReloads(const reload::hands::Config& words) {
        Config c;
        c.on = true;
        c.stows = c.withhold = c.hint = false;
        c.hips = words;
        return c;
    }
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
        {"zone_size", &c.zone, 5, 100}, {"zone_front", &c.front, -50, 50}, {"zone_keep", &c.keep, 0, 50}, {"lost", &c.lost, 0, 60},
        {"band", &c.band, 0, 50},       {"early", &c.early, 0, 1},         {"way", &c.way, 0, 2},         {"guard", &c.guard, 0, 3},
        {"slow", &c.slow, 20, 2000},    {"across", &c.across, 0, 50},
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
        else if (key == "shoulder" && w.size() == 4 && Number(w[1], &v) && Number(w[2], &u) && Number(w[3], &t) && v >= 0 && v <= 60 &&
                 u >= -60 && u <= 60 && t >= -20 && t <= 60) {
            c.out = v;
            c.up = u;
            c.back = t;
        } else if (key == "shoulder") add(&r.errors, at + "shoulder takes three distances: out, above the neck, behind it");
        // Words from when the holsters were at the hips.
        else if (key == "hip" || key == "height") add(&r.errors, at + key + " is the reload's word: the holsters are behind the shoulders, `shoulder OUT UP BACK`");
        else if (key == "stay" || key == "nearer") add(&r.errors, at + key + " is not needed any more: an open hand behind the shoulder has the holster as long as it is there");
        else add(&r.others, key);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[900], soon[80] = "";
    if (c.early > 0) std::snprintf(soon, sizeof(soon), ", or up to %g s too soon within %g cm more", c.early, c.band);
    std::snprintf(s, sizeof(s),
                  "on; the grip stows and draws behind %s shoulder: within %g cm of a place %g out, %g above and %g behind the neck, at most "
                  "%g ahead of it (left %g past that; the other one from %g past the middle); only a hand that is open there%s; one the "
                  "headset loses there counts for %g s; the weapon flies %g s; not within %g s of the trigger, nor faster than %g cm/s; a "
                  "stowed weapon's trigger %s; tick %s%s",
                  c.cross ? "either" : "the hand's own", c.zone, c.out, c.up, c.back, c.front, c.keep, c.across, soon, c.lost, c.way,
                  c.guard, c.slow, c.withhold ? "withheld" : "passed on", c.hint ? "on" : "off",
                  c.sim ? "; SIM: no picture needed, every tick is logged" : "");
    r.notes = s;
    return r;
}

}  // namespace rv::carry
