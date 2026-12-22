#pragma once
// The sword's push, its words (docs/SWORD-PUSH.md): rubiconvr_sword_push.txt next to the game's exe, read again every
// 250 ms. No file: off, and nothing here reads or writes anything of the game's.
// Pure (no Windows or game code): sword_push_selftest.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::swordpush {

inline constexpr const wchar_t* kFile = L"rubiconvr_sword_push.txt";

// How the AC is moved.
enum class Way : uint8_t {
    Velocity,  // a velocity the game adds to the AC's own, frame by frame (bridge/MoveObjects.h, Channel::Add)
    Carry,     // the game's own "carried along": the speed stays the AC's, and the game slows it down (Channel::Carry)
    Boost,     // the game's own quick boost, through the VR pad (push/PushPad.h)
};
inline const char* WayText(Way w) { return w == Way::Velocity ? "velocity" : w == Way::Carry ? "carry" : "boost"; }

struct Pair {
    float least = 0, most = 0;  // at min_speed, and at full_speed or more
    float At(float strength) const { return least + (most - least) * strength; }
};

// Why these numbers: docs/SWORD-PUSH.md "The numbers". Metres and seconds of the game's.
struct Config {
    bool on = false;
    bool sim = false;    // says what it would do; moves nothing
    bool log = true;     // a line for each swing (off: only what goes wrong)
    bool weapons = false;  // read-only, once: every weapon of the game with its type and its name, into the log
    bool probe = false;  // read-only: which numbers of the game's are the AC's velocity and "on the ground"
    Way way = Way::Velocity;
    Pair ground{4, 8};           // how far a swing pushes on the ground
    Pair air{14, 30};            // ... and in the air
    Pair groundTime{0.15f, 0.25f};
    Pair airTime{0.25f, 0.40f};
    float reach = 90;            // an enemy further off is none to push at
    float stopShort = 5.5f;      // from the AC's middle to the enemy's hull
    // The magnet: an enemy so near is reached by every swing, and the swing lands there.
    bool magnet = true;
    bool meet = true;            // ... it lands as the AC arrives, wherever the blade is
    Pair magnetGround{50, 70};   // metres to its hull, for a light and a hard swing
    Pair magnetAir{70, 90};
    Pair magnetSpeed{120, 220};  // m/s at the start of the way
    float minSpeed = 40;         // the sword's tip, m/s: the slowest swing that pushes (it counts one from 45)
    float fullSpeed = 130;       // ... and one that gets the most
    float cooldown = 0.35f;      // seconds from one push to the next
    float cone = 35;             // degrees from the reticle to an enemy's hull: further off it is not meant
    float free = 0.5f;           // with nobody to push at, this much of the distance, straight ahead; 0: none
    float most = 220;            // m/s: never more than this is added
    float quickRoom = 40;        // `way boost`: a quick boost needs this much room before the enemy
    bool Any() const { return on || probe || weapons; }
};

struct ConfigParse {
    Config config;
    std::string notes;   // what is in force
    std::string errors;  // lines that were not understood
};

inline ConfigParse ParseConfig(std::string_view text) {
    ConfigParse r;
    Config& c = r.config;
    c.on = true;  // the file is there
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    struct Ranged {
        const char* word;
        float* to;
        float lo, hi;
    };
    const Ranged numbers[] = {
        {"reach", &c.reach, 5, 500},         {"stop_short", &c.stopShort, 2, 60}, {"min_speed", &c.minSpeed, 5, 1000},
        {"full_speed", &c.fullSpeed, 6, 2000}, {"cooldown", &c.cooldown, 0, 5},   {"cone", &c.cone, 5, 90},
        {"free", &c.free, 0, 1},             {"most", &c.most, 10, 300},          {"quick_room", &c.quickRoom, 0, 200},
    };
    struct Paired {
        const char* word;
        Pair* to;
        float lo, hi;
    };
    const Paired pairs[] = {{"ground", &c.ground, 0, 60},
                            {"air", &c.air, 0, 150},
                            {"ground_time", &c.groundTime, 0.05f, 1.5f},
                            {"air_time", &c.airTime, 0.05f, 1.5f},
                            {"magnet_ground", &c.magnetGround, 0, 200},
                            {"magnet_air", &c.magnetAir, 0, 200},
                            {"magnet_speed", &c.magnetSpeed, 20, 300}};
    struct Switch {
        const char* word;
        bool* to;
    };
    const Switch switches[] = {{"sim", &c.sim}, {"log", &c.log}, {"probe", &c.probe}, {"weapons", &c.weapons}, {"magnet", &c.magnet}, {"meet", &c.meet}};
    auto number = [](const std::string& s, float* out) {
        char* end = nullptr;
        const float v = std::strtof(s.c_str(), &end);
        if (s.empty() || *end || !std::isfinite(v)) return false;
        *out = v;
        return true;
    };
    for (int lineNo = 1; !text.empty(); ++lineNo) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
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
        auto wrong = [&](const std::string& what) {
            r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(lineNo) + ": " + what;
        };
        char s[120];
        bool known = false;
        for (const Ranged& n : numbers) {
            if (w[0] != n.word) continue;
            known = true;
            float v = 0;
            std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
            if (w.size() == 2 && number(w[1], &v) && v >= n.lo && v <= n.hi) *n.to = v;
            else wrong(s);
        }
        for (const Paired& n : pairs) {
            if (w[0] != n.word) continue;
            known = true;
            float a = 0, b = 0;
            const bool one = w.size() == 2 && number(w[1], &a);
            const bool two = w.size() == 3 && number(w[1], &a) && number(w[2], &b);
            if (one) b = a;
            std::snprintf(s, sizeof(s), "%s takes one number, or a light and a hard swing's, from %g to %g", n.word, n.lo, n.hi);
            if ((one || two) && a >= n.lo && b >= a && b <= n.hi) *n.to = {a, b};
            else wrong(s);
        }
        for (const Switch& n : switches) {
            if (w[0] != n.word) continue;
            known = true;
            if (w.size() == 1 || (w.size() == 2 && w[1] == "on")) *n.to = true;
            else if (w.size() == 2 && w[1] == "off") *n.to = false;
            else wrong(w[0] + " takes on or off");
        }
        if (known) continue;
        if ((w[0] == "on" || w[0] == "off") && w.size() == 1) c.on = w[0] == "on";
        else if (w[0] == "way" && w.size() == 2 && w[1] == "velocity") c.way = Way::Velocity;
        else if (w[0] == "way" && w.size() == 2 && w[1] == "carry") c.way = Way::Carry;
        else if (w[0] == "way" && w.size() == 2 && w[1] == "boost") c.way = Way::Boost;
        else if (w[0] == "way") wrong("way takes velocity, carry or boost");
        else wrong("'" + w[0] + "' is no word of the push");
    }
    if (c.fullSpeed < c.minSpeed + 1) {
        c.fullSpeed = c.minSpeed + 1;
        r.errors += (r.errors.empty() ? "" : "; ") + std::string("full_speed is over min_speed: ") + std::to_string(static_cast<int>(c.fullSpeed));
    }
    char s[1200], pull[300] = "NO magnet";
    if (c.magnet && c.way == Way::Velocity)
        std::snprintf(pull, sizeof(pull), "the MAGNET: an enemy within %g to %g m on the ground, %g to %g in the air, is reached, from %g to %g m/s%s",
                      c.magnetGround.least, c.magnetGround.most, c.magnetAir.least, c.magnetAir.most, c.magnetSpeed.least, c.magnetSpeed.most,
                      c.meet ? ", and the swing lands there" : ", but only the blade's own sweep hits");
    std::snprintf(s, sizeof(s),
                  "%s%s; way %s; a swing from %g m/s of the tip to %g; at the enemy within %g deg of the reticle, or the locked one; %s; else (within %g m) it "
                  "pushes %g to %g m in %g to %g s on the ground, %g to %g m in %g to %g s in the air; at most %g m/s; stops %g m from it; with "
                  "nobody there %g of it straight ahead; again after %g s%s%s",
                  c.on ? "on" : "off", c.sim ? ", SIM: nothing is moved" : "", WayText(c.way), c.minSpeed, c.fullSpeed, c.cone, pull, c.reach, c.ground.least,
                  c.ground.most, c.groundTime.least, c.groundTime.most, c.air.least, c.air.most, c.airTime.least, c.airTime.most, c.most, c.stopShort, c.free,
                  c.cooldown, c.probe ? "; PROBE: read-only" : "", c.log ? "" : "; no line for each swing");
    r.notes = c.on ? s : c.probe ? "off, but for the PROBE: read-only" : "off";
    return r;
}

}  // namespace rv::swordpush
