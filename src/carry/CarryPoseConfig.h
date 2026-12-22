#pragma once

// The picture's words in rubiconvr_holsters.txt (docs/HOLSTERS.md), next to the game's exe, re-read live: where a stowed
// weapon hangs, and `show`. The hands' words in the same file are read by their own parser (carry/CarryConfig.h): each
// leaves the other's alone (IsPoseWord says which are these). `hip` is the hands' word: the PILOT's hip, in centimetres;
// `place` is the AC's, in metres. Pure: carry_pose_selftest.
//
//   show left|right|both|off            draw that arm's weapon stowed, whatever the hands do (to look at the place)
//   place [left|right] <out> <up> <ahead>   metres from the thigh's joint, in the pelvis' own directions
//   hang [left|right] <pitch> <yaw> <roll>  degrees: the barrel (or blade) down from straight ahead (90: straight down, more:
//                                       leaning back), turned outward about the vertical, its upper side turned outward
//   spread <0..1>                       how much of the leg's own spread at the knee pushes the weapon further out
//   arc <metres>                        how far outward the way to the hand and back bows
//   open <0..1>                         the empty hand's fingers: 0 as the game holds them, 1 as the skeleton's rest pose has them
//   carrier left|right <bone>|off       a second bone below the elbow that goes along in the POSE (docs/HOLSTERS.md: the sword)

#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "body/VrikPlan.h"
#include "carry/CarryTypes.h"

namespace rv::carry {

inline constexpr const wchar_t* kPoseFile = L"rubiconvr_holsters.txt";

struct PoseConfig {
    bool there = false;  // the file is; without it both weapons are in their hands
    bool show[kWeapons] = {};
    float place[kSides][3] = {{1.1f, 0.2f, -0.7f}, {1.1f, 0.2f, -0.7f}};  // out, up, ahead, metres [guess]
    float hang[kSides][3] = {{100, 0, 0}, {100, 0, 0}};                 // pitch, yaw, roll, degrees [guess]
    float spread = 1.0f;
    float arc = 0.6f;
    float open = 0.5f;
    std::string carrier[kWeapons];
    int carrierBone[kWeapons] = {-1, -1};  // its number in the skeleton (FindCarriers)
};

struct PoseConfigParse {
    PoseConfig config;
    std::string notes, errors;
    std::string others;  // words that are not the picture's (the hands', or a slip)
};

inline bool IsPoseWord(std::string_view w) {
    return w == "show" || w == "place" || w == "hang" || w == "spread" || w == "arc" || w == "open" || w == "carrier";
}

// The file's text; `there` is set (the caller found the file).
inline PoseConfigParse ParsePoseConfig(std::string_view text) {
    PoseConfigParse r;
    PoseConfig& c = r.config;
    c.there = true;
    int lineNo = 0;
    auto error = [&](const std::string& what) { r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(lineNo) + ": " + what); };
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (++lineNo == 1 && line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);
        line = line.substr(0, line.find('#'));
        const std::vector<std::string> w = vrik::detail::Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        const std::string arg = w.size() > 1 ? w[1] : "";
        if (!IsPoseWord(key)) {
            r.others += (r.others.empty() ? "" : " ") + key;
            continue;
        }
        const int one = arg == "left" ? 0 : arg == "right" ? 1 : -1;
        if (key == "show") {
            if (w.size() != 2 || (one < 0 && arg != "both" && arg != "off")) {
                error("show takes left, right, both or off");
                continue;
            }
            for (int s = 0; s < kWeapons; ++s) c.show[s] = arg == "both" || s == one;
        } else if (key == "place" || key == "hang") {
            const size_t at = one >= 0 ? 2 : 1;
            const float most = key == "place" ? 8.0f : 180.0f;
            float v[3];
            bool good = w.size() == at + 3;
            for (size_t i = 0; good && i < 3; ++i) good = vrik::detail::Number(w[at + i], &v[i]) && std::fabs(v[i]) <= most;
            if (!good) {
                error(key == "place" ? "place takes metres out, up and ahead (each -8 to 8), after left or right for one side"
                                     : "hang takes degrees of pitch, yaw and roll (each -180 to 180), after left or right for one side");
                continue;
            }
            for (int s = 0; s < kSides; ++s)
                for (int i = 0; i < 3; ++i)
                    if (one < 0 || s == one) (key == "place" ? c.place : c.hang)[s][i] = v[i];
        } else if (key == "carrier") {
            if (w.size() != 3 || one < 0 || w[2].size() > 31) error("carrier takes left or right, then a bone's name or off");
            else c.carrier[one] = w[2] == "off" ? "" : w[2];
        } else {
            const float most = key == "arc" ? 4.0f : 1.0f;
            float v = 0;
            if (w.size() != 2 || !vrik::detail::Number(arg, &v) || v < 0 || v > most) {
                error(key + " takes a number from 0 to " + (key == "arc" ? "4" : "1"));
                continue;
            }
            (key == "arc" ? c.arc : key == "open" ? c.open : c.spread) = v;
        }
    }
    char s[512];
    std::snprintf(s, sizeof(s),
                  "the hips (out, up, ahead): L %g %g %g R %g %g %g m; hanging (pitch, yaw, roll): L %g %g %g R %g %g %g deg; spread %g, arc %g m, "
                  "the empty hand %g open; carrier L %s R %s; show %s",
                  c.place[0][0], c.place[0][1], c.place[0][2], c.place[1][0], c.place[1][1], c.place[1][2], c.hang[0][0], c.hang[0][1], c.hang[0][2], c.hang[1][0],
                  c.hang[1][1], c.hang[1][2], c.spread, c.arc, c.open, c.carrier[0].empty() ? "-" : c.carrier[0].c_str(),
                  c.carrier[1].empty() ? "-" : c.carrier[1].c_str(),
                  c.show[0] && c.show[1] ? "BOTH" : c.show[0] ? "LEFT" : c.show[1] ? "RIGHT" : "off");
    r.notes = s;
    return r;
}

// The carriers' numbers in this skeleton: after each new file and each new skeleton.
inline void FindCarriers(const std::vector<std::string>& bones, PoseConfig* c) {
    for (int w = 0; w < kWeapons; ++w) c->carrierBone[w] = c->carrier[w].empty() ? -1 : vrik::FindBone(bones, c->carrier[w]);
}

}  // namespace rv::carry
