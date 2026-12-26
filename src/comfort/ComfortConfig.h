#pragma once
// The words of rubiconvr_comfort.txt next to the game's exe, read again every 250 ms (docs/COMFORT.md). No file: all off. The launcher's Comfort
// page writes them through launcher.ini (docs/LAUNCHER-SETTINGS.md). Pure: comfort_config_selftest.
//
//   preset off|light|strong      a set of the words below; words after it change single ones
//   vignette off|light|medium|strong     shape round|sides|floor     narrow <0..30 degrees a side>
//   around none|visor|cockpit    clear <0..1>    crosses off|moving|always    horizon off|moving|always
//   snap <0, 15..90 degrees>     repeat on|off (a held stick steps on)        blink on|off     turnspeed <0.2..2>
//   steady on|off                rumble <0..1>
//   lunge auto|soft|hard         the sword's lunge: auto goes by `steady` (push/SoftLunge.h; not on the page)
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
    if (strength >= 2) c.vignette = 3, c.crosses = 1, c.around = Around::Cockpit, c.snap = 45, c.blink = true, c.rumble = 0.6f;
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
        else if (a == "repeat") pick({"off", "on"}, [&](int i) { c.repeat = i == 1; });
        else if (a == "blink") pick({"off", "on"}, [&](int i) { c.blink = i == 1; });
        else if (a == "turnspeed") range(0.2f, 2, &c.turnSpeed);
        else if (a == "steady") pick({"off", "on"}, [&](int i) { c.steady = i == 1; });
        else if (a == "lunge") pick({"auto", "soft", "hard"}, [&](int i) { c.lunge = i; });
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
    return c.vignette || c.narrow > 0 || c.around != Around::None || c.crosses || c.horizon || c.snap || c.blink || c.turnSpeed != 1 || c.steady || c.lunge == 1 || c.rumble > 0 || c.test >= 0;
}

// Every word as the file has it, each followed by `end`: a preset spelled out. For the launcher's page and the log.
inline std::string Words(const Config& c, const char* end = "\n") {
    static constexpr const char* kVignette[] = {"off", "light", "medium", "strong"};
    static constexpr const char* kShape[] = {"round", "sides", "floor"};
    static constexpr const char* kAround[] = {"none", "visor", "cockpit"};
    static constexpr const char* kWhen[] = {"off", "moving", "always"};
    std::string r;
    auto word = [&](const char* name, const char* is) { r.append(name).append(" ").append(is).append(end); };
    auto number = [&](const char* name, float is) {
        char s[32];
        std::snprintf(s, sizeof(s), "%.4g", is);
        word(name, s);
    };
    word("vignette", kVignette[c.vignette & 3]);
    word("shape", kShape[static_cast<int>(c.shape) % 3]);
    number("narrow", c.narrow);
    word("around", kAround[static_cast<int>(c.around) % 3]);
    number("clear", c.aroundLight);
    word("crosses", kWhen[c.crosses % 3]);
    word("horizon", kWhen[c.horizon % 3]);
    number("snap", static_cast<float>(c.snap));
    if (c.repeat) word("repeat", "on");
    word("blink", c.blink ? "on" : "off");
    number("turnspeed", c.turnSpeed);
    word("steady", c.steady ? "on" : "off");
    if (c.lunge) word("lunge", c.lunge == 1 ? "soft" : "hard");
    number("rumble", c.rumble);
    return r;
}

// The words in force, for the log.
inline std::string ConfigText(const Config& c) {
    std::string r = Words(c, ", ");
    r.resize(r.size() - 2);
    if (c.test < 0) return r;
    char s[48];
    std::snprintf(s, sizeof(s), ", TEST: held at %.4g", c.test);
    return r + s;
}

}  // namespace rv::comfort
