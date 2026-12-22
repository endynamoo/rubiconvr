#pragma once
// Keeps a weapon's own moving parts where the player has them (docs/RELOAD-PARTS.md "The hold"): the cover up until it is
// pressed and along the hand while it is, the gun's own magazine out of sight until one is put in. PartsWanted says what,
// WeaponPlan between which places, PartWatch.h where the weapon's pose is.
//
// Where it is written: into the weapon model's own hkaPose, as the arms are written into the AC's (body/Vrik.cpp `at
// pose`). The weapon's pose hangs off an object of the same class, at the same place, as the AC's own (run14's names:
// "CSPartsModelIns(WP_R_1820).chrDecoAnimData.animpose" +0xA0 "AnimCtrl(WP_R_1820).m_animPose"; the AC's:
// "ChrIns(c0000).m_animToMdlModifier" +0xA0). That the picture is made from it is seen live for the arms, NOT YET for a
// weapon: `parts test` shows it. Should it not show, the same answer goes into the draw data instead (HeldPose, below).
//
// Letting go: the parts go back to the game's own places in kEase, and then nothing is written any more. Not only "stop
// writing": a weapon's pose may stand still while nothing animates it, and ours would stay in it for good. So the last
// write of a hold puts the game's own values back over whatever still holds ours.
//
// Pure (no Windows or game code) down to the live part at the end: part_hold_selftest, over the bridge's fake memory.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "body/BodyFind.h"
#include "body/BodyPose.h"
#include "body/VrikMath.h"
#include "bridge/Memory.h"
#include "reload/PartPlan.h"
#include "reload/PartTypes.h"
#include "reload/PartWatch.h"

namespace rv::reload::parthold {

using body::Qs;
using body::Xf;
using bridge::Memory;
using stereo::Quat;

inline constexpr size_t kQs = body::kQsSize;
inline constexpr int kMostBones = kMostTrackBones;
inline constexpr uint64_t kFreshMs = 250;     // a PartsWanted older than this holds nothing
inline constexpr float kEase = 0.1f;          // s: from the game's pose to the player's, and back
inline constexpr float kGone = 0.02f;         // the hidden magazine's size: a few millimetres inside the gun. Not 0: a
                                              // matrix nobody can invert, and body::PlausibleQs calls it no bone at all
inline constexpr float kInside = 0.5f;        // m: `hide inside` pushes it this far on into the gun
inline constexpr float kFarthest = 8.0f;      // m: a part further from its shut place than this is no part of this gun
inline constexpr double kRestSeconds = 0.3;   // the gun still for this long: that is how it looks at rest

// ---- The words -------------------------------------------------------------------------------------------------------
//
// In rubiconvr_reload.txt, lines that start with `parts` (the other parts read their own from the same lines):
//   parts off                     no part is held (nor by `parts test`)
//   parts test                    a trial without hands, right arm: each time the magazine runs empty, the bone that went up
//                                 furthest in the game's last reload is held up for 3 s, then let down slowly, and the one
//                                 that fell is out of sight meanwhile. The first reload is only watched; the trial follows
//                                 it at once
//   parts test now                ... over and over, whatever is in the magazine
//   parts test [now] bone N UP    bone N of the weapon's skeleton, UP metres up (0.02 to 3): nothing to watch first.
//                                 `parts test now bone 0 0.4` lifts the whole gun: does the picture follow the pose at all?
//   parts test [now] hide N       bone N out of sight (after `bone N UP`, or alone)
//   parts hide scale|inside       the gun's own magazine out of sight by size (the default), or pushed into the gun
//   parts write off               worked out and published, not written into the pose

struct Config {
    bool on = true, write = true, inside = false;
    bool test = false, testNow = false;
    int testBone = -1, testHide = -1;  // both -1: what the game's reload lifts most, and what falls out of the gun
    float testUp = 0;
};
struct ConfigParse {
    Config config;
    std::string notes, errors;
};

inline ConfigParse ParseConfig(const std::string& text) {
    ConfigParse r;
    Config& c = r.config;
    std::istringstream in(text);
    std::string line;
    int no = 0;
    while (std::getline(in, line)) {
        ++no;
        if (no == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        line = line.substr(0, line.find('#'));
        for (char& ch : line) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) w.push_back(s);
        if (w.size() == 1 && (w[0] == "off" || w[0] == "on")) c.on = w[0] == "on";  // the whole feature's word
        if (w.size() < 2 || w[0] != "parts") continue;
        auto error = [&](const char* what) { r.errors += (r.errors.empty() ? "" : "; ") + ("line " + std::to_string(no) + ": " + what); };
        const bool off = w.size() == 3 && w[2] == "off", on = w.size() == 2 || (w.size() == 3 && w[2] == "on");
        if ((w[1] == "off" || w[1] == "on") && w.size() == 2) {
            c.on = w[1] == "on";
        } else if (w[1] == "hide") {
            if (w.size() == 3 && (w[2] == "scale" || w[2] == "inside")) c.inside = w[2] == "inside";
            else error("parts hide takes scale or inside");
        } else if (w[1] == "write") {
            if (on || off) c.write = !off;
            else error("parts write takes on or off");
        } else if (w[1] == "test") {
            if (off) {
                c.test = false;
                continue;
            }
            size_t i = 2;
            const bool now = i < w.size() && w[i] == "now";
            if (now) ++i;
            int bone = -1, hide = -1;
            float up = 0;
            bool good = true;
            auto number = [&](const std::string& s) {
                char* end = nullptr;
                const long n = std::strtol(s.c_str(), &end, 10);
                good &= end != s.c_str() && !*end && n >= 0 && n < kMostBones;
                return static_cast<int>(n);
            };
            if (i + 3 <= w.size() && w[i] == "bone") {
                char* end = nullptr;
                bone = number(w[i + 1]);
                up = std::strtof(w[i + 2].c_str(), &end);
                good &= !*end && std::fabs(up) >= 0.02f && std::fabs(up) <= 3;
                i += 3;
            }
            if (i + 2 <= w.size() && w[i] == "hide") {
                hide = number(w[i + 1]);
                i += 2;
            }
            if (!good || i != w.size()) {
                error("parts test takes now, then bone with its number (0 to 63) and metres up (0.02 to 3), then hide with a number");
                continue;
            }
            c.test = true;
            c.testNow = now;
            c.testBone = bone;
            c.testHide = hide;
            c.testUp = up;
        }  // any other word is another part's
    }
    if (!c.on) {
        c.test = false;
        r.notes = "off: every part of the gun is the game's";
        return r;
    }
    r.notes = std::string("the held parts are ") + (c.write ? "written into the weapon's pose" : "worked out only, NOT written") +
              ", its own magazine is hidden " + (c.inside ? "inside the gun" : "by its size");
    if (c.test) {
        char s[160];
        if (c.testBone >= 0) std::snprintf(s, sizeof(s), "; TEST: bone %d of the right gun held %.2f m up for 3 s", c.testBone, c.testUp);
        else if (c.testHide >= 0) std::snprintf(s, sizeof(s), "; TEST: the right gun for 3 s");
        else std::snprintf(s, sizeof(s), "; TEST: the part of the right gun that the game's reload lifts most, held up for 3 s");
        r.notes += s;
        if (c.testHide >= 0) r.notes += " with bone " + std::to_string(c.testHide) + " out of sight";
        r.notes += c.testNow ? ", over and over" : ", each time the magazine runs empty";
    }
    return r;
}

// ---- What is wanted of one arm ------------------------------------------------------------------------------------

struct Want {
    bool hold = false, magazineOut = false;
    float open[kMostParts] = {};
    bool operator==(const Want& o) const {
        return hold == o.hold && magazineOut == o.magazineOut && std::equal(open, open + kMostParts, o.open);
    }
};
inline Want WantOf(const PartsWanted& w, int arm, uint32_t weapon, uint64_t now) {
    Want out;
    if (arm < 0 || arm >= kArms || !w.hold[arm] || !weapon || w.weapon[arm] != weapon || now > w.tickMs + kFreshMs) return out;
    out.hold = true;
    out.magazineOut = w.magazineOut[arm];
    for (int i = 0; i < kMostParts; ++i) {
        const float k = w.open[arm][i];
        out.open[i] = std::isfinite(k) ? std::clamp(k, 0.0f, 1.0f) : 0.0f;
    }
    return out;
}

// ---- Places ----------------------------------------------------------------------------------------------------------

inline Qs ToQs(const Xf& x) {
    Qs q;
    q.t = x.t;
    q.s = {vrik::Len(x.r0), vrik::Len(x.r1), vrik::Len(x.r2)};
    q.q = vrik::FromAxes(vrik::UnitOr(x.r0, {1, 0, 0}), vrik::UnitOr(x.r1, {0, 1, 0}), vrik::UnitOr(x.r2, {0, 0, 1}));
    return q;
}
inline std::vector<Qs> ToQs(const std::vector<Xf>& x) {
    std::vector<Qs> out;
    out.reserve(x.size());
    for (const Xf& b : x) out.push_back(ToQs(b));
    return out;
}
// A transform that may be written: vrik::Writable, but any scale from nothing up (a gun may hide a part of its own that way).
inline bool Sound(const Qs& x) {
    if (!vrik::Finite(x.t) || !vrik::Finite(x.s) || !vrik::FiniteQ(x.q) || !(vrik::Len(x.t) < 1e4f)) return false;
    const float q = std::sqrt(x.q.x * x.q.x + x.q.y * x.q.y + x.q.z * x.q.z + x.q.w * x.q.w);
    auto size = [](float v) { return v >= 0 && v <= 100; };
    return std::fabs(q - 1) <= 0.005f && size(x.s.x) && size(x.s.y) && size(x.s.z);
}
inline Qs Rigid(Qs x) {
    x.s = {1, 1, 1};
    return x;
}
inline Qs Blend(const Qs& a, const Qs& b, float k) {
    Qs out;
    out.t = vrik::Lerp(a.t, b.t, k);
    out.q = vrik::Nlerp(a.q, b.q, k);
    out.s = vrik::Lerp(a.s, b.s, k);
    return out;
}

// A part `k` of its way from `shut` (0) to `open` (1): along a line, or round the hinge the two places have between them
// (a lid whose bone sits off its hinge would cut the corner on a line).
inline Qs Between(const Qs& shut, const Qs& open, float k) {
    k = std::clamp(k, 0.0f, 1.0f);
    if (k <= 0) return shut;
    if (k >= 1) return open;
    Qs out = Blend(shut, open, k);
    Quat d = vrik::QNorm(vrik::QMul(open.q, vrik::QConj(shut.q)));
    if (d.w < 0) d = {-d.x, -d.y, -d.z, -d.w};
    V3 axis{d.x, d.y, d.z};
    const float half = std::atan2(vrik::Len(axis), d.w);
    if (half < 0.5f * vrik::kRad || !vrik::Unit(&axis)) return out;
    // open = turn(shut) + move: a turn about a point c and a slide along the axis.
    const V3 move = open.t - vrik::Rot(d, shut.t);
    const float slide = vrik::Dot(move, axis);
    const V3 flat = move - axis * slide;
    const V3 c = (flat + vrik::Cross(axis, flat) * (std::cos(half) / std::sin(half))) * 0.5f;
    if (!vrik::Finite(c) || vrik::Len(c - shut.t) > 20) return out;  // hardly a hinge
    const Quat turn = vrik::AxisAngle(axis, 2 * half * k);
    out.t = c + vrik::Rot(turn, shut.t - c) + axis * (slide * k);
    out.q = vrik::QNorm(vrik::QMul(turn, shut.q));
    return out;
}

// ---- The bones as they should be ---------------------------------------------------------------------------------------

struct Pose {
    std::vector<Qs> local, model;  // each bone in its parent, and in the weapon model's own space
};
enum : uint8_t { kMovedModel = 1, kMovedLocal = 2 };  // as vrik::Solution's

// What stays the same of a gun.
struct Gun {
    std::vector<int16_t> parents;  // a parent comes before its children
    std::vector<Qs> home;          // the gun at rest, model space
    Xf toWeapon;                   // watch::Rig::toWeapon: from the model's space to the plan's
};

struct Answer {
    bool ok = false;
    const char* why = "";
    Pose pose;
    std::vector<uint8_t> moved;
};

// `game`: the bones as the game has them now. `k`: how far the held ones are the player's (0..1; the ease). A part's places
// are given with everything else at home, so it is put into its parent as it hangs there at home, and rides with that
// parent as the game moves it; its children ride with it, and so do its twins (`with`), each by the part's own way.
// The hidden magazine is hidden whole, whatever `k`: ours is in the hand by then, or ours has just become it.
inline Answer Posed(const WeaponPlan& plan, const Want& w, const Gun& g, const Pose& game, float k, bool inside = false) {
    Answer a;
    const int n = static_cast<int>(g.parents.size());
    auto fail = [&](const char* why) {
        a.why = why;
        return a;
    };
    if (!plan.ok) return fail("this weapon has no plan");
    if (n <= 0 || n > kMostBones || static_cast<int>(g.home.size()) != n || static_cast<int>(game.local.size()) != n ||
        static_cast<int>(game.model.size()) != n)
        return fail("the gun's bones do not add up");
    for (int i = 0; i < n; ++i)
        if (g.parents[i] >= i || g.parents[i] < -1) return fail("a bone comes before its parent");
    a.pose = game;
    a.moved.assign(static_cast<size_t>(n), 0);
    const Xf back = body::InvRigid(g.toWeapon);
    auto inModel = [&](const Xf& x) { return ToQs(body::Compose(x, back)); };
    auto put = [&](int b, const Qs& at, float share) {
        const int p = g.parents[b];
        const Qs held = p >= 0 ? vrik::LocalFromModel(g.home[p], at) : at;
        a.pose.local[b] = share >= 1 ? held : Blend(game.local[b], held, share);
        a.moved[b] |= kMovedLocal;
    };
    k = std::clamp(k, 0.0f, 1.0f);
    for (int i = 0; i < std::min(plan.parts, kMostParts); ++i) {
        const PartStep& s = plan.part[i];
        if (s.kind == PartKind::None) continue;
        if (s.bone < 0 || s.bone >= n) return fail("the plan names a bone this gun has not");
        const Qs shut = inModel(s.shut), at = Between(shut, inModel(s.open), w.open[i]);
        if (!vrik::Finite(at.t) || vrik::Len(at.t - shut.t) > kFarthest) return fail("the plan carries a part away from the gun");
        put(s.bone, at, k);
        const Qs way = vrik::Mul(Rigid(at), vrik::Inverse(Rigid(shut)));
        for (int b = 0; b < n; ++b)
            if ((s.with >> b & 1) && b != s.bone) put(b, vrik::Mul(way, g.home[b]), k);
    }
    for (int b = 0; b < n; ++b)  // the game's reload opens them, ours does not
        if ((plan.still >> b & 1) && !(a.moved[b] & kMovedLocal)) put(b, g.home[b], k);
    if (plan.magazineBone >= n) return fail("the plan's magazine is a bone this gun has not");
    if (plan.magazineBone >= 0) {
        for (int b = 0; b < n; ++b) {
            if ((b != plan.magazineBone && !(plan.magazineWith >> b & 1)) || (a.moved[b] & kMovedLocal)) continue;
            Qs in = b == plan.magazineBone ? inModel(plan.magazineIn) : g.home[b];
            if (w.magazineOut && inside) in.t = in.t + vrik::UnitOr(body::ApplyDir(back, plan.into), {0, 1, 0}) * kInside;
            else if (w.magazineOut) in.s = in.s * kGone;
            put(b, in, w.magazineOut ? 1 : k);
        }
    }
    bool any = false;
    for (int i = 0; i < n; ++i) {
        const int p = g.parents[i];
        if (!(a.moved[i] & kMovedLocal) && !(p >= 0 && (a.moved[p] & kMovedModel))) continue;
        a.pose.model[i] = p >= 0 ? vrik::Mul(a.pose.model[p], a.pose.local[i]) : a.pose.local[i];
        a.moved[i] |= kMovedModel;
        any = true;
        if (!Sound(a.pose.model[i]) || !Sound(a.pose.local[i])) return fail("a held bone would come out as no bone");
    }
    if (!any) return fail("the plan holds no bone of this gun");
    a.ok = true;
    return a;
}

// For the writer of the draw data (docs/BONE-PALETTE.md), the other way to show the same answer: a held bone's palette entry
// E = bind x bone x V becomes E x V^-1 x Change x V, whatever the bind. Row vectors, as there.
struct HeldPose {
    uint64_t tickMs = 0;       // GetTickCount64; older than kFreshMs: nothing is held
    uint32_t weapon = 0, generation = 0;  // watch::Watched's
    int32_t bones = 0;         // 0: nothing is held
    uint8_t moved[kMostBones] = {};
    Qs game[kMostBones], posed[kMostBones];  // model space
};
inline Xf Change(const HeldPose& h, int bone) {
    return body::Compose(body::FromQs(vrik::Inverse(h.game[bone])), body::FromQs(h.posed[bone]));
}

// ---- In and out without a jump ------------------------------------------------------------------------------------------

class Grip {
public:
    void Reset() { *this = Grip{}; }
    // How far the parts are the player's now, 0..1; `held` gets what to hold (the last word while it goes out).
    float Step(const Want& now, double at, Want* held) {
        const float dt = last_ < 0 ? 0.0f : static_cast<float>(std::clamp(at - last_, 0.0, 0.05));
        last_ = at;
        if (now.hold) want_ = now;
        else want_.magazineOut = false;
        k_ = std::clamp(k_ + (now.hold ? dt : -dt) / kEase, 0.0f, 1.0f);
        if (now.hold && k_ <= 0) k_ = 1e-3f;  // the first moment: the magazine is out of sight at once
        *held = want_;
        return k_ * k_ * (3 - 2 * k_);
    }
    bool Out() const { return k_ <= 0; }

private:
    Want want_;
    float k_ = 0;
    double last_ = -1;
};

// ---- What the game has in the arrays, and what we put over it -------------------------------------------------------------

enum : int { kLocalArray = 0, kModelArray = 1, kArrays = 2 };

class Keeper {
public:
    struct Counts {
        uint32_t looks = 0, stood = 0;     // looks while something of ours was in; ... and all of it still was
        uint32_t takes = 0;                // looks that found the game had written over it
        uint32_t of[kArrays] = {};         // ... in the local array; in the model one (which the game may also make anew from
                                           // our local ones: then it is ours again but for the last digit)
        uint32_t torn = 0;                 // looks in the middle of the game's own blend
        uint32_t writes = 0, refused = 0;  // runs of bones written; refused by the bridge
    };

    void Reset() {
        const Counts keep = count;
        *this = Keeper{};
        count = keep;
    }
    bool Live() const { return live_; }
    // Every bone was seen whole once (`both`: in the local array too).
    bool Have(bool both) const { return have_[kModelArray] && (!both || have_[kLocalArray]); }

    // The arrays as just read (local empty: there is none). `home`: the scale each bone has when the game is done with it.
    // True when the game had taken something of ours back.
    bool See(const std::vector<uint8_t>& local, const std::vector<uint8_t>& model, const std::vector<Qs>& home) {
        now_[kLocalArray] = local;
        now_[kModelArray] = model;
        bool torn = false, took[kArrays] = {};
        for (int a = 0; a < kArrays; ++a) {
            const std::vector<uint8_t>& now = now_[a];
            const size_t n = now.size() / kQs;
            if (game_[a].size() != now.size()) {
                game_[a] = ours_[a] = now;
                is_[a].assign(n, 0);
                good_[a].assign(n, 0);
            }
            for (size_t i = 0; i < n; ++i) {
                const uint8_t* p = now.data() + i * kQs;
                if (is_[a][i] && std::memcmp(p, ours_[a].data() + i * kQs, kQs) == 0) continue;
                took[a] |= is_[a][i] != 0;
                is_[a][i] = 0;
                if (Whole(body::LoadQs(p), i < home.size() ? home[i].s : V3{1, 1, 1})) {
                    std::memcpy(game_[a].data() + i * kQs, p, kQs);
                    good_[a][i] = 1;
                } else {
                    torn = true;  // the last whole one stands
                }
            }
        }
        const bool back = took[kLocalArray] || took[kModelArray];
        count.torn += torn;
        if (live_) {
            ++count.looks;
            ++(back ? count.takes : count.stood);
        }
        for (int a = 0; a < kArrays; ++a) {
            count.of[a] += took[a];
            have_[a] = !good_[a].empty() && std::find(good_[a].begin(), good_[a].end(), uint8_t{0}) == good_[a].end();
        }
        return back;
    }

    // The game's own pose. `both`: the local array is the pose's, and what the model array says is made from it: ours too
    // once ours is in the local one. So the model places are worked out from the game's local ones. Else the other way.
    Pose Game(const std::vector<int16_t>& parents, bool both) const {
        Pose p;
        const size_t n = game_[kModelArray].size() / kQs;
        p.local.resize(n);
        p.model.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const int up = i < parents.size() ? parents[i] : -1;
            const bool root = up < 0 || static_cast<size_t>(up) >= i;
            if (both) {
                p.local[i] = body::LoadQs(game_[kLocalArray].data() + i * kQs);
                p.model[i] = root ? p.local[i] : vrik::Mul(p.model[up], p.local[i]);
            } else {
                p.model[i] = body::LoadQs(game_[kModelArray].data() + i * kQs);
                p.local[i] = root ? p.model[i] : vrik::LocalFromModel(p.model[up], p.model[i]);
            }
        }
        return p;
    }
    // Both arrays as last seen.
    Pose Now() const {
        Pose p;
        for (int a = 0; a < kArrays; ++a) {
            std::vector<Qs>& to = a == kLocalArray ? p.local : p.model;
            to.resize(now_[a].size() / kQs);
            for (size_t i = 0; i < to.size(); ++i) to[i] = body::LoadQs(now_[a].data() + i * kQs);
        }
        return p;
    }

    // The moved bones of `to` over what is there, and the game's own back into any other bone that still holds ours.
    // `write(array, first bone, bytes, bones)`: false when it was refused.
    template <class Write>
    void Put(const Pose& to, const std::vector<uint8_t>& moved, const Pose& game, bool both, Write&& write) {
        live_ = false;
        for (int a = both ? kLocalArray : kModelArray; a < kArrays; ++a) {
            const uint8_t flag = a == kLocalArray ? kMovedLocal : kMovedModel;
            const std::vector<Qs>& bones = a == kLocalArray ? to.local : to.model;
            const std::vector<Qs>& own = a == kLocalArray ? game.local : game.model;
            std::vector<uint8_t>& now = now_[a];
            const size_t n = std::min({now.size() / kQs, bones.size(), moved.size(), own.size()});
            next_ = now;
            for (size_t i = 0; i < n; ++i) {
                if (moved[i] & flag) vrik::StoreQs(next_.data() + i * kQs, bones[i]);
                else if (is_[a][i]) vrik::StoreQs(next_.data() + i * kQs, own[i]);
            }
            for (size_t i = 0; i < n;) {
                size_t end = i;
                while (end < n && std::memcmp(next_.data() + end * kQs, now.data() + end * kQs, kQs) != 0) ++end;
                if (end == i) {
                    if (moved[i] & flag) Mark(a, i);
                    ++i;
                    continue;
                }
                const bool ok = write(a, static_cast<int>(i), next_.data() + i * kQs, static_cast<int>(end - i));
                ++(ok ? count.writes : count.refused);
                for (; i < end; ++i) {
                    if (!ok) continue;  // what stood there stands: ours of before is still known as ours
                    std::memcpy(now.data() + i * kQs, next_.data() + i * kQs, kQs);
                    is_[a][i] = 0;
                    if (moved[i] & flag) Mark(a, i);
                }
            }
        }
        for (const std::vector<uint8_t>& is : is_)
            for (uint8_t b : is) live_ |= b != 0;
    }
    template <class Write>
    void PutBack(const Pose& game, bool both, Write&& write) {
        Put(game, std::vector<uint8_t>(game.model.size(), 0), game, both, write);
    }

    Counts count;

private:
    void Mark(int a, size_t i) {
        is_[a][i] = 1;
        std::memcpy(ours_[a].data() + i * kQs, now_[a].data() + i * kQs, kQs);
    }
    // The game is done with this bone (body/VrikPlan.h WholeQs has the story: in the middle of a blend every number is a
    // weighted sum, and the scale is the last to come right). A weapon may hide a part by scaling it to nothing.
    static bool Whole(const Qs& x, V3 scale) {
        if (!Sound(x)) return false;
        auto same = [](float a, float b) { return std::fabs(a - b) <= 0.01f * std::max(1.0f, std::fabs(b)); };
        return (same(x.s.x, scale.x) && same(x.s.y, scale.y) && same(x.s.z, scale.z)) || vrik::Len(x.s) < 0.005f;
    }

    std::vector<uint8_t> now_[kArrays], game_[kArrays], ours_[kArrays], next_;
    std::vector<uint8_t> is_[kArrays];    // by bone: ours is in
    std::vector<uint8_t> good_[kArrays];  // by bone: game_ was seen whole
    bool live_ = false, have_[kArrays] = {};
};

// ---- The game's objects ---------------------------------------------------------------------------------------------------

// Where one weapon's pose is: the one place that says which of its poses is written.
struct Target {
    uint64_t player = 0, poser = 0, poserVt = 0, pose = 0, skeleton = 0, skeletonVt = 0, local = 0, model = 0;
    int bones = 0;
    uint32_t weapon = 0, generation = 0;
    // The watch's own check, the whole way from the player to these bones (watch::StillThere). A weapon that was taken off
    // may be freed and still look whole: only that way says whose it is.
    bool (*whole)(const watch::Watched& w) = nullptr;
    watch::Watched seen;
    bool SamePlace(const Target& o) const {
        return pose == o.pose && skeleton == o.skeleton && local == o.local && model == o.model && bones == o.bones && poser == o.poser &&
               weapon == o.weapon;
    }
};
inline Target TargetOf(const watch::Watched& w, uint64_t skeletonVt, bool (*whole)(const watch::Watched&)) {
    Target t;
    if (!w.ok) return t;
    t.whole = whole;
    t.seen = w;
    t.player = w.player;
    t.poser = w.poser;
    t.poserVt = w.poserVt;
    t.pose = w.pose;
    t.skeleton = w.skeleton;
    t.skeletonVt = skeletonVt;
    t.local = w.local;
    t.model = w.posed;
    t.bones = w.bones;
    t.weapon = w.weapon;
    t.generation = w.generation;
    return t;
}
// Every step read again, right before a write. The player himself is the caller's to check (bridge::Player::Find).
inline bool StillThere(Memory& m, const Target& t, const char** why) {
    uint64_t pose = 0, skeleton = 0;
    body::HkArray local, model;
    *why = "the weapon's pose is not known";
    if (!t.poser || !t.pose || !t.model || t.bones <= 0 || t.bones > kMostBones) return false;
    *why = "the weapon model is gone";
    if (!m.HasVtable(t.poser, t.poserVt)) return false;
    *why = "its pose is another";
    if (!m.Read(static_cast<uintptr_t>(t.poser + watch::kPoserPose), &pose) || pose != t.pose) return false;
    *why = "its skeleton is another";
    if (!m.Read(static_cast<uintptr_t>(t.pose + watch::kPoseSkeleton), &skeleton) || skeleton != t.skeleton ||
        !m.HasVtable(skeleton, t.skeletonVt))
        return false;
    *why = "its bones are elsewhere";
    if (!m.Read(static_cast<uintptr_t>(t.pose + watch::kPoseModel), &model) || model.data != t.model || model.size != t.bones) return false;
    if (t.local &&
        (!m.Read(static_cast<uintptr_t>(t.pose + watch::kPoseLocal), &local) || local.data != t.local || local.size != t.bones))
        return false;
    *why = "the player no longer has this weapon";
    if (t.whole && !t.whole(t.seen)) return false;
    *why = "";
    return true;
}

// ---- One arm ------------------------------------------------------------------------------------------------------------

// Bones into one of the pose's two arrays, through the bridge.
struct Writer {
    Memory& m;
    const Target& t;
    bool operator()(int array, int first, const uint8_t* bytes, int count) const {
        const uint64_t data = array == kLocalArray ? t.local : t.model;
        return m.WriteBytes(static_cast<uintptr_t>(data + static_cast<uint64_t>(first) * kQs), bytes, static_cast<size_t>(count) * kQs);
    }
};

class ArmParts {
public:
    struct In {
        double now = 0;                 // s
        Target target;                  // found when target.pose is set
        const watch::Rig* rig = nullptr;
        const WeaponPlan* plan = nullptr;
        Want want;
        bool may = false;               // in play, the camera at the AC's eyes, the bridge lets us
        uint64_t player = 0;            // the player, read just now
        bool write = true, inside = false;
        bool atRest = false;            // loaded, no reload runs: how it stands now may be how it rests
    };

    // One look, and what follows from it. True while something is held (look again at once).
    bool Step(Memory& m, const In& in) {
        why = "";
        if (!in.target.SamePlace(target_)) {
            // Another weapon, or another AC: the old one's bones are its own again, if it is still the player's.
            if (keep_.Live() && in.player && in.player == target_.player) Release(m);
            Take(in);
        } else if (in.rig && in.rig != rig_ && !holds_) {
            // The same bones known better: how the gun stands in the hand is measured some seconds after it was found.
            if (in.rig->parents != gun_.parents) Take(in);
            rig_ = in.rig;
            gun_.toWeapon = in.rig->toWeapon;
        }
        target_.player = in.target.player;
        target_.generation = in.target.generation;
        target_.seen = in.target.seen;
        if (!target_.pose || !in.rig || gun_.parents.size() != static_cast<size_t>(target_.bones)) return No("the weapon's pose is not found");
        if (!in.may || !in.player || in.player != target_.player) {
            if (keep_.Live() && in.player && in.player == target_.player) Release(m);
            keep_.Reset();
            grip_.Reset();
            return No("not in play");
        }
        if (!Read(m)) return No("its bones could not be read");
        const bool back = keep_.See(read_[kLocalArray], read_[kModelArray], gun_.home);
        if (!keep_.Have(both_)) return No("no whole look at its pose yet");
        if (!keep_.Live()) Learn(in);
        share = grip_.Step(in.want, in.now, &held_);
        if (grip_.Out()) {
            if (keep_.Live()) Release(m);
            return No("");
        }
        // Between two of the game's own writes nothing changes but the hand: once a millisecond is plenty.
        if (!back && holds_ && held_ == posedFor_ && in.now - posedAt_ < 0.001) return true;
        game_ = keep_.Game(gun_.parents, both_);
        if (gun_.home.empty()) gun_.home = game_.model;
        answer_ = Posed(in.plan ? *in.plan : WeaponPlan{}, held_, gun_, game_, share, in.inside);
        posedAt_ = in.now;
        posedFor_ = held_;
        if (!answer_.ok) {
            if (keep_.Live()) Release(m);
            return No(answer_.why);
        }
        holds_ = true;
        ++answers;
        if (!in.write) {
            if (keep_.Live()) Release(m);
            why = "parts write off";
        } else if (!StillThere(m, target_, &why)) {
            keep_.Reset();
        } else {
            keep_.Put(answer_.pose, answer_.moved, game_, both_, Writer{m, target_});
        }
        return true;
    }

    bool Holds() const { return holds_; }             // the last Step held something: Held() is it
    const Answer& Held() const { return answer_; }
    const Pose& Game() const { return game_; }        // the game's own, as the answer was made from it
    const Gun& TheGun() const { return gun_; }
    bool Knows(const watch::Rig* rig) const { return rig && rig == rig_; }  // TheGun is made of this one
    bool RestSeen() const { return restSeen_; }       // home is the gun as it stood in play, not only its skeleton's rest
    bool Both() const { return both_; }               // both arrays are written
    bool Live() const { return keep_.Live(); }        // something of ours is in the game's arrays
    Pose Now() const { return keep_.Now(); }          // as they stood at the last look
    Keeper::Counts TakeCounts() {
        const Keeper::Counts c = keep_.count;
        keep_.count = {};
        return c;
    }
    const char* why = "";   // nothing is held or written: the reason
    float share = 0;        // the ease
    uint32_t answers = 0;   // worked out so far

private:
    bool No(const char* because) {
        why = because;
        holds_ = false;
        share = 0;
        return false;
    }
    void Take(const In& in) {
        keep_.Reset();
        grip_.Reset();
        gun_ = Gun{};
        both_ = holds_ = restSeen_ = false;
        still_.clear();
        target_ = in.target;
        rig_ = nullptr;
        if (!in.rig || !target_.pose) return;
        rig_ = in.rig;
        gun_.parents = in.rig->parents;
        gun_.toWeapon = in.rig->toWeapon;
        gun_.home = ToQs(in.rig->rest);
        if (gun_.home.size() != gun_.parents.size()) gun_.home.clear();
    }
    bool Read(Memory& m) {
        const size_t size = static_cast<size_t>(target_.bones) * kQs;
        read_[kLocalArray].resize(target_.local ? size : 0);
        read_[kModelArray].resize(size);
        return m.ReadBytes(static_cast<uintptr_t>(target_.model), read_[kModelArray].data(), size) &&
               (!target_.local || m.ReadBytes(static_cast<uintptr_t>(target_.local), read_[kLocalArray].data(), size));
    }
    // The game's own values over whatever still holds ours, looked at again just before.
    void Release(Memory& m) {
        const char* gone = "";
        if (StillThere(m, target_, &gone) && Read(m)) {
            keep_.See(read_[kLocalArray], read_[kModelArray], gun_.home);
            if (keep_.Live()) keep_.PutBack(keep_.Game(gun_.parents, both_), both_, Writer{m, target_});
        }
        keep_.Reset();
    }
    // Nothing of ours is in: whether the two arrays are one pose, and how the gun stands at rest.
    void Learn(const In& in) {
        if (both_ && !in.atRest) return;
        const Pose now = keep_.Now();
        const size_t n = now.model.size();
        if (!both_ && now.local.size() == n) {
            size_t agree = 0;
            for (size_t i = 0; i < n; ++i) {
                const int p = gun_.parents[i];
                if (p >= static_cast<int>(n)) return;
                const vrik::QsDiff d = vrik::Diff(p >= 0 ? vrik::Mul(now.model[p], now.local[i]) : now.local[i], now.model[i]);
                if (d.metres < 0.002f && d.radians < 0.2f * vrik::kRad) ++agree;
            }
            both_ = agree * 10 >= n * 9;
        }
        if (!in.atRest) {
            still_.clear();
            return;
        }
        bool same = still_.size() == n;
        for (size_t i = 0; same && i < n; ++i) {
            const vrik::QsDiff d = vrik::Diff(still_[i], now.model[i]);
            same = d.metres < 0.001f && d.radians < 0.1f * vrik::kRad && vrik::Len(still_[i].s - now.model[i].s) < 0.01f;
        }
        if (!same) {
            still_ = now.model;
            stillSince_ = in.now;
        } else if (in.now - stillSince_ >= kRestSeconds) {
            gun_.home = still_;
            restSeen_ = true;
        }
    }

    Target target_;
    const watch::Rig* rig_ = nullptr;
    Gun gun_;
    Keeper keep_;
    Grip grip_;
    Want held_, posedFor_;
    Pose game_;
    Answer answer_;
    std::vector<uint8_t> read_[kArrays];
    std::vector<Qs> still_;
    double stillSince_ = 0, posedAt_ = -1;
    bool both_ = false, holds_ = false, restSeen_ = false;
};

// ---- The trial without hands (`parts test`) --------------------------------------------------------------------------------

// The bone that the game's own reload lifts most against its parent. A lid swings about its bone, so what counts is the lift
// of the bone and of the points half a metre before and behind it; a bone that drops (the magazine) is none.
class Lifted {
public:
    void Reset() { *this = Lifted{}; }
    // `up`: the gun's upper side in the weapon model's space, unit; `along`: its barrel.
    void See(const Gun& g, const std::vector<Qs>& now, V3 up, V3 along) {
        const size_t n = std::min({g.parents.size(), g.home.size(), now.size(), static_cast<size_t>(kMostBones)});
        for (size_t i = 0; i < n; ++i) {
            const int p = g.parents[i];
            if ((dropped_ >> i & 1) || !(vrik::Len(now[i].s) > 0.5f * vrik::Len(g.home[i].s))) continue;
            // Where it would be with its parent at home.
            const Qs at = p >= 0 && static_cast<size_t>(p) < n ? vrik::Mul(g.home[p], vrik::LocalFromModel(now[p], now[i])) : now[i];
            const Qs way = vrik::Mul(Rigid(at), vrik::Inverse(Rigid(g.home[i])));
            auto lift = [&](V3 q) { return vrik::Dot(way.t + vrik::Rot(way.q, q) - q, up); };
            const V3 o = g.home[i].t;
            const float own = lift(o), most = std::max({own, lift(o + along * 0.5f), lift(o - along * 0.5f)});
            if (own < -0.3f || vrik::Len(at.t - o) > 1.5f) {
                dropped_ |= 1ull << i;
                if (fell < 0 && own < -0.3f) fell = static_cast<int>(i);
                if (bone == static_cast<int>(i)) bone = -1, metres = 0;
                continue;
            }
            if (own < -0.5f * most || most < kLeast || most <= metres) continue;
            bone = static_cast<int>(i);
            metres = most;
            open = at;
        }
    }
    static constexpr float kLeast = 0.03f;  // m: less is a shake
    int bone = -1;
    float metres = 0;
    Qs open;  // the bone at its highest, model space, with the rest of the gun at home
    int fell = -1;  // the first that dropped out of the gun: its magazine, most likely

private:
    uint64_t dropped_ = 0;
};

// Up for 3 s, down in 1.5.
class Trial {
public:
    static constexpr double kUp = 3.0, kDown = 1.5, kPause = 2.0;
    void Reset() { *this = Trial{}; }
    // The part's share, 1 up to 0 down; below 0: nothing is held now. `start` counts only when none runs.
    float Step(double now, bool start) {
        if (from_ < 0 && start && now >= until_) from_ = now;
        if (from_ < 0) return -1;
        const double t = now - from_;
        if (t >= kUp + kDown) {
            from_ = -1;
            until_ = now + kPause;
            return -1;
        }
        return t < kUp ? 1.0f : 1.0f - static_cast<float>((t - kUp) / kDown);
    }
    bool Runs() const { return from_ >= 0; }

private:
    double from_ = -1, until_ = -1e9;
};

// A plan for the trial: `bone` from the gun's rest to `open` (model space), `hide` for a magazine; -1: none.
inline WeaponPlan TrialPlan(const Gun& g, uint32_t weapon, int bone, const Qs& open, int hide) {
    WeaponPlan p;
    const int n = static_cast<int>(g.home.size());
    if (bone >= n || hide >= n || (bone < 0 && hide < 0)) return p;
    p.ok = true;
    p.weapon = weapon;
    p.magazineBone = -1;
    if (hide >= 0 && hide != bone) {
        p.magazineBone = hide;
        p.magazineIn = body::Compose(body::FromQs(g.home[static_cast<size_t>(hide)]), g.toWeapon);
    }
    if (bone < 0) return p;
    p.parts = 1;
    p.part[0].bone = bone;
    p.part[0].kind = PartKind::Press;
    p.part[0].shut = body::Compose(body::FromQs(g.home[static_cast<size_t>(bone)]), g.toWeapon);
    p.part[0].open = body::Compose(body::FromQs(open), g.toWeapon);
    return p;
}

// ---- The live part (PartHold.cpp) ----------------------------------------------------------------------------------------
//
// One thread of ours. It looks at both guns some 250 times a second in play, and without a pause while something is held: as
// the arms' `at pose` does, it puts ours in again the moment the game has written its own. It writes only through the bridge,
// only in play with the camera at the AC's eyes, and only after every pointer was read again.

struct Sources {
    bool (*wanted)(PartsWanted* out) = nullptr;                               // reload::LatestParts
    bool (*plan)(Arm arm, uint32_t weapon, WeaponPlan* out) = nullptr;        // PartPlanStore's
};
// Once, at the mod's start, after the bridge, the ammunition and the watch. Either source may be null: then only the trial
// (`parts test`) holds anything.
void Start(const Sources& sources);

// Any thread, no lock. Whether something of ours is in this arm's weapon bones, or was in the last quarter second
// (watch::Others::writing).
bool Writing(Arm arm);
// What is held now, for whoever writes the draw data. False: nothing.
bool LatestHeld(Arm arm, HeldPose* out);

}  // namespace rv::reload::parthold
