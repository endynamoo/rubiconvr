#pragma once
// The energy blade's picture: its words in rubiconvr_blade.txt (docs/BLADE.md "The picture"). The hand's words are in the
// same file (blade/BladeConfig.h): each parser passes over the other's, so a word neither knows is only said by neither.
// Here a word of ours with a bad value is an error, and keeps its default. Pure: blade_draw_selftest.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "blade/BladeTypes.h"
#include "camwrite/CamMath.h"

namespace rv::blade {

struct DrawConfig {
    uint32_t rgb = 0x2F9BFF;    // `colour RRGGBB`: the glow's; the core is white-hot whatever it is
    float core = 1;             // `core`: how hot the middle is, 0..4
    float glow = 1;             // `glow`: how strong the light around it is, 0..4
    float width = Tuning{}.width;  // `width`: the core's, metres
    float flicker = 0.05f;      // `flicker`: how much the light itself wavers, 0..0.5 (both eyes the same)
    bool trail = true;          // `trail on|off`
    bool flame = false;         // `shape flame`: the game's sword, wide past the root and drawn out to a point; `shape beam`
    enum class Test : uint8_t { No, Still, Swing } test = Test::No;  // `test`, `test swing`
    enum class Hide : uint8_t { Depth, Arms, Nothing } hide = Hide::Depth;  // `behind depth|arms|nothing`
    int lag = 0;                // `lag N`: the AC of N frames later, -3..3 (should it swim against the weapon)
    bool off = false;           // `off`: the whole feature's word
};

struct DrawParse {
    DrawConfig config;
    std::vector<std::string> errors;
};

inline DrawParse ParseDraw(const std::string& text) {
    DrawParse p;
    DrawConfig& c = p.config;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        for (char& ch : line)
            if (ch == '=' || ch == ',') ch = ' ';
        // A comment begins with # at the line's start or after a space, but `colour #2F9BFF` is still a colour.
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) {
            for (char& ch : s) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
            if (w.empty() && s.size() >= 3 && s.compare(0, 3, "\xEF\xBB\xBF") == 0) s.erase(0, 3);  // a UTF-8 mark
            if (s.empty()) continue;
            const bool colour = w.size() == 1 && (w[0] == "colour" || w[0] == "color");
            if (s[0] == '#' && !(colour && s.size() == 7)) break;
            w.push_back(s);
        }
        if (w.empty()) continue;
        const std::string& k = w[0];
        const std::string v = w.size() > 1 ? w[1] : "";
        auto number = [&](float low, float high, float* out) {
            char* end = nullptr;
            const float f = std::strtof(v.c_str(), &end);
            if (w.size() != 2 || end == v.c_str() || *end || !std::isfinite(f) || f < low || f > high) return false;
            *out = f;
            return true;
        };
        bool ok = true;
        if (k == "off" || k == "on") {
            if (w.size() == 1) c.off = k == "off";
        } else if (k == "blade") {
            if (w.size() == 2 && (v == "on" || v == "off")) c.off = v == "off";
        } else if (k == "colour" || k == "color") {
            const std::string hex = !v.empty() && v[0] == '#' ? v.substr(1) : v;
            char* end = nullptr;
            const unsigned long rgb = std::strtoul(hex.c_str(), &end, 16);
            ok = w.size() == 2 && hex.size() == 6 && !*end && hex.find_first_not_of("0123456789abcdef") == std::string::npos;
            if (ok) c.rgb = static_cast<uint32_t>(rgb);
        } else if (k == "core") {
            ok = number(0, 4, &c.core);
        } else if (k == "glow") {
            ok = number(0, 4, &c.glow);
        } else if (k == "width") {
            ok = number(0.02f, 3, &c.width);
        } else if (k == "flicker") {
            ok = number(0, 0.5f, &c.flicker);
        } else if (k == "trail") {
            ok = w.size() == 2 && (v == "on" || v == "off");
            if (ok) c.trail = v == "on";
        } else if (k == "shape") {
            ok = w.size() == 2 && (v == "flame" || v == "beam");
            if (ok) c.flame = v == "flame";
        } else if (k == "test") {
            ok = w.size() == 1 || (w.size() == 2 && (v == "swing" || v == "off"));
            if (ok) c.test = w.size() == 1 ? DrawConfig::Test::Still : v == "swing" ? DrawConfig::Test::Swing : DrawConfig::Test::No;
        } else if (k == "behind") {
            ok = w.size() == 2 && (v == "depth" || v == "arms" || v == "nothing");
            if (ok) c.hide = v == "depth" ? DrawConfig::Hide::Depth : v == "arms" ? DrawConfig::Hide::Arms : DrawConfig::Hide::Nothing;
        } else if (k == "lag") {
            float f = 0;
            ok = number(-3, 3, &f) && f == std::floor(f);
            if (ok) c.lag = static_cast<int>(f);
        }
        if (!ok && p.errors.size() < 8) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            p.errors.push_back(line.substr(0, 60));
        }
    }
    return p;
}

// A colour of the file (as a screen's 0..255 values) in linear light.
inline camwrite::V3 LinearOf(uint32_t rgb) {
    auto one = [](uint32_t v) {
        const float c = static_cast<float>(v & 255) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {one(rgb >> 16), one(rgb >> 8), one(rgb)};
}

}  // namespace rv::blade
