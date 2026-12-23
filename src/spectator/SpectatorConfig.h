#pragma once

// The words of rubiconvr_spectator.txt (docs/VR-UI.md 8): the game's window as the pilot sees it, for recordings and streams.
// Read again within half a second when the file changes. Any order; the last word on a thing counts. `on` and `off` stand on a line of their own:
// the launcher reads them so.
//   on | off
//   left | right              whose eye (right)
//   wide | eye                the window full, straight ahead in its middle; or all that eye sees, black beside it (wide)
//   fov 100                   wide: degrees across, 40 to 130, never past the picture's edge (else as wide as the eye sees to both sides)
//   hud on | off              the game's display, the reticle and the lines at the guns (on)
//   menus screen | window     menus and scenes on their curved screen, as the pilot has it; or straight in the window, as without us (screen)
//   calm on | off             the head's small movements evened out, for whoever watches (off)
//   edges on | off            the stairs along slanted edges smoothed, as in the headset (on)
//   hide 0.7 0 1 0.1 | off    a part of the menus' picture left black: left, top, right, bottom, fractions of it (a name, say)
//
// Pure (no Windows, D3D or OpenXR code): spectator_selftest.

#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "ui/ReticleSplit.h"

namespace rv::spectator {

inline constexpr const wchar_t* kFile = L"rubiconvr_spectator.txt";

struct Config {
    bool on = false;
    int eye = 1;            // 0 left, 1 right
    bool wide = true;
    float fovDeg = 0;       // 0: as wide as the eye sees
    bool hud = true;
    bool menus = true;      // on their screen
    bool calm = false;
    bool edges = true;
    ui::Rect hide{};        // empty: nothing
    bool operator==(const Config&) const = default;
    bool Hides() const { return hide.l < hide.r && hide.t < hide.b; }
};

struct Parse {
    Config config;
    std::string errors;
};

inline Parse ParseConfig(std::string_view text) {
    std::vector<std::string> w;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        line = line.substr(0, line.find('#'));
        for (size_t i = 0; i < line.size();) {
            const size_t a = line.find_first_not_of(" \t\r=,", i);
            if (a == std::string_view::npos) break;
            size_t b = line.find_first_of(" \t\r=,", a);
            if (b == std::string_view::npos) b = line.size();
            std::string s(line.substr(a, b - a));
            for (char& c : s)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            w.push_back(std::move(s));
            i = b;
        }
    }
    Parse p;
    Config& c = p.config;
    auto error = [&](const std::string& what) { p.errors += (p.errors.empty() ? "" : "; ") + what; };
    auto number = [&](size_t i, float lo, float hi, float* out) {
        if (i >= w.size()) return false;
        char* end = nullptr;
        const float v = std::strtof(w[i].c_str(), &end);
        if (end == w[i].c_str() || *end || !(v >= lo) || !(v <= hi)) return false;
        *out = v;
        return true;
    };
    // A word of two: true when the next one was one of them.
    auto either = [&](size_t* i, const char* yes, const char* no, bool* out) {
        const std::string next = *i + 1 < w.size() ? w[*i + 1] : std::string();
        if (next != yes && next != no) return error(w[*i] + " takes " + yes + " or " + no), false;
        *out = next == yes;
        ++*i;
        return true;
    };
    for (size_t i = 0; i < w.size(); ++i) {
        const std::string& s = w[i];
        if (s == "on" || s == "off") c.on = s == "on";
        else if (s == "left" || s == "right") c.eye = s == "right";
        else if (s == "wide" || s == "eye") c.wide = s == "wide";
        else if (s == "hud") either(&i, "on", "off", &c.hud);
        else if (s == "menus") either(&i, "screen", "window", &c.menus);
        else if (s == "calm") either(&i, "on", "off", &c.calm);
        else if (s == "edges") either(&i, "on", "off", &c.edges);
        else if (s == "fov") {
            if (number(i + 1, 40, 130, &c.fovDeg)) ++i;
            else error("fov takes degrees across, 40 to 130");
        } else if (s == "hide") {
            ui::Rect r;
            if (i + 1 < w.size() && w[i + 1] == "off") c.hide = {}, ++i;
            else if (number(i + 1, 0, 1, &r.l) && number(i + 2, 0, 1, &r.t) && number(i + 3, 0, 1, &r.r) && number(i + 4, 0, 1, &r.b) && r.l < r.r && r.t < r.b)
                c.hide = r, i += 4;
            else error("hide takes off, or left top right bottom, 0 to 1");
        } else {
            error("\"" + s + "\" is not a word of this file");
        }
    }
    return p;
}

}  // namespace rv::spectator
