#pragma once
// What the watch (PartWatch.h) makes of its looks: the words that switch it, when a pose is a new game frame's, one reload
// cut out of the stream as a PartTrack, and the trace's lines. Pure (no Windows code): part_watch_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "body/BodyPose.h"
#include "body/VrikMath.h"
#include "reload/PartFind.h"
#include "reload/PartPlan.h"

namespace rv::reload::watch {

// ---- The words: rubiconvr_reload.txt's `parts` lines ------------------------------------------------------------------------

struct Words {
    bool trace = false;  // parts trace
    bool off = false;    // parts off, or the file's own `off`
};

inline Words ParseWords(const std::string& text) {
    Words w;
    bool fileOff = false, partsOff = false;  // each by its last word: the launcher's `on` may stand under a file's `off`
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        std::istringstream words(Lower(line.substr(0, line.find('#'))));
        std::string first, second, third;
        words >> first >> second >> third;
        if (first == "off" || (first == "on" && second.empty())) fileOff = first == "off";
        if (first != "parts") continue;
        // Only the word right after `parts` is ours: `parts write off` and `parts test off` are PartHold's.
        if (second == "trace") w.trace = third != "off";
        else if (second == "off") partsOff = true;
        else if (second == "on") partsOff = false;
    }
    w.off = fileOff || partsOff;
    return w;
}

// ---- One game frame's bones --------------------------------------------------------------------------------------------------

// The game's side of one look at one arm.
struct Count {
    bool ok = false;
    uint32_t weapon = 0;
    int rounds = 0, reserve = 0;
    int aside = 0;                  // rounds a reload before the last shot has taken out: they come back with it
    bool active = false;            // the game's reload runs
    float elapsed = 0, total = 0;   // its seconds
    bool waits = false;             // our hold has it (`hold on`)
    bool ours = false;              // PartHold writes this arm's bones
};

struct Frame {
    double t = 0;                   // seconds, the thread's own clock
    uint64_t tickMs = 0;
    Count count;
    const Rig* rig = nullptr;
    uint32_t generation = 0;
    Bones bones;
    AnimNow anim;
    bool still = false;             // nothing moved since the frame before: written once in a while all the same
};

// When a pose is a new one: the bytes changed, and were the same at the next look too (a frame half written is gone by then).
// While nothing moves a frame is given now and then, so that the gun's standing still is seen as well.
class Settle {
public:
    static constexpr double kStill = 0.014;     // seconds between two frames in which nothing moved
    static constexpr double kPatience = 0.012;  // a pose that is another at every look: taken as it is after this long
    enum class Is : uint8_t { Nothing, Moved, Still };

    // `*raw` is taken (swapped) when it is kept. For Moved, `*at` is when it was first seen.
    Is Tick(double t, RawPose* raw, double* at) {
        *at = t;
        if (have_ && *raw == last_) {
            pending_ = false;
            if (t - given_ < kStill) return Is::Nothing;
            given_ = t;
            return Is::Still;
        }
        if (!pending_) {
            pending_ = true;
            since_ = first_ = t;
            std::swap(next_, *raw);
            return Is::Nothing;
        }
        const bool same = *raw == next_;
        if (!same) {
            first_ = t;
            std::swap(next_, *raw);
            if (t - since_ < kPatience) return Is::Nothing;
        }
        *at = first_;
        pending_ = false;
        have_ = true;
        given_ = t;
        std::swap(last_, next_);
        return Is::Moved;
    }
    void Reset() { have_ = pending_ = false; }
    const RawPose& Pose() const { return last_; }

private:
    RawPose last_, next_;
    bool have_ = false, pending_ = false;
    double given_ = 0, since_ = 0, first_ = 0;
};

// How far the farthest bone went between two frames of one weapon: metres, and degrees as a thousandth of a metre each.
inline float Moved(const Bones& a, const Bones& b) {
    float most = 0;
    const size_t n = std::min(a.model.size(), b.model.size());
    for (size_t i = 0; i < n; ++i) {
        const uint64_t bit = 1ull << (i & 63);
        if ((a.unread | b.unread) & bit) continue;
        most = std::max(most, camwrite::Len(a.model[i].t - b.model[i].t));
        most = std::max(most, 0.001f * TurnBetween(a.model[i], b.model[i]));
        if ((a.hidden ^ b.hidden) & bit) most = std::max(most, 1.0f);
    }
    return most;
}

// ---- One reload out of the stream ------------------------------------------------------------------------------------------------

// What the weapon's animation runs by: its own clock against the reload's count and against ours, frame by frame.
struct ClockFit {
    int anim = -1, frames = 0;
    float countLow = 0, countHigh = 0;  // animation - count, seconds: the least and the most
    float clockLow = 0, clockHigh = 0;  // animation - seconds since the reload began
    void Add(int id, float time, float count, float clock) {
        if (id < 0 || time < 0) return;
        if (id != anim) *this = ClockFit{};
        const float a = time - count, b = time - clock;
        countLow = frames ? std::min(countLow, a) : a;
        countHigh = frames ? std::max(countHigh, a) : a;
        clockLow = frames ? std::min(clockLow, b) : b;
        clockHigh = frames ? std::max(clockHigh, b) : b;
        anim = id;
        ++frames;
    }
};

struct Cut {
    PartTrack track;
    int number = 0;                 // this arm's reloads this run, from 1
    int roundsBefore = 0, roundsAfter = 0;
    bool measured = false;          // the track is in the weapon bone's frame for sure (Rig::measured)
    bool began = false;             // the reload is seen from its start
    bool whole = false;             // ... to its end, the gun at rest again, one weapon all through
    const char* how = "";           // how it ended
    ClockFit clock;
    bool FromEmpty() const { return roundsBefore == 0; }
    bool Loaded() const { return roundsAfter > roundsBefore; }
};

// Fed with every frame of one arm. The track begins a little before the reload and ends when the gun has been still for a
// tenth of it, or at 2.5 times its length. A reload that is held stands still for as long as the player lets it: that time counts
// for nothing here, so the player's own reload is seen to its end as well (PartPlan.h Unheld).
class Cutter {
public:
    static constexpr double kBefore = 0.25;     // seconds kept before the reload (0.1 are asked for)
    static constexpr float kStillMove = 0.0005f;  // metres between two frames: still
    static constexpr double kRest = 0.1;        // of the reload's length: still for so long is at rest
    static constexpr double kMostAt = 2.5;
    static constexpr double kGone = 0.25;       // seconds without a frame: the weapon is gone
    static constexpr size_t kMostSamples = 4096;
    static constexpr double kThinFrom = 2.6;    // reloads' lengths: held for longer, with nothing moving, one frame in half a second is
    static constexpr double kThin = 0.5;        // ... kept (a hold may last for minutes)

    explicit Cutter(Arm arm) : arm_(arm) {}

    bool Running() const { return running_; }
    int Number() const { return number_; }

    // The frames kept before a reload, for the trace: valid right after Tick began one.
    const std::deque<Frame>& Before() const { return before_; }
    // True when this frame began a reload.
    bool Began() const { return beganNow_; }

    // One frame. True: a reload is done, `*done` has it.
    bool Tick(const Frame& f, Cut* done) {
        beganNow_ = false;
        bool finished = false;
        const Count& c = f.count;
        const bool starts = c.ok && c.active && c.total > 0.05f && c.total < 60 && (!wasActive_ || c.weapon != lastWeapon_ || c.elapsed + 0.05f < lastElapsed_);
        if (running_ && (f.generation != generation_ || (c.ok && c.weapon != cut_.track.weapon))) {
            if (c.weapon && !cut_.track.sample.empty()) cut_.track.sample.back().weapon = c.weapon;
            finished = End("the weapon changed", done);
        } else if (running_ && starts) {
            finished = End("another reload began", done);
        }
        if (running_) {
            const float moved = Moved(f.bones, lastBones_);
            const bool stands = c.active && c.elapsed <= most_;
            if (c.active) {
                most_ = std::max(most_, static_cast<double>(c.elapsed));
                stood_ = std::max(0.0, f.t - t0_ - most_);
            }
            if (!stands || moved > kStillMove || f.t - t0_ < kThinFrom * cut_.track.seconds || f.t - keptAt_ >= kThin) Add(f);
            const double at = (f.t - t0_ - stood_) / cut_.track.seconds;
            if (moved > kStillMove) restSince_ = f.t;
            if (c.active) restSince_ = f.t;
            lastBones_ = f.bones;
            if (c.ok) cut_.roundsAfter = c.rounds;
            if (!c.active && f.t - restSince_ >= kRest * cut_.track.seconds) {
                cut_.whole = cut_.began && !cut_.track.ours;
                finished = End("the gun is at rest again", done);
            } else if (at > kMostAt) {
                finished = End("the gun still moved at 2.5 times its length", done);
            }
        } else if (starts) {
            Begin(f);
        }
        if (!running_) {
            before_.push_back(f);
            while (!before_.empty() && f.t - before_.front().t > kBefore) before_.pop_front();
        }
        wasActive_ = c.ok && c.active;
        lastElapsed_ = c.elapsed;
        lastWeapon_ = c.weapon;
        lastT_ = f.t;
        return finished;
    }

    // No frame this time (no weapon, no bones). True: a reload broke off.
    bool Lost(double t, const char* why, Cut* done) {
        beganNow_ = false;
        if (t - lastT_ < kGone) return false;
        before_.clear();
        wasActive_ = false;
        return running_ && End(why, done);
    }

private:
    void Begin(const Frame& f) {
        running_ = beganNow_ = true;
        ++number_;
        cut_ = Cut{};
        cut_.number = number_;
        cut_.began = f.count.elapsed < 0.25f * f.count.total;
        cut_.roundsBefore = std::max(0, f.count.rounds) + std::max(0, f.count.aside);
        cut_.roundsAfter = f.count.rounds;
        toWeapon_ = body::Xf{};   // no description of the weapon: the model's own space, never the last weapon's
        PartTrack& t = cut_.track;
        t.arm = arm_;
        t.weapon = f.count.weapon;
        t.seconds = f.count.total;
        generation_ = f.generation;
        if (f.rig) {
            toWeapon_ = f.rig->toWeapon;
            cut_.measured = f.rig->measured;
            t.model = f.rig->model;
            t.names = f.rig->names;
            t.parents = f.rig->parents;
            t.rest.reserve(f.rig->rest.size());
            for (const body::Xf& x : f.rig->rest) t.rest.push_back(body::Compose(x, toWeapon_));
        }
        t.toWeapon = toWeapon_;
        t.measured = cut_.measured;
        t.left = f.count.ok ? cut_.roundsBefore : -1;
        t0_ = f.t - f.count.elapsed;
        most_ = f.count.elapsed;
        stood_ = 0;
        restSince_ = f.t;
        lastBones_ = f.bones;
        while (!before_.empty() && before_.front().generation != f.generation) before_.pop_front();
        for (const Frame& b : before_)
            if (b.generation == f.generation && b.t < t0_) Add(b);
        Add(f);
    }
    void Add(const Frame& f) {
        PartTrack& t = cut_.track;
        t.ours |= f.count.ours;
        if (const int a = f.anim.First(); a >= 0 && f.count.active)
            cut_.clock.Add(f.anim.id[a], f.anim.time[a], f.count.elapsed, static_cast<float>(f.t - t0_));
        if (t.sample.size() >= kMostSamples) return;
        keptAt_ = f.t;
        TrackSample s;
        s.at = static_cast<float>((f.t - t0_) / t.seconds);
        if (!t.sample.empty() && s.at <= t.sample.back().at) return;
        s.count = f.count.ok && f.count.active && f.count.total > 0 ? f.count.elapsed / f.count.total : -1;
        s.weapon = f.count.weapon;
        s.bone.reserve(f.bones.model.size());
        for (const body::Xf& x : f.bones.model) s.bone.push_back(body::Compose(x, toWeapon_));
        s.unread = f.bones.unread;
        s.hidden = f.bones.hidden;
        t.sample.push_back(std::move(s));
    }
    bool End(const char* how, Cut* done) {
        cut_.how = how;
        *done = std::move(cut_);
        cut_ = Cut{};
        running_ = false;
        before_.clear();
        return true;
    }

    Arm arm_;
    Cut cut_;
    std::deque<Frame> before_;
    Bones lastBones_;
    body::Xf toWeapon_;
    bool running_ = false, beganNow_ = false, wasActive_ = false;
    int number_ = 0;
    uint32_t generation_ = 0, lastWeapon_ = 0;
    float lastElapsed_ = 0;
    double t0_ = 0, restSince_ = 0, lastT_ = -1e9;
    double most_ = 0, stood_ = 0;  // the count's farthest, and how long it was kept from running so far
    double keptAt_ = 0;            // the newest frame in the track
};

// ---- How the gun stands, and what its shots move -------------------------------------------------------------------------------------

// A bone's place without its scale. False for one that is scaled away.
inline bool Axes(body::Xf* x) {
    for (V3* r : {&x->r0, &x->r1, &x->r2}) {
        const float l = camwrite::Len(*r);
        if (!(l > 0.02f)) return false;
        *r = *r * (1 / l);
    }
    return true;
}

// One weapon's, over the whole run: where each of its bones stands for most of the time in which nothing is done with it. Never
// the frames before a reload alone: in run72 the last shot's kick was in them. And how far each bone goes with a shot. Every
// bone is told from its parent. Fed with every frame of the weapon.
class Stance {
public:
    static constexpr double kCalm = 0.5;        // s after the last shot, and after a reload (some parts come home after its end)
    static constexpr float kKnown = 1;          // s of calm in all: from then on it is known
    static constexpr float kMost = 30;          // s in one place, after which the past counts half
    static constexpr double kShot = 0.3;        // s a shot's kick lasts at most
    static constexpr float kSamePlace = 0.02f;  // m, and half that for a radian: one place
    static constexpr float kKicked = 0.03f;     // as far as this: the shot moved it

    void Tick(const Frame& f) {
        const size_t n = std::min<size_t>(f.bones.model.size(), 64);
        if (!f.rig || f.rig->parents.size() < n) return;
        if (n != bone_.size() || parents_ != f.rig->parents) {
            *this = Stance{};
            bone_.resize(n);
            parents_ = f.rig->parents;
            rest_ = f.rig->rest;
        }
        const Count& c = f.count;
        const float dt = have_ ? static_cast<float>(std::clamp(f.t - t_, 0.0, 0.1)) : 0;
        const bool same = have_ && c.ok && ok_ && c.weapon == weapon_ && c.aside == aside_;
        const bool shot = same && !c.active && !active_ && !c.ours && c.rounds < rounds_;
        // An empty gun may stand with its bolt open: it does not count.
        if (!same || c.active || c.ours || c.waits || c.rounds <= 0 || c.rounds != rounds_) busyAt_ = f.t;
        have_ = true;
        t_ = f.t;
        ok_ = c.ok;
        active_ = c.active;
        weapon_ = c.weapon;
        rounds_ = c.rounds;
        aside_ = c.aside;

        if (shot) {
            EndShot();
            shotAt_ = f.t;
            inShot_ = true;
        } else if (inShot_ && (f.t - shotAt_ > kShot || c.active || c.ours || !same)) {
            EndShot();
        }
        const bool calm = f.t - busyAt_ >= kCalm;
        if (!calm && !inShot_) return;
        if (calm) calm_ += dt;
        for (size_t b = 0; b < n; ++b) {
            const int p = parents_[b];
            const uint64_t mine = (1ull << b) | (p >= 0 ? 1ull << p : 0);
            Seen& s = bone_[b];
            body::Xf x = f.bones.model[b], up = p >= 0 ? f.bones.model[static_cast<size_t>(p)] : body::Xf{};
            const bool unread = (f.bones.unread & mine) != 0, there = !unread && !(f.bones.hidden & mine) && Axes(&x) && Axes(&up);
            if (calm && !unread) {
                s.all += dt;
                if (!there) s.gone += dt;
            }
            if (!there) continue;
            if (p >= 0) x = body::RelTo(x, up);
            if (calm) s.Stands(x, dt);
            if (!inShot_ || !Known()) continue;
            const Place* home = s.Home();
            const float off = home ? Off(x, home->at) : 0;
            if (off > s.now) s.now = off, s.nowAt = x;
        }
    }

    bool Known() const { return calm_ >= kKnown; }
    int Shots() const { return shots_; }
    // How many bones stand still, and how many of these not where the skeleton has them.
    int Bones(int* elsewhere) const {
        int n = 0;
        for (size_t b = 0; b < bone_.size(); ++b) {
            const Place* p = bone_[b].Home();
            if (!p) continue;
            ++n;
            *elsewhere += b < rest_.size() && Off(p->at, Rest(b)) > 3 * kSamePlace;
        }
        return n;
    }

    // Into a track of this weapon, in the track's own frame. Nothing while it is not known.
    void Fill(PartTrack* t) const {
        const size_t n = bone_.size();
        if (!Known() || !n || t->names.size() != n || t->parents != parents_) return;
        std::vector<body::Xf> model(n);
        t->stand.assign(n, body::Xf{});
        t->stood.assign(n, 0);
        t->kick = t->stand;
        t->kicks = t->standHidden = 0;
        t->shots = shots_;
        for (size_t b = 0; b < n; ++b) {
            const Seen& s = bone_[b];
            const Place* home = s.Home();
            const body::Xf up = parents_[b] >= 0 ? model[static_cast<size_t>(parents_[b])] : body::Xf{};
            model[b] = body::Compose(home ? home->at : Rest(b), up);
            t->stand[b] = body::Compose(model[b], t->toWeapon);
            t->stood[b] = home ? home->s : 0;
            if (s.gone > 0.5f * s.all) t->standHidden |= 1ull << b;
            const bool kicks = home && s.kicks > 0 && s.kicks * 2 >= shots_;
            t->kick[b] = kicks ? body::Compose(body::Compose(s.mostAt, up), t->toWeapon) : t->stand[b];
            if (kicks) t->kicks |= 1ull << b;
        }
    }

private:
    struct Place {
        body::Xf at;
        float s = 0;
    };
    static float Off(const body::Xf& a, const body::Xf& b) { return camwrite::Len(a.t - b.t) + 0.5f * 0.017453292f * TurnBetween(a, b); }
    struct Seen {
        Place place[4];
        float all = 0, gone = 0;     // s of calm, and of these not drawn
        float now = 0, most = 0;     // the farthest off in this shot, and in all of them
        body::Xf nowAt, mostAt;
        int kicks = 0;
        void Stands(const body::Xf& x, float dt) {
            Place* least = &place[0];
            for (Place& p : place) {
                if (p.s > 0 && Off(p.at, x) < kSamePlace) {
                    p.s += dt;
                    if (p.s > kMost) {
                        for (Place& o : place) o.s *= 0.5f;
                        all *= 0.5f;
                        gone *= 0.5f;
                    }
                    return;
                }
                if (p.s < least->s) least = &p;
            }
            *least = {x, std::max(dt, 1e-4f)};
        }
        // Where it is for more than half of the time.
        const Place* Home() const {
            const Place* best = &place[0];
            for (const Place& p : place)
                if (p.s > best->s) best = &p;
            return best->s > 0.5f * all && best->s > 0.25f ? best : nullptr;
        }
    };
    // The skeleton's own, from its parent.
    body::Xf Rest(size_t b) const {
        if (b >= rest_.size()) return {};
        body::Xf x = rest_[b], up = parents_[b] >= 0 ? rest_[static_cast<size_t>(parents_[b])] : body::Xf{};
        return Axes(&x) && Axes(&up) && parents_[b] >= 0 ? body::RelTo(x, up) : x;
    }
    void EndShot() {
        if (inShot_ && Known()) {
            ++shots_;
            for (Seen& s : bone_) {
                s.kicks += s.now > kKicked;
                if (s.now > s.most) s.most = s.now, s.mostAt = s.nowAt;
                s.now = 0;
            }
        }
        inShot_ = false;
    }

    std::vector<Seen> bone_;
    std::vector<int16_t> parents_;
    std::vector<body::Xf> rest_;
    float calm_ = 0;
    int shots_ = 0, rounds_ = 0, aside_ = 0;
    uint32_t weapon_ = 0;
    bool have_ = false, ok_ = false, active_ = false, inShot_ = false;
    double t_ = 0, busyAt_ = 0, shotAt_ = 0;
};

// ---- What a track says, in a few lines for the log --------------------------------------------------------------------------------

struct Mover {
    int bone = 0;
    float reach = 0, deg = 0;       // how far it went by itself: in its parent's own frame, from its rest
    float leaves = 0, farAt = 0, back = -1;  // seconds after the reload began; back -1: it did not come back
    float ends = 0;               // metres from its rest, at the end
    float kick = 0;               // metres a shot moves it (0: it does not)
    bool hides = false;
};

inline std::string ClockLine(const ClockFit& c) {
    if (!c.frames) return "the weapon's own animation: none seen, or its clock not read";
    char s[256];
    std::snprintf(s, sizeof(s),
                  "the weapon's own animation %d: its clock less the reload's count: %.3f to %.3f s; less our clock since the reload began: %.3f to %.3f s "
                  "(%d frames)",
                  c.anim, c.countLow, c.countHigh, c.clockLow, c.clockHigh, c.frames);
    return s;
}

// Every bone that moves in its parent's frame, the farthest first (a child carried along is not one). From where it stands when
// nothing is done with the gun; while that is not known, from where it was a little before the reload.
inline std::vector<Mover> Movers(const PartTrack& t) {
    std::vector<Mover> out;
    if (t.sample.empty()) return out;
    const TrackSample& first = t.sample.front();
    auto axes = [](body::Xf x) {  // without its scale
        for (V3* r : {&x.r0, &x.r1, &x.r2}) {
            const float l = camwrite::Len(*r);
            if (l > 1e-6f) *r = *r * (1 / l);
        }
        return x;
    };
    const bool known = t.stand.size() == t.names.size() && t.stood.size() == t.names.size() && t.kick.size() == t.names.size();
    for (size_t b = 0; b < t.names.size() && b < first.bone.size() && b < 64; ++b) {
        const int p = b < t.parents.size() ? t.parents[b] : -1;
        const uint64_t mine = (1ull << b) | (p >= 0 ? 1ull << p : 0);
        auto local = [&](const std::vector<body::Xf>& of) { return p >= 0 ? body::RelTo(axes(of[b]), axes(of[static_cast<size_t>(p)])) : axes(of[b]); };
        auto own = [&](const TrackSample& s) { return local(s.bone); };
        const bool stands = known && t.stood[b] > 0;
        if (!stands && (first.unread & mine)) continue;
        const body::Xf from = stands ? local(t.stand) : own(first);
        Mover m;
        if (stands && (t.kicks >> b & 1)) m.kick = camwrite::Len(t.kick[b].t - t.stand[b].t);
        m.bone = static_cast<int>(b);
        m.leaves = -1;
        for (const TrackSample& s : t.sample) {
            if (s.bone.size() <= b || (s.unread & mine) || (stands && s.at < 0)) continue;
            const body::Xf now = own(s);
            const float dist = camwrite::Len(now.t - from.t), deg = TurnBetween(now, from), at = s.at * t.seconds;
            const bool away = dist > 0.005f || deg > 1;
            if (away && m.leaves < 0) m.leaves = at;
            if (away) m.back = -1;
            else if (m.leaves >= 0 && m.back < 0) m.back = at;
            if (dist > m.reach) m.farAt = at;
            m.reach = std::max(m.reach, dist);
            m.deg = std::max(m.deg, deg);
            m.ends = dist;
            m.hides |= ((s.hidden ^ first.hidden) >> b) & 1;
        }
        if (m.leaves >= 0 || m.hides) out.push_back(m);
    }
    std::sort(out.begin(), out.end(), [](const Mover& a, const Mover& b) { return a.reach + 0.002f * a.deg > b.reach + 0.002f * b.deg; });
    return out;
}

inline std::string MoverLine(const PartTrack& t, const Mover& m) {
    char s[320];
    const size_t b = static_cast<size_t>(m.bone);
    std::snprintf(s, sizeof(s), "bone %d %s: %.3f m, %.0f deg; leaves at %.2f s, farthest at %.2f s, ", m.bone, t.names[b].c_str(), m.reach, m.deg, m.leaves,
                  m.farAt);
    std::string line = s;
    if (m.back >= 0) std::snprintf(s, sizeof(s), "back at %.2f s", m.back);
    else std::snprintf(s, sizeof(s), "NOT back (%.3f m off at the end)", m.ends);
    line += s;
    if (m.hides) line += ", hidden for a while";
    if (m.kick > 0) {
        std::snprintf(s, sizeof(s), "; a shot moves it %.3f m", m.kick);
        line += s;
    }
    if (MagazineName(t.names[b])) line += " <- a magazine?";
    return line;
}

// "  3 Mag under 1 Body, at rest (0.012, -0.300, 0.455)"
inline std::string RestLine(const Rig& r, int i) {
    const size_t k = static_cast<size_t>(i);
    const int p = r.parents[k];
    const V3 at = k < r.rest.size() ? r.rest[k].t : V3{};
    char t[256];
    std::snprintf(t, sizeof(t), "%2d %s under %d %s, at rest (%.3f, %.3f, %.3f)%s", i, r.names[k].c_str(), p,
                  p >= 0 ? r.names[static_cast<size_t>(p)].c_str() : "nothing", at.x, at.y, at.z, MagazineName(r.names[k]) ? " <- a magazine?" : "");
    return t;
}

// ---- rubiconvr_reload_parts.csv ---------------------------------------------------------------------------------------------------------

inline constexpr const char* kCsvHead =
    "t_s,arm,reload,weapon,rounds,reserve,active,count_s,total_s,held,ours,anim,anim_s,bone,name,x,y,z,qx,qy,qz,qw,sx,sy,sz,flags\n";
// `flags`: what the bone's line is worth.
inline constexpr int kCsvDirty = 1, kCsvUnread = 2, kCsvHidden = 4, kCsvStill = 8;

// One frame: a line a bone, places in the weapon model's own space.
inline void CsvFrame(const Frame& f, Arm arm, int reload, std::string* out) {
    char s[320];
    const int a = f.anim.First();
    const Count& c = f.count;
    std::snprintf(s, sizeof(s), "%.4f,%c,%d,%u,%d,%d,%d,%.4f,%.4f,%d,%d,%d,%.4f,", f.t, arm == Arm::Left ? 'L' : 'R', reload, c.weapon, c.rounds, c.reserve,
                  c.active ? 1 : 0, c.elapsed, c.total, c.waits ? 1 : 0, c.ours ? 1 : 0, a >= 0 ? f.anim.id[a] : -1, a >= 0 ? f.anim.time[a] : -1.0f);
    const std::string head = s;
    for (size_t b = 0; b < f.bones.model.size() && b < 64; ++b) {
        const body::Xf& x = f.bones.model[b];
        const float l0 = camwrite::Len(x.r0), l1 = camwrite::Len(x.r1), l2 = camwrite::Len(x.r2);
        stereo::Quat q;
        if (l0 > 1e-6f && l1 > 1e-6f && l2 > 1e-6f) q = vrik::FromAxes(x.r0 * (1 / l0), x.r1 * (1 / l1), x.r2 * (1 / l2));
        const uint64_t bit = 1ull << b;
        const int flags = ((f.bones.dirty & bit) ? kCsvDirty : 0) | ((f.bones.unread & bit) ? kCsvUnread : 0) | ((f.bones.hidden & bit) ? kCsvHidden : 0) |
                          (f.still ? kCsvStill : 0);
        const char* name = f.rig && b < f.rig->names.size() ? f.rig->names[b].c_str() : "";
        std::snprintf(s, sizeof(s), "%d,%s,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.4f,%.4f,%.4f,%d\n", static_cast<int>(b), name, x.t.x, x.t.y, x.t.z, q.x, q.y,
                      q.z, q.w, l0, l1, l2, flags);
        *out += head;
        *out += s;
    }
}

// A weapon at first sight, as comment lines.
inline std::string CsvRig(const Rig& r, Arm arm, uint32_t weapon) {
    char s[320];
    std::snprintf(s, sizeof(s), "# %c %u %s: %d bones\n", arm == Arm::Left ? 'L' : 'R', weapon, r.model.c_str(), static_cast<int>(r.names.size()));
    std::string out = s;
    for (size_t i = 0; i < r.names.size(); ++i) out += "# " + RestLine(r, static_cast<int>(i)) + "\n";
    return out;
}

// What the plan of a reload is made with beside its frames, as comment lines: how the gun stands, and what its shots move.
inline std::string CsvStand(const PartTrack& t, int reload) {
    char s[320];
    const char arm = t.arm == Arm::Left ? 'L' : 'R';
    if (t.stand.size() != t.names.size() || t.stood.size() != t.names.size() || t.kick.size() != t.names.size()) {
        std::snprintf(s, sizeof(s), "# %c reload %d: how the gun stands at rest is not known yet\n", arm, reload);
        return s;
    }
    const body::Xf back = body::InvRigid(t.toWeapon);
    std::string out;
    for (size_t b = 0; b < t.names.size(); ++b) {
        const V3 at = body::Apply(back, t.stand[b].t), to = body::Apply(back, t.kick[b].t);
        std::snprintf(s, sizeof(s), "# %c reload %d: bone %d stands at (%.3f, %.3f, %.3f), seen for %.1f s", arm, reload, static_cast<int>(b), at.x, at.y, at.z,
                      t.stood[b]);
        out += s;
        if (t.kicks >> b & 1) {
            std::snprintf(s, sizeof(s), "; its shots (%d) take it to (%.3f, %.3f, %.3f)", t.shots, to.x, to.y, to.z);
            out += s;
        }
        out += "\n";
    }
    return out;
}

// Which frames go into the file: a reload's, a little before it, and until the gun has been still for half a second after.
class Gate {
public:
    static constexpr double kAfter = 0.5, kMostAfter = 4.0, kLongStill = 1.0;
    bool Tick(const Frame& f, bool moved) {
        if (f.count.active || (on_ && moved)) lastSeen_ = f.t;
        if (f.count.active) {
            lastActive_ = f.t;
            on_ = true;
        }
        if (moved || !on_) lastMoved_ = f.t;
        if (on_ && (f.t - lastSeen_ > kAfter || f.t - lastActive_ > kMostAfter)) on_ = false;
        if (!on_) return false;
        // A held reload stands still for as long as the player lets it: ten lines a second are enough then.
        if (f.still && f.t - lastMoved_ > kLongStill && f.t - lastGiven_ < 0.1) return false;
        lastGiven_ = f.t;
        return true;
    }
    bool On() const { return on_; }

private:
    bool on_ = false;
    double lastSeen_ = 0, lastActive_ = 0, lastMoved_ = 0, lastGiven_ = -1;
};

}  // namespace rv::reload::watch
