#pragma once
// The words of rubiconvr_reload_sign.txt, next to the game's exe, read again every 250 ms (docs/RELOAD.md "The sign at the gun").
// No file: off. Pure: reload_sign_selftest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::reload::sign {

inline constexpr const wchar_t* kFile = L"rubiconvr_reload_sign.txt";

// What a sign shows. In the order a reload goes through them; SignFlow.h counts on it.
enum class Picture : uint8_t {
    None,
    Low,       // a fifth of the magazine or less
    Empty,     // no magazine in it, and nobody brings one: a magazine to the gun
    Magazine,  // ... it is on its way
    Rack,      // it is in; now the part on top, pulled back and let go
    Press,     // ... or a part that is pushed shut
    Spent,     // empty, and nothing left to load
};
inline constexpr int kPictures = 7;
inline const char* NameOf(Picture p) {
    static constexpr const char* kNames[kPictures] = {"nothing", "LOW", "EMPTY", "the MAGAZINE to the gun", "PULL the part on top", "PRESS the part shut", "nothing left to load"};
    return kNames[static_cast<int>(p)];
}

struct Config {
    bool on = false;       // the file is there and does not say off
    float size = 1.0f;     // times as large
    float bright = 1.0f;   // how strongly it shines
    float low = 0.2f;      // of the magazine; 0: a gun is never low
    bool count = true;     // the rounds left, beside a low magazine
    bool tick = false;     // a short tick in the gun's hand as it gets low (running empty has its own: ReloadFeel.h kOut)
    bool edge = true;      // a gun out of the picture: its sign waits at the picture's edge
    bool log = true;
    Picture test = Picture::None;  // on both guns, without a fight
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
    const Number numbers[] = {{"size", &c.size, 0.5f, 2}, {"bright", &c.bright, 0.2f, 2}, {"low", &c.low, 0, 0.5f}};
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"count", &c.count}, {"tick", &c.tick}, {"edge", &c.edge}, {"log", &c.log}};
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
            if (w.size() == 1 || v == "empty") c.test = Picture::Empty;
            else if (v == "low") c.test = Picture::Low;
            else if (v == "magazine") c.test = Picture::Magazine;
            else if (v == "rack") c.test = Picture::Rack;
            else if (v == "press") c.test = Picture::Press;
            else if (v == "off") c.test = Picture::None;
            else bad("test takes low, empty, magazine, rack, press or off");
        } else bad("no word of this file: " + k);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[320];
    std::snprintf(s, sizeof(s), "on: size %g, bright %g, low at %g of the magazine, count %s, tick %s, edge %s%s%s%s", static_cast<double>(c.size), static_cast<double>(c.bright),
                  static_cast<double>(c.low), c.count ? "on" : "off", c.tick ? "on" : "off", c.edge ? "on" : "off", c.test == Picture::None ? "" : "; TEST: ",
                  c.test == Picture::None ? "" : NameOf(c.test), c.test == Picture::None ? "" : ", on both guns, without a fight");
    r.notes = s;
    return r;
}

}  // namespace rv::reload::sign
