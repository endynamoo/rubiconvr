#pragma once
// The words of rubiconvr_sparks.txt, next to the game's exe, read again every 250 ms (docs/SPARKS.md "The words"). No file: off.
// `glow`, `bright`, `size`, `flash` and `embers` are Genkō's (src/render/SparkLook.h there). Pure: sparks_selftest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::sparks {

inline constexpr const wchar_t* kFile = L"rubiconvr_sparks.txt";

enum class Test : uint8_t { No, Hit, Kill, Stab, Contact };

struct Config {
    bool on = false;       // the file is there and does not say off
    bool log = true;       // a line for each hit, one for each touch
    float glow = 1.0f;     // the wide light around each spark
    float bright = 1.3f;   // their white-hot middle
    float size = 1.0f;     // how thick they are, and how wide the flash
    float amount = 1.0f;   // times as many
    bool flash = true;     // the pop where the blade meets, and its light
    bool embers = true;    // some glow on and drift
    bool contact = true;   // a stream while the blade is in an enemy
    bool world = true;     // ... or in the ground or a wall
    float light = 1.0f;    // how strongly they light what is around them
    float grind = 1.0f;    // the buzz in the hand and the frying in the ears while they fly
    Test test = Test::No;  // one ahead of the seat every 2 s, without an enemy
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
    const Number numbers[] = {{"glow", &c.glow, 0, 4},     {"bright", &c.bright, 0.2f, 4}, {"size", &c.size, 0.25f, 4},
                              {"amount", &c.amount, 0, 4}, {"light", &c.light, 0, 3},      {"grind", &c.grind, 0, 2}};
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"log", &c.log}, {"flash", &c.flash}, {"embers", &c.embers}, {"contact", &c.contact}, {"world", &c.world}};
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
            if (w.size() == 1 || v == "hit") c.test = Test::Hit;
            else if (v == "kill") c.test = Test::Kill;
            else if (v == "stab") c.test = Test::Stab;
            else if (v == "contact") c.test = Test::Contact;
            else if (v == "off") c.test = Test::No;
            else bad("test takes hit, kill, stab, contact or off");
        } else bad("no word of this file: " + k);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    auto f = [](float v) { return static_cast<double>(v); };
    static constexpr const char* kTests[] = {"", "a hit", "a kill", "a stab", "a touch that goes to and fro"};
    char s[400];
    std::snprintf(s, sizeof(s), "on: glow %g, bright %g, size %g, amount %g, flash %s, embers %s, light %g; while the blade is in an enemy: %s, in the ground or a wall: %s, grind %g%s%s%s",
                  f(c.glow), f(c.bright), f(c.size), f(c.amount), c.flash ? "on" : "off", c.embers ? "on" : "off", f(c.light), c.contact ? "a stream" : "none",
                  c.world ? "a stream" : "none", f(c.grind), c.test == Test::No ? "" : "; TEST: ", kTests[static_cast<int>(c.test)],
                  c.test == Test::No ? "" : " ahead of the seat, without an enemy");
    r.notes = s;
    return r;
}

}  // namespace rv::sparks
