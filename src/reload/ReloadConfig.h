#pragma once
// Manual reloads, the hands' words (docs/RELOAD.md "The words"): rubiconvr_reload.txt next to the game's exe, read
// again every 250 ms. No file: the feature is off. Distances are the PLAYER's, in centimetres. The other parts read
// their own words from the same file: `sound` is ReloadSound's, any other unknown word is named in the log.
// Pure (no Windows or game code): reload_flow_selftest.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "reload/HipRack.h"

namespace rv::reload::hands {

inline constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";

inline constexpr float kFlick = 60;  // degrees: `eject flick` without a number

struct Config {
    bool on = false;
    // Where a magazine is taken: at either hip, or anywhere.
    bool anywhere = false;
    float height = 175;              // the player's, for how far the hips are under the eyes
    float hipOut = 20, hipBack = 5;  // each hip from the neck: sideways, behind it
    float hipDown = 0;               // the hips under the neck; 0: from `height` (HipDown)
    float zone = 45;                 // this near the hip takes
    float front = 30;                // no further ahead of the body than this
    float keep = 6;                  // past both by this the hand has left
    // What takes a magazine, and what brings the gun down onto one. The owner, 2026-12-22: "Seems to also just work with grip so
    // let's remove the thumbrest from the equation and just use clever gating". So the grip alone does it all, wherever there is
    // something to take, and is the shoulder weapon's everywhere else. `take thumb`: the thumbrest, as before.
    bool gripOnly = true;
    // ... and what that gate is: a small place around the magazine, and a hand that went there or eyes that are on it (HipReach.h).
    // `grab zone`: any hand within `zone_size`, as until run78.
    bool reaches = true;
    float grab = 12;                 // cm round it
    // The thumb (`take grip`: the grip in its place), seconds.
    float touch = 0.05f;             // a new touch counts after this
    float early = 1.0f;              // a touch this fresh still counts when the hand gets to the hip
    float lift = 0.17f;              // the thumb was off at least this long before a new touch
    float grace = 0.25f;             // the thumb may read off this long and still hold the magazine
    bool arrive = true;              // a RESTING thumb takes one as the hand arrives
    float arriveTime = 0.12f;
    // The grip with it (carry/CarryFlow.h decides whose squeeze it is), seconds.
    float pair = 0.3f;               // thumb and grip this far apart, in either order, are one press
    float after = 0.5f;              // a hand that just had a magazine stows nothing for this long
    // The quick reload: the weapon itself at a hip, grip and thumb held. No bonus.
    float quick = 0.3f;              // s the magazine waits for the push before it goes in by itself; 0: no quick reload
    bool quickPush = true;           // the gun comes down onto the hip's magazine (QuickReload.h); off: a hand at a hip is enough
    float quickReach = 25;           // cm from the gun's well to that magazine
    float quickWay = 5;              // cm the hand pushes down
    bool quickGrip = true;           // it asks for the grip; off: the movement alone is enough (QuickReload.h kBarePush)
    // The magazines at the hips.
    RackWords rack;
    // The magazine in the hand, from the palm: up out of the fist, ahead, and to the hand's inner side while it has a gun.
    float holdUp = 10, holdAhead = 0, holdSide = 5;
    // The magnet.
    float reach = 35;                // from the well's line
    float span = 15;                 // how long that line is, before the well
    float leave = 8;                 // past the reach by this lets go
    float angle = 180;               // degrees: the magazine's most turn from the well's line (180: any)
    float lock = 0.16f;              // s onto the line
    float pullIn = 30;               // cm/s: drawn in by itself
    float back = 0.2f;               // s for the hand to be the player's again
    bool arm = true;                 // the AC's hand goes along (off: only the magazine)
    float turn = 0;                  // degrees that hand turns with it, at most (it holds a gun: 0 keeps the gun's line)
    // The perfect reload.
    float slam = 120;                // cm/s along the well's line, toward it, or more: slammed in; 0: never
    float slamWait = 0.25f;          // s the magnet leaves a hand that still moves the time for it
    float bonus = 0.15f;             // rounds over the magazine's size, a share of it, from the reserve
    // A part-used magazine thrown out on purpose: the gun rolled sharply about its barrel by this much; 0: no way to.
    float flick = 0;
    // The weapon's own parts, for a weapon with a plan (docs/RELOAD-PARTS.md).
    bool parts = true;               // off: every weapon is loaded with its magazine
    bool learn = true;               // off: no reload ever runs by itself so that a weapon's parts can be learned from it
    float partsZone = 14;            // cm beside a part's way in which a hand is on it; more where the plan is not sure
    float gripRoom = 10;             // cm past that in which the hand's grip is the part's, not its shoulder weapon's
    bool slide = true;               // a cover the game lifts off the gun stays on it and is pulled back instead (PartSlide.h)
    float partsWait = 1.5f;          // s until a part nobody comes to shuts by itself (run81: with 4 the gun was dead that long in a fight, 5 times in 15)
    float perfectParts = 1.2f;       // s after the slam in which a part has to be struck shut for the bonus; 0: the slam alone
    float partsHaptics = 1;          // 0..2: the parts' vibrations, on top of `haptics`
    // The rest.
    bool withhold = true;            // an empty weapon's trigger does not reach the game
    bool keepWalk = false;           // the walk goes on as it was while the left thumb is off the stick
    bool hint = true;                // a tick when an empty hand comes to the hip and a magazine is wanted
    float haptics = 1;               // 0..2
    bool log = true;                 // the line a second
    // The stand-ins: a made-up magazine in each arm, wells at the arms' ends.
    bool sim = false;
    int simRounds = 30, simReserve = 150;
    float simRate = 8;               // rounds a second while the trigger is held
};

// The hips under the neck's pivot, cm. A standing person's eyes are at 0.936 and the hip joints at 0.530 of the body's
// height (Drillis and Contini's segment lengths), sitting or standing the same distance apart; the neck's pivot is 14.7
// under the eyes (Genkō's neck model, docs/ROOM-SCALE.md), and a hand at the hip is some 5 over the joint.
inline float HipDown(const Config& c) { return c.hipDown > 0 ? c.hipDown : c.height * (0.936f - 0.530f) - 14.7f - 5.0f; }

struct ConfigParse {
    Config config;
    std::string notes;    // what is in force
    std::string errors;   // words of ours that were not understood
    std::string others;   // words this part does not know
};

namespace detail {
inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out(1);
    for (char ch : line) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '=' || ch == ',') {
            if (!out.back().empty()) out.emplace_back();
        } else {
            out.back() += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
    }
    if (out.back().empty()) out.pop_back();
    return out;
}
inline bool Number(const std::string& s, float* out) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (s.empty() || *end != '\0' || !std::isfinite(v)) return false;
    *out = v;
    return true;
}
}  // namespace detail

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    int lineNo = 0;
    auto add = [](std::string* to, const std::string& what) { *to += (to->empty() ? "" : "; ") + what; };
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {
        {"height", &c.height, 100, 230},     {"zone_size", &c.zone, 5, 100},   {"zone_front", &c.front, -50, 100},
        {"zone_keep", &c.keep, 0, 50},       {"touch", &c.touch, 0, 1},        {"early", &c.early, 0, 10},
        {"lift", &c.lift, 0, 1},             {"grace", &c.grace, 0, 2},        {"arrive_time", &c.arriveTime, 0, 2},
        {"reach", &c.reach, 2, 100},         {"span", &c.span, 0, 100},        {"leave", &c.leave, 0, 100},
        {"angle", &c.angle, 0, 180},         {"lock", &c.lock, 0, 2},          {"pull_in", &c.pullIn, 0, 500},
        {"back", &c.back, 0, 3},             {"turn", &c.turn, 0, 180},        {"haptics", &c.haptics, 0, 2},    {"sim_rate", &c.simRate, 0.1f, 100},
        {"pair", &c.pair, 0, 1},             {"after", &c.after, 0, 3},        {"slam_wait", &c.slamWait, 0, 2},
        {"grab_size", &c.grab, 4, 60},       {"quick_reach", &c.quickReach, 5, 80}, {"quick_push", &c.quickWay, 1, 30},
        {"parts_zone", &c.partsZone, 3, 40}, {"grip_room", &c.gripRoom, 0, 40}, {"parts_wait", &c.partsWait, 1, 60}, {"parts_haptics", &c.partsHaptics, 0, 2},
    };
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"arm", &c.arm}, {"withhold", &c.withhold}, {"keep_walk", &c.keepWalk},
                               {"hint", &c.hint}, {"log", &c.log}, {"sim", &c.sim}, {"learn", &c.learn}, {"slide", &c.slide}};
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        line = line.substr(0, line.find('#'));
        const std::vector<std::string> w = detail::Words(line);
        if (w.empty()) continue;
        const std::string& key = w[0];
        const std::string arg = w.size() == 2 ? w[1] : "";
        const std::string at = "line " + std::to_string(lineNo) + ": ";
        float v = 0, u = 0, t = 0;
        const bool num = w.size() == 2 && detail::Number(arg, &v);
        bool known = false;
        for (const Ranged& n : numbers) {
            if (key != n.word) continue;
            known = true;
            char s[96];
            std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
            if (num && v >= n.lo && v <= n.hi) *n.to = v;
            else add(&r.errors, at + s);
        }
        for (const Switch& s : switches) {
            if (key != s.word) continue;
            known = true;
            if (w.size() == 1 || arg == "on") *s.to = true;
            else if (arg == "off") *s.to = false;
            else add(&r.errors, at + key + " takes on or off");
        }
        if (known) continue;
        if ((key == "on" || key == "off") && w.size() == 1) c.on = key == "on";
        else if (key == "reload" && (arg == "on" || arg == "off")) c.on = arg == "on";
        else if (key == "take" && (arg == "grip" || arg == "thumb")) c.gripOnly = arg == "grip";
        else if (key == "take") add(&r.errors, at + "take takes grip or thumb");
        else if (key == "grab" && (arg == "reach" || arg == "zone")) c.reaches = arg == "reach";
        else if (key == "grab") add(&r.errors, at + "grab takes reach or zone");
        else if (key == "zone" && (arg == "hip" || arg == "any")) c.anywhere = arg == "any";
        else if (key == "zone") add(&r.errors, at + "zone takes hip or any");
        else if (key == "arrive" && (arg == "on" || arg == "off")) c.arrive = arg == "on";
        else if (key == "arrive" && num && v >= 0 && v <= 1) c.arrive = true;  // once a share of the magazine
        else if (key == "arrive") add(&r.errors, at + "arrive takes on or off");
        else if (key == "quick" && (arg == "on" || arg == "off")) c.quick = arg == "on" ? Config{}.quick : 0;
        else if (key == "quick" && num && v >= 0.05f && v <= 3) c.quick = v;
        else if (key == "quick") add(&r.errors, at + "quick takes on, off, or seconds from 0.05 to 3");
        else if (key == "quick_way" && (arg == "push" || arg == "hold")) c.quickPush = arg == "push";
        else if (key == "quick_grip" && (arg == "on" || arg == "off")) c.quickGrip = arg == "on";
        else if (key == "quick_grip") add(&r.errors, at + "quick_grip takes on or off");
        else if (key == "quick_way") add(&r.errors, at + "quick_way takes push or hold");
        else if (key == "rack" && (arg == "need" || arg == "on")) c.rack.show = RackShow::Need;
        else if (key == "rack" && arg == "always") c.rack.show = RackShow::Always;
        else if (key == "rack" && arg == "off") c.rack.show = RackShow::Off;
        else if (key == "rack") add(&r.errors, at + "rack takes need, always or off");
        else if (key == "rack_at" && w.size() == 4 && detail::Number(w[1], &v) && detail::Number(w[2], &u) && detail::Number(w[3], &t) &&
                 v >= 0 && v <= 60 && std::fabs(u) <= 60 && std::fabs(t) <= 60) {
            c.rack.out = v;
            c.rack.lift = u;
            c.rack.ahead = t;
        } else if (key == "rack_at") add(&r.errors, at + "rack_at takes three distances: out, above the hip, ahead of it");
        else if (key == "slam" && (arg == "on" || arg == "off")) c.slam = arg == "on" ? Config{}.slam : 0;
        else if (key == "slam" && num && v >= 20 && v <= 1000) c.slam = v;
        else if (key == "slam") add(&r.errors, at + "slam takes on, off, or cm/s from 20 to 1000");
        else if (key == "parts" && (w.size() == 1 || arg == "on" || arg == "off")) c.parts = arg != "off";
        else if (key == "parts") add(&r.others, key + " " + w[1]);  // the hold's (PartHold.h)
        else if (key == "perfect_parts" && (arg == "on" || arg == "off")) c.perfectParts = arg == "on" ? Config{}.perfectParts : 0;
        else if (key == "perfect_parts" && num && v >= 0.3f && v <= 5) c.perfectParts = v;
        else if (key == "perfect_parts") add(&r.errors, at + "perfect_parts takes on, off, or seconds from 0.3 to 5");
        else if (key == "bonus" && arg == "off") c.bonus = 0;
        else if (key == "bonus" && num && v >= 0 && v <= 0.5f) c.bonus = v;
        else if (key == "bonus") add(&r.errors, at + "bonus takes off, or a share of the magazine from 0 to 0.5");
        else if (key == "eject" && arg == "off") c.flick = 0;
        else if (key == "eject" && arg == "flick") c.flick = kFlick;
        else if (key == "eject" && w.size() == 3 && w[1] == "flick" && detail::Number(w[2], &v) && v >= 20 && v <= 150) c.flick = v;
        else if (key == "eject") add(&r.errors, at + "eject takes off, or flick with degrees from 20 to 150");
        else if (key == "hip" && w.size() == 4 && detail::Number(w[1], &v) && detail::Number(w[2], &u) && detail::Number(w[3], &t) &&
                 v >= 0 && v <= 60 && u >= 0 && u <= 120 && std::fabs(t) <= 50) {
            c.hipOut = v;
            c.hipDown = u;
            c.hipBack = t;
        } else if (key == "hip") add(&r.errors, at + "hip takes three distances: out, down (0: from height), back");
        else if (key == "hold" && (w.size() == 3 || w.size() == 4) && detail::Number(w[1], &v) && detail::Number(w[2], &u) &&
                 (w.size() == 3 || detail::Number(w[3], &t)) && std::fabs(v) <= 50 && std::fabs(u) <= 50 && std::fabs(t) <= 50) {
            c.holdUp = v;
            c.holdAhead = u;
            if (w.size() == 4) c.holdSide = t;
        } else if (key == "hold" && w.size() >= 2 && w[1].find_first_not_of("+-.0123456789") != std::string::npos) {
            add(&r.others, key + " " + w[1]);  // the game side's (AmmoConfig.h)
        } else if (key == "hold") add(&r.errors, at + "hold takes two or three distances, each -50 to 50: up, ahead, to the inner side");
        else if (key == "sim_rounds" && num && v >= 1 && v <= 10000) c.simRounds = static_cast<int>(v);
        else if (key == "sim_reserve" && num && v >= 0 && v <= 100000) c.simReserve = static_cast<int>(v);
        else if (key == "sim_rounds" || key == "sim_reserve") add(&r.errors, at + key + " takes a number of rounds");
        else if (key != "sound" && key != "sound_part" && key != "sounds") add(&r.others, key);
    }
    if (!c.on) {
        r.notes = "off";
        return r;
    }
    char s[1024], more[800], quick[256] = "no quick reload", slam[96] = "no perfect reload", eject[80] = "only an empty one";
    if (c.quick > 0 && !c.quickPush) std::snprintf(quick, sizeof(quick), "a weapon brought to a hip with both is loaded in %g s", c.quick);
    else if (c.quick > 0)
        std::snprintf(quick, sizeof(quick), "a weapon whose well comes within %g cm of a hip's magazine with both held takes it, in with %g cm of push or "
                      "after %g s", c.quickReach, c.quickWay, c.quick);
    if (c.slam > 0) std::snprintf(slam, sizeof(slam), "slammed in at %g cm/s or more: %.0f %% more rounds", c.slam, c.bonus * 100);
    if (c.flick > 0) std::snprintf(eject, sizeof(eject), "an empty one, or a gun rolled %g deg in a flick", c.flick);
    char taken[160] = "the grip alone takes them";
    if (c.gripOnly && c.reaches)
        std::snprintf(taken, sizeof(taken), "the grip alone takes them, within %g cm of one, of a hand that went there or with the eyes on it; every other grip is the shoulder weapon's", c.grab);
    if (!c.gripOnly) std::snprintf(taken, sizeof(taken), "thumb and grip within %g s are one press", c.pair);
    std::snprintf(more, sizeof(more), "; %s, %s%s; %s; thrown out: %s", taken, quick,
                  c.quick > 0 && c.quickPush && !c.quickGrip ? "; an empty weapon pushed down onto it needs no grip" : "", slam, eject);
    std::snprintf(s, sizeof(s),
                  "on; magazines %s (%s), within %g cm, at most %g ahead, height %g (hips %.0f under the neck, %g out, %g back), seen there %s "
                  "(%g out, %g above, %g ahead of the hip); in the hand %g up %g ahead %g inward of the palm; magnet %g cm round %g cm of the well's line, let go %g past it, any turn to %g deg, on in "
                  "%g s, in at %g cm/s, back in %g s, the arm %s; dry trigger %s; walk %s; haptics %g%s",
                  c.anywhere ? "ANYWHERE" : "at the hips", !c.arrive || c.anywhere ? "a new touch only" : "a resting thumb too as the hand comes", c.zone, c.front,
                  c.height, HipDown(c), c.hipOut, c.hipBack,
                  c.rack.show == RackShow::Off ? "never" : c.rack.show == RackShow::Need ? "while one is needed" : "always",
                  c.rack.out, c.rack.lift, c.rack.ahead, c.holdUp, c.holdAhead, c.holdSide, c.reach, c.span, c.leave, c.angle, c.lock,
                  c.pullIn, c.back, c.arm ? "goes along" : "stays", c.withhold ? "withheld" : "passed on",
                  c.keepWalk ? "kept while the left hand reloads" : "stops with the thumb", c.haptics,
                  c.sim ? "; SIM: made-up magazines and wells" : "");
    r.notes = std::string(s) + more;
    if (!c.parts) r.notes += "; the weapon's own parts are the game's (parts off)";
    else if (!c.learn) r.notes += "; no reload runs by itself, also not to learn a weapon's parts (learn off)";
    else {
        char struck[96] = "the slam alone brings the bonus";
        if (c.perfectParts > 0) std::snprintf(struck, sizeof(struck), "the bonus needs them struck shut within %g s as well", c.perfectParts);
        std::snprintf(s, sizeof(s), "; a weapon with a plan is loaded when its parts are shut by hand (%s, %g cm beside them, a grip is theirs %g further, by themselves after %g s, %s, haptics %g)",
                      c.slide ? "a cover is a slide: pulled back and let go" : "a cover is pressed shut", c.partsZone, c.gripRoom, c.partsWait, struck, c.partsHaptics);
        r.notes += s;
    }
    if (c.sim) {
        std::snprintf(s, sizeof(s), " (%d rounds, %d in reserve, %g a second)", c.simRounds, c.simReserve, c.simRate);
        r.notes += s;
    }
    return r;
}

}  // namespace rv::reload::hands
