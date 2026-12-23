#pragma once
// A weapon's plan, built from one watched reload of the game's own (docs/RELOAD-PARTS.md "The plan"). The owner, 2026-12-22:
// "make a system that automatically builds it based off that concept". No table made by hand: which bone is the magazine,
// which parts are pressed, pulled or turned, how far and in which order, all come from how the bones moved.
//
//   PartWatch fills a PartTrack; BuildPlan makes the WeaponPlan of it; PartPlanStore keeps it on the player's own PC.
//
// Pure (no Windows or game code): part_plan_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "body/BodyPose.h"
#include "reload/PartTypes.h"
#include "reload/WeaponBones.h"
#include "reload/WellMath.h"

namespace rv::reload {

// ---- One watched reload (PartWatch fills it) --------------------------------------------------------------------------

inline constexpr int kMostTrackBones = 64;  // the masks below; the weapon models seen so far have 4 to 18

struct TrackSample {
    // Seconds since the reload began over PartTrack::seconds: 0 as it begins, 1 where the game's count would end by itself.
    // Under 0 before it, over 1 after it.
    float at = 0;
    float count = -1;                 // the game's own count at that moment, as a share of its total (-1: none runs, or not read)
    uint32_t weapon = 0;              // the arm's weapon at that moment (Ammo::weapon)
    std::vector<body::Xf> bone;       // every bone, in the weapon bone's frame (the model's own space), scale left in
    uint64_t unread = 0;              // bit b: bone b could not be read in this sample; its Xf says nothing
    uint64_t hidden = 0;              // bit b: known NOT to be drawn now (a scale of about 0, a flag, a palette entry)
};

struct PartTrack {
    std::string model;                // WP_R_4610, "" when it is not known
    Arm arm = Arm::Right;             // the left arm's guns have their upper side at -y (aim/HandRay.h)
    uint32_t weapon = 0;              // Ammo::weapon as the reload began
    float seconds = 0;                // the game's own total for this reload
    std::vector<std::string> names;   // the bones', "" for one that could not be read
    std::vector<int16_t> parents;     // -1: a root. A parent comes before its children, as Havok has them
    std::vector<body::Xf> rest;       // the skeleton's reference pose in the same frame (empty: not read); only for the log
    std::vector<TrackSample> sample;  // rising `at`, one a game frame; missing ones are fine
    bool ours = false;                // PartHold wrote bones of this arm during it (Writing(arm)): our own doing, never a plan
    // From the model's own space to the weapon bone's frame, as the samples and `rest` were put into it (watch::Rig::toWeapon).
    // `measured` false: it was not known, they are in the model's own space.
    body::Xf toWeapon;
    bool measured = false;
    int left = -1;                    // rounds still in the magazine as the reload began (-1: not known)
    // How the gun stands when nothing is done with it: loaded, half a second after the last shot and the last reload, for most
    // of the time it was seen so in this run of the game (watch::Stance). Never from the frames before this reload: the last
    // shot's kick is in them (run72). Empty: not known yet. In the same frame as the samples.
    std::vector<body::Xf> stand;
    std::vector<float> stood;         // seconds it was seen there; 0: this bone never stands still, and `stand` is a guess
    uint64_t standHidden = 0;         // bit b: bone b is not drawn then (nor is it known where it is)
    // What its own shots move: the farthest place of each bone in a shot, its parent standing still. `kicks`, bit b: with most
    // of the `shots` that were seen.
    std::vector<body::Xf> kick;
    uint64_t kicks = 0;
    int shots = 0;
};

// What a good track has: from a little before the reload (0.1 s is enough) until the gun has been still again for a tenth of
// the reload, at most to at = 2.5 (without the time in which the count was held). One that breaks off earlier, or in which the
// weapon changes, is handed over all the same: BuildPlan says why it makes no plan of it. A reload that is held (`hold on`) is a
// good track too: `at` runs on, `count` stands, and Unheld takes that out again.

// ---- What came of it --------------------------------------------------------------------------------------------------

struct PlanMade {
    WeaponPlan plan;                   // plan.ok only when nothing about it is in doubt
    std::string why;                   // no plan: the reason, plain words
    std::vector<std::string> notes;    // what was left out, and what is only a guess
    bool wantsFree = false;            // no plan, and it was held (its animation may wait for the count): it takes one that is NOT held
    enum class Clock : uint8_t { Unknown, Own, Count } clock = Clock::Unknown;  // what drives the animation (only a held one tells)
    float magazineOut = 0, magazineBack = 0;  // shares of the reload
};

// The AC's metres to one of the player's (the arms' live scale is about this), and the shortest way a hand still feels as one.
inline constexpr float kAcMetres = 8.19f;
inline constexpr float kFeltWay = 0.04f;    // the player's metres: 0.33 m of the AC. Under it: a tap

namespace planning {

using camwrite::Cross;
using camwrite::Dot;
using camwrite::Len;
using body::Xf;

inline constexpr float kRad = 0.017453292f;
inline constexpr float kLever = 0.5f;       // m: what a turn is worth beside a way: half the size of a part
inline constexpr float kPart = 0.08f;       // m (or 9 degrees): less than this is no part, only a shake
inline constexpr float kStill = 0.02f;      // m (or 2.3 degrees): nothing moves
inline constexpr float kSame = 0.06f;       // m (or 7 degrees): the same pose
inline constexpr float kSettle = 0.08f;     // of the reload: still for this long is at rest
inline constexpr float kLeaves = 0.9f;      // m: further than any part that hangs on the gun goes
inline constexpr float kNearSeat = 0.8f;    // m: the last piece of the magazine's way, which gives the way in
inline constexpr float kMostGap = 0.12f;    // of the reload without a sample: a part could have opened and shut in it
inline constexpr float kTurnDeg = 25;       // from here on a swing is a Turn; under it a fold, pushed like a slide
inline constexpr float kFarthest = 5;       // m from the weapon bone: nothing of a gun is further out
inline constexpr int kFewest = 10;          // samples within the reload
inline constexpr int kFewShots = 3;         // seen, before they say how far a part may go
inline constexpr float kSlideOff = 0.25f;   // m from the barrel's line: nearer it is the barrel that recoils

inline V3 UpOf(Arm a) { return a == Arm::Left ? V3{0, -1, 0} : V3{0, 1, 0}; }
inline V3 RightOf(Arm a) { return Cross(UpOf(a), V3{1, 0, 0}); }  // as WellMath.h GunOf has it
inline V3 UnitOr(V3 v, V3 other) {
    const float l = Len(v);
    return l > 1e-6f && std::isfinite(l) ? v * (1.0f / l) : other;
}

// The bone's place with unit, square axes: scale is the game's business. False for one scaled away.
inline bool Straightened(const Xf& x, Xf* out) {
    if (!body::Finite(x.t) || !body::Finite(x.r0) || !body::Finite(x.r1) || !body::Finite(x.r2)) return false;
    const float a = Len(x.r0), b = Len(x.r1), c = Len(x.r2);
    if (a < 0.02f || b < 0.02f || c < 0.02f) return false;
    Xf o;
    o.t = x.t;
    o.r0 = x.r0 * (1 / a);
    o.r1 = x.r1 - o.r0 * Dot(x.r1, o.r0);
    const float l = Len(o.r1);
    if (l < 0.1f * b) return false;
    o.r1 = o.r1 * (1 / l);
    o.r2 = Cross(o.r0, o.r1);
    if (Dot(o.r2, x.r2) < 0) return false;  // mirrored: no pose of a bone
    *out = o;
    return true;
}

// The rotation of a rigid move: unit axis (right-handed) and degrees, 0 to 180.
inline float TurnOf(const Xf& d, V3* axis) {
    const V3 v{d.r1.z - d.r2.y, d.r2.x - d.r0.z, d.r0.y - d.r1.x};
    const float s = Len(v) * 0.5f, c = (d.r0.x + d.r1.y + d.r2.z - 1) * 0.5f;
    if (axis) {
        if (s > 1e-3f) {
            *axis = v * (0.5f / s);
        } else if (c > 0) {
            *axis = {0, 0, 1};
        } else {  // half a turn: from the largest of the diagonal
            const float x = std::max(0.0f, (d.r0.x + 1) / 2), y = std::max(0.0f, (d.r1.y + 1) / 2), z = std::max(0.0f, (d.r2.z + 1) / 2);
            if (x >= y && x >= z) *axis = UnitOr({x, d.r0.y / 2, d.r0.z / 2}, {1, 0, 0});
            else if (y >= z) *axis = UnitOr({d.r0.y / 2, y, d.r1.z / 2}, {0, 1, 0});
            else *axis = UnitOr({d.r0.z / 2, d.r1.z / 2, z}, {0, 0, 1});
        }
    }
    return std::atan2(s, c) / kRad;
}

// How a point of the weapon's frame moves as a bone goes from `from` to `to`.
inline Xf MoveOf(const Xf& from, const Xf& to) { return body::Compose(body::InvRigid(from), to); }

inline float Apart(const Xf& a, const Xf& b) { return Len(a.t - b.t) + TurnOf(MoveOf(a, b), nullptr) * kRad * kLever; }

}  // namespace planning

// The hinge of a part's swing from `from` to `to`: its axis (right-handed), the degrees, a point on it (the one nearest the
// bone), and the metres it slides along the axis meanwhile. False when it hardly turns.
inline bool SwingOf(const body::Xf& from, const body::Xf& to, V3* axis, float* deg, V3* hinge, float* slide) {
    const body::Xf d = planning::MoveOf(from, to);
    V3 a;
    const float turn = planning::TurnOf(d, &a);
    if (turn < 1) return false;
    const float along = camwrite::Dot(d.t, a);
    const V3 across = d.t - a * along;
    const float half = turn * planning::kRad * 0.5f;
    const V3 c = (across + camwrite::Cross(a, across) * (std::cos(half) / std::sin(half))) * 0.5f;
    if (axis) *axis = a;
    if (deg) *deg = turn;
    if (hinge) *hinge = c + a * camwrite::Dot(from.t, a);
    if (slide) *slide = along;
    return true;
}

// Which way on the gun, as its owner would say it: "back and down".
inline std::string WayText(V3 d, Arm arm) {
    const V3 up{0, arm == Arm::Left ? -1.0f : 1.0f, 0};
    const float rise = camwrite::Dot(d, up), side = camwrite::Dot(d, camwrite::Cross(up, V3{1, 0, 0}));
    const std::pair<float, const char*> ways[] = {{std::fabs(rise), rise > 0 ? "up" : "down"},
                                                  {std::fabs(d.x), d.x > 0 ? "forward" : "back"},
                                                  {std::fabs(side), side > 0 ? "to the right" : "to the left"}};
    int best = 0, next = -1;
    for (int i = 1; i < 3; ++i)
        if (ways[i].first > ways[best].first) best = i;
    for (int i = 0; i < 3; ++i)
        if (i != best && ways[i].first > 0.4f * ways[best].first && (next < 0 || ways[i].first > ways[next].first)) next = i;
    return std::string(ways[best].second) + (next < 0 ? "" : std::string(" and ") + ways[next].second);
}

namespace planning {

// A spell of a bone away from home.
struct Out {
    size_t from = 0, to = 0;           // samples: the first one out, the last one out
    float begins = 0, ends = 0;        // shares of the reload
    float most = 0;
    bool stays = false;                // never came home
};

// One bone's way through the reload, seen from its parent and with everything else at home.
struct Way {
    std::vector<Xf> at;
    std::vector<uint8_t> ok, hidden;
    std::vector<float> out;            // metres (and turns, kLever) from home
    Xf home;
    bool moves = false, spins = false, homeHidden = false, leaves = false, vanishes = false;
    int standsIn = -1;                 // for this bone: it comes to its place while that one is away
    float most = 0;
    std::vector<Out> outs;
};

inline std::string BoneText(const PartTrack& t, size_t b) {
    return "bone " + std::to_string(b) + (t.names[b].empty() ? "" : " " + t.names[b]);
}
inline std::string Num(float v) {
    char s[48];
    std::snprintf(s, sizeof(s), "%.2f", v);
    return s;
}

// A name that speaks of cooling. Names are a hint only: no weapon bone's name has been seen yet.
inline bool VentName(const std::string& name) {
    const std::string s = Lower(name);
    for (const char* k : {"vent", "exhaust", "cool", "heat", "radiat", "louver"})
        if (s.find(k) != std::string::npos) return true;
    return false;
}

struct Work {
    const PartTrack& t;
    size_t bones = 0, n = 0;
    std::vector<std::vector<Xf>> raw, local;      // [bone][sample], unit axes
    std::vector<std::vector<uint8_t>> ok, hidden;
    std::vector<Way> way;
    std::vector<Xf> home;                         // each bone's, in the weapon's frame
    size_t last = 0;                              // samples after this one are not looked at (it fires again)

    explicit Work(const PartTrack& track) : t(track) {}

    float At(size_t k) const { return t.sample[k].at; }

    // Every bone from its parent.
    void Relate() {
        bones = t.names.size();
        n = t.sample.size();
        raw.assign(bones, std::vector<Xf>(n));
        local = raw;
        ok.assign(bones, std::vector<uint8_t>(n, 0));
        hidden = ok;
        way.assign(bones, Way{});
        for (size_t k = 0; k < n; ++k) {
            const TrackSample& s = t.sample[k];
            for (size_t b = 0; b < bones; ++b) {
                const int p = t.parents[b];
                const size_t up = static_cast<size_t>(p);
                const bool unread = (s.unread >> b & 1) != 0;
                hidden[b][k] = (s.hidden >> b & 1) || (p >= 0 && hidden[up][k]);
                bool good = !unread && Straightened(s.bone[b], &raw[b][k]);
                if (!good && !unread && body::Finite(s.bone[b].t)) hidden[b][k] = 1;  // scaled away
                if (good && p >= 0) good = ok[up][k] != 0;
                if (good) local[b][k] = p >= 0 ? body::RelTo(raw[b][k], raw[up][k]) : raw[b][k];
                ok[b][k] = good;
            }
        }
    }

    // A pose read half way through its being written stands alone between two that agree: it is dropped. Then who spins.
    void DropTorn() {
        for (size_t b = 0; b < bones; ++b)
            for (size_t k = 1; k + 1 < n; ++k)
                if (ok[b][k - 1] && ok[b][k] && ok[b][k + 1] && Apart(local[b][k - 1], local[b][k + 1]) < 0.05f &&
                    Apart(local[b][k - 1], local[b][k]) > 0.3f && Apart(local[b][k], local[b][k + 1]) > 0.3f)
                    ok[b][k] = 0;
        for (size_t b = 0; b < bones; ++b) way[b].spins = Spins(b);
    }

    // Round and round on the spot: a barrel cluster, a fan.
    bool Spins(size_t b) const {
        float net = 0;
        V3 about{};
        size_t was = n;
        V3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        for (size_t k = 0; k < n; ++k) {
            if (!ok[b][k]) continue;
            const V3 p = local[b][k].t;
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            if (was < n) {
                V3 a;
                const float deg = TurnOf(MoveOf(local[b][was], local[b][k]), &a);
                if (deg > 1) {
                    if (Len(about) < 0.5f) about = a;
                    net += Dot(a, about) * deg;
                }
            }
            was = k;
        }
        return std::fabs(net) > 330 && Len(high - low) < 0.15f;
    }

    // Whether no bone moves from sample i for kSettle; `j`: the end of that.
    bool StillFrom(size_t i, size_t* j) const {
        size_t e = i;
        while (e + 1 < n && At(e) - At(i) < kSettle) ++e;
        if (At(e) - At(i) < kSettle * 0.95f || e < i + 2) return false;
        for (size_t b = 0; b < bones; ++b) {
            if (way[b].spins) continue;
            Xf mean;
            V3 sum{};
            float seen = 0;
            for (size_t k = i; k <= e; ++k)
                if (ok[b][k]) mean = local[b][k], sum = sum + mean.t, ++seen;
            if (seen > 0) mean.t = sum * (1 / seen);
            for (size_t k = i; k <= e; ++k)
                if (ok[b][k] && Apart(mean, local[b][k]) > kStill) return false;
        }
        *j = e;
        return true;
    }

    // The gun as it is with everything shut: how it stands (PartTrack::stand), and the first rest after the reload in which
    // every bone is there again. `held`: the count still stands, for a magazine nobody has brought yet, but the animation has
    // run on without it. "" or why there is none.
    std::string FindHome(bool held) {
        bool counted = false;
        for (const TrackSample& s : t.sample) counted = counted || s.count >= 0;
        std::vector<Xf> rest(bones);
        std::vector<uint8_t> haveRest(bones, 0);
        for (size_t b = 0; b < bones; ++b) {
            const int p = t.parents[b];
            Xf me, up;
            haveRest[b] = t.stood[b] > 0 && Straightened(t.stand[b], &me) && (p < 0 || Straightened(t.stand[static_cast<size_t>(p)], &up));
            if (haveRest[b]) rest[b] = p < 0 ? me : body::RelTo(me, up);
            else if (!(t.standHidden >> b & 1)) way[b].spins = true;  // it never stands still, reload or not
        }
        // Not where it stands when nothing is done with the gun.
        auto odd = [&](size_t b, const Xf& now) { return !way[b].spins && haveRest[b] && Apart(rest[b], now) >= kSame; };
        size_t over = 0;  // the first sample after the reload
        for (bool run = false; over < n; ++over) {
            run = run || t.sample[over].count >= 0;
            if (counted ? run && t.sample[over].count < 0 : At(over) >= 1.0f) break;
        }
        const bool stillHeld = over == n && held;
        if (stillHeld)
            for (over = 0; over < n && At(over) < 1.0f;) ++over;
        if (over == n || At(n - 1) < 1.0f) return "the track breaks off at " + Num(At(n - 1)) + " of the reload";
        size_t at = n, end = n, fewest = bones + 1;
        for (size_t i = over; i < n && fewest > 0; ++i) {
            size_t j = 0;
            if (!StillFrom(i, &j)) continue;
            size_t odds = 0;
            for (size_t b = 0; b < bones; ++b) {
                size_t k = i;
                while (k < j && !ok[b][k]) ++k;
                odds += ok[b][k] && odd(b, local[b][k]);
            }
            if (odds < fewest && !(stillHeld && odds)) fewest = odds, at = i, end = j;
        }
        // It fires the moment it is loaded: then the rest just before that, if everything is home by then and stays there.
        for (size_t i = over; i-- > 0 && at == n && !stillHeld && At(i) > 0.8f;) {
            size_t j = 0;
            if (!StillFrom(i, &j) || j > over) continue;
            bool whole = true;
            for (size_t b = 0; b < bones; ++b)
                for (size_t k = i; k < over && whole; ++k) whole = !ok[b][k] || way[b].spins || (ok[b][i] && !odd(b, local[b][k]) && Apart(local[b][i], local[b][k]) < kSame);
            if (whole) at = i, end = j;
        }
        if (at == n) return "the gun never comes to rest: the track ends while it still moves";
        for (size_t b = 0; b < bones; ++b) {
            if (!ok[b][at] || !odd(b, local[b][at])) continue;
            // One that only stands turned on its spot (a drum that stepped on) is left out; anything else is a doubt.
            if (Len(rest[b].t - local[b][at].t) >= kSame)
                return BoneText(t, b) + " did not come back: " + Num(Len(rest[b].t - local[b][at].t)) + " m off its rest as the reload ends";
            way[b].spins = true;
        }
        last = end;
        home.assign(bones, Xf{});
        for (size_t b = 0; b < bones; ++b) {
            V3 sum{};
            int seen = 0;
            for (size_t k = at; k <= end; ++k)
                if (ok[b][k]) {
                    home[b] = raw[b][k];
                    sum = sum + raw[b][k].t;
                    ++seen;
                }
            if (seen) {
                home[b].t = sum * (1.0f / static_cast<float>(seen));
                continue;
            }
            way[b].homeHidden = true;  // not drawn when the gun is whole (a stand-in magazine), or never read there
            for (size_t k = 0; k <= end; ++k)
                if (ok[b][k]) home[b] = raw[b][k];
        }
        // Shut is where it stands, to the millimetre, and not where the reload has just left it.
        std::vector<uint8_t> turned(bones, 0);
        for (size_t b = 0; b < bones; ++b) {
            turned[b] = way[b].spins || (t.parents[b] >= 0 && turned[static_cast<size_t>(t.parents[b])]);
            if (!turned[b] && !way[b].homeHidden && haveRest[b]) Straightened(t.stand[b], &home[b]);
        }
        return "";
    }

    // Whether the reload takes bone b, to `open`, only where every shot takes it: a bolt, a slide, a barrel that recoils.
    bool AsAShot(size_t b, const Xf& open) const {
        Xf shot;
        if (t.shots <= 0 || !(t.kicks >> b & 1) || t.kick.size() != bones || !Straightened(t.kick[b], &shot)) return false;
        const V3 by = open.t - way[b].home.t, kicked = shot.t - way[b].home.t;
        V3 axis, about;
        const float turn = TurnOf(MoveOf(way[b].home, open), &axis), turned = TurnOf(MoveOf(way[b].home, shot), &about);
        const bool goes = Len(by) >= kPart, turns = turn >= 9;
        if (goes && (Len(kicked) < 0.5f * Len(by) || Dot(by, kicked) < 0.9f * Len(by) * Len(kicked))) return false;
        if (turns && (turned < 0.5f * turn || Dot(axis, about) < 0.9f)) return false;
        return goes || turns;
    }
    // How far most shots throw bone b straight back along the barrel, metres; 0: they do not.
    float BackInAShot(size_t b) const {
        Xf shot;
        if (t.shots < kFewShots || !(t.kicks >> b & 1) || t.kick.size() != bones || !Straightened(t.kick[b], &shot)) return 0;
        const V3 by = shot.t - way[b].home.t;
        return Len(by) >= kPart && -by.x >= 0.95f * Len(by) && TurnOf(MoveOf(way[b].home, shot), nullptr) < 9 ? -by.x : 0.0f;
    }
    // Whether the reload FINDS it out, and standing there: the last shot has left it open, and the reload is what shuts it.
    bool FoundOpen(size_t b, const Out& use) const {
        if (use.begins > 0) return false;
        size_t first = n;
        for (size_t k = 0; k <= last && At(k) <= kSettle; ++k) {
            if (At(k) < 0 || !ok[b][k]) continue;
            if (first == n) first = k;
            else if (Apart(way[b].at[first], way[b].at[k]) >= kSame) return false;
        }
        return first < n;
    }
    // When a bone that is home at `in` set out for it: backwards from there as long as it was ever further off, and no further
    // than to where it stood waiting. Told from its parent, which may move meanwhile; `seat`: its home there.
    float ComesAt(size_t b, float in, V3 seat) const {
        std::vector<std::pair<float, float>> way;  // when, and how far off
        float most = 0, grew = in, was = 0;
        for (size_t k = last + 1; k-- > 0;) {
            if (At(k) >= in || !ok[b][k]) continue;
            const float d = Len(local[b][k].t - seat);
            if (hidden[b][k] || d + 0.03f < was || grew - At(k) > 0.04f) break;
            if (d > most + 0.01f) most = d, grew = At(k);
            way.push_back({At(k), d});
            was = d;
        }
        for (const auto& [at, d] : way)
            if (d >= 0.95f * most) return std::clamp(at, 0.0f, 1.0f);
        return std::clamp(in, 0.0f, 1.0f);
    }
    V3 SeatOf(size_t b, size_t like) const { return t.parents[b] < 0 ? home[like].t : body::RelTo(home[like], home[static_cast<size_t>(t.parents[b])]).t; }

    // Every bone's spells away from home.
    void FindWays() {
        for (size_t b = 0; b < bones; ++b) {
            Way& w = way[b];
            const int p = t.parents[b];
            w.home = home[b];
            w.at.assign(n, w.home);
            w.ok = ok[b];
            w.hidden = hidden[b];
            w.out.assign(n, 0);
            int gone = 0;
            for (size_t k = 0; k <= last; ++k) {
                gone += w.hidden[k] && At(k) >= -0.02f;
                if (!w.ok[k]) continue;
                w.at[k] = p < 0 ? local[b][k] : body::Compose(local[b][k], home[static_cast<size_t>(p)]);
                w.out[k] = Apart(w.home, w.at[k]);
                if (At(k) >= 0) w.most = std::max(w.most, w.out[k]);  // before it: the last shots' kicks
            }
            // Hidden for a while and back again, the parent's own hiding apart.
            w.vanishes = gone >= 2 && !w.homeHidden && !(p >= 0 && way[static_cast<size_t>(p)].vanishes) && !w.spins;
            w.moves = !w.spins && (w.most >= kPart || w.vanishes);
            if (!w.moves) continue;
            const float low = std::clamp(w.most * 0.1f, kStill, 0.05f), high = low * 2;
            bool isOut = false;
            Out o;
            size_t was = n;  // the sample read before this one
            for (size_t k = 0; k <= last; ++k) {
                const bool away = w.vanishes && w.hidden[k];
                if (!w.ok[k] && !away) continue;
                const float v = away ? std::max(w.most, high * 2) : w.out[k];
                // Between two samples the crossing is where a straight line has it; a vanishing has none.
                auto cross = [&](float level) {
                    if (was == n || away || w.hidden[was] || std::fabs(v - w.out[was]) < 1e-5f) return At(k);
                    return At(was) + (At(k) - At(was)) * std::clamp((level - w.out[was]) / (v - w.out[was]), 0.0f, 1.0f);
                };
                if (!isOut && v > high) {
                    isOut = true;
                    o = Out{};
                    o.from = k;
                    o.begins = cross(low);
                }
                if (isOut && v < low) {
                    isOut = false;
                    o.ends = std::max(o.begins, cross(low));
                    if (o.ends > 0) w.outs.push_back(o);
                }
                if (isOut) {
                    o.to = k;
                    if (w.ok[k]) o.most = std::max(o.most, w.out[k]);
                }
                was = k;
            }
            if (isOut) {
                o.ends = At(last);
                o.stays = true;
                w.outs.push_back(o);
            }
        }
    }

    // Bones that take another one's place while that one is away: the new magazine, where it is a bone of its own.
    void FindStandIns() {
        for (size_t b = 0; b < bones; ++b) {
            Way& y = way[b];
            if (!y.moves && !y.homeHidden) continue;
            for (size_t a = 0; a < bones && y.standsIn < 0; ++a) {
                if (a == b || !way[a].moves || way[a].homeHidden) continue;
                if (!y.homeHidden && Len(home[b].t - home[a].t) < kLeaves) continue;
                int there = 0;
                for (size_t k = 0; k <= last; ++k)
                    there += ok[b][k] && !hidden[b][k] && Len(raw[b][k].t - home[a].t) < 0.05f && (hidden[a][k] || !ok[a][k] || way[a].out[k] > 0.2f);
                if (there >= 3) y.standsIn = static_cast<int>(a);
            }
        }
    }

    // How far the bone itself gets from its place (without the turn).
    float Far(size_t b) const {
        float m = 0;
        for (size_t k = 0; k <= last; ++k)
            if (way[b].ok[k]) m = std::max(m, Len(way[b].at[k].t - way[b].home.t));
        return m;
    }

    // The way in: the samples before `in`, backwards, each one further from the seat, without a leap. In the weapon's frame.
    std::vector<V3> WayIn(size_t b, float in, V3 seat) const {
        std::vector<V3> p;
        float was = 0;
        for (size_t k = last + 1; k-- > 0;) {
            if (At(k) >= in || !ok[b][k]) continue;
            const float d = Len(raw[b][k].t - seat);
            if (hidden[b][k] || d > kNearSeat || d + 0.03f < was) break;
            p.push_back(raw[b][k].t);
            was = d;
        }
        return p;
    }
    std::vector<V3> WayOut(size_t b, float from, V3 seat) const {
        std::vector<V3> p;
        float was = 0;
        for (size_t k = 0; k <= last; ++k) {
            if (At(k) <= from || !ok[b][k]) continue;
            const float d = Len(raw[b][k].t - seat);
            if (hidden[b][k] || d > kNearSeat || d + 0.03f < was) break;
            p.push_back(raw[b][k].t);
            was = d;
        }
        return p;
    }

    // Where the bone sits as it comes home at `in`: its parent may stand open then (a drum swung out), so not simply its home.
    V3 SeatAt(size_t b, float in) const {
        if (t.parents[b] < 0) return home[b].t;
        const size_t p = static_cast<size_t>(t.parents[b]);
        for (size_t k = 0; k <= last; ++k)
            if (ok[p][k] && At(k) >= in) return body::Apply(raw[p][k], body::RelTo(home[b], home[p]).t);
        return home[b].t;
    }

    // A swing on a hinge of the gun, however wide: a drum, a barrel that breaks open. It leaves nothing.
    bool Hangs(size_t b) const {
        const Way& y = way[b];
        size_t peak = 0;
        for (size_t k = 0; k <= last; ++k)
            if (y.ok[k] && y.out[k] > y.out[peak]) peak = k;
        V3 hinge;
        float deg = 0, slide = 0;
        if (!SwingOf(y.home, y.at[peak], nullptr, &deg, &hinge, &slide) || deg < kTurnDeg || std::fabs(slide) > 0.15f || Len(y.home.t - hinge) > 2.5f)
            return false;
        int on = 0, all = 0;
        for (const Out& o : y.outs)
            for (size_t k = o.from; k <= o.to; ++k)
                if (y.ok[k]) ++all, on += Len(body::Apply(MoveOf(y.home, y.at[k]), hinge) - hinge) < 0.12f;
        return all > 0 && on * 10 >= all * 9;
    }

    // Held (`hold on`): the count stands while the clock runs. What the parts do meanwhile tells which of the two moves them.
    PlanMade::Clock ClockOf() const {
        size_t from = 0, a = 0, e = 0;
        for (size_t k = 1; k < n; ++k) {
            const float c = t.sample[k].count, was = t.sample[from].count;
            if (c < 0 || was < 0 || std::fabs(c - was) > 0.04f) from = k;
            else if (At(k) - At(from) > std::max(0.15f, At(e) - At(a))) a = from, e = k;
        }
        if (e == a) return PlanMade::Clock::Unknown;
        for (size_t b = 0; b < bones; ++b) {
            size_t first = n;
            for (size_t k = a; k <= e && !way[b].spins; ++k) {
                // The count's own play at either end is no movement of the held spell.
                if (!ok[b][k] || At(k) < At(a) + 0.05f || At(k) > At(e) - 0.03f) continue;
                if (first == n) first = k;
                else if (Apart(local[b][first], local[b][k]) >= kPart) return PlanMade::Clock::Own;
            }
        }
        return PlanMade::Clock::Count;
    }

    // Two bones that move as one: every point goes the same way at every moment.
    bool AsOne(size_t a, size_t b) const {
        const Way &x = way[a], &y = way[b];
        int same = 0, all = 0;
        for (size_t k = 0; k <= last; ++k) {
            if (!x.ok[k] || !y.ok[k]) continue;
            const Xf m = MoveOf(x.home, x.at[k]), o = MoveOf(y.home, y.at[k]);
            auto off = [&](V3 p) { return Len(body::Apply(m, p) - body::Apply(o, p)); };
            ++all;
            same += std::max(off(x.home.t), off(y.home.t)) < std::max(0.03f, 0.1f * std::max(x.most, y.most)) && TurnOf(MoveOf(m, o), nullptr) < 6;
        }
        return all >= kFewest && same * 10 >= all * 9;
    }
};

// Why this cannot be a track of the weapon's reload ("" when it can).
inline std::string WhyNoTrack(const PartTrack& t, uint32_t weapon, Feed feed, int size) {
    const size_t bones = t.names.size();
    if (!weapon || t.weapon != weapon) return "the track is of another weapon (" + std::to_string(t.weapon) + ")";
    if (t.ours) return "we moved its parts ourselves during that reload";
    if (feed == Feed::Melee || feed == Feed::None || feed == Feed::Unknown) return "it takes no magazine";
    if (feed != Feed::Heat && size <= 0) return "its magazine's size is not known";
    if (bones < 2 || bones > static_cast<size_t>(kMostTrackBones) || t.parents.size() != bones)
        return "its skeleton cannot be used (" + std::to_string(bones) + " bones)";
    for (size_t b = 0; b < bones; ++b)
        if (t.parents[b] < -1 || t.parents[b] >= static_cast<int>(b)) return "its skeleton's parents are not in order";
    if (!(t.seconds >= 0.2f && t.seconds <= 30)) return "the reload's time is not known";
    int within = 0;
    for (size_t k = 0; k < t.sample.size(); ++k) {
        const TrackSample& s = t.sample[k];
        if (s.weapon != weapon) return "the weapon was changed at " + Num(s.at) + " of the reload";
        if (s.bone.size() != bones) return "its skeleton changed at " + Num(s.at) + " of the reload";
        if (!std::isfinite(s.at) || (k && s.at <= t.sample[k - 1].at)) return "the track's clock is wrong";
        within += s.at >= 0 && s.at <= 1;
    }
    if (within < kFewest) return "too few samples (" + std::to_string(within) + " within the reload)";
    if (t.sample.front().at > 0.1f) return "the track begins only at " + Num(t.sample.front().at) + " of the reload";
    return "";
}

// Why too much is missing between the samples ("" when not).
inline std::string WhyNotWhole(const Work& w) {
    for (size_t k = 1; k <= w.last; ++k)
        if (w.At(k) - w.At(k - 1) > kMostGap) return "nothing was read from " + Num(w.At(k - 1)) + " to " + Num(w.At(k)) + " of the reload";
    for (size_t b = 0; b < w.bones; ++b) {
        size_t was = 0;
        for (size_t k = 1; k <= w.last; ++k) {
            if (!w.ok[b][k] && !w.hidden[b][k] && k < w.last) continue;
            if (w.At(k) - w.At(was) > kMostGap && !w.hidden[b][k] && !w.hidden[b][was]) return BoneText(w.t, b) + " could not be read for a while";
            was = k;
        }
    }
    return "";
}

// The magazine: what leaves the gun and comes back, or vanishes from it. Its name is only a hint. "" or why it is in doubt;
// `taken`: the bones that are no parts of the gun for that.
inline std::string FindMagazine(Work& w, PlanMade* r, std::vector<uint8_t>* taken) {
    struct Leaver {
        size_t b = 0;
        float score = 0, out = 0, in = 0, reach = 0;  // (`far` and `near` are macros where windows.h is read first)
        bool comes = false;  // seen on its way in
    };
    std::vector<Leaver> leavers;
    bool drops = false;
    for (size_t b = 0; b < w.bones; ++b) {
        Way& y = w.way[b];
        if (y.standsIn >= 0) (*taken)[b] = 1;
        if (!y.moves || y.homeHidden || y.standsIn >= 0) continue;
        Leaver l;
        l.b = b;
        l.reach = w.Far(b);
        const bool named = MagazineName(w.t.names[b]);
        bool any = false, stays = false;
        for (const Out& o : y.outs) {
            if (o.most < 0.5f * y.most && !y.vanishes) continue;
            if (!any) l.out = o.begins;
            any = true;
            l.in = o.ends;
            stays = o.stays;
        }
        if (!any || stays) continue;
        y.leaves = y.vanishes || ((l.reach >= kLeaves || (named && l.reach >= 0.25f)) && !w.Hangs(b));
        if (!y.leaves) continue;
        l.comes = w.WayIn(b, l.in, w.SeatAt(b, l.in)).size() >= 2;
        bool relieved = false;
        for (const Way& o : w.way) relieved = relieved || o.standsIn == static_cast<int>(b);
        l.score = std::min(l.reach, 3.0f) / 3 + (l.comes || relieved ? 1.0f : 0) + (named ? 0.75f : 0) + (y.vanishes ? 0.5f : 0);
        leavers.push_back(l);
    }
    // One that only drops a hand's width out of its well, and is then no longer drawn; no bone shows that. So the rifle
    // 10020100 (run72's bones, run68's picture): 0.25 m down as the reload begins, the old one falls as a thing of its own,
    // the new one is seen 0.25 m under its seat and goes up.
    if (leavers.empty()) {
        const V3 up = UpOf(w.t.arm);
        for (size_t b = 0; b < w.bones; ++b) {
            Way& y = w.way[b];
            if (!y.moves || y.homeHidden || (*taken)[b] || Dot(w.home[b].t, up) > 0.1f || y.outs.size() != 1) continue;
            const Out& o = y.outs[0];
            if (o.stays || o.begins > 0.1f || o.ends - o.begins < 0.4f) continue;
            V3 down{};
            for (size_t k = o.from; k <= o.to; ++k)
                if (y.ok[k] && Len(y.at[k].t - y.home.t) > Len(down)) down = y.at[k].t - y.home.t;
            if (Len(down) < 0.15f || Dot(down, up) > -0.9f * Len(down)) continue;
            y.leaves = drops = true;
            leavers.push_back({b, Len(down), o.begins, o.ends, Len(down), true});
        }
    }
    if (leavers.empty()) return "";
    std::stable_sort(leavers.begin(), leavers.end(), [](const Leaver& a, const Leaver& b) { return a.score > b.score; });
    const Leaver best = leavers[0];
    Leaver mag = best;
    uint64_t twins = 1ull << best.b;
    for (const Leaver& o : leavers) {
        (*taken)[o.b] = 1;
        if (o.b == best.b) continue;
        if (std::fabs(o.out - best.out) < 0.15f && std::fabs(o.in - best.in) < 0.15f && o.comes == best.comes && o.reach < best.reach * 2 && best.reach < o.reach * 2) {
            twins |= 1ull << o.b;
            if (o.b < mag.b) mag = o;  // of twins the first bone leads
        } else if (best.score - o.score < 0.25f) {
            return "two parts leave the gun, " + BoneText(w.t, best.b) + " and " + BoneText(w.t, o.b) + ": which one is the magazine is not clear";
        } else {
            r->notes.push_back(BoneText(w.t, o.b) + " flies off and is left out");
        }
    }
    const size_t m = mag.b;
    const V3 home = w.home[m].t, up = UpOf(w.t.arm);
    V3 seat = drops ? home : w.SeatAt(m, mag.in);
    std::vector<V3> in = w.WayIn(m, mag.in, seat);
    r->magazineOut = std::clamp(mag.out, 0.0f, 1.0f);
    r->magazineBack = mag.in;
    r->plan.closesAt = w.ComesAt(m, mag.in, w.SeatOf(m, m));
    if (drops) r->notes.push_back("the magazine, " + BoneText(w.t, m) + ", is only seen to drop " + Num(mag.reach) + " m and to come up again");
    for (size_t b = 0; b < w.bones; ++b) {
        const int a = w.way[b].standsIn;
        if (a < 0 || !(twins >> a & 1)) continue;
        twins |= 1ull << b;
        size_t there = 0;
        while (there <= w.last && !(w.ok[b][there] && !w.hidden[b][there] && Len(w.raw[b][there].t - w.home[static_cast<size_t>(a)].t) < 0.05f)) ++there;
        if (a != static_cast<int>(m) || mag.comes || there > w.last) continue;
        in = w.WayIn(b, w.At(there), home);
        seat = home;
        r->magazineBack = w.At(there);
        r->plan.closesAt = w.ComesAt(b, w.At(there), w.SeatOf(b, static_cast<size_t>(a)));
        r->notes.push_back("the new magazine is a bone of its own, " + BoneText(w.t, b));
    }
    WeaponPlan& p = r->plan;
    p.magazineBone = static_cast<int>(m);
    p.magazineWith = twins & ~(1ull << m);
    p.magazineIn = w.home[m];
    p.well = seat;
    const std::vector<V3> out = w.WayOut(m, mag.out, home);
    if (in.size() >= 2 && Len(seat - in.back()) >= 0.1f) {
        p.into = UnitOr(seat - in.back(), up);
    } else if (out.size() >= 2 && Len(out.back() - home) >= 0.1f) {
        p.into = UnitOr(home - out.back(), up);
        r->notes.push_back("the magazine is not seen going in: its way out, turned round, is the way in");
    } else {
        p.into = UnitOr(V3{0, -p.well.y, -p.well.z}, up);
        r->notes.push_back("the magazine only vanishes and is back: the way in is a GUESS, toward the barrel");
    }
    if (Len(p.well) > kFarthest) return "the magazine's place, " + Num(Len(p.well)) + " m from the weapon bone, cannot be true";
    if (r->magazineBack > 1.5f) return "the magazine is back only at " + Num(r->magazineBack) + " of the reload";
    return "";
}

// One part's step, from its bone's spell `use` away from home.
inline PartStep StepOf(const Work& w, size_t b, const Out& use, const PlanMade& r) {
    const Way& y = w.way[b];
    const V3 up = UpOf(w.t.arm);
    PartStep s;
    s.bone = static_cast<int>(b);
    s.shut = y.home;
    // Its open end: where it stands. One that is out for a moment only: its furthest place.
    std::vector<std::pair<float, size_t>> away;
    float firstFar = 1e9f, lastFar = -1e9f;
    for (size_t k = use.from; k <= use.to; ++k)
        if (y.ok[k] && y.out[k] >= 0.75f * use.most) {
            away.push_back({y.out[k], k});
            firstFar = std::min(firstFar, w.At(k));
            lastFar = std::max(lastFar, w.At(k));
        }
    if (away.empty()) return s;
    std::sort(away.begin(), away.end());
    const bool stands = lastFar - firstFar >= 0.1f;
    const std::pair<float, size_t> open = stands ? away[away.size() / 2] : away.back();
    s.open = y.at[open.second];
    s.openAt = use.begins;
    for (size_t k = use.from, was = w.n; k <= use.to; ++k) {
        if (!y.ok[k]) continue;
        if (y.out[k] >= 0.9f * open.first) {
            s.openAt = w.At(k);
            if (was < w.n && y.out[k] - y.out[was] > 1e-5f)
                s.openAt = w.At(was) + (w.At(k) - w.At(was)) * std::clamp((0.9f * open.first - y.out[was]) / (y.out[k] - y.out[was]), 0.0f, 1.0f);
            break;
        }
        was = k;
    }
    // Who opens it? What stands open before the magazine is in has sprung open by itself, and the hand only shuts it. What the
    // game takes out after that, the player takes out.
    const bool pulled = r.plan.magazineBone >= 0 ? use.begins > r.magazineBack - (stands ? 0.0f : 0.1f) : !stands;

    V3 axis{0, 0, 1}, hinge = s.shut.t;
    float deg = 0, slide = 0;
    const bool swings = SwingOf(s.shut, s.open, &axis, &deg, &hinge, &slide) && deg >= 5 && std::fabs(slide) < 0.15f && Len(s.shut.t - hinge) < 2.5f;
    // Where a hand meets it while it is shut: the bone itself, when it lies out on the part.
    V3 on = s.shut.t;
    s.touchSure = 0.6f;
    if (swings && Len(on - hinge) < 0.2f) {
        // The bone is the hinge: a child further out, else a guess of half a part's length on the side that rises.
        size_t child = w.bones;
        float best = 0.2f;
        for (size_t c = b + 1; c < w.bones; ++c) {
            int p = w.t.parents[c];
            while (p > static_cast<int>(b)) p = w.t.parents[static_cast<size_t>(p)];
            const V3 d = w.home[c].t - hinge;
            const float out = Len(d - axis * Dot(d, axis));
            if (p == static_cast<int>(b) && !w.way[c].leaves && out > best) best = out, child = c;
        }
        const V3 across = V3{0, hinge.y, hinge.z} - up * 0.2f;  // from the barrel's line, some 0.2 over the bone
        const V3 outward = Len(across) > 0.1f ? UnitOr(across, up) : up;
        on = child < w.bones ? w.home[child].t : hinge + UnitOr(Cross(outward, axis), V3{1, 0, 0}) * 0.6f;
        s.touchSure = child < w.bones ? 0.5f : 0.3f;
    } else if (Len(on) < 0.05f || Len(on - w.t.toWeapon.t) < 0.05f) {
        // The bone sits at the gun's own origin, the grip, or at its model's: that says nothing of the part. Over the magazine, on the side it opens to.
        on = V3{r.plan.magazineBone >= 0 ? std::max(0.4f, r.plan.well.x) : 1.2f, 0, 0} + up * 0.2f + UnitOr(s.open.t - s.shut.t, up) * 0.3f;
        s.touchSure = 0.1f;
    }
    s.touch = body::Apply(MoveOf(s.shut, s.open), on);
    const V3 arm = on - hinge;
    if (!pulled && swings && deg >= kTurnDeg) {
        s.kind = PartKind::Turn;
        s.along = UnitOr(Cross(axis * -1.0f, s.touch - hinge), up * -1.0f);  // as the swing home begins
        s.travel = Len(arm - axis * Dot(arm, axis)) * deg * kRad;
    } else {
        s.kind = pulled ? PartKind::Pull : PartKind::Press;
        s.along = UnitOr((s.touch - on) * (pulled ? 1.0f : -1.0f), up * -1.0f);
        s.travel = Len(s.touch - on);
    }
    if (swings) s.axis = axis * -1.0f, s.turnDeg = deg;  // from open to shut
    s.openAt = std::clamp(s.openAt, 0.0f, 1.0f);
    s.shutAt = std::clamp(use.ends, s.openAt, 1.0f);
    s.startsAt = std::clamp(use.begins, 0.0f, s.openAt);
    s.closesAt = s.openAt;
    for (size_t k = use.from; k <= use.to; ++k)
        if (y.ok[k] && Apart(y.at[k], s.open) < std::max(kStill, 0.05f * use.most)) s.closesAt = std::clamp(w.At(k), s.openAt, s.shutAt);
    s.tap = s.travel < kFeltWay * kAcMetres;
    return s;
}

// Whether a hand would have to push it off the gun to shut it: no part of a gun is shut so, its places are wrong.
inline bool PushedAway(const PartStep& s, Arm arm) {
    if (s.kind == PartKind::Pull) return false;
    const V3 up = UpOf(arm), out = V3{0, s.touch.y, s.touch.z} - up * 0.2f;  // from the barrel's line, some 0.2 over the bone
    const V3 by = body::Apply(MoveOf(s.open, s.shut), s.touch) - s.touch;
    return Len(out) > 0.1f && Dot(by, out) > 0.5f * Len(by) * Len(out);
}

// The parts for the hand: open while the magazine is out and shut after it is in, or taken out and home again after it. Not
// one that only does what it does in every shot, unless the last shot has left it open.
inline std::string FindParts(const Work& w, Feed feed, const std::vector<uint8_t>& taken, PlanMade* r) {
    std::vector<PartStep> found;
    const bool magazine = r->plan.magazineBone >= 0;
    auto left = [&](size_t b, const char* why) { r->notes.push_back(BoneText(w.t, b) + " " + why); };
    for (size_t b = 0; b < w.bones; ++b) {
        const Way& y = w.way[b];
        if (y.spins) left(b, "turns on its spot and is left out");
        if (!y.moves || taken[b] || y.homeHidden) continue;
        int big = 0;
        const Out* use = nullptr;
        for (const Out& o : y.outs) {
            if (o.most < 0.5f * y.most) continue;
            ++big;
            if (o.begins <= 1.0f && o.ends > (magazine ? r->magazineBack - 0.03f : 0.5f)) use = &o;
        }
        if (big >= 3) {
            left(b, "shakes and is left out");
        } else if (!use) {
            left(b, "is not open once the magazine is in, and is left out");
        } else if (use->stays) {
            return BoneText(w.t, b) + " never comes home";
        } else if (feed != Feed::Heat && VentName(w.t.names[b])) {
            left(b, "sounds like a vent and is left out");
        } else {
            const PartStep s = StepOf(w, b, *use, *r);
            if (s.kind == PartKind::None || s.travel < kPart) {
                left(b, "hardly moves and is left out");
            } else if (w.AsAShot(b, s.open) && !w.FoundOpen(b, *use)) {
                left(b, "goes there with every shot too, and the reload did not find it open: the game's, left out");
                r->plan.itsOwn |= 1ull << b;
            } else if (PushedAway(s, w.t.arm)) {
                return BoneText(w.t, b) + " would have to be pressed away from the gun, " + Num(s.travel) + " m " + WayText(s.along, w.t.arm);
            } else if (Len(s.touch) > kFarthest) {
                left(b, "is out of reach and is left out");
            } else {
                bool one = false;
                for (PartStep& have : found)
                    if (!one && w.AsOne(static_cast<size_t>(have.bone), b)) have.with |= 1ull << b, one = true;
                if (!one) found.push_back(s);
            }
        }
    }
    // Three or more small flaps that open and shut together but each its own way: slats, nothing to push.
    if (feed != Feed::Heat) {
        std::vector<PartStep> keep;
        for (const PartStep& s : found) {
            int together = 0;
            for (const PartStep& o : found) together += o.tap && std::fabs(o.openAt - s.openAt) < 0.04f && std::fabs(o.shutAt - s.shutAt) < 0.04f;
            if (!s.tap || together < 3) keep.push_back(s);
        }
        if (keep.size() < found.size()) r->notes.push_back(std::to_string(found.size() - keep.size()) + " small flaps move together: vents, left out");
        found = std::move(keep);
    }
    if (found.size() > static_cast<size_t>(kMostParts)) {
        // The biggest, and of two the nearer one, are the player's; the game does the rest.
        auto worth = [](const PartStep& s) { return std::min(s.travel, 1.5f) / (1 + Len(s.touch) / 4); };
        std::stable_sort(found.begin(), found.end(), [&](const PartStep& a, const PartStep& b) { return worth(a) > worth(b); });
        for (size_t i = kMostParts; i < found.size(); ++i) left(static_cast<size_t>(found[i].bone), "is one too many: the game does it");
        found.resize(kMostParts);
    }
    std::stable_sort(found.begin(), found.end(), [](const PartStep& a, const PartStep& b) { return a.shutAt < b.shutAt; });
    if (!magazine) r->plan.closesAt = 1;
    for (PartStep& s : found) {
        s.back = w.BackInAShot(static_cast<size_t>(s.bone));
        r->plan.part[r->plan.parts++] = s;
        r->plan.closesAt = std::min(r->plan.closesAt, s.closesAt);
    }
    return "";
}

// The slide of a gun whose reload opens nothing: what its shots throw straight back, on top or at a side of the barrel. Of
// several the one furthest out: there a hand finds it.
inline void FindSlide(const Work& w, const std::vector<uint8_t>& taken, PlanMade* r) {
    const V3 up = UpOf(w.t.arm);
    float most = 0;
    WeaponPlan& p = r->plan;
    for (size_t b = 0; b < w.bones; ++b) {
        const Way& y = w.way[b];
        const float back = w.BackInAShot(b);
        const V3 out = V3{0, y.home.t.y, y.home.t.z} - up * 0.2f;  // from the barrel's line, some 0.2 over the bone
        if (taken[b] || y.homeHidden || y.leaves || back < 0.15f || Len(y.home.t) > kFarthest || VentName(w.t.names[b])) continue;
        if (Len(out) < kSlideOff || Dot(out, up) < -0.5f * Len(out) || Len(out) <= most) continue;
        most = Len(out);
        p.slideBone = static_cast<int>(b);
        p.slideAt = y.home;
        p.slideBack = back;
    }
    if (p.slideBone < 0) return;
    const size_t s = static_cast<size_t>(p.slideBone);
    auto under = [&](size_t child, size_t b) {
        for (int k = w.t.parents[child]; k >= 0; k = w.t.parents[static_cast<size_t>(k)])
            if (k == static_cast<int>(b)) return true;
        return false;
    };
    for (size_t b = 0; b < w.bones; ++b)  // its other half
        if (b != s && !taken[b] && !w.way[b].homeHidden && std::fabs(w.BackInAShot(b) - p.slideBack) < 0.03f && !under(b, s) && !under(s, b)) p.slideWith |= 1ull << b;
    r->notes.push_back("its reload opens nothing; " + BoneText(w.t, s) + ", which every shot throws " + Num(p.slideBack) + " m back, is its slide");
}

}  // namespace planning

// ---- The plan ---------------------------------------------------------------------------------------------------------

inline PlanMade MakePlanAsItIs(const PartTrack& track, uint32_t weapon, Feed feed, int size) {
    PlanMade r;
    r.plan.weapon = weapon;
    r.plan.seconds = track.seconds;
    r.why = planning::WhyNoTrack(track, weapon, feed, size);
    if (!r.why.empty()) return r;
    planning::Work w(track);
    w.Relate();
    w.DropTorn();
    r.clock = w.ClockOf();
    r.wantsFree = r.clock != PlanMade::Clock::Unknown;  // until there is a plan
    if (r.clock == PlanMade::Clock::Count) {
        r.why = "the reload was held and nothing moved meanwhile, and it was not seen to its end";
        return r;
    }
    if (track.stand.size() != w.bones || track.stood.size() != w.bones) {
        r.why = "it is not known yet how the gun stands at rest: it was not seen loaded and left alone for long enough before this reload";
        r.wantsFree = false;
        return r;
    }
    r.why = w.FindHome(r.clock == PlanMade::Clock::Own);
    if (r.why.empty()) r.why = planning::WhyNotWhole(w);
    if (!r.why.empty()) return r;
    w.FindWays();
    w.FindStandIns();
    std::vector<uint8_t> taken(w.bones, 0);
    r.why = planning::FindMagazine(w, &r, &taken);
    if (r.why.empty()) r.why = planning::FindParts(w, feed, taken, &r);
    if (!r.why.empty()) return r;
    // An energy weapon's parts stay in the plan for the log, but nobody is to work them.
    if (feed == Feed::Heat) r.why = "it cools by itself: there is nothing to load by hand";
    else if (r.plan.magazineBone < 0 && !r.plan.parts) r.why = "nothing leaves the gun and nothing opens: no part of it was seen to move";
    else if (track.left > 0 && !r.plan.parts) {
        // A slide or a cover may stay open only on an empty gun. Better no plan yet than one without its part for good.
        r.why = "there were still " + std::to_string(track.left) + " rounds in it, and only the magazine moved: a reload from empty has to show whether a part opens";
        r.wantsFree = false;
    }
    if (r.why.empty() && r.plan.magazineBone < 0) r.notes.push_back("the magazine was not seen to move: its well stays the file's, or the guess");
    if (!track.measured) r.notes.push_back("its places are the model's own: how it stands in the hand was not measured yet");
    if (r.why.empty() && !r.plan.parts) planning::FindSlide(w, taken, &r);
    r.plan.ok = r.why.empty();
    r.wantsFree = r.wantsFree && !r.plan.ok;
    return r;
}

// A held reload whose parts wait for the count, as if nobody had held it: the time in which the count stood is taken out. Run 72
// has the same rifle held for 3.8 s and then not at all: at the same count its bones stand at the same places, to the millimetre,
// until 1.35 of its 1.5 s; the last of it closes some 0.07 s sooner. So the player's own first reload teaches as much as the game's.
// A count that was put forward meanwhile, or to its end, leaves a gap, and WhyNotWhole says so.
inline PartTrack Unheld(PartTrack t) {
    std::vector<TrackSample> out;
    out.reserve(t.sample.size());
    bool ran = false;
    float most = 0, was = 0;  // the count's farthest, and the `at` of the newest sample with one
    for (TrackSample& s : t.sample) {
        const float at = s.at;
        if (s.count >= 0) {
            was = at;
            if (ran && s.count <= most) continue;  // it stands, or is put back by a frame's worth
            s.at = most = s.count;
            ran = true;
        } else if (ran) {
            s.at = std::max(most, 1.0f) + (at - was);
        }
        if (out.empty() || s.at > out.back().at) out.push_back(std::move(s));
    }
    t.sample = std::move(out);
    return t;
}

inline constexpr float kOwnClock = 2.5f;  // reloads' lengths: a part that moves by its own clock while the count is held has come home by then

inline PlanMade MakePlan(const PartTrack& track, uint32_t weapon, Feed feed, int size) {
    PlanMade r = MakePlanAsItIs(track, weapon, feed, size);
    if (r.clock == PlanMade::Clock::Count) {
        const PartTrack whole = Unheld(track);
        if (whole.sample.empty() || whole.sample.back().at < 1) return r;
        r = MakePlanAsItIs(whole, weapon, feed, size);
        r.clock = PlanMade::Clock::Count;
        r.wantsFree = !r.plan.ok && track.measured && !track.stand.empty();
    } else if (r.clock == PlanMade::Clock::Own && track.sample.back().at > kOwnClock) {
        PartTrack early = track;
        std::erase_if(early.sample, [](const TrackSample& s) { return s.at > kOwnClock; });
        r = MakePlanAsItIs(early, weapon, feed, size);
    }
    return r;
}

inline WeaponPlan BuildPlan(const PartTrack& track, uint32_t weapon, Feed feed, int size) { return MakePlan(track, weapon, feed, size).plan; }

// A plan that was made with one `toWeapon` (PartTrack's), as it is with another. Who writes a place back to its bone does it
// with the rig's toWeapon of that moment, and that is measured anew in every run of the game.
inline WeaponPlan InFrame(WeaponPlan p, const body::Xf& from, const body::Xf& to) {
    if (planning::Apart(from, to) < 1e-6f) return p;
    const body::Xf way = body::Compose(body::InvRigid(from), to);
    p.magazineIn = body::Compose(p.magazineIn, way);
    p.well = body::Apply(way, p.well);
    p.into = body::ApplyDir(way, p.into);
    p.slideAt = body::Compose(p.slideAt, way);
    for (int i = 0; i < p.parts; ++i) {
        PartStep& s = p.part[i];
        s.shut = body::Compose(s.shut, way);
        s.open = body::Compose(s.open, way);
        s.touch = body::Apply(way, s.touch);
        s.along = body::ApplyDir(way, s.along);
        s.axis = body::ApplyDir(way, s.axis);
    }
    return p;
}

// The plan's well in the numbers of WellMath.h (`well id N ...`), for the picture and the hands. Only with a magazine bone. Its
// place is the bone's, seated: how far that is from the magazine's mouth, no bone can tell.
inline Well WellOfPlan(const WeaponPlan& p, Arm arm) {
    const Gun g = GunOf(body::Xf{}, arm);
    Well w = NumbersOf(g, p.well);
    const float right = camwrite::Dot(p.into, g.right), up = camwrite::Dot(p.into, g.up), ahead = camwrite::Dot(p.into, g.forward);
    const float upright = std::sqrt(up * up + ahead * ahead);
    w.tilt = upright > 0.02f ? std::atan2(-ahead, up) / planning::kRad : 0;  // straight in from a side: no foot to lean
    w.roll = std::atan2(right, upright) / planning::kRad;
    return w;
}

// ---- In plain words ---------------------------------------------------------------------------------------------------

// Where on the gun a place is, as its owner would say it.
inline const char* PlaceText(V3 p, Arm arm) {
    const float up = camwrite::Dot(p, planning::UpOf(arm)) - 0.2f, side = camwrite::Dot(p, planning::RightOf(arm));  // from the barrel
    if (p.x < -0.4f && -p.x > std::max(std::fabs(up), std::fabs(side))) return "at the back";
    if (std::fabs(up) >= std::fabs(side)) return up > 0 ? "on top" : "under the barrel";
    return side > 0 ? "on the right side" : "on the left side";
}

inline std::string StepText(const PartStep& s, Arm arm) {
    char t[160] = "nothing";
    const char* place = PlaceText(s.touch, arm);
    const std::string says = WayText(s.along, arm);
    const char* way = says.c_str();
    if (s.kind == PartKind::Press) std::snprintf(t, sizeof(t), "%s the part %s %s %.2f m", s.tap ? "tap" : "press", place, way, s.travel);
    if (s.kind == PartKind::Pull) std::snprintf(t, sizeof(t), "pull the part %s %s %.2f m and let it go", place, way, s.travel);
    if (s.kind == PartKind::Turn) std::snprintf(t, sizeof(t), "swing the part %s %s, %.0f degrees, shut", place, way, s.turnDeg);
    return t;
}

// "R arm 10020100: magazine out under the barrel, then press the part on top down 0.42 m"
inline std::string PlanText(const WeaponPlan& p, Arm arm) {
    std::string s = std::string(arm == Arm::Left ? "L" : "R") + " arm " + std::to_string(p.weapon) + ": ";
    s += p.magazineBone < 0 ? std::string("a magazine nobody saw move") : std::string("magazine out ") + PlaceText(p.well, arm);
    for (int i = 0; i < p.parts; ++i) s += ", then " + StepText(p.part[i], arm);
    if (!p.parts && p.slideBone >= 0) s += std::string(", then the slide ") + PlaceText(p.slideAt.t, arm);
    else if (!p.parts) s += ", and it is loaded";
    return s;
}

}  // namespace rv::reload
