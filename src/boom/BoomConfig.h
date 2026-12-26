#pragma once
// The words of rubiconvr_boom.txt, next to the game's exe, read again every 250 ms (docs/BOOM.md "The words"). No file: off.
// Pure: boom_selftest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::boom {

inline constexpr const wchar_t* kFile = L"rubiconvr_boom.txt";

enum class Test : uint8_t { No, Gun, Cut, Stab, End };

struct Config {
    bool on = false;         // the file is there and does not say off
    bool log = true;         // a line for each
    bool deaths = false;     // by itself, at each enemy the player kills
    bool flash = true;       // the first tenth of a second
    float size = 1;          // times as large
    float bright = 1;        // its fire
    float smoke = 1;         // how thick its smoke is; 0: fire alone
    float splinters = 1;     // times as many
    float ring = 1;          // the dust along the ground
    float light = 1;         // on what is around it, and in the air
    float after = 1.1f;      // `deaths`: the world's seconds from a sword's kill until the body goes up
    Test test = Test::No;    // one 30 m ahead every 5 s, without an enemy
};

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    struct Number {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Number numbers[] = {{"size", &c.size, 0.25f, 2}, {"bright", &c.bright, 0.1f, 2}, {"smoke", &c.smoke, 0, 2}, {"splinters", &c.splinters, 0, 2},
                              {"ring", &c.ring, 0, 2},     {"light", &c.light, 0, 2},      {"after", &c.after, 0, 5}};
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"log", &c.log}, {"flash", &c.flash}, {"deaths", &c.deaths}};
    struct Tests {
        const char* word;
        Test test;
    };
    static constexpr Tests tests[] = {{"off", Test::No}, {"gun", Test::Gun}, {"cut", Test::Cut}, {"stab", Test::Stab}, {"end", Test::End}};
    int lineNo = 0;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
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
        const std::string &k = w[0], v = w.size() == 2 ? w[1] : "";
        auto bad = [&](const std::string& what) { r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(lineNo) + ": " + what); };
        bool known = false;
        for (const Number& n : numbers) {
            if (k != n.word) continue;
            known = true;
            char* stop = nullptr;
            const float f = std::strtof(v.c_str(), &stop);
            if (!v.empty() && !*stop && std::isfinite(f) && f >= n.lo && f <= n.hi) {
                *n.to = f;
                continue;
            }
            char s[80];
            std::snprintf(s, sizeof(s), "%s takes %g to %g", n.word, static_cast<double>(n.lo), static_cast<double>(n.hi));
            bad(s);
        }
        for (const Switch& s : switches) {
            if (k != s.word) continue;
            known = true;
            if (w.size() == 1 || v == "on") *s.to = true;
            else if (v == "off") *s.to = false;
            else bad(k + " takes on or off");
        }
        if (known) continue;
        if ((k == "on" || k == "off") && w.size() == 1) c.on = k == "on";
        else if (k == "test") {
            for (const Tests& t : tests) {
                if (v != t.word && !(w.size() == 1 && t.test == Test::Gun)) continue;
                c.test = t.test;
                known = true;
            }
            if (!known) bad("test takes gun, cut, stab, end or off");
        } else bad("no word of this file: " + k);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    auto f = [](float v) { return static_cast<double>(v); };
    static constexpr const char* kTests[] = {"", "shot", "cut", "stabbed", "given way"};
    char s[400];
    std::snprintf(s, sizeof(s), "on: size %g, bright %g, smoke %g, splinters %g, ring %g, light %g, flash %s; %s%s%s%s", f(c.size), f(c.bright), f(c.smoke), f(c.splinters), f(c.ring), f(c.light),
                  c.flash ? "on" : "off", c.deaths ? "by itself, at each enemy that is killed" : "when it is told to", c.test == Test::No ? "" : "; TEST: one that is ",
                  kTests[static_cast<int>(c.test)], c.test == Test::No ? "" : ", 30 m ahead, every 5 s");
    r.notes = s;
    return r;
}

}  // namespace rv::boom
