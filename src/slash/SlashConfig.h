#pragma once
// The words of rubiconvr_sword_slash.txt, next to the game's exe, read again every 250 ms (docs/SWORD-SLASH.md "The
// words"). No file: off. Pure: sword_slash_selftest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::slash {

inline constexpr const wchar_t* kFile = L"rubiconvr_sword_slash.txt";

struct Config {
    bool on = false;            // the file is there and does not say off
    bool log = true;            // a line for each slash
    bool picture = true;        // ours is drawn; off: only the place is worked out, for another picture
    bool test = false;          // one ahead of the seat every second and a half, without a swing
    // Where.
    bool hold = false;          // keep the angle of the game's own slash; only the place follows the cut
    float turn[3] = {0, 0, 0};  // degrees on top: clockwise, its far side up, to the right
    float move[3] = {0, 0, 0};  // metres on top: right, up, ahead
    float follow = 0.15f;       // seconds it goes with the cockpit before it stays behind in the world
    float size = 1.0f;          // times everything: length, thickness, sparks
    float length = 30.0f;       // metres from end to end [live, run65: across the whole view and beyond, at about 9 m]
    float last = 0.9f;          // seconds until it is gone [live, run65]
    // How our picture looks.
    float width = 1.0f;         // times the thickness of the game's
    float light = 1.0f;         // times its brightness
    float sparks = 1.0f;        // 0 none .. 1 as many as the game's
    uint32_t rgb = 0x3CDCA0;    // the game's green, from run65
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
    const Number numbers[] = {{"size", &c.size, 0.1f, 5}, {"length", &c.length, 1, 100}, {"width", &c.width, 0.1f, 10}, {"last", &c.last, 0.1f, 10},
                              {"light", &c.light, 0, 5},  {"sparks", &c.sparks, 0, 1},   {"follow", &c.follow, 0, 10}};
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"log", &c.log}, {"test", &c.test}, {"hold", &c.hold}, {"picture", &c.picture}};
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
        const std::string& k = w[0];
        auto bad = [&](const std::string& what) { r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(lineNo) + ": " + what); };
        // One to `most` numbers within the limits, all or none; the ones left out are 0.
        auto read = [&](size_t most, float lo, float hi, float* out) {
            float v[3] = {};
            if (w.size() < 2 || w.size() - 1 > most) return false;
            for (size_t i = 0; i + 1 < w.size(); ++i) {
                char* stop = nullptr;
                v[i] = std::strtof(w[i + 1].c_str(), &stop);
                if (*stop || !std::isfinite(v[i]) || v[i] < lo || v[i] > hi) return false;
            }
            for (size_t i = 0; i < most; ++i) out[i] = v[i];
            return true;
        };
        bool known = false;
        for (const Number& n : numbers) {
            if (k != n.word) continue;
            known = true;
            char s[80];
            std::snprintf(s, sizeof(s), "%s takes %g to %g", n.word, static_cast<double>(n.lo), static_cast<double>(n.hi));
            if (!read(1, n.lo, n.hi, n.to)) bad(s);
        }
        for (const Switch& s : switches) {
            if (k != s.word) continue;
            known = true;
            if (w.size() == 1 || (w.size() == 2 && w[1] == "on")) *s.to = true;
            else if (w.size() == 2 && w[1] == "off") *s.to = false;
            else bad(k + " takes on or off");
        }
        if (known) continue;
        if ((k == "on" || k == "off") && w.size() == 1) c.on = k == "on";
        else if (k == "turn") {
            if (!read(3, -180, 180, c.turn)) bad("turn takes degrees: clockwise, then its far side up, then to the right");
        } else if (k == "move") {
            if (!read(3, -50, 50, c.move)) bad("move takes metres: right, then up, then ahead");
        } else if (k == "colour" || k == "color") {
            const bool hex = w.size() == 2 && w[1].size() == 6 && w[1].find_first_not_of("0123456789abcdef") == std::string::npos;
            if (hex) c.rgb = static_cast<uint32_t>(std::strtoul(w[1].c_str(), nullptr, 16));
            else bad("colour takes six hex digits, RRGGBB");
        } else bad("no word of this file: " + k);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    auto f = [](float v) { return static_cast<double>(v); };
    char s[480];
    std::snprintf(s, sizeof(s),
                  "on: a slash along each real cut; turn %g %g %g degrees, move %g %g %g m, size %g, %g m long, with the cockpit for %g s, gone after "
                  "%g s; thickness %g, light %g, sparks %g, %06X%s%s%s",
                  f(c.turn[0]), f(c.turn[1]), f(c.turn[2]), f(c.move[0]), f(c.move[1]), f(c.move[2]), f(c.size), f(c.length), f(c.follow), f(c.last),
                  f(c.width), f(c.light), f(c.sparks), c.rgb, c.hold ? "; HOLD: always at the angle of the game's own" : "",
                  c.picture ? "" : "; our picture is off: only the place is worked out", c.test ? "; TEST: one ahead of the seat every 1.5 s" : "");
    r.notes = s;
    return r;
}

}  // namespace rv::slash
