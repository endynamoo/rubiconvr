#pragma once
// The plans learned on this PC (docs/RELOAD-PARTS.md): each arm weapon's is built once, from the game's own reload
// (PartPlan.h), and kept in rubiconvr_reload_plans.txt next to the game's exe. It is the player's own file: never part of
// the mod, never sent anywhere, plain words and numbers to look at and to correct. A plan is given out only after the
// weapon in the hand was seen to have the very skeleton and magazine it was learned from; else it is forgotten and
// learned again.
//
//   parts learn        (rubiconvr_reload.txt) forgets every plan, once, when the word appears
//   parts learn N      ... the plan of the weapon with that id, in both arms
//   parts free         a weapon whose parts did not show in the player's own reload gets one that runs by itself, at most twice
//
// A plan is learned from the player's own reload: the time it was held is taken out again (PartPlan.h Unheld). For that a weapon
// that is new here plays the whole rest of the game's count once it is loaded by hand (Learns), up to a second, three times at
// most. No weapon is without a reload meanwhile, or for good: ForHands (PartPlain.h) gives it the plain one.
//
// The book and what is done with it are pure (part_plan_selftest); the thread and the files are PartPlanStore.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "reload/PartKnown.h"
#include "reload/PartPlain.h"
#include "reload/PartPlan.h"
#include "reload/PartSlide.h"
#include "reload/PartTypes.h"

namespace rv::reload::plans {

inline constexpr const wchar_t* kFile = L"rubiconvr_reload_plans.txt";

// ---- The live part ----------------------------------------------------------------------------------------------------

// The weapon model in an arm now, as the watch has it.
struct Rigged {
    uint32_t weapon = 0;
    std::string model;
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    body::Xf toWeapon;                 // watch::Rig's, and whether it is measured
    bool measured = false;
    std::vector<body::Xf> rest;        // the skeleton's reference pose in the model's own space (may be empty)
};
struct Others {
    bool (*ammo)(Arm arm, Ammo* out) = nullptr;    // weaponammo::Latest
    bool (*rig)(Arm arm, Rigged* out) = nullptr;   // from watch::Latest
};

// Once, at the mod's start: a thread of ours looks twice a second, and only while rubiconvr_reload.txt is there.
void Start(const Others& others);

// The plan of the weapon in this arm; the hands' reload::PartSources::plan. Any thread, no lock, no waiting. The learned one, or
// the plain one (WeaponPlan::plain) while there is none or it is not measured yet how the weapon's model stands in the hand
// (Rigged::measured): the learned places would be somewhere else. False: a weapon not loaded by hand, or not looked at yet.
bool Plan(Arm arm, uint32_t weapon, WeaponPlan* out);

// Whether this weapon's parts are still to be learned: once it is loaded by hand, the rest of the game's count should run to its
// end by itself, so that its reload is seen whole. Any thread.
bool Learns(Arm arm, uint32_t weapon);

// A whole watched reload of the game's own: makes the plan if there is none, keeps it, says so in the log. On a slow thread
// (watch::Others::track).
void Learn(const PartTrack& track);

// Whether this weapon's next reload should run by itself, not held for the player's magazine: only with `parts free`, and when the
// player's own showed nothing. Two reloads at most, then never again until the game is started anew. Any thread.
bool WantsFree(Arm arm, uint32_t weapon);

// ---- The book ---------------------------------------------------------------------------------------------------------

struct Card {
    Arm arm = Arm::Right;
    std::string model;                 // "" when it was not known
    int bones = 0;
    uint32_t mark = 0;                 // of the bones' names and parents
    int size = 0;                      // the magazine's
    std::string magazineName, slideName, partName[kMostParts];
    WeaponPlan plan;
    body::Xf toWeapon;                 // what the plan's places were made with (PartTrack's, always a measured one)
};

// FNV-1a over every bone's name and parent: another model, or another version of it, has another one.
inline uint32_t MarkOf(const std::vector<std::string>& names, const std::vector<int16_t>& parents) {
    uint32_t h = 2166136261u;
    auto eat = [&h](uint8_t c) { h = (h ^ c) * 16777619u; };
    for (size_t i = 0; i < names.size(); ++i) {
        for (char c : names[i]) eat(static_cast<uint8_t>(c));
        const uint16_t p = static_cast<uint16_t>(i < parents.size() ? parents[i] : -1);
        eat(static_cast<uint8_t>(p));
        eat(static_cast<uint8_t>(p >> 8));
        eat(0xFF);
    }
    return h;
}

inline stereo::Quat QuatOf(const body::Xf& x) {
    const V3 &a = x.r0, &b = x.r1, &c = x.r2;
    const float tr = a.x + b.y + c.z;
    if (tr > 0) {
        const float s = std::sqrt(tr + 1) * 2;
        return {(b.z - c.y) / s, (c.x - a.z) / s, (a.y - b.x) / s, s / 4};
    }
    if (a.x >= b.y && a.x >= c.z) {
        const float s = std::sqrt(std::max(1e-9f, 1 + a.x - b.y - c.z)) * 2;
        return {s / 4, (b.x + a.y) / s, (c.x + a.z) / s, (b.z - c.y) / s};
    }
    if (b.y >= c.z) {
        const float s = std::sqrt(std::max(1e-9f, 1 + b.y - a.x - c.z)) * 2;
        return {(b.x + a.y) / s, s / 4, (c.y + b.z) / s, (c.x - a.z) / s};
    }
    const float s = std::sqrt(std::max(1e-9f, 1 + c.z - a.x - b.y)) * 2;
    return {(c.x + a.z) / s, (c.y + b.z) / s, s / 4, (a.y - b.x) / s};
}

// What cannot be in a card ("" when it is sound). The unit vectors are made unit as they are read.
inline std::string WhyNotSound(const Card& c) {
    const WeaponPlan& p = c.plan;
    auto place = [](V3 v) { return body::Finite(v) && camwrite::Len(v) <= 2 * planning::kFarthest; };
    auto unit = [](V3 v) { return body::Finite(v) && std::fabs(camwrite::Len(v) - 1) < 0.01f; };
    if (!p.weapon) return "no weapon id";
    if (c.bones < 2 || c.bones > kMostTrackBones) return "its skeleton line";
    if (c.size < 1 || c.size > 100000) return "its size";
    if (!(p.seconds >= 0.2f && p.seconds <= 30)) return "its seconds";
    if (!body::IsRigid(c.toWeapon, 0.01f) || !place(c.toWeapon.t)) return "its stands line";
    if (p.magazineBone < -1 || p.magazineBone >= c.bones) return "its magazine's bone";
    if (p.magazineBone < 0 && !p.parts) return "neither a magazine nor a part";
    if (p.parts < 0 || p.parts > kMostParts) return "too many parts";
    if (!(p.closesAt >= 0 && p.closesAt <= 1)) return "its closes_at";
    if (!place(p.magazineIn.t) || !place(p.well) || !unit(p.into)) return "the magazine's places";
    const uint64_t all = c.bones >= 64 ? ~0ull : (1ull << c.bones) - 1;
    uint64_t used = p.magazineBone >= 0 ? 1ull << p.magazineBone : 0;
    if ((p.magazineWith & ~all) || (p.magazineWith & used)) return "magazine_with";
    used |= p.magazineWith;
    if (p.slideBone < -1 || p.slideBone >= c.bones) return "its slide's bone";
    if (p.slideBone >= 0) {
        const uint64_t its = 1ull << p.slideBone;
        if ((p.slideWith & its) || (p.slideWith & ~all) || (used & (its | p.slideWith))) return "slide_with";
        if (!place(p.slideAt.t) || !(p.slideBack >= 0.01f && p.slideBack <= 2)) return "its slide's places";
    }
    for (int i = 0; i < p.parts; ++i) {
        const PartStep& s = p.part[i];
        const std::string which = "part " + std::to_string(i + 1) + ": ";
        if (s.kind == PartKind::None) return which + "its kind";
        if (s.bone < 0 || s.bone >= c.bones) return which + "its bone";
        const uint64_t its = 1ull << s.bone;
        if ((s.with & its) || (s.with & ~all) || (used & (its | s.with))) return which + "a bone that is named twice, or none of the weapon's";
        used |= its | s.with;
        if (!place(s.shut.t) || !place(s.open.t) || !place(s.touch)) return which + "its places";
        if (!unit(s.along) || !unit(s.axis)) return which + "its along or axis";
        if (!(s.travel >= 0.01f && s.travel <= 10)) return which + "its travel";
        if (!(s.turnDeg >= 0 && s.turnDeg <= 180) || (s.kind == PartKind::Turn && s.turnDeg < 1)) return which + "its turn";
        if (!(s.startsAt >= 0 && s.startsAt <= s.openAt && s.openAt <= s.closesAt && s.closesAt <= s.shutAt && s.shutAt <= 1))
            return which + "starts_at, open_at, closes_at or shut_at";
        if (!(s.touchSure >= 0 && s.touchSure <= 1)) return which + "touch_sure";
        if (!(s.back >= 0 && s.back <= 2)) return which + "its back";
    }
    if ((p.itsOwn & ~all) || (p.itsOwn & used)) return "its_own";
    return "";
}

namespace book {

inline const char* const kKinds[] = {"none", "press", "pull", "turn"};

inline std::string Numbers(std::initializer_list<float> v) {
    std::string s;
    char t[32];
    for (float f : v) {
        std::snprintf(t, sizeof(t), " %.5g", std::fabs(f) < 5e-5f ? 0.0f : f);
        s += t;
    }
    return s;
}
inline std::string Text(V3 v) { return Numbers({v.x, v.y, v.z}); }
inline std::string Text(const body::Xf& x) {
    const stereo::Quat q = QuatOf(x);
    return Text(x.t) + Numbers({q.x, q.y, q.z, q.w});
}
// A bone's name as one word of plain letters ("" when nothing is left of it).
inline std::string Word(const std::string& s) {
    std::string o;
    for (char c : s)
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-') o += c;
    return o.substr(0, 48);
}
inline std::string Bones(uint64_t mask) {
    std::string s;
    for (int b = 0; b < 64; ++b)
        if (mask >> b & 1) s += " " + std::to_string(b);
    return s;
}

}  // namespace book

inline std::string CardText(const Card& c) {
    using namespace book;
    const WeaponPlan& p = c.plan;
    char mark[16];
    std::snprintf(mark, sizeof(mark), "%08X", c.mark);
    std::string s = "# " + PlanText(p, c.arm) + "\n";
    s += "weapon " + std::to_string(p.weapon) + "\narm " + (c.arm == Arm::Left ? "left" : "right") + "\n";
    if (!Word(c.model).empty()) s += "model " + Word(c.model) + "\n";
    s += "skeleton " + std::to_string(c.bones) + " " + mark + "\nsize " + std::to_string(c.size) + "\nseconds" + Numbers({p.seconds}) + "\n";
    s += "stands" + Text(c.toWeapon) + "\ncloses_at" + Numbers({p.closesAt}) + "\n";
    auto name = [](const std::string& n) { return Word(n).empty() ? std::string() : " " + Word(n); };
    if (p.magazineBone >= 0) {
        s += "magazine " + std::to_string(p.magazineBone) + name(c.magazineName) + "\n";
        if (p.magazineWith) s += "magazine_with" + Bones(p.magazineWith) + "\n";
        s += "magazine_in" + Text(p.magazineIn) + "\nwell" + Text(p.well) + "\ninto" + Text(p.into) + "\n";
    }
    if (p.itsOwn) s += "its_own" + Bones(p.itsOwn) + "\n";
    if (p.slideBone >= 0) {
        s += "slide " + std::to_string(p.slideBone) + name(c.slideName) + "\n";
        if (p.slideWith) s += "slide_with" + Bones(p.slideWith) + "\n";
        s += "slide_at" + Text(p.slideAt) + "\nslide_back" + Numbers({p.slideBack}) + "\n";
    }
    for (int i = 0; i < p.parts; ++i) {
        const PartStep& t = p.part[i];
        s += std::string("part ") + kKinds[static_cast<int>(t.kind)] + "\n  bone " + std::to_string(t.bone) + name(c.partName[i]) + "\n";
        if (t.with) s += "  with" + Bones(t.with) + "\n";
        s += "  shut" + Text(t.shut) + "\n  open" + Text(t.open) + "\n  along" + Text(t.along) + "\n  travel" + Numbers({t.travel}) + "\n";
        if (t.turnDeg > 0) s += "  axis" + Text(t.axis) + "\n  turn" + Numbers({t.turnDeg}) + "\n";
        s += "  touch" + Text(t.touch) + "\n  touch_sure" + Numbers({t.touchSure}) + "\n  starts_at" + Numbers({t.startsAt}) + "\n  open_at" + Numbers({t.openAt}) +
             "\n  closes_at" + Numbers({t.closesAt}) + "\n  shut_at" + Numbers({t.shutAt}) + "\n";
        if (t.back > 0) s += "  back" + Numbers({t.back}) + "\n";
        if (t.tap) s += "  tap\n";
    }
    return s + "end\n";
}

inline std::string BookText(const std::vector<Card>& cards) {
    std::string s =
        "# How your weapons are reloaded by hand. Rubicon Eyes learned this on this PC from the game's own reload.\n"
        "# Every number may be corrected here; it counts within a second. Places and ways are metres in the weapon bone's frame:\n"
        "# x along the barrel, y up (down for the left arm's guns), z across; the four numbers after a place are its turn (a\n"
        "# quaternion). starts_at, open_at, closes_at and shut_at are shares of the game's reload: a part begins to open, is open,\n"
        "# begins to shut, is shut; closes_at before the parts is the first of it all. back and slide_back: so far every shot throws\n"
        "# it straight back, which is how far the hand pulls it; its_own are bones that cycle with every shot. A weapon whose lines do not add up is left\n"
        "# out and learned again. `stands` is how the weapon's model stood in that frame when it was learned: measured, best left as it is.\n"
        "# To learn a weapon again, delete its lines (weapon to end); for all of them delete this file, or write `parts learn` into\n"
        "# rubiconvr_reload.txt for a moment.\n";
    for (const Card& c : cards) s += "\n" + CardText(c);
    return s;
}

struct BookParse {
    std::vector<Card> cards;
    std::vector<std::string> errors;   // one for each weapon that was left out
};

inline BookParse ParseBook(const std::string& text) {
    BookParse r;
    Card c;
    PartStep* part = nullptr;
    bool in = false;
    std::string bad, had;  // had: the words of this weapon, or of its newest part, so far
    int no = 0;
    // A line that is missing would leave a part at the gun's grip.
    auto missing = [&](std::initializer_list<const char*> words) {
        for (const char* w : words)
            if (bad.empty() && had.find(std::string(" ") + w + " ") == std::string::npos) bad = std::string("a `") + w + "` line is missing before line " + std::to_string(no);
    };
    auto close = [&] {
        if (part) missing({"bone", "shut", "open", "along", "travel", "touch", "starts_at", "open_at", "closes_at", "shut_at"});
        else missing({"arm", "skeleton", "size", "seconds", "stands", "closes_at"});  // run72's had none, and its last shot's kick in it: again
        if (!part && c.plan.magazineBone >= 0) missing({"magazine_in", "well", "into"});
        if (!part && c.plan.slideBone >= 0) missing({"slide_at", "slide_back"});
        had = " ";
    };
    auto finish = [&](bool whole) {
        if (!in) return;
        c.plan.ok = true;
        if (bad.empty() && !whole) bad = "no `end`";
        close();
        if (bad.empty()) bad = WhyNotSound(c);
        if (bad.empty())
            for (const Card& o : r.cards)
                if (o.arm == c.arm && o.plan.weapon == c.plan.weapon) bad = "it is there twice";
        if (bad.empty()) r.cards.push_back(c);
        else r.errors.push_back("weapon " + std::to_string(c.plan.weapon) + " is left out: " + bad);
        in = false;
    };
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        ++no;
        if (no == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) w.push_back(s);
        if (w.empty()) continue;
        const std::string& k = w[0];
        std::vector<float> v;  // what follows the word, as numbers
        bool numbers = true;
        for (size_t i = 1; i < w.size(); ++i) {
            char* end = nullptr;
            const float f = std::strtof(w[i].c_str(), &end);
            numbers = numbers && end != w[i].c_str() && !*end && std::isfinite(f);
            v.push_back(f);
        }
        auto whole = [](const std::string& s, int base, unsigned long* out) {
            char* end = nullptr;
            *out = std::strtoul(s.c_str(), &end, base);
            return !s.empty() && s[0] != '-' && end != s.c_str() && !*end;
        };
        auto wrong = [&](const char* takes) {
            if (bad.empty()) bad = "line " + std::to_string(no) + ": " + k + " takes " + takes;
        };
        unsigned long id = 0;
        if (k == "weapon") {
            finish(false);
            c = Card{};
            part = nullptr;
            bad.clear();
            had = " ";
            in = true;
            if (w.size() == 2 && whole(w[1], 10, &id)) c.plan.weapon = static_cast<uint32_t>(id);
            else wrong("the weapon's id");
            continue;
        }
        if (!in) continue;
        if (k == "part") close();
        had += k + " ";
        auto one = [&](float* to) {
            if (numbers && v.size() == 1) *to = v[0];
            else wrong("one number");
        };
        auto place = [&](V3* to) {
            if (numbers && v.size() == 3) *to = {v[0], v[1], v[2]};
            else wrong("three numbers");
        };
        auto unit = [&](V3* to) {
            place(to);
            const float l = camwrite::Len(*to);
            if (l > 0.1f) *to = *to * (1 / l);
        };
        auto pose = [&](body::Xf* to) {
            const float l = numbers && v.size() == 7 ? std::sqrt(v[3] * v[3] + v[4] * v[4] + v[5] * v[5] + v[6] * v[6]) : 0;
            if (l < 0.9f || l > 1.1f) return wrong("a place and a quaternion, seven numbers");
            *to = body::FromQs({{v[0], v[1], v[2]}, {v[3] / l, v[4] / l, v[5] / l, v[6] / l}, {1, 1, 1}});
        };
        auto bones = [&](uint64_t* to) {
            *to = 0;
            for (size_t i = 1; i < w.size(); ++i) {
                if (!whole(w[i], 10, &id) || id > 63) return wrong("bones' numbers");
                *to |= 1ull << id;
            }
        };
        auto bone = [&](int* to, std::string* name) {
            if ((w.size() != 2 && w.size() != 3) || !whole(w[1], 10, &id) || id > 63) return wrong("a bone's number");
            *to = static_cast<int>(id);
            *name = w.size() == 3 ? w[2] : "";
        };
        WeaponPlan& p = c.plan;
        if (k == "end") {
            if (w.size() > 1) wrong("nothing");
            finish(true);
        } else if (k == "part") {
            int kind = 0;
            for (int i = 1; i < 4; ++i)
                if (w.size() == 2 && w[1] == book::kKinds[i]) kind = i;
            if (!kind) wrong("press, pull or turn");
            if (p.parts >= kMostParts) wrong("no more than three of them");
            else part = &p.part[p.parts++], part->kind = static_cast<PartKind>(kind);
        } else if (!part) {
            if (k == "arm" && w.size() == 2 && (w[1] == "left" || w[1] == "right")) c.arm = w[1] == "left" ? Arm::Left : Arm::Right;
            else if (k == "arm") wrong("left or right");
            else if (k == "model" && w.size() == 2) c.model = w[1];
            else if (k == "skeleton") {
                unsigned long n = 0;
                if (w.size() != 3 || !whole(w[1], 10, &n) || !whole(w[2], 16, &id)) wrong("the number of bones and their mark");
                c.bones = static_cast<int>(std::min(n, 1000ul));
                c.mark = static_cast<uint32_t>(id);
            } else if (k == "size") {
                float f = 0;
                one(&f);
                c.size = static_cast<int>(std::clamp(f, 0.0f, 1e6f));
            } else if (k == "seconds") one(&p.seconds);
            else if (k == "stands") pose(&c.toWeapon);
            else if (k == "closes_at") one(&p.closesAt);
            else if (k == "magazine") bone(&p.magazineBone, &c.magazineName);
            else if (k == "magazine_with") bones(&p.magazineWith);
            else if (k == "magazine_in") pose(&p.magazineIn);
            else if (k == "well") place(&p.well);
            else if (k == "into") unit(&p.into);
            else if (k == "slide") bone(&p.slideBone, &c.slideName);
            else if (k == "slide_with") bones(&p.slideWith);
            else if (k == "its_own") bones(&p.itsOwn);
            else if (k == "slide_at") pose(&p.slideAt);
            else if (k == "slide_back") one(&p.slideBack);
            else if (bad.empty()) bad = "line " + std::to_string(no) + ": `" + k + "` is no word of a weapon's";
        } else {
            if (k == "bone") bone(&part->bone, &c.partName[p.parts - 1]);
            else if (k == "with") bones(&part->with);
            else if (k == "shut") pose(&part->shut);
            else if (k == "open") pose(&part->open);
            else if (k == "along") unit(&part->along);
            else if (k == "travel") one(&part->travel);
            else if (k == "axis") unit(&part->axis);
            else if (k == "turn") one(&part->turnDeg);
            else if (k == "touch") place(&part->touch);
            else if (k == "touch_sure") one(&part->touchSure);
            else if (k == "starts_at") one(&part->startsAt);
            else if (k == "open_at") one(&part->openAt);
            else if (k == "closes_at") one(&part->closesAt);
            else if (k == "shut_at") one(&part->shutAt);
            else if (k == "back") one(&part->back);
            else if (k == "tap" && w.size() == 1) part->tap = true;
            else if (bad.empty()) bad = "line " + std::to_string(no) + ": `" + k + "` is no word of a part's";
        }
    }
    finish(false);
    return r;
}

// `parts learn` or `parts learn N` in rubiconvr_reload.txt; `weapon` 0: all of them.
inline bool LearnWord(const std::string& text, uint32_t* weapon) {
    std::istringstream lines(text);
    std::string line;
    bool asked = false;
    while (std::getline(lines, line)) {
        std::istringstream words(Lower(line.substr(0, line.find('#'))));
        std::string a, b, n, more;
        words >> a >> b >> n >> more;
        if (a.compare(0, 3, "\xEF\xBB\xBF") == 0) a.erase(0, 3);
        char* end = nullptr;
        const unsigned long id = std::strtoul(n.c_str(), &end, 10);
        if (a != "parts" || b != "learn" || !more.empty() || (!n.empty() && (*end || !id))) continue;
        asked = true;
        *weapon = static_cast<uint32_t>(id);
    }
    return asked;
}

// `parts free` in rubiconvr_reload.txt.
inline bool FreeWord(const std::string& text) {
    std::istringstream lines(text);
    std::string line;
    bool on = false;
    while (std::getline(lines, line)) {
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        std::istringstream words(Lower(line.substr(0, line.find('#'))));
        std::string a, b, c;
        words >> a >> b >> c;
        if (a == "parts" && b == "free") on = c != "off";
    }
    return on;
}

// ---- What is done with the book -----------------------------------------------------------------------------------------

// One thread at a time. The files, the log and the other parts are handed in.
class Shelf {
public:
    struct World {
        std::function<bool(std::string*)> read;                // the plans' file; false: there is none
        std::function<bool(const std::string&)> write;
        std::function<bool(const std::string&)> keep;          // a copy beside it, before lines of the player's are lost
        std::function<bool(Arm, Ammo*)> ammo;
        std::function<bool(Arm, Rigged*)> rig;
        std::function<void(const std::string&)> say;           // the log
    };
    // `known`: the plans that come with the mod (PartKnown.h), a book of their own.
    explicit Shelf(World w, const std::string& known = "") : w_(std::move(w)), known_(ParseBook(known).cards) {}

    // Twice a second. `words`: rubiconvr_reload.txt.
    void Look(const std::string& words) {
        Read();
        mayFree_ = FreeWord(words);
        uint32_t only = 0;
        const bool asked = LearnWord(words, &only);
        if (asked && (!asked_ || only != askedFor_)) ForgetAll(only);
        asked_ = asked;
        askedFor_ = only;
        for (int i = 0; i < kArms; ++i) Check(static_cast<Arm>(i));
    }

    void Learn(const PartTrack& t) {
        Read();
        Ammo a;
        if (!t.weapon || !w_.ammo(t.arm, &a) || a.weapon != t.weapon || !ByHand(a.feed)) return;
        // Learned once, whether it is given out already or not. (Another reload time or magazine: Check forgets it.)
        if (const Card* c = Find(t.arm, t.weapon); c && c->mark == MarkOf(t.names, t.parents)) return;
        // Not measured how the model stands in the hand: what a part's place is guessed from (where up is, the grip) is not
        // known either. Such a track is only told, for whoever reads the log, and the next one is learned from.
        PlanMade m = MakePlan(t, t.weapon, a.feed, a.magazineSize);
        if (!t.measured) m.wantsFree = false;
        const std::string who = std::string(t.arm == Arm::Left ? "L" : "R") + " arm " + std::to_string(t.weapon);
        Tried& tried = TriesOf(t.arm, t.weapon);
        if (!m.plan.ok) {
            if (m.wantsFree) tried.free = tried.frees < kMostFree;
            else if (t.measured && tried.free && ++tried.frees >= kMostFree) tried.free = false;
            // Only a reload that could have taught something counts.
            if (t.measured && !t.stand.empty() && tried.whole < kMostWhole && ++tried.whole == kMostWhole)
                w_.say(who + ": " + std::to_string(kMostWhole) + " whole reloads showed no plan: it keeps the plain rack in this run of the game");
            const std::string why = m.why + (tried.free && mayFree_ ? "; its next reload runs by itself" : "");
            if (tried.why != why) w_.say(who + ": no plan yet, it is reloaded with its magazine and a plain rack: " + why);
            tried.why = why;
            return;
        }
        const std::string early = "NOT KEPT, for it is not measured yet how the model stands in the hand; it would be ";
        if (!t.measured && tried.why == early) return;
        if (t.measured) tried = Tried{t.arm, t.weapon};
        else tried.why = early;
        Card c;
        c.arm = t.arm;
        c.model = t.model;
        c.bones = static_cast<int>(t.names.size());
        c.mark = MarkOf(t.names, t.parents);
        c.size = a.magazineSize;
        c.plan = m.plan;
        c.toWeapon = t.toWeapon;
        if (m.plan.magazineBone >= 0) c.magazineName = t.names[static_cast<size_t>(m.plan.magazineBone)];
        if (m.plan.slideBone >= 0) c.slideName = t.names[static_cast<size_t>(m.plan.slideBone)];
        for (int i = 0; i < m.plan.parts; ++i) c.partName[i] = t.names[static_cast<size_t>(m.plan.part[i].bone)];
        if (const std::string why = WhyNotSound(c); !why.empty()) {
            w_.say(who + ": no plan yet: what came of it does not add up: " + why);
            return;
        }
        bool saved = true;
        if (t.measured) {
            Forget(t.arm, t.weapon);
            cards_.push_back(c);
            saved = Save();
        }
        w_.say((t.measured ? "NEW PLAN, " : early) + PlanText(c.plan, c.arm) + (saved ? "" : "; it could NOT be written to the file"));
        char s[400];
        std::snprintf(s, sizeof(s), "  %s, %d bones, reload %.2f s; magazine %s, out at %.2f, in at %.2f, seat (%.2f, %.2f, %.2f), way in (%.2f, %.2f, %.2f)%s",
                      c.model.empty() ? "a model not known" : c.model.c_str(), c.bones, c.plan.seconds,
                      c.plan.magazineBone < 0 ? "not found" : ("bone " + std::to_string(c.plan.magazineBone) + " " + c.magazineName).c_str(), m.magazineOut,
                      m.magazineBack, c.plan.well.x, c.plan.well.y, c.plan.well.z, c.plan.into.x, c.plan.into.y, c.plan.into.z,
                      m.clock == PlanMade::Clock::Own ? "; held, its animation ran on: a clock of its own"
                      : m.clock == PlanMade::Clock::Count ? "; learned from the player's own reload, the time it was held taken out" : "");
        w_.say(s);
        for (int i = 0; i < c.plan.parts; ++i) {
            const PartStep& p = c.plan.part[i];
            std::snprintf(s, sizeof(s), "  part %d: bone %d %s, open at %.2f, shut at %.2f; touch (%.2f, %.2f, %.2f), %.0f %% sure; %.1f cm for the player",
                          i + 1, p.bone, c.partName[i].c_str(), p.openAt, p.shutAt, p.touch.x, p.touch.y, p.touch.z, p.touchSure * 100, p.travel * 100 / kAcMetres);
            w_.say(s);
        }
        for (const std::string& n : m.notes) w_.say("  " + n);
        Check(t.arm);  // given out at once
    }

    // The weapon now shown for an arm: ok only after its skeleton was seen to be the plan's, and its place in the hand measured.
    const WeaponPlan& Shown(Arm a) const { return shown_[static_cast<int>(a)]; }
    // What the hands get for it. `slide`: with a rack (PartSlide.h), and so the plain one where there is no other (PartPlain.h);
    // else as the game has it, and a weapon without a plan is loaded with its magazine alone.
    WeaponPlan Handed(Arm a, bool slide) const {
        const WeaponPlan& p = Shown(a);
        const Now& n = now_[static_cast<int>(a)];
        return slide ? ForHands(AsSlide(p, a), n.ammo, a, n.top) : p;
    }
    // The weapon in this arm whose next reload should run by itself (0: none).
    uint32_t Free(Arm a) const {
        for (const Tried& t : tries_)
            if (t.arm == a && t.free && mayFree_) return t.weapon;
        return 0;
    }
    // The weapon in this arm whose reload is still to be seen whole (0: none): one with a magazine, measured in the hand, that has
    // no plan.
    uint32_t Learning(Arm a) const {
        const Now& n = now_[static_cast<int>(a)];
        if (!n.ammo.ok || !n.ammo.weapon || !ByHand(n.ammo.feed) || !n.measured || Find(a, n.ammo.weapon)) return 0;
        for (const Tried& t : tries_)
            if (t.arm == a && t.weapon == n.ammo.weapon && t.whole >= kMostWhole) return 0;
        return n.ammo.weapon;
    }
    size_t Count() const { return cards_.size(); }

private:
    static constexpr int kMostFree = 2;
    static constexpr int kMostWhole = 3;
    // The arm's weapon at the last look.
    struct Now {
        Ammo ammo;
        float top = kPlainUp;         // PartPlain.h TopOf
        bool measured = false;
    };
    struct Tried {
        Arm arm = Arm::Right;
        uint32_t weapon = 0;
        std::string why;
        int whole = 0;                // reloads seen to their end that taught nothing
        bool free = false;
        int frees = 0;                // free reloads that taught nothing
        int seen = 0;                 // free reloads the ammunition showed, whether or not the watch brought them
        bool running = false;
    };

    Tried& TriesOf(Arm a, uint32_t weapon) {
        for (Tried& t : tries_)
            if (t.arm == a && t.weapon == weapon) return t;
        tries_.push_back({a, weapon});
        return tries_.back();
    }
    // This PC's own before the mod's.
    const Card* Find(Arm a, uint32_t weapon) const {
        for (const std::vector<Card>* book : {&cards_, &known_})
            for (const Card& c : *book)
                if (c.arm == a && c.plan.weapon == weapon) return &c;
        return nullptr;
    }
    void Forget(Arm a, uint32_t weapon) {
        for (std::vector<Card>* book : {&cards_, &known_}) std::erase_if(*book, [&](const Card& c) { return c.arm == a && c.plan.weapon == weapon; });
        WeaponPlan& s = shown_[static_cast<int>(a)];
        if (s.weapon == weapon) s = WeaponPlan{};
    }
    void ForgetAll(uint32_t only) {
        const size_t had = cards_.size();
        for (std::vector<Card>* book : {&cards_, &known_}) std::erase_if(*book, [&](const Card& c) { return !only || c.plan.weapon == only; });
        std::erase_if(tries_, [&](const Tried& t) { return !only || t.weapon == only; });
        for (WeaponPlan& s : shown_)
            if (!only || s.weapon == only) s = WeaponPlan{};
        if (had != cards_.size()) Save();
        w_.say("parts learn: " + std::to_string(had - cards_.size()) + " plans forgotten; each is learned again from the game's next own reload");
    }

    void Read() {
        std::string text;
        const bool has = w_.read(&text);
        if (read_ && has == has_ && text == text_) return;
        const bool first = !read_;
        read_ = true;
        has_ = has;
        text_ = text;
        const BookParse p = ParseBook(text);
        cards_ = p.cards;
        lost_ = !p.errors.empty();
        for (WeaponPlan& s : shown_) s = WeaponPlan{};  // looked at again before they are given out
        if (has || !first) w_.say(std::to_string(cards_.size()) + " weapons' plans " + (has ? "read from the file" : "gone with the file"));
        for (const std::string& e : p.errors) w_.say(e);
    }
    bool Save() {
        if (lost_ && w_.keep(text_)) lost_ = false;
        text_ = BookText(cards_);
        has_ = w_.write(text_);
        return has_;
    }

    void Check(Arm arm) {
        WeaponPlan& shown = shown_[static_cast<int>(arm)];
        Now& now = now_[static_cast<int>(arm)];
        Ammo a;
        if (!w_.ammo(arm, &a)) return;  // not read just now: what was shown is still for that weapon only
        if (!a.weapon) {                // an empty hand: shot off, thrown away
            now = Now{};
            return;
        }
        Rigged r;
        const bool rigged = w_.rig(arm, &r) && r.weapon == a.weapon;
        if (rigged || now.ammo.weapon != a.weapon) {
            now.measured = rigged && r.measured;
            now.top = rigged ? TopOf(r.rest, r.toWeapon, r.measured, arm) : kPlainUp;
        }
        now.ammo = a;
        // A free reload the watch never brings must not make the weapon reload by itself for good.
        for (Tried& t : tries_) {
            if (t.arm != arm || t.weapon != a.weapon || !t.free) continue;
            if (t.running && !a.reloading && ++t.seen > kMostFree) t.free = false, t.frees = kMostFree;
            t.running = a.reloading;
        }
        const Card* found = Find(arm, a.weapon);
        if (!found) {
            shown = WeaponPlan{};
            return;
        }
        if (!rigged) {
            if (shown.weapon != a.weapon) shown = WeaponPlan{};
            return;
        }
        const Card& c = *found;
        std::string other;
        if (static_cast<int>(r.names.size()) != c.bones || MarkOf(r.names, r.parents) != c.mark || (!r.model.empty() && !c.model.empty() && r.model != c.model))
            other = "its model is another than the one the plan was learned from";
        else if (ByHand(a.feed) && a.magazineSize != c.size)
            other = "its magazine holds " + std::to_string(a.magazineSize) + " now, not " + std::to_string(c.size);
        // In a reload's first moment its time may be an old one: only what two looks find counts.
        const bool slow = a.reloading && a.total > 0.05f && std::fabs(a.total - c.plan.seconds) > 0.1f * c.plan.seconds;
        int& times = otherTime_[static_cast<int>(arm)];
        times = slow ? times + 1 : 0;
        if (other.empty() && times >= 2) other = "the game's reload takes another time now";
        if (other.empty()) {
            uint32_t& waits = waits_[static_cast<int>(arm)];
            if (!r.measured) {
                if (waits != a.weapon) w_.say(PlanText(c.plan, arm) + "; it waits until it is measured how the model stands in the hand");
                waits = a.weapon;
                shown = WeaponPlan{};
                return;
            }
            waits = 0;
            shown = InFrame(c.plan, c.toWeapon, r.toWeapon);  // measured anew in every run of the game, never to the last digit
            return;
        }
        w_.say(std::string(arm == Arm::Left ? "L" : "R") + " arm " + std::to_string(a.weapon) + ": " + other + ": learned again");
        Forget(arm, a.weapon);
        Save();
    }

    World w_;
    std::vector<Card> cards_;
    std::vector<Card> known_;          // the mod's own, less those that did not fit or were put aside
    std::vector<Tried> tries_;
    Now now_[kArms];
    bool mayFree_ = false;             // `parts free`
    WeaponPlan shown_[kArms];
    std::string text_;
    bool read_ = false, has_ = false, lost_ = false;
    int otherTime_[kArms] = {};
    uint32_t waits_[kArms] = {};       // said that this weapon's plan waits for the measure
    bool asked_ = false;
    uint32_t askedFor_ = 0;
};

}  // namespace rv::reload::plans
