#pragma once

// rubiconvr_aim.txt, next to the game's exe, re-read live (docs/SHOT-AIM.md 4). Pure: shot_aim_selftest.
//   probe                 read-only: one line per shot of the player's, where it went and why
//   aim slots | aim off   the arm weapons' shots along the hands' rays, through the game's per-slot shot matrix
//   aim slots <which ...> only these: left-arm right-arm left-shoulder right-shoulder (a shoulder named here goes to
//                         the reticle)
//   shoulder reticle | shoulder game   both shoulder weapons' shots to where the reticle is seen while nothing is
//                         locked (docs/SHOULDER-AIM.md), whatever `aim` says of the arms; or the game's own aim
//   arms reticle | arms hand   without motion controls (docs/GAMEPAD.md): the arm weapons' shots go where the reticle is seen too, with the shoulders' help;
//                         or along the hands' rays (default)
//   shoulder distance N   metres: where those shots cross the line of sight (20..2000, default 150)
//   shoulder limit N      degrees: the most a shoulder weapon turns off the AC's front (5..90, default 60)
//   assist F N | assist off   an arm's shot that leaves within F degrees of an enemy goes to it, from N degrees on it goes where the
//                         hand points, between the two by a share (docs/AIM-ASSIST.md). `assist on`: 5 12. Default: off
//   assist lead on | off  the shot of a flying enemy goes where the bullet would meet it, or keeps the lead the hand gives (default: off, not
//                         proven in the game yet)
//   assist range N        metres: no enemy further away, but for the lock's own (20..2000, default 400)
//   assist shoulders on | off   with `assist` and `shoulder reticle`: the shoulders' shots go to the enemy under the reticle, else to the lock's
//                         target (default: on; off: the reticle, and the game's own aim while something is locked)
//   shoulder lead on | off      those go where the shell will meet the enemy: nobody leads with the head (default: on)
//   bend muzzle | flight | off   where an arm's shot gets that help (docs/AIM-ASSIST.md 7): at the muzzle, all at once (default); on the bullet's way, the
//                         shot leaving exactly along the barrel (to be tried); or nowhere. The shoulders: always at the muzzle
//   bend probe | bend probe off   read-only: the bullets are followed and what `bend flight` would do with them is said, nothing of theirs is written
//   test N                the writer's own proof, no hands needed: those weapons fire N degrees up, ahead of the
//                         AC, wherever they point (1..80; 0: off)
// `#` starts a comment. Default: nothing.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "aim/AimAssist.h"
#include "aim/ReticleRay.h"

namespace rv::shots {

inline constexpr const wchar_t* kFile = L"rubiconvr_aim.txt";

enum class BendBy { Muzzle, Flight, Off };

struct Config {
    bool probe = false;
    bool slot[4] = {};  // which slots we aim, in the game's order (bridge/AimObjects.h)
    float testDeg = 0;
    bool armsLook = false;    // `arms reticle`
    ReticleSettings reticle;  // the shoulders', and the arms' with `arms reticle`
    AssistSettings assist;    // the arms', and the shoulders' but for the lead
    bool assistShoulders = true, shoulderLead = true;
    BendBy bend = BendBy::Muzzle;  // the arms'
    bool bendProbe = false;
    bool Follows() const { return !armsLook && (Assists(0) || Assists(1)) && (bend == BendBy::Flight || bendProbe); }  // the arms' bullets are watched on their way
    bool Shoulders() const { return slot[2] || slot[3]; }
    bool ArmsLook() const { return armsLook && (slot[0] || slot[1]); }
    bool Assists(int s) const { return assist.on && slot[s] && !(testDeg > 0) && (s < 2 || assistShoulders); }
    bool Assists() const { return Assists(0) || Assists(1) || Assists(2) || Assists(3); }
    bool Slots() const { return slot[0] || slot[1] || slot[2] || slot[3]; }
    bool Any() const { return probe || Slots(); }
};

inline constexpr const char* kSlotWords[4] = {"left-arm", "right-arm", "left-shoulder", "right-shoulder"};

struct ConfigParse {
    Config config;
    std::string notes;   // what it asks for, one line
    std::string errors;  // what was not understood
};

inline ConfigParse ParseConfig(const std::string& text) {
    ConfigParse r;
    Config& c = r.config;
    std::istringstream in(text);
    std::string line;
    int no = 0, shoulders = -1;  // -1: `aim` decides; 0 the game's; 1 the reticle
    auto error = [&](const std::string& what) {
        r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(no) + ": " + what);
    };
    while (std::getline(in, line)) {
        ++no;
        if (no == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) {
            for (char& ch : s)
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            w.push_back(s);
        }
        if (w.empty()) continue;
        if (w[0] == "probe" && w.size() == 1) {
            c.probe = true;
        } else if (w[0] == "off" && w.size() == 1) {
            c = Config{};
            shoulders = -1;
        } else if (w[0] == "aim" && w.size() == 2 && w[1] == "off") {
            for (bool& s : c.slot) s = false;
        } else if (w[0] == "aim" && w.size() >= 2 && w[1] == "slots") {
            bool want[4] = {w.size() == 2, w.size() == 2, false, false}, known = true;
            for (size_t i = 2; i < w.size(); ++i) {
                int at = -1;
                for (int s = 0; s < 4; ++s)
                    if (w[i] == kSlotWords[s]) at = s;
                if (at < 0) {
                    error("'" + w[i] + "' is no slot: left-arm right-arm left-shoulder right-shoulder");
                    known = false;
                    break;
                }
                want[at] = true;
            }
            if (known)
                for (int s = 0; s < 4; ++s) c.slot[s] = want[s];
        } else if (w[0] == "aim" && w.size() == 2 && (w[1] == "point" || w[1] == "bullet")) {
            error("aim " + w[1] + " is not built (docs/SHOT-AIM.md 1): aim slots");
        } else if (w[0] == "aim") {
            error("aim takes slots or off");
        } else if (w[0] == "arms" && w.size() == 2 && (w[1] == "reticle" || w[1] == "hand")) {
            c.armsLook = w[1] == "reticle";
        } else if (w[0] == "arms") {
            error("arms takes reticle or hand");
        } else if (w[0] == "shoulder" && w.size() == 2 && (w[1] == "reticle" || w[1] == "game")) {
            shoulders = w[1] == "reticle" ? 1 : 0;
        } else if (w[0] == "shoulder" && w.size() == 3 && (w[1] == "distance" || w[1] == "limit")) {
            const bool distance = w[1] == "distance";
            const float least = distance ? 20.0f : 5.0f, most = distance ? 2000.0f : 90.0f;
            char* end = nullptr;
            const float v = std::strtof(w[2].c_str(), &end);
            if (end == w[2].c_str() || *end || !(v >= least && v <= most)) error(distance ? "shoulder distance takes metres from 20 to 2000" : "shoulder limit takes degrees from 5 to 90");
            else (distance ? c.reticle.distanceM : c.reticle.limitDeg) = v;
        } else if (w[0] == "shoulder" && w.size() == 3 && w[1] == "lead" && (w[2] == "on" || w[2] == "off")) {
            c.shoulderLead = w[2] == "on";
        } else if (w[0] == "shoulder") {
            error("shoulder takes reticle, game, distance N, limit N, lead on or lead off");
        } else if (w[0] == "assist" && w.size() == 2 && (w[1] == "on" || w[1] == "off")) {
            c.assist.on = w[1] == "on";
        } else if (w[0] == "assist" && w.size() == 3 && w[1] == "lead" && (w[2] == "on" || w[2] == "off")) {
            c.assist.lead = w[2] == "on";
        } else if (w[0] == "assist" && w.size() == 3 && w[1] == "shoulders" && (w[2] == "on" || w[2] == "off")) {
            c.assistShoulders = w[2] == "on";
        } else if (w[0] == "assist") {
            float v[2] = {};
            const bool range = w.size() == 3 && w[1] == "range";
            bool good = w.size() == 3;
            for (size_t i = range ? 2 : 1; good && i < 3; ++i) {
                char* end = nullptr;
                v[i - 1] = std::strtof(w[i].c_str(), &end);
                good = end != w[i].c_str() && !*end && std::isfinite(v[i - 1]);
            }
            if (range) {
                if (!good || !(v[1] >= 20 && v[1] <= 2000)) error("assist range takes metres from 20 to 2000");
                else c.assist.rangeM = v[1];
            } else if (!good || !(v[0] >= 0 && v[0] < v[1] && v[1] <= kAssistMostDeg)) {
                error("assist takes on, off, lead on, lead off, shoulders on, shoulders off, range N, or two angles, the smaller first, up to 45 degrees");
            } else {
                c.assist.on = true;
                c.assist.fullDeg = v[0];
                c.assist.noneDeg = v[1];
            }
        } else if (w[0] == "bend" && w.size() == 2 && (w[1] == "muzzle" || w[1] == "flight" || w[1] == "off")) {
            c.bend = w[1] == "muzzle" ? BendBy::Muzzle : w[1] == "flight" ? BendBy::Flight : BendBy::Off;
        } else if (w[0] == "bend" && w.size() >= 2 && w.size() <= 3 && w[1] == "probe" && (w.size() == 2 || w[2] == "on" || w[2] == "off")) {
            c.bendProbe = w.size() == 2 || w[2] == "on";
        } else if (w[0] == "bend") {
            error("bend takes muzzle, flight, off, probe or probe off");
        } else if (w[0] == "test") {
            char* end = nullptr;
            const float v = w.size() == 2 ? std::strtof(w[1].c_str(), &end) : -1;
            if (!end || *end || !(v >= 0 && v <= 80)) error("test takes degrees from 0 to 80");
            else c.testDeg = v;
        } else {
            error("'" + w[0] + "' is not a setting");
        }
    }
    if (shoulders >= 0) c.slot[2] = c.slot[3] = shoulders == 1;
    if (c.probe) r.notes = "probe";
    if (c.Slots()) {
        std::string who;
        for (int s = 0; s < 4; ++s)
            if (c.slot[s]) who += std::string(" ") + kSlotWords[s];
        char s[160];
        if (c.testDeg > 0) std::snprintf(s, sizeof(s), "aim slots%s, TEST: %.0f deg up", who.c_str(), c.testDeg);
        else if (!c.Shoulders()) std::snprintf(s, sizeof(s), "aim slots%s, the arms along the hands' rays", who.c_str());
        else std::snprintf(s, sizeof(s), "aim slots%s, the shoulders to the reticle (%.0f m, at most %.0f deg)", who.c_str(), c.reticle.distanceM, c.reticle.limitDeg);
        r.notes += (r.notes.empty() ? "" : " + ") + std::string(s);
        if (c.ArmsLook()) r.notes += ", THE ARMS TOO: without motion controls";
    }
    if (c.assist.on) {
        char s[400];
        if (!c.Slots()) std::snprintf(s, sizeof(s), "assist (NOTHING to help: it needs `aim slots` or `shoulder reticle`)");
        else
            std::snprintf(s, sizeof(s), "ASSIST: onto an enemy within %.1f deg, no help from %.1f deg on, enemies up to %.0f m, %s; %s%s", c.assist.fullDeg, c.assist.noneDeg, c.assist.rangeM,
                          c.assist.lead ? "with a LEAD" : "no lead but the hand's own", !c.Shoulders() ? "the shoulders are the game's" : !c.assistShoulders ? "the shoulders get none"
                          : "the shoulders by the reticle, and to the lock's target when nobody is under it", !c.Shoulders() || !c.assistShoulders ? "" : c.shoulderLead ? ", LED" : ", not led");
        r.notes += (r.notes.empty() ? "" : ", ") + std::string(s);
        if (c.slot[0] || c.slot[1])
            r.notes += c.bend == BendBy::Flight ? "; the arms' shots leave ALONG THE BARREL and are helped ON THEIR WAY (bend flight)" : c.bend == BendBy::Off ? "; the arms' shots get NO help (bend off)" : "; the arms' shots are bent at the muzzle";
        if (c.Follows() && c.bend != BendBy::Flight) r.notes += "; their bullets are watched (bend probe, read-only)";
    }
    if (r.notes.empty()) r.notes = "nothing (off)";
    return r;
}

}  // namespace rv::shots
