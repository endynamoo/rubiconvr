#pragma once
// The director's words (docs/DIRECTOR.md): rubiconvr_director.txt next to the game's exe, read again every 250 ms.
// No file: the director is off and every part of the mod decides as it did before.
// Pure (no Windows or game code): director_selftest.
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "camwrite/CamMath.h"
#include "director/Director.h"
#include "reload/ReloadConfig.h"

namespace rv::director {

inline constexpr const wchar_t* kFile = L"rubiconvr_director.txt";

struct Config {
    bool on = false;      // it decides
    bool watch = false;   // it only says what it would decide: the state log, nothing changed
    Times times;
    bool chase = true;    // the chase camera's word counts (off: the old rule, 3 m moved)
    float sameM = 1.5f;   // the camera the game wrote is the chase camera's when it is this near it ...
    float sameDeg = 8;    // ... and turned this little from it; plus twice what the chase camera moved in that frame
    bool log = true;      // how it goes in play, every 30 s
    bool Runs() const { return on || watch; }
};

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    struct Ms {
        const char* word;
        uint32_t* to;
        float lo, hi;
    };
    const Ms times[] = {{"cut", &c.times.cutMs, 0, 1000},     {"back", &c.times.backMs, 0, 5000},   {"old", &c.times.backOldMs, 0, 20000},
                        {"quiet", &c.times.quietMs, 100, 2000}, {"pause", &c.times.pauseMs, 0, 60000}, {"wreck", &c.times.wreckMs, 0, 60000},
                        {"doubt", &c.times.doubtMs, 100, 60000}};
    const auto bad = [&](const std::string& what) { r.errors += (r.errors.empty() ? "" : "; ") + what; };
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        const std::vector<std::string> w = reload::hands::detail::Words(line.substr(0, line.find('#')));
        const size_t n = w.size();
        if (!n) continue;
        const std::string k = w[0], v = n > 1 ? w[1] : "";
        const auto number = [&](size_t i, float lo, float hi, float* out) {
            float f = 0;
            if (i >= n || !reload::hands::detail::Number(w[i], &f) || !(f >= lo && f <= hi)) return false;
            *out = f;
            return true;
        };
        bool known = false;
        for (const Ms& t : times) {
            if (k != t.word) continue;
            known = true;
            float f = 0;
            if (n == 2 && number(1, t.lo, t.hi, &f)) *t.to = static_cast<uint32_t>(f);
            else bad(k + " takes milliseconds from " + std::to_string(static_cast<int>(t.lo)) + " to " + std::to_string(static_cast<int>(t.hi)));
        }
        if (known) continue;
        const bool yes = n == 2 && v == "on", no = n == 2 && v == "off";
        if (k == "on" && n == 1) c.on = true, c.watch = false;
        else if (k == "off" && n == 1) c.on = c.watch = false;
        else if (k == "watch" && n == 1) c.on = false, c.watch = true;
        else if (k == "chase" && (yes || no)) c.chase = yes;
        else if (k == "log" && (yes || no)) c.log = yes;
        else if (k == "same") {
            if (!(n == 3 && number(1, 0.01f, 50, &c.sameM) && number(2, 0.1f, 90, &c.sameDeg))) bad("same takes metres and degrees");
        } else bad("\"" + k + "\" is not a word, or not with that");
    }
    if (!c.Runs()) {
        r.notes = "off";
        return r;
    }
    char s[400];
    std::snprintf(s, sizeof(s),
                  "%s; the view let go %u ms after play's signs end and taken %u ms after they are back; %s; the head stays %u ms on "
                  "the wreck; a stop without Menu is a pause for %u ms",
                  c.watch ? "WATCH: it says what it would do and changes nothing" : "on", c.times.cutMs, c.times.backMs,
                  c.chase ? "the chase camera has a vote" : "the chase camera has NO vote (the old rule: 3 m moved)", c.times.wreckMs, c.times.pauseMs);
    r.notes = s;
    return r;
}

// ---- Is the camera the game wrote its chase camera's? -----------------------------------------------------------

inline float DegBetween(camwrite::V3 a, camwrite::V3 b) {
    const float d = camwrite::Dot(a, b);
    return std::acos(d > 1 ? 1.0f : d < -1 ? -1.0f : d) * 57.29578f;
}

// Both read at the same camera write. The chase camera is worked out in the same frame a moment before it is written, or
// a frame apart: what it moved since the look before says how much that can be.
struct SameCam {
    float offM = 0, offDeg = 0;  // the last look's, for the log
    bool have = false;
    camwrite::CamPose last;
    Tri Look(const camwrite::CamPose& game, const camwrite::CamPose& chase, const Config& c) {
        const float stepM = have ? camwrite::Len(chase.pos - last.pos) : 0, stepDeg = have ? DegBetween(chase.fwd, last.fwd) : 0;
        last = chase;
        have = true;
        offM = camwrite::Len(game.pos - chase.pos);
        offDeg = std::fmax(DegBetween(game.fwd, chase.fwd), DegBetween(game.up, chase.up));
        // A cut of the chase camera itself is no reason to call another camera the same.
        const float moreM = stepM < 10 ? 2 * stepM : 0, moreDeg = stepDeg < 20 ? 2 * stepDeg : 0;
        return Of(offM <= c.sameM + moreM && offDeg <= c.sameDeg + moreDeg);
    }
};

}  // namespace rv::director
