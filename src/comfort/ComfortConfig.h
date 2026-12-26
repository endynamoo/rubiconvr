#pragma once
// The words of rubiconvr_comfort.txt next to the game's exe, read again every 250 ms (docs/COMFORT.md). No file: all off. The launcher's Comfort
// page writes them through launcher.ini (docs/LAUNCHER-SETTINGS.md). Pure: comfort_config_selftest.
//
//   preset off|light|strong      a set of the words below; words after it change single ones
//   vignette off|light|medium|strong     shape round|sides|floor     narrow <0..30 degrees a side>
//   around none|visor|cockpit    clear <0..1>    crosses off|moving|always    horizon off|moving|always
//   snap <0, 15..90 degrees>     blink on|off    turnspeed <0.2..2>           steady on|off    rumble <0..1>
//   test <0..1>                  holds how far everything has come out (Motion::amount), to look at it
//   tint picture|grey|black      blinkhold <20..300 ms>    blinkdark <0.3..1>    (tuning of the view, not on the page)
//   off
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <string_view>

#include "comfort/ComfortTypes.h"

namespace rv::comfort {

inline constexpr const wchar_t* kFile = L"rubiconvr_comfort.txt";

struct ConfigParse {
    Config config;
    std::string errors;  // what was not understood, by line
};

inline Config Preset(int strength) {  // 0 off, 1 light, 2 strong
    Config c;
    c.on = true;
    if (strength >= 1) c.vignette = 1, c.shape = Shape::Floor, c.horizon = 1, c.steady = true, c.rumble = 0.4f;
    if (strength >= 2) c.vignette = 3, c.shape = Shape::Round, c.crosses = 1, c.around = Around::Cockpit, c.snap = 45, c.blink = true, c.rumble = 0.6f;
    return c;
}

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    int line = 0;
    for (size_t at = 0; at <= text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string_view l = text.substr(at, end - at);
        at = end + 1;
        ++line;
        l = l.substr(0, l.find('#'));
        std::string w[3];
        int n = 0;
        bool in = false;
        for (const char ch : l) {
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '=') {
                in = false;
                continue;
            }
            if (!in && n < 3) ++n;
            in = true;
            w[n - 1] += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
        if (!n) continue;
        const std::string &a = w[0], &b = w[1];
        char* stop = nullptr;
        const float v = std::strtof(b.c_str(), &stop);
        const bool num = n == 2 && !*stop && std::isfinite(v);
        auto one = [&](std::initializer_list<const char*> words) {
            int i = 0;
            for (const char* x : words) {
                if (n == 2 && b == x) return i;
                ++i;
            }
            return -1;
        };
        bool good = true;
        auto pick = [&](std::initializer_list<const char*> words, auto&& set) {
            const int i = one(words);
            if (i < 0) good = false;
            else set(i);
        };
        auto range = [&](float lo, float hi, float* to) {
            if (num && v >= lo && v <= hi) *to = v;
            else good = false;
        };
        if (a == "off" && n == 1) c.on = false;
        else if (a == "on" && n == 1) c.on = true;
        else if (a == "preset") pick({"off", "light", "strong"}, [&](int i) { c = Preset(i); });
        else if (a == "vignette") pick({"off", "light", "medium", "strong"}, [&](int i) { c.vignette = i; });
        else if (a == "shape") pick({"round", "sides", "floor"}, [&](int i) { c.shape = static_cast<Shape>(i); });
        else if (a == "narrow") range(0, 30, &c.narrow);
        else if (a == "around") pick({"none", "visor", "cockpit"}, [&](int i) { c.around = static_cast<Around>(i); });
        else if (a == "clear") range(0, 1, &c.aroundLight);
        else if (a == "crosses") pick({"off", "moving", "always"}, [&](int i) { c.crosses = i; });
        else if (a == "horizon") pick({"off", "moving", "always"}, [&](int i) { c.horizon = i; });
        else if (a == "snap" && num && (v == 0 || (v >= 15 && v <= 90))) c.snap = static_cast<int>(std::lround(v));
        else if (a == "blink") pick({"off", "on"}, [&](int i) { c.blink = i == 1; });
        else if (a == "turnspeed") range(0.2f, 2, &c.turnSpeed);
        else if (a == "steady") pick({"off", "on"}, [&](int i) { c.steady = i == 1; });
        else if (a == "rumble") range(0, 1, &c.rumble);
        else if (a == "test") range(0, 1, &c.test);
        else if (a == "tint") pick({"picture", "grey", "black"}, [&](int i) { c.tint = static_cast<uint8_t>(i); });
        else if (a == "blinkhold") range(20, 300, &c.blinkHold);
        else if (a == "blinkdark") range(0.3f, 1, &c.blinkDark);
        else good = false;
        if (!good) r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(line) + ": " + a + (b.empty() ? "" : " " + b);
    }
    return r;
}

// Whether anything is asked for at all: with every word at off nothing has to run.
inline bool Asks(const Config& c) {
    return c.vignette || c.narrow > 0 || c.around != Around::None || c.crosses || c.horizon || c.snap || c.blink || c.turnSpeed != 1 || c.steady || c.rumble > 0 || c.test >= 0;
}

// The words in force, for the log.
inline std::string ConfigText(const Config& c) {
    static constexpr const char* kVignette[] = {"off", "light", "medium", "strong"};
    static constexpr const char* kShape[] = {"round", "sides", "floor"};
    static constexpr const char* kAround[] = {"none", "visor", "cockpit"};
    static constexpr const char* kWhen[] = {"off", "moving", "always"};
    char s[320];
    std::snprintf(s, sizeof(s), "vignette %s, shape %s, narrow %g, around %s, clear %g, crosses %s, horizon %s, snap %d, blink %s, turnspeed %g, steady %s, rumble %g", kVignette[c.vignette & 3],
                  kShape[static_cast<int>(c.shape) % 3], c.narrow, kAround[static_cast<int>(c.around) % 3], c.aroundLight, kWhen[c.crosses % 3], kWhen[c.horizon % 3], c.snap, c.blink ? "on" : "off",
                  c.turnSpeed, c.steady ? "on" : "off", c.rumble);
    std::string r = s;
    if (c.test >= 0) std::snprintf(s, sizeof(s), ", TEST: held at %g", c.test), r += s;
    return r;
}

}  // namespace rv::comfort
