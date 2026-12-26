#pragma once
// The game's sword in the pilot's hand (docs/GAME-SWORD.md): its file, its words and its rule. The blade's own parts do
// the rest (BladeFlow.h the switch and the swing, BladeHits, BladeDraw, BladeSound): the sword is the blade by other rules.
//
//   rubiconvr_sword.txt   next to the game's exe, read again every 250 ms. While it is there and does not say `off`, all
//                         parts of the blade read it instead of rubiconvr_blade.txt, on top of kPreset below.
//
// `rules contact` (the owner, 2026-12-26: "contact should make damage but it should take a threshold of force. Perhaps this calls
// for a DOT effect and `up time` drain. Currently, it has a timer cool down, but these change will fix that and remove it"):
// being out costs energy, a share each second, and more while the blade burns in an enemy (Upkeep.h). Swing as often as you
// like; nothing heats, nothing is owed when it goes in. What cuts is how fast the blade meets the enemy (BladeSweep.h Touch).
//
// `rules swing` (the owner, 2026-12-22; the rule until then): the pull only brings the sword out, and costs nothing; another puts
// it away, and still nothing. The first real swing pays for the attack, once. After the last swing, or when none follows for `wait`
// seconds, or when it is put away after a swing, it is used up: it goes, and the weapon is overheated as the game's own
// attack leaves it. The game then cools it by itself. All of class Rule and class Cooler below is that rule's.
//
// Pure (no Windows or game code): game_sword_selftest.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace rv::blade::sword {

inline constexpr const wchar_t* kFile = L"rubiconvr_sword.txt";

// What the sword is without a word in its file, in the blade's own words and ours. Every line ends in a line break: the
// parsers count these lines away (LinesBefore), so an error names the line of the file. The numbers of the first one and why:
// docs/GAME-SWORD.md "The numbers".
inline constexpr char kPreset[] =
    "sword\n"
    "rules contact\n"
    "colour 3CDCA0\n"    // its looks: as below
    "shape flame\n"
    "length 8\n"
    "width 1.1\n"
    "root 1.2 0.5 -0.6\n"
    "slash_hold off\n"
    "drain 0.08\n"       // of the whole energy a second: 12.5 s from full
    "drain_burn 0.08\n"  // ... and as much again while it burns in an enemy
    "ignite 0\n"
    "enough 0.2\n"       // so much must be there to draw it: after running dry it has that 0.1 s after the game gives any back
    "lunge 150\n"        // energy units for each lunge of a swing or a stab
    "swing_from 55\n"
    "swing_sweep 6\n"
    "swing_rest 0.25\n"
    "stab on\n"
    "hits kill\n"
    "slowmo on\n"
    "damage 5\n"
    "contact 0.65\n"     // of a full swing: the hardest contact through the middle
    "contact_from 50\n"  // m/s into the enemy: walking reaches 36, a boost 80 to 100
    "contact_full 120\n"
    "contact_rest 0.5\n" // s out of a body before a contact cuts it anew
    "burn 0.5\n"         // of a full swing a second, held through the middle
    "again 0.2\n";
// `rules swing`: what it was until 2026-12-26, to the letter.
inline constexpr char kPresetSwing[] =
    "sword\n"
    "colour 3CDCA0\n"    // the game's green, from the run65 recording
    "shape flame\n"
    "length 8\n"         // [guess], as the next: from one picture
    "width 1.1\n"
    "root 1.2 0.5 -0.6\n"
    "slash_hold off\n"   // no pull reaches the game: its attack starts at a swing or not at all
    "drain 0\n"
    "ignite 0\n"
    "swing_from 55\n"    // a swing is paid for: hands at rest reached 28 (run65); with 45 and 2 m half strokes counted (run66)
    "swing_sweep 6\n"
    "swing_rest 0.25\n"  // the way back is no second swing (BladeFlow.h, run66)
    "stab on\n"         // the hand drives it ahead along itself: a swing like another (BladeFlow.h)
    "swing_wait 0.6\n"   // after the last swing: if it was the wind-up, the cut still comes, and is part of it
    "hits kill\n"
    "slowmo on\n"        // the world slows for 1.5 s at a kill (KillSlow.h; the owner, run82: good)
    "damage 5\n"        // 5000 AP for a full swing: with 1 the boss of run81 (22796 AP) lost 638 and 467
    "burn 0\n"           // held in an enemy without a swing it does nothing
    "again 0.2\n";       // both swings may hit the same enemy, one right after the other
inline constexpr int CountLines(const char* s) {
    int n = 0;
    for (; *s; ++s) n += *s == '\n' ? 1 : 0;
    return n;
}
inline constexpr int kPresetLines = CountLines(kPreset), kPresetSwingLines = CountLines(kPresetSwing);

// How long an overheated weapon waits before it cools [live, run64 and run65: 1.50 s at each of six attacks]. How fast it
// then cools is the weapon's own (282 a second for the pulse blade).
inline constexpr float kHeatWait = 1.5f;
inline constexpr float kStrokeMost = 2.0f;  // s: the last swing cuts to its end (with `swing_wait`), and no longer than this

inline constexpr int kKindFirst = 2000, kKindLast = 2009;  // the melee weapons' kinds: an id's first four figures (BladeWeapon.h)
inline constexpr int kPulseBlade = 2001;

struct Config {
    // The kinds that are swung; every other melee weapon keeps the game's own attack.
    uint32_t kinds = 1u << (kPulseBlade - kKindFirst);
    bool Swings(int kind) const { return kind >= kKindFirst && kind <= kKindLast && (kinds >> (kind - kKindFirst) & 1); }
    bool on = false;
    bool contact = false;     // `rules contact`; the numbers from here to `gameAttack` are `rules swing`'s
    int swings = 1;           // for one payment (the owner, after run66: "count should just be one for now"; it was 2)
    float wait = 3.0f;        // s after a swing for the next one
    bool payAtHit = false;    // `pay hit`: a swing through the air is free
    float price = 279.0f;     // energy units, once: what the game's attack took each time [live, run65: 278.9]
    bool cool = true;         // overheat the weapon at the end
    float heatWait = kHeatWait;
    bool gameAttack = false;  // `attack game`: the swing also starts the game's own attack, which pays for itself
    bool forearm = true;      // `mount forearm`: along the forearm, as the game's; else along the barrel
};

struct Parse {
    Config config;
    std::string errors;
};

namespace detail {
// The next word of `line`, small letters, "" at its end.
inline std::string Word(std::string_view* line) {
    auto gap = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '=' || c == ','; };
    while (!line->empty() && gap(line->front())) line->remove_prefix(1);
    std::string w;
    while (!line->empty() && !gap(line->front())) {
        const char c = line->front();
        w += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        line->remove_prefix(1);
    }
    return w;
}
// Each line's words up to three, comments left out.
template <class F>
void Lines(std::string_view text, F&& f) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    for (int n = 1; !text.empty(); ++n) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        line = line.substr(0, line.find('#'));
        const std::string a = Word(&line), b = Word(&line), c = Word(&line);
        if (!a.empty()) f(n, a, b, c);
    }
}
}  // namespace detail

// The words of this part (the others are the blade's: BladeConfig.h, BladeDrawConfig.h, HitsConfig.h, BladeSynth.h).
inline bool Owns(const std::string& word) {
    for (const char* w : {"sword", "rules", "swings", "wait", "pay", "price", "cool", "cool_wait", "attack", "mount", "kind"})
        if (word == w) return true;
    return false;
}

// `off` as the last word on it.
inline bool SaysOff(std::string_view text) {
    bool off = false;
    detail::Lines(text, [&](int, const std::string& a, const std::string& b, const std::string&) {
        if ((a == "on" || a == "off") && b.empty()) off = a == "off";
    });
    return off;
}

// The last word on the rules is `rules swing`.
inline bool SaysSwing(std::string_view text) {
    bool swing = false;
    detail::Lines(text, [&](int, const std::string& a, const std::string& b, const std::string& c) {
        if (a == "rules" && c.empty() && (b == "swing" || b == "contact")) swing = b == "swing";
    });
    return swing;
}

// The text all parts of the blade go by. False: neither file is there.
inline bool Effective(bool haveSword, const std::string& swordText, bool haveBlade, const std::string& bladeText, std::string* out) {
    if (haveSword && !SaysOff(swordText)) {
        std::string_view s = swordText;
        if (s.substr(0, 3) == "\xEF\xBB\xBF") s.remove_prefix(3);  // the mark belongs at a file's start only
        *out = SaysSwing(s) ? kPresetSwing : kPreset;
        out->append(s);
        return true;
    }
    *out = haveBlade ? bladeText : "";
    return haveBlade;
}
// Without the preset: for a parser that has no word in it and counts lines by itself (the sound's).
inline std::string_view OwnText(std::string_view text) {
    for (const std::string_view p : {std::string_view(kPreset), std::string_view(kPresetSwing)})
        if (text.substr(0, p.size()) == p) return text.substr(p.size());
    return text;
}
// The preset's lines in front of such a text; 0: it is the blade's file.
inline int LinesBefore(std::string_view text) {
    return text.substr(0, sizeof(kPreset) - 1) == kPreset ? kPresetLines : text.substr(0, sizeof(kPresetSwing) - 1) == kPresetSwing ? kPresetSwingLines : 0;
}

inline Parse ParseWords(std::string_view text) {
    Parse r;
    Config& c = r.config;
    const int before = LinesBefore(text);
    std::string idle;  // words of the other rule
    detail::Lines(text, [&](int n, const std::string& a, const std::string& b, const std::string& extra) {
        if (!Owns(a)) return;
        for (const char* w : {"swings", "wait", "pay", "price", "cool", "cool_wait", "attack"})
            if (n > before && a == w) idle += (idle.empty() ? "" : ", ") + a;
        char* end = nullptr;
        const float v = std::strtof(b.c_str(), &end);
        const bool num = !b.empty() && !*end && std::isfinite(v) && extra.empty();
        auto wrong = [&](const char* what) {
            r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(n - before) + ": " + what;
        };
        if (a == "sword") c.on = b != "off";
        else if (a == "rules" && extra.empty() && (b == "contact" || b == "swing")) c.contact = b == "contact";
        else if (a == "rules") wrong("rules takes contact or swing");
        else if (a == "swings" && num && v >= 1 && v <= 20 && v == std::floor(v)) c.swings = static_cast<int>(v);
        else if (a == "swings") wrong("swings takes a whole number from 1 to 20");
        else if (a == "wait" && num && v >= 0.5f && v <= 60) c.wait = v;
        else if (a == "wait") wrong("wait takes 0.5 to 60 seconds");
        else if (a == "pay" && extra.empty() && (b == "swing" || b == "hit")) c.payAtHit = b == "hit";
        else if (a == "pay") wrong("pay takes swing or hit");
        else if (a == "price" && num && v >= 0 && v <= 100000) c.price = v;
        else if (a == "price") wrong("price takes 0 to 100000 units of energy");
        else if (a == "cool" && extra.empty() && (b == "on" || b == "off")) c.cool = b == "on";
        else if (a == "cool") wrong("cool takes on or off");
        else if (a == "cool_wait" && num && v >= 0 && v <= 10) c.heatWait = v;
        else if (a == "cool_wait") wrong("cool_wait takes 0 to 10 seconds");
        else if (a == "attack" && extra.empty() && (b == "ours" || b == "game")) c.gameAttack = b == "game";
        else if (a == "attack") wrong("attack takes ours or game");
        else if (a == "kind" && num == false && !b.empty() && *end == 0 && v >= kKindFirst && v <= kKindLast && v == std::floor(v) && (extra == "swing" || extra == "game")) {
            const uint32_t bit = 1u << (static_cast<int>(v) - kKindFirst);
            c.kinds = extra == "swing" ? c.kinds | bit : c.kinds & ~bit;
        } else if (a == "kind") wrong("kind takes a melee weapon's first four figures (2000 to 2009), and swing or game");
        else if (a == "mount" && extra.empty() && (b == "forearm" || b == "hand")) c.forearm = b == "forearm";
        else wrong("mount takes forearm or hand");
    });
    if (c.contact && !idle.empty()) r.errors += (r.errors.empty() ? "" : "; ") + ("only `rules swing` goes by: " + idle);
    return r;
}

inline std::string Notes(const Config& c) {
    char s[520];
    char pays[120];
    if (c.contact) std::snprintf(s, sizeof(s), "`rules contact`: it cuts by how fast it meets an enemy, and burns while it is in; being out costs energy, a swing nothing, and nothing heats; out along the %s; swung:",
                                 c.forearm ? "forearm" : "barrel");
    if (c.gameAttack) std::snprintf(pays, sizeof(pays), "the game's own attack starts with it and pays for itself");
    else std::snprintf(pays, sizeof(pays), "takes %g energy, once; at the end %s", static_cast<double>(c.price),
                       c.cool ? "the weapon overheats, as after the game's attack" : "nothing heats");
    if (!c.contact)
        std::snprintf(s, sizeof(s), "out and away for nothing; the first %s %s; %d swing%s for it, %g s for the next one; out along the %s; swung:",
                      c.payAtHit ? "HIT" : "swing", pays, c.swings, c.swings == 1 ? "" : "s", static_cast<double>(c.wait),
                      c.forearm ? "forearm" : "barrel");
    std::string all = s;
    for (int k = kKindFirst; k <= kKindLast; ++k)
        if (c.Swings(k)) all += " " + std::to_string(k) + (k == kPulseBlade ? " (the pulse blade)" : "");
    return all + (c.kinds ? "" : " none") + ", every other melee weapon keeps the game's own attack";
}

// ---- The rule -------------------------------------------------------------------------------------------------------------

struct RuleIn {
    float dt = 0;          // seconds of play since the last step: a pause is none, a hitch counts as a tenth at most
    bool on = false;       // the sword is out
    bool stroke = false;   // a swing is still going on (Blade::swing over 0, or Output::swinging)
    uint32_t swings = 0;   // Blade::swings
    uint32_t hits = 0;     // Blade::hits
};
struct RuleOut {
    bool pay = false;      // now, once: the attack's price
    bool attack = false;   // ask the game for its own attack now
    bool end = false;      // used up: put the sword away
    bool cool = false;     // it is away, after at least one swing: overheat the weapon now, once
};

class Rule {
public:
    // Once a step, from the blade as the last step left it.
    RuleOut Step(const RuleIn& in, const Config& c) {
        RuleOut o;
        if (!in.on) {
            o.cool = used_ > 0 && c.cool && !c.gameAttack;
            Forget();
            return o;
        }
        if (!out_) {  // just drawn: what was swung before was another sword
            out_ = true;
            swings_ = in.swings;
            hits_ = in.hits;
        }
        since_ += in.dt > 0 ? (in.dt < 0.1f ? in.dt : 0.1f) : 0.0f;
        bool use = false;
        if (used_ < c.swings) {
            // One use for one swing, however many enemies it goes through.
            if (!c.payAtHit) use = in.swings != swings_;
            else if (in.hits != hits_) use = used_ == 0 || in.swings != usedSwing_;
        }
        swings_ = in.swings;
        hits_ = in.hits;
        if (use) {
            usedSwing_ = in.swings;
            since_ = 0;
            o.pay = used_ == 0 && !c.gameAttack && c.price > 0;
            o.attack = c.gameAttack;
            ++used_;
        }
        if (used_ >= c.swings) o.end = (!in.stroke && !use) || since_ > kStrokeMost;
        else if (used_ > 0) o.end = since_ > c.wait;
        return o;
    }
    void Forget() { *this = Rule{}; }
    int Used() const { return used_; }

private:
    bool out_ = false;
    int used_ = 0;
    uint32_t swings_ = 0, hits_ = 0, usedSwing_ = 0;
    float since_ = 0;  // s since the last swing that counted
};

// The overheating of the weapon that was swung: once, and looked at. The game's own update runs on another thread and may
// put its numbers over ours in the very moment they are written, so the next steps read the weapon again.
class Cooler {
public:
    static constexpr int kTries = 4;
    // At the first swing: this weapon will have to cool, whatever is in the hand by then.
    void Of(int arm, int weapon) {
        arm_ = arm;
        weapon_ = weapon;
    }
    void Ask() { left_ = weapon_ ? kTries : 0; }
    void Drop() { left_ = 0; }
    bool Pending() const { return left_ > 0; }
    int Arm() const { return arm_; }
    // Once a step after the weapons were read. `away`: no AC any more. `play`: the game runs. `weapon`, `overheated`: what
    // that arm holds as last read. True: write it now.
    bool Step(bool away, bool play, int weapon, bool overheated) {
        if (left_ <= 0) return false;
        if (away || weapon != weapon_ || overheated) {
            left_ = 0;
            return false;
        }
        if (!play) return false;
        --left_;
        return true;
    }

private:
    int left_ = 0, arm_ = 0, weapon_ = 0;
};

}  // namespace rv::blade::sword
