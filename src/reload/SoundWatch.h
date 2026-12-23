#pragma once
// Which sounds the game itself starts while an arm's weapon reloads, and when its trigger is pulled on nothing
// (docs/GAME-SOUNDS.md "The watch"). Read only: the numbers of Wwise's own bookkeeping, through bridge/SoundObjects.h.
// GameSounds.cpp is the live part. Pure: sound_watch_selftest.
//
//   Follower   every sound started since the last look, and when it ended
//   Clock      one arm's weapon: it ran empty, its reload began and ended, its trigger was pulled on nothing
//   Window     the sounds around one of those, with their times from it
//   Tally      the windows of one weapon side by side: what comes every time at the same moment belongs to the reload
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "bridge/SoundObjects.h"
#include "reload/ReloadTypes.h"

namespace rv::reload::gamesound {

namespace snd = bridge::snd;

// ---- The words in rubiconvr_reload.txt -----------------------------------------------------------------------------

struct Words {
    bool watch = false;  // `sounds watch`: the lines in the log
    bool all = false;    // `sounds watch all`: every sound of the game into rubiconvr_sounds.csv as well
    std::string error;
};

inline Words ParseWords(std::string_view text) {
    Words r;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    bool off = false;
    int no = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        ++no;
        line = line.substr(0, line.find('#'));
        std::vector<std::string> w;
        for (size_t i = 0; i < line.size();) {
            const size_t from = line.find_first_not_of(" \t\r", i);
            if (from == std::string_view::npos) break;
            i = std::min(line.size(), line.find_first_of(" \t\r", from));
            w.emplace_back(line.substr(from, i - from));
            for (char& c : w.back())
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (w.empty()) continue;
        if (w.size() == 1 && (w[0] == "off" || w[0] == "on")) off = w[0] == "off";
        if (w[0] != "sounds") continue;
        if (w.size() == 2 && w[1] == "watch") r.watch = true;
        else if (w.size() == 3 && w[1] == "watch" && w[2] == "all") r.watch = r.all = true;
        else if (w.size() == 2 && w[1] == "off") r.watch = r.all = false;
        else r.error = "line " + std::to_string(no) + ": sounds takes watch, watch all, or off";
    }
    if (off) r.watch = r.all = false;
    return r;
}

// ---- One sound ----------------------------------------------------------------------------------------------------------

struct Heard {
    double t = 0;             // seconds, the watch's clock: when it was first seen
    uint32_t id = 0, event = 0;
    uint64_t object = 0;
    bool placed = false;      // its object is registered and has a place
    snd::Spot spot;
    float metres = -1;        // from the AC (-1: not known)
    double ended = -1;        // when it was seen gone; -1: it still plays
};

// ---- What was started since the last look -----------------------------------------------------------------------------------

class Follower {
public:
    static constexpr uint32_t kMostAtOnce = 256;  // the counter leapt further than this: begin anew
    static constexpr double kWaitS = 0.040;       // a number was taken, its sound not in the table: this long, then it is missed

    // `begun(Heard&)` for every new sound; `gone(id, t)` for those Watch was asked for. False: the engine is not read.
    template <class Begun, class Gone>
    bool Look(bridge::Memory& m, const bridge::AddressTable& t, double now, Begun&& begun, Gone&& gone) {
        uint32_t count = 0;
        if (!snd::Started(m, t, &count)) return false;
        if (!have_ || count - last_ > kMostAtOnce) {
            if (have_) ++leaps_;
            have_ = true;
            last_ = count;
            pending_.clear();
        }
        // The counter goes up before the sound is in the table: what is not there yet is asked for again.
        for (; last_ != count; ++last_) pending_.push_back({last_ + 1, now});
        size_t keep = 0;
        for (size_t i = 0; i < pending_.size(); ++i) {
            snd::Playing p;
            if (snd::Find(m, t, pending_[i].id, &p)) {
                Heard h;
                h.t = pending_[i].t;
                h.id = p.id;
                h.event = p.event;
                h.object = p.object;
                snd::FindObject(m, t, p.object, &h.spot, &h.placed);
                ++seen_;
                begun(h);
            } else if (now - pending_[i].t > kWaitS) {
                ++missed_;
            } else {
                pending_[keep++] = pending_[i];
            }
        }
        pending_.resize(keep);
        // Their ends, a few each look: a walk of the table for each.
        for (int n = 0; n < 6 && !watched_.empty(); ++n) {
            next_ %= watched_.size();
            snd::Playing p;
            if (snd::Find(m, t, watched_[next_], &p)) {
                ++next_;
                continue;
            }
            // One look may meet the table just as it changes: gone is gone twice.
            if (snd::Find(m, t, watched_[next_], &p)) continue;
            gone(watched_[next_], now);
            watched_.erase(watched_.begin() + static_cast<ptrdiff_t>(next_));
        }
        return true;
    }
    void Watch(uint32_t id) {
        if (watched_.size() < 96) watched_.push_back(id);
    }
    void Reset() { *this = Follower{}; }

    uint32_t Seen() const { return seen_; }
    uint32_t Missed() const { return missed_; }  // began and ended between two looks, or could not be read
    uint32_t Leaps() const { return leaps_; }

private:
    struct Pending {
        uint32_t id = 0;
        double t = 0;
    };
    bool have_ = false;
    uint32_t last_ = 0, seen_ = 0, missed_ = 0, leaps_ = 0;
    std::vector<Pending> pending_;
    std::vector<uint32_t> watched_;
    size_t next_ = 0;
};

// ---- One arm's weapon --------------------------------------------------------------------------------------------------------

struct Gun {
    bool ok = false;
    uint32_t weapon = 0;
    int rounds = 0, reserve = 0;
    bool reloading = false;
    float elapsed = 0, total = 0;
    bool held = false;     // our own hold has its count (WeaponAmmo.h)
    bool trigger = false;  // the player's
};

enum class Kind : uint8_t { None, Reload, Dry };  // a window's: what it is around

class Clock {
public:
    // What begins now. Reload: the last round has left the gun, or its reload begins without that (a part-used magazine).
    Kind Tick(const Gun& g) {
        Kind k = Kind::None;
        if (g.ok && was_.ok && g.weapon == was_.weapon) {
            const bool pulled = g.trigger && !was_.trigger;
            if ((g.rounds == 0 && was_.rounds > 0) || (g.reloading && !was_.reloading && !(was_.rounds == 0 && emptied_))) k = Kind::Reload;
            else if (pulled && g.rounds == 0) k = Kind::Dry;
            if (g.rounds == 0 && was_.rounds > 0) emptied_ = true;
        }
        if (!g.ok || g.rounds > 0) emptied_ = false;
        was_ = g;
        return k;
    }

private:
    Gun was_;
    bool emptied_ = false;  // the window of this reload is open already
};

// ---- The sounds around one moment --------------------------------------------------------------------------------------------

struct InWindow {
    Heard heard;
    float at = 0;        // seconds from the moment
    bool reloading = false;
    float count = 0;     // the reload's own count then
    bool held = false;
};

struct Window {
    static constexpr double kBefore = 0.10;    // sounds this long before the moment belong to it (the look may be late)
    static constexpr double kAfter = 1.0;      // a reload's: still this long after its end
    static constexpr double kDryLasts = 0.40;
    static constexpr double kMost = 12.0;      // a reload held for longer: enough
    static constexpr size_t kMostSounds = 200;

    Kind kind = Kind::None;
    Arm arm = Arm::Left;
    uint32_t weapon = 0;
    double t0 = 0, endedAt = -1, beganAt = -1;
    bool held = false;                          // our hold had a part in it: not the game's own reload
    std::vector<InWindow> sounds;

    bool Open() const { return kind != Kind::None; }
    void Begin(Kind k, Arm a, const Gun& g, double t) {
        *this = Window{};
        kind = k;
        arm = a;
        weapon = g.weapon;
        t0 = t;
    }
    void Add(const Heard& h, const Gun& g) {
        if (sounds.size() >= kMostSounds) return;
        InWindow s;
        s.heard = h;
        s.at = static_cast<float>(h.t - t0);
        s.reloading = g.reloading;
        s.count = g.reloading ? g.elapsed : 0;
        s.held = g.held;
        sounds.push_back(s);
    }
    void End(uint32_t id, double t) {
        for (InWindow& s : sounds)
            if (s.heard.id == id) s.heard.ended = t;
    }
    // True: it is over.
    bool Tick(const Gun& g, double t) {
        if (kind == Kind::Dry) return t - t0 > kDryLasts;
        if (g.held) held = true;
        if (g.ok && g.reloading && beganAt < 0) beganAt = t;
        if (g.ok && g.rounds > 0 && !g.reloading && endedAt < 0 && (beganAt >= 0 || t - t0 > 1.0)) endedAt = t;
        return (endedAt >= 0 && t - endedAt > kAfter) || t - t0 > kMost || !g.ok || g.weapon != weapon;
    }
};

// ---- Many of them -------------------------------------------------------------------------------------------------------------

// One event over the windows of a weapon.
struct Regular {
    uint32_t event = 0;
    int in = 0;                      // windows it was in
    int times = 0;                   // ... all together
    float first = 0, last = 0;       // the earliest and latest of its first starts in a window, from the moment
    float middle = 0;                // their mean
    float length = -1;               // the last known, seconds
    float metres = -1;               // from the AC, the last known
    int elsewhere = 0;               // starts outside every window
    uint64_t object = 0;             // what it was started on, the last time
    bool sameObject = true;          // ... and every time before
    bool Steady() const { return last - first < 0.12f; }
};

class Tally {
public:
    void Outside(uint32_t event) {
        for (Row& r : rows_)
            if (r.regular.event == event) ++r.regular.elsewhere;
    }
    void Add(const Window& w) {
        ++windows_;
        for (const InWindow& s : w.sounds) {
            Row* r = nullptr;
            for (Row& x : rows_)
                if (x.regular.event == s.heard.event) r = &x;
            if (!r) {
                if (rows_.size() >= 400) continue;
                rows_.push_back({});
                r = &rows_.back();
                r->regular.event = s.heard.event;
            }
            Regular& g = r->regular;
            if (g.times++ && g.object != s.heard.object) g.sameObject = false;
            g.object = s.heard.object;
            if (s.heard.ended >= 0) g.length = static_cast<float>(s.heard.ended - s.heard.t);
            if (s.heard.metres >= 0) g.metres = s.heard.metres;
            if (r->window == windows_) continue;  // its first in this window counts
            r->window = windows_;
            g.first = g.in ? std::min(g.first, s.at) : s.at;
            g.last = g.in ? std::max(g.last, s.at) : s.at;
            g.middle += (s.at - g.middle) / static_cast<float>(++g.in);
        }
    }
    int Windows() const { return windows_; }
    // What was in every window, or all but one of three and more, by its time.
    std::vector<Regular> Always() const {
        std::vector<Regular> out;
        const int need = windows_ >= 3 ? windows_ - 1 : windows_;
        for (const Row& r : rows_)
            if (need > 0 && r.regular.in >= need) out.push_back(r.regular);
        std::sort(out.begin(), out.end(), [](const Regular& a, const Regular& b) { return a.middle < b.middle; });
        return out;
    }

private:
    struct Row {
        Regular regular;
        int window = 0;
    };
    int windows_ = 0;
    std::vector<Row> rows_;
};

// ---- The lines ------------------------------------------------------------------------------------------------------------------

inline const char* ArmText(Arm a) { return a == Arm::Left ? "L arm" : "R arm"; }

inline std::string LineOf(const Window& w, const InWindow& s) {
    char line[320], where[64] = "no place", count[48] = "no reload runs", length[32] = "";
    if (s.heard.metres >= 0) std::snprintf(where, sizeof(where), "%.1f m from the AC", s.heard.metres);
    else if (s.heard.placed) std::snprintf(where, sizeof(where), "somewhere");
    if (s.reloading) std::snprintf(count, sizeof(count), "the reload's count %.2f%s", s.count, s.held ? ", HELD" : "");
    if (s.heard.ended >= 0) std::snprintf(length, sizeof(length), ", lasted %.2f s", s.heard.ended - s.heard.t);
    std::snprintf(line, sizeof(line), "%s %u %+.3f s: event %08X on object %llX, %s, %s%s", ArmText(w.arm), w.weapon, s.at, s.heard.event,
                  static_cast<unsigned long long>(s.heard.object), where, count, length);
    return line;
}

// `there`: its object is registered now; `loaded`: the event is in memory now. A sound that is to be asked for again needs both.
inline std::string LineOf(const Regular& r, int windows, bool there, bool loaded) {
    char line[384], length[32] = "", where[32] = "";
    if (r.length >= 0) std::snprintf(length, sizeof(length), ", lasts %.2f s", r.length);
    if (r.metres >= 0) std::snprintf(where, sizeof(where), ", %.1f m away", r.metres);
    std::snprintf(line, sizeof(line), "event %08X in %d of %d, at %+.3f s (%+.3f to %+.3f)%s%s%s; %d elsewhere; object %llX, %s, %s; the event is %s", r.event,
                  r.in, windows, r.middle, r.first, r.last, r.Steady() ? "" : ", NOT STEADY", length, where, r.elsewhere,
                  static_cast<unsigned long long>(r.object), r.sameObject ? "the same each time" : "ANOTHER each time", there ? "still there" : "GONE since",
                  loaded ? "in memory" : "NOT in memory");
    return line;
}

}  // namespace rv::reload::gamesound
