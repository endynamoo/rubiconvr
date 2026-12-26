#pragma once

// The words of rubiconvr_wreck.txt that say how a killed enemy breaks and how its pieces move (docs/WRECK.md "The break and the
// motion"). The file is shared with the other parts of the feature: words that are not ours are the others' and are left alone.
// Metres, seconds, and shares of the whole enemy. Pure: wreck_motion_selftest.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rv::wreck {

// What a deadly stab does. Fold: the mech stays whole, two glowing holes, a beat, then its joints give way. Tear: it breaks in two at the
// wound. Burst: as by a gun.
enum class StabDoes : uint8_t { Fold, Tear, Burst };
inline const char* StabText(StabDoes s) { return s == StabDoes::Fold ? "folds" : s == StabDoes::Tear ? "breaks in two" : "bursts"; }

struct PieceConfig {
    StabDoes stab = StabDoes::Fold;

    float tallest = 120;     // m: a taller one is left to the game. (22 until the owner beat the boss of the Wall, 55 m, on 2026-12-26: "Bosses should be slicable too")

    // The break.
    float most = 8;          // parts a sword cuts it into, at most
    float crumb = 0.012f;    // a smaller part goes with its neighbour
    float least = 0.12f;     // the smaller side of a cut: a blade that only grazed it still takes so much
    float limb = 0.022f;     // a bone with less than this goes with the next one
    float limbs = 12;        // pieces that hang together by joints, at most (torso, thighs, shins, arms)
    float chunks = 14;       // big pieces of a gun's kill, at full strength
    float plates = 20;       // ... and small plates
    float rough = 0.05f;     // how rough a torn face is, of the torso's size
    float hole = 0.32f;      // m: a stab's glowing hole, its radius
    float fold = 0;          // a shot weaker than this (Death::strength) leaves it whole: it folds and falls. 0: every shot bursts it

    // The sword's kill, in the world's seconds (slow motion makes them longer).
    float beat = 0.07f;      // it stands as if nothing had happened
    float slip = 2.1f;       // m/s: how fast the upper part slides off
    float apart = 0.35f;     // m/s: the two sides part
    float stand = 0.75f;     // the legs stand so long, then buckle
    float give = 0.35f;      // how long joints take to give way
    float nudge = 0.7f;      // m/s: what tips the one that stands

    // A gun's kill.
    float burst = 8.5f;      // m/s: a middling piece, at full strength
    float up = 0.55f;        // how much of that goes up
    float along = 0.75f;     // ... and along the shot
    float torso = 0.35f;     // the torso's share of that speed
    float spin = 5.0f;       // rad/s
    float keep = 0.75f;      // m/s of a m/s: what it had of its own speed when it died

    // Every piece.
    float gravity = 9.81f;
    float friction = 0.65f;
    float hot = 0.10f;       // friction on the fresh cut
    float bounce = 0.18f;
    float stiff = 2.5f;      // 1/s: how a limp joint brakes
    float bend = 75;         // degrees: as far as a limp joint goes
    float snap = 9.0f;       // m/s: landing so hard an arm comes off; 0: never
    float life = 20;         // s until they sink into the ground; 0: never
    float sink = 2;          // s: how long that takes
};

struct PieceWord {
    const char* word;
    float PieceConfig::*to;
    float lo, hi;
};
inline constexpr PieceWord kPieceWords[] = {
    {"parts", &PieceConfig::most, 2, 16},      {"crumb", &PieceConfig::crumb, 0, 0.2f},      {"least", &PieceConfig::least, 0, 0.45f},
    {"limb", &PieceConfig::limb, 0, 0.3f},      {"limbs", &PieceConfig::limbs, 1, 20},        {"chunks", &PieceConfig::chunks, 2, 20},
    {"plates", &PieceConfig::plates, 0, 40},    {"rough", &PieceConfig::rough, 0, 0.3f},      {"hole", &PieceConfig::hole, 0.02f, 3},
    {"fold", &PieceConfig::fold, 0, 1.01f},      {"tallest", &PieceConfig::tallest, 0, 500},
    {"beat", &PieceConfig::beat, 0, 2},         {"slip", &PieceConfig::slip, 0, 20},          {"apart", &PieceConfig::apart, 0, 10},
    {"stand", &PieceConfig::stand, 0, 10},      {"give", &PieceConfig::give, 0.02f, 5},       {"nudge", &PieceConfig::nudge, 0, 10},
    {"burst", &PieceConfig::burst, 0, 60},      {"up", &PieceConfig::up, 0, 3},               {"along", &PieceConfig::along, 0, 3},
    {"torso", &PieceConfig::torso, 0, 2},       {"spin", &PieceConfig::spin, 0, 30},          {"keep", &PieceConfig::keep, 0, 1},
    {"gravity", &PieceConfig::gravity, 0.5f, 40}, {"friction", &PieceConfig::friction, 0, 2}, {"hot", &PieceConfig::hot, 0, 2},
    {"bounce", &PieceConfig::bounce, 0, 0.8f},  {"stiff", &PieceConfig::stiff, 0, 30},        {"bend", &PieceConfig::bend, 5, 170},
    {"snap", &PieceConfig::snap, 0, 100},       {"life", &PieceConfig::life, 0, 600},         {"sink", &PieceConfig::sink, 0.1f, 30},
};

struct PieceParse {
    PieceConfig config;
    std::string notes, errors;
};

inline PieceParse ParsePieces(std::string_view text) {
    PieceParse r;
    PieceConfig& c = r.config;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    int lineNo = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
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
        auto wrong = [&](const char* what) { r.errors += (r.errors.empty() ? "line " : "; line ") + std::to_string(lineNo) + ": " + what; };
        if (w[0] == "stab") {
            if (w.size() == 2 && w[1] == "fold") c.stab = StabDoes::Fold;
            else if (w.size() == 2 && w[1] == "tear") c.stab = StabDoes::Tear;
            else if (w.size() == 2 && w[1] == "burst") c.stab = StabDoes::Burst;
            else wrong("stab takes fold, tear or burst");
            continue;
        }
        for (const PieceWord& n : kPieceWords) {
            if (w[0] != n.word) continue;
            char* stop = nullptr;
            const float v = w.size() == 2 ? std::strtof(w[1].c_str(), &stop) : NAN;
            if (w.size() == 2 && !*stop && std::isfinite(v) && v >= n.lo && v <= n.hi) {
                c.*n.to = v;
            } else {
                char s[96];
                std::snprintf(s, sizeof(s), "%s takes a number from %g to %g", n.word, n.lo, n.hi);
                wrong(s);
            }
        }
    }
    char s[400];
    std::snprintf(s, sizeof(s),
                  "a cut makes %g parts at most, a gun's kill %g chunks and %g plates at %g m/s; a stab: it %s; %g s of beat, the top slips at %g m/s, "
                  "the legs stand %g s; the pieces lie %g s",
                  c.most, c.chunks, c.plates, c.burst, StabText(c.stab), c.beat, c.slip, c.stand, c.life);
    r.notes = s;
    return r;
}

}  // namespace rv::wreck
