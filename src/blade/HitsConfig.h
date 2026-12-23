#pragma once

// The hits' words in rubiconvr_blade.txt (docs/BLADE.md "The hits"), the file all parts of the blade share: words that are
// not ours are the others' and are left alone. No file: nothing runs. A file without a word of ours: `hits log`.
// Pure: blade_sweep_selftest.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "blade/BladeTypes.h"
#include "blade/Sword.h"

namespace rv::blade::hits {

inline constexpr const wchar_t* kFile = L"rubiconvr_blade.txt";

enum class Mode : uint8_t {
    Off,
    Log,   // says what it would have hit; writes nothing
    On,    // takes AP, and leaves the last point: nobody dies of it
    Kill,  // and kills
};
inline const char* ModeText(Mode m) {
    switch (m) {
        case Mode::Off: return "off";
        case Mode::Log: return "log only";
        case Mode::On: return "ON, the last point left";
        case Mode::Kill: return "ON, and it kills";
    }
    return "?";
}

struct Config {
    Mode mode = Mode::Off;
    bool enemies = false;    // the probe: every enemy's AP once a second and at each change
    float slash = 1000;      // AP: what the weapon's own slash is taken to do (a choice; the game's number is not read)
    float damage = Tuning{}.damage;  // times that, for a full swing through the middle
    float width = Tuning{}.width;    // the beam's
    float reach = 0.5f;      // metres added around the beam: a swing lands easier than it looks
    float graze = 0.25f;     // of the full hit: the lightest cut
    float again = 0.3f;      // seconds before a new swing hits the same enemy again
    float burn = 0.05f;      // of the full hit a second: a still blade that touches
    float radius = 3.5f, height = 10;  // an enemy whose size is not read, metres
    float range = 400;       // enemies further from the AC are not looked at
    bool Any() const { return mode != Mode::Off || enemies; }
    bool Writes() const { return mode == Mode::On || mode == Mode::Kill; }
    float Full() const { return slash * damage; }
};

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.mode = Mode::Log;
    bool on = true, sim = false;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    auto number = [](const std::string& s, float* out) {
        char* end = nullptr;
        const float v = std::strtof(s.c_str(), &end);
        if (s.empty() || *end || !std::isfinite(v)) return false;
        *out = v;
        return true;
    };
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {{"slash", &c.slash, 1, 100000}, {"damage", &c.damage, 0, 1000}, {"width", &c.width, 0.01f, 10},
                              {"reach", &c.reach, 0, 20},     {"graze", &c.graze, 0, 1},      {"again", &c.again, 0, 10},
                              {"burn", &c.burn, 0, 10},       {"range", &c.range, 10, 5000}};
    int lineNo = -sword::LinesBefore(text);
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        ++lineNo;
        line = line.substr(0, line.find('#'));
        std::vector<std::string> w(1);
        for (char ch : line) {
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '=' || ch == ',') {
                if (!w.back().empty()) w.emplace_back();
            } else {
                w.back() += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
            }
        }
        if (w.back().empty()) w.pop_back();
        if (w.empty()) continue;
        const std::string arg = w.size() == 2 ? w[1] : "";
        auto wrong = [&](const char* what) {
            r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(lineNo) + ": " + what;
        };
        if (w[0] == "hits") {
            if (arg == "log") c.mode = Mode::Log;
            else if (arg == "on") c.mode = Mode::On;
            else if (arg == "kill") c.mode = Mode::Kill;
            else if (arg == "off") c.mode = Mode::Off;
            else wrong("hits takes log, on, kill or off");
        } else if (w[0] == "enemies") {
            if (w.size() == 1 || arg == "on") c.enemies = true;
            else if (arg == "off") c.enemies = false;
            else wrong("enemies takes on or off");
        } else if (w[0] == "size") {
            float a = 0, b = 0;
            if (w.size() == 3 && number(w[1], &a) && number(w[2], &b) && a >= 0.2f && a <= 100 && b >= 0.2f && b <= 300) {
                c.radius = a;
                c.height = b;
            } else {
                wrong("size takes an enemy's radius and height in metres");
            }
        } else if ((w[0] == "on" || w[0] == "off") && w.size() == 1) {
            on = w[0] == "on";
        } else if (w[0] == "blade" && (arg == "on" || arg == "off")) {
            on = arg == "on";
        } else if (w[0] == "sim" && (w.size() == 1 || arg == "on" || arg == "off")) {
            sim = arg != "off";
        } else {
            for (const Ranged& n : numbers) {
                if (w[0] != n.word) continue;
                float v = 0;
                if (w.size() == 2 && number(arg, &v) && v >= n.lo && v <= n.hi) {
                    *n.to = v;
                } else {
                    char s[96];
                    std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
                    wrong(s);
                }
            }
        }
    }
    if (!on) c.mode = Mode::Off, c.enemies = false;
    if (sim && c.Writes()) c.mode = Mode::Log;  // `sim`: nothing is hit
    char s[400];
    std::snprintf(s, sizeof(s),
                  "%s%s%s; a full swing takes %.0f AP (%g x %g), a graze %g of it, a still blade %g of it a second; again after %g s; "
                  "%g m wide and %g m around; an enemy is %g m thick and %g m high unless read",
                  ModeText(c.mode), sim ? " (sim)" : "", c.enemies ? ", enemies' AP logged" : "", c.Full(), c.slash, c.damage, c.graze,
                  c.burn, c.again, c.width, c.reach, c.radius * 2, c.height);
    r.notes = c.Any() ? s : "off";
    return r;
}

}  // namespace rv::blade::hits
