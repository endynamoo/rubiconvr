#pragma once

// What the AC stands on (docs/LEGS.md): two legs, reverse-joint legs, four legs or a tank's tracks. The game gives each
// kind a skeleton of its own; from the hips up all of them have the same bones with the same names and parents, so the
// chest and the arms (body/VrikFrame.h) are the same for all. This tells the kinds apart for what is not, today only the log.
//
// Pure (no Windows or game code): legs_selftest.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rv::legs {

enum class Kind : uint8_t { Unknown, Two, Reverse, Four, Tank };
inline const char* KindText(Kind k) {
    switch (k) {
        case Kind::Two: return "two legs";
        case Kind::Reverse: return "reverse-joint legs";
        case Kind::Four: return "four legs";
        case Kind::Tank: return "a tank";
        case Kind::Unknown: break;
    }
    return "legs of a kind not known";
}

struct Found {
    Kind kind = Kind::Unknown;
    int part = 0;                                 // the leg part's number out of its helper bones' names (AP_LG_1400_100: 1400); 0: none seen
    const char* by = "no bone or name that tells";  // what told (a constant)
};

// The game's own names (docs/LEGS.md 1). A tank's skeleton has Tank_Height, a reverse joint two thighs to a leg; four legs
// have four thighs, or say so in the skeleton's name (c0100; the AC's own copy of it is c0100_CSSkeleton).
inline Found Find(const std::vector<std::string>& names, const std::string& skeleton) {
    Found f;
    int thighs = 0;
    bool tank = false, reverse = false;
    for (const std::string& n : names) {
        if (n == "Tank_Height") tank = true;
        if (n == "L_Thigh_A" || n == "L_Thigh_B") reverse = true;
        if (n.size() > 6 && n[0] != '_' && n.compare(n.size() - 6, 6, "_Thigh") == 0) ++thighs;
        const size_t at = n.find("_LG_");
        if (!f.part && at != std::string::npos && at + 8 <= n.size()) {
            int number = 0;
            for (size_t i = at + 4; i < at + 8 && number >= 0; ++i) number = n[i] >= '0' && n[i] <= '9' ? number * 10 + (n[i] - '0') : -1;
            if (number > 0) f.part = number;
        }
    }
    const auto called = [&](const char* start) { return skeleton.rfind(start, 0) == 0; };
    const auto is = [&](Kind k, const char* by) {
        f.kind = k;
        f.by = by;
        return f;
    };
    if (tank) return is(Kind::Tank, "its Tank_Height bone");
    if (reverse) return is(Kind::Reverse, "two thighs to a leg");
    if (called("c01")) return is(Kind::Four, "its skeleton's name");
    if (thighs >= 4) return is(Kind::Four, "four thighs");
    if (thighs == 2) return is(Kind::Two, "two thighs");
    if (called("c02")) return is(Kind::Reverse, "its skeleton's name");
    if (called("c03")) return is(Kind::Tank, "its skeleton's name");
    if (called("c0001")) return is(Kind::Two, "its skeleton's name");
    return f;
}

// The kind, from whoever finds the AC (body/AcEyes.cpp), for any thread.
inline std::atomic<uint8_t> g_kind{0};
inline Kind Now() { return static_cast<Kind>(g_kind.load(std::memory_order_relaxed)); }

// ---- The log's one line for each AC ------------------------------------------------------------------------------------

struct Line {
    Found found;
    std::string skeleton;
    int bones = 0;
    bool haveEye = false;
    float eye = 0;           // the camera over the ground, without the head's own movement
    float head = 0;          // the rest pose's head
    float restHips = 0, hips = 0;  // the bone the chest turns at: at rest, and as it stands now (0: not known, not seen)
    std::string noArms;            // why the arms are the game's ("": they are the player's)
    float scale = 0;
};
inline std::string LineText(const Line& l) {
    char s[640], eye[80], hips[48], arms[64];
    if (l.haveEye) std::snprintf(eye, sizeof(eye), "%.2f m up", l.eye);
    else std::snprintf(eye, sizeof(eye), "over its head at rest (how low it stands is seen with the arms alone)");
    if (l.hips > 0) std::snprintf(hips, sizeof(hips), "%.2f m up, %.2f at rest", l.hips, l.restHips);
    else std::snprintf(hips, sizeof(hips), "%.2f m up at rest", l.restHips);
    if (l.noArms.empty()) std::snprintf(arms, sizeof(arms), "the arms are yours, scale %.2f to 1", l.scale);
    else std::snprintf(arms, sizeof(arms), "the arms stay the GAME'S: ");
    std::snprintf(s, sizeof(s), "legs: %s (by %s), leg part %d, skeleton '%.40s' with %d bones; the eyes %s, its head %.2f m at rest; the hips %s; %s",
                  KindText(l.found.kind), l.found.by, l.found.part, l.skeleton.c_str(), l.bones, eye, l.head, hips, arms);
    return s + l.noArms;
}

}  // namespace rv::legs
