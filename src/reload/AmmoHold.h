#pragma once
// Holding an arm weapon's reload open (docs/RELOAD.md, the game side). Pure: weapon_ammo_selftest plays the game's own
// reload against it on a fake memory.
//
// The game's reload (+0x908940) counts seconds up to a total and then loads the magazine. ArmHold keeps the count a
// little under the total until the magazine is seated, then puts it past the total: the game loads the magazine
// itself. Nothing is ever taken away from the game, so letting go is only to stop writing: the count runs on, and the
// weapon is loaded at most kMargin later. `time N` puts it N seconds under the total instead, and the game runs the rest: the
// reload's own sounds seem to come with the count (docs/GAME-SOUNDS.md).
//
// A perfect reload's extra rounds come after that load (`perfect on`): rounds and reserve in one step, 30 and 570 to 35
// and 565. The game's own load (+0x90BD60) adds rounds without looking at the magazine's size, its supply (+0x907750)
// takes none away over it, and its only other question is "fewer than the size?" (+0x900800): so read, 35 of 30 stands
// [static]. Whether anything else cuts it, and what the HUD shows, only the game can say: it is watched for half a
// second, and after a cut no more are given.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "bridge/AmmoObjects.h"
#include "reload/AmmoConfig.h"
#include "reload/PartTypes.h"
#include "reload/ReloadTypes.h"

namespace rv::weaponammo {

namespace ammo = bridge::ammo;
using reload::Arm;
using reload::Feed;

// ---- What a weapon takes ---------------------------------------------------------------------------------------

inline const char* FeedName(Feed f) {
    switch (f) {
        case Feed::Unknown: return "unknown";
        case Feed::None: return "no magazine";
        case Feed::Magazine: return "magazine";
        case Feed::Single: return "single shot";
        case Feed::Heat: return "heat or recharge";
        case Feed::Melee: return "melee";
    }
    return "?";
}
// `s` is ok(); a row that could not be read, or a weapon the game has not updated yet: Unknown (never held).
inline Feed FeedOf(const ammo::Slot& s, const ammo::Row& r) {
    if (!s.ok) return Feed::Unknown;
    if (s.empty) return Feed::None;
    if (!r.ok || s.unit.kind < 0) return Feed::Unknown;
    if (r.magazine > 0) {
        if (s.unit.kind != 0) return Feed::Heat;
        return r.magazine == 1 ? Feed::Single : Feed::Magazine;
    }
    if (r.cooling > 0) return Feed::Heat;
    return s.unit.rounds < 0 ? Feed::Melee : Feed::None;
}

inline constexpr int kPlenty = 9999;  // what the other parts see for "without end"

inline reload::Ammo ToAmmo(const ammo::Slot& s, const ammo::Row& r) {
    reload::Ammo a;
    if (!s.ok) return a;
    a.ok = true;
    a.feed = FeedOf(s, r);
    if (s.empty) return a;
    a.weapon = static_cast<uint32_t>(s.unit.weapon);
    a.magazineSize = r.ok ? std::max(0, r.magazine) : 0;
    a.inMagazine = s.unit.rounds < 0 ? a.magazineSize : s.unit.rounds;
    a.reserve = s.unit.reserve < 0 ? kPlenty : s.unit.reserve;
    // A mode where ammunition is free (+0x904D90) keeps the number it had. The game begins a reload with a reserve of 0
    // only then: without this the player would be told nothing is left, and the held weapon would stay empty.
    if (s.unit.active && s.unit.rounds == 0 && s.unit.reserve == 0) a.reserve = kPlenty;
    if (s.unit.active && std::isfinite(s.unit.total) && std::isfinite(s.unit.elapsed)) {
        a.reloading = true;
        a.total = s.unit.total;
        a.left = std::max(0.0f, s.unit.total - s.unit.elapsed);
    }
    return a;
}

// ---- The hold ---------------------------------------------------------------------------------------------------

inline constexpr float kMargin = 1.0f;          // s: how long the game's own reload still has when we stop writing
inline constexpr float kPast = 0.1f;            // s past the total: loaded in the game's next frame
inline constexpr uint64_t kSeatWaitMs = 3000;   // a magazine seated before the game began its reload waits this long
inline constexpr uint64_t kFinishMs = 2000;     // the game has not loaded it by then: this reload is the game's
inline constexpr uint64_t kEjectMs = 1500;      // no reload after our eject: the rounds go back
inline constexpr uint64_t kBonusMs = 500;       // the extra rounds are in by then, or not at all; and watched this long

// `time plan`: the seconds of the count that still run once the weapon is loaded by hand. From a little before the first of it closes: its
// sounds begin before anything moves (run 72, one rifle: about 0.15 to 0.2 s before). 0 (at once): nothing is known to close.
inline constexpr float kLead = 0.25f;
inline float LastSecOf(float closesAt, float total) {
    if (!(closesAt > 0 && closesAt < 1) || !(total > 0) || !std::isfinite(total)) return 0;
    return std::min(total * (1 - closesAt) + kLead, kMostRun);
}

// ... of a weapon with the plain reload (PartPlain.h), of which nobody knows when it closes: as long as run 72's rifle needs.
inline constexpr float kPlainLast = 0.35f;

// NOBODY IS LEFT WITH A GUN THAT CANNOT BE LOADED. A weapon that waits, and that no hand is busy with, goes back to the game after
// `loads_itself` seconds, whatever the reason: the player does not know how, has no hand free, a place cannot be reached. Loading
// one by hand took the owner 9 to 12 s in runs 73 to 77.
inline constexpr float kBusyCounts = 0.5f;  // while a hand is at it the time runs at half the pace: it never stops for good

inline float MarginOf(float total) { return std::min(kMargin, total * 0.5f); }
// A reload whose numbers can be true. The total is 0 or old in its first frame.
inline bool SaneReload(const ammo::Unit& u) {
    return u.total >= 0.05f && u.total <= ammo::kMostReload && u.elapsed >= 0 && u.elapsed <= u.total + 1.0f;
}

// Why a reload cannot be started early ("" when it can). A reserve of 0 above all: the game would never begin, and the
// rounds would stay aside.
inline const char* WhyNoStart(const ammo::Unit& u, int size) {
    if (u.active) return "a reload runs already";
    if (u.rounds < 0) return "its rounds have no end";
    if (u.rounds >= size) return "its magazine is full";
    if (u.reserve == 0) return "nothing in reserve";
    if (u.aside != 0) return "rounds are aside already";
    return "";
}
// Reasons that pass: the ask waits for them.
inline const char* WhyNotYet(const ammo::Unit& u) {
    if (u.burstLeft > 0) return "it is firing a burst";
    if (u.noStartNow || u.noStartNext) return "an animation forbids it now";
    return "";
}

struct HoldIn {
    uint64_t now = 0;           // ms
    const char* letGo = "";     // why this arm is the game's now ("": it may be held)
    bool forGood = false;       // ... and it stays the game's (`off`, the launcher's Auto): what is ours in the weapon goes back first
    bool read = false;          // slot.ok and not empty
    uint64_t module = 0;        // which module, unit and weapon: any change starts over
    int unitIndex = 0;
    ammo::Unit unit;
    Feed feed = Feed::Unknown;
    int size = 0;
    bool seated = false;        // asked since the last tick
    int bonus = 0;              // ... with this many rounds over the magazine's size
    bool start = false;
    bool gameTime = false;
    float lastSec = 0;          // s of the count that still run once it is seated (0: none, or all with gameTime)
    float itself = 0;           // s after which one that nobody loads is the game's (0: never)
    bool busy = false;          // a hand is at it: it has its magazine, or works its part
};

struct HoldOut {
    enum class Do : uint8_t { Nothing, Elapsed, Eject, PutBack, ClearAside, Move };
    Do act = Do::Nothing;
    float elapsed = 0;
    int rounds = 0;             // Eject: how many go aside; PutBack: how many come back; Move: in the magazine then
    int reserve = 0;            // Move: ... and in the reserve; and what both were
    int wasRounds = 0, wasReserve = 0;
    const char* news = "";      // something worth a log line
    const char* why = "";       // with the news: the reason
};

class ArmHold {
public:
    enum class Phase : uint8_t { Free, Holding, Finishing };
    Phase phase() const { return phase_; }
    bool Held() const { return phase_ == Phase::Holding; }
    // Something of ours is still in the weapon: one more look is needed, though nobody holds it any more.
    bool Owes() const { return wrote_ || ejected_; }
    // How long the reload that runs now has been held.
    uint64_t HeldMs(uint64_t now) const { return Held() ? now - since_ : 0; }

    HoldOut Tick(const HoldIn& in) {
        HoldOut out;
        using Do = HoldOut::Do;
        if (!in.read || in.module != module_ || in.unitIndex != unit_ || in.unit.weapon != weapon_) {
            const bool held = phase_ != Phase::Free, cuts = cuts_;
            *this = ArmHold{};
            cuts_ = cuts;
            if (in.read) module_ = in.module, unit_ = in.unitIndex, weapon_ = in.unit.weapon;
            if (held) out.news = "let go", out.why = in.read ? "another weapon" : "the weapon could not be read";
            if (!in.read) return out;
        }
        const ammo::Unit& u = in.unit;
        if (in.seated) seatAt_ = in.now, seatAsked_ = true, bonus_ = cuts_ ? 0 : in.bonus;
        if (in.start) startAt_ = in.now, startAsked_ = true;
        const char* letGo = *in.letGo ? in.letGo : !ByHand(in.feed) ? "no magazine to reload by hand" : "";
        if (*letGo) {
            if (phase_ != Phase::Free) out.news = "let go", out.why = letGo;
            phase_ = Phase::Free;
            seatAsked_ = startAsked_ = false;
            give_ = 0;
            watch_ = false;
            if (in.forGood) GiveBack(in, &out);
            if (!u.active) idle_ = 0;
            return out;
        }
        if (seatAsked_ && in.now - seatAt_ > kSeatWaitMs) {
            seatAsked_ = false;
            out.news = "the seated magazine is forgotten", out.why = u.rounds > 0 ? WhyNotYet(u) : "the game began no reload";
        }
        if (startAsked_ && in.now - startAt_ > kSeatWaitMs) {
            startAsked_ = false;
            out.news = "not started early", out.why = WhyNotYet(u);
        }

        if (u.active) {
            ejected_ = startAsked_ = watch_ = false;
            give_ = 0;
            if (u.rounds != 0) {  // loaded meanwhile (a supply): the game's reload tops it up
                if (phase_ != Phase::Free) out.news = "let go", out.why = "it has rounds again";
                phase_ = Phase::Free;
                seatAsked_ = false;
                return out;
            }
            if (gaveUp_ || !SaneReload(u)) return out;
            if (seatAsked_) {
                seatAsked_ = false;
                phase_ = Phase::Finishing;
                since_ = in.now;
                out.news = "seated";
            }
            if (phase_ == Phase::Finishing) {
                const float runs = in.gameTime ? u.total : std::min(in.lastSec, u.total);
                if (in.now - since_ > static_cast<uint64_t>(runs * 1000.0f) + kFinishMs) {
                    gaveUp_ = true;
                    phase_ = Phase::Free;
                    out.news = "let go", out.why = "the game did not load it";
                    return out;
                }
                // With seconds to run: only forward, and once it is there the count is the game's.
                const float to = in.lastSec > 0 ? u.total - runs : u.total;
                if (in.gameTime || u.elapsed >= to) return out;
                out.act = Do::Elapsed;
                out.elapsed = in.lastSec > 0 ? to : u.total + kPast;
                wrote_ = true;
                return out;
            }
            if (phase_ == Phase::Free) {
                phase_ = Phase::Holding;
                since_ = lookedAt_ = in.now;
                out.news = "held";
            }
            idle_ += static_cast<float>(in.now - lookedAt_) / 1000.0f * (in.busy ? kBusyCounts : 1.0f);
            lookedAt_ = in.now;
            if (in.itself > 0 && idle_ >= in.itself) {
                gaveUp_ = true;  // for this reload
                phase_ = Phase::Free;
                out.news = "let go", out.why = "nobody loaded it for so long: the game does (`loads_itself`)";
                return out;
            }
            const float cap = u.total - MarginOf(u.total);
            if (u.elapsed > cap) {
                out.act = Do::Elapsed;
                out.elapsed = cap;
                wrote_ = true;
            }
            return out;
        }

        // No reload runs.
        idle_ = 0;
        if (phase_ != Phase::Free) out.news = u.rounds > 0 ? "loaded" : "the reload ended with nothing loaded";
        if (phase_ == Phase::Finishing) {
            give_ = u.rounds > 0 ? bonus_ : 0;
            giveAt_ = in.now;
            told_ = watch_ = false;
            bonus_ = 0;
        }
        phase_ = Phase::Free;
        gaveUp_ = false;
        if (wrote_) {
            // Our last write may have landed just after the game ended the reload: left there, the next one
            // would be over at once.
            wrote_ = false;
            if (u.elapsed != 0) {
                out.act = Do::Elapsed;
                out.elapsed = 0;
                return out;
            }
        }
        if (!*out.news && Extra(in, &out)) return out;
        if (ejected_) {
            if (u.rounds > 0) {  // the game wrote its own count over ours (it was firing): the copy goes
                ejected_ = false;
                if (u.aside == aside_) out.act = Do::ClearAside;
                out.news = "not started early", out.why = "it fired";
            } else if (u.aside != aside_) {
                ejected_ = false;
            } else if (in.now - ejectedAt_ > kEjectMs) {
                ejected_ = false;
                out.act = Do::PutBack;
                out.rounds = aside_;
                out.news = "the rounds are put back", out.why = "the game began no reload";
            }
            return out;
        }
        // Started early: asked for, or a magazine seated in a weapon that still had rounds.
        if (u.rounds == 0) startAsked_ = false;  // empty: the game starts that one, and a seated magazine waits for it
        if (startAsked_ || (seatAsked_ && u.rounds != 0)) {
            const char* why = WhyNoStart(u, in.size);
            if (*why) {
                startAsked_ = false;
                seatAsked_ = false;
                out.news = "not started early", out.why = why;
                return out;
            }
            if (*WhyNotYet(u)) return out;
            startAsked_ = false;
            ejected_ = true;
            ejectedAt_ = in.now;
            aside_ = u.rounds;
            out.act = Do::Eject;
            out.rounds = u.rounds;
            out.news = "started early";
        }
        return out;
    }

    // What became of it (Apply's answer). Only a Move can fail in good order: the game fired in that very moment.
    void Applied(const HoldOut& o, bool ok) {
        if (o.act != HoldOut::Do::Move || !ok) return;
        if (give_ > 0) {
            give_ = 0;
            watch_ = true;
            giveAt_ = 0;
        }
        saw_ = o.rounds;
    }

private:
    // The reloads are the game's again from now on, whatever moment that is. Its count runs on by itself from where we kept it; only
    // what Tick would have put right later is put right here: a count we left behind, and rounds we put aside for a reload the
    // game then did not begin.
    void GiveBack(const HoldIn& in, HoldOut* out) {
        const ammo::Unit& u = in.unit;
        if (u.active) {  // it loads the magazine, takes the rounds aside in with it, and leaves the count clean
            wrote_ = ejected_ = false;
            return;
        }
        if (wrote_) {
            wrote_ = false;
            if (u.elapsed != 0) {
                out->act = HoldOut::Do::Elapsed;
                out->elapsed = 0;
                return;
            }
        }
        if (!ejected_) return;
        if (u.aside != aside_) {
            ejected_ = false;
        } else if (u.rounds > 0) {  // it fired in that moment, and wrote its own count over ours: the copy goes
            ejected_ = false;
            out->act = HoldOut::Do::ClearAside;
        } else if (in.now - ejectedAt_ > kEjectMs) {
            ejected_ = false;
            out->act = HoldOut::Do::PutBack;
            out->rounds = aside_;
            out->news = "the rounds are put back", out->why = "the game began no reload";
        }
    }
    // The rounds over the magazine's size, and whether they stay. True: that is this tick's.
    bool Extra(const HoldIn& in, HoldOut* out) {
        const ammo::Unit& u = in.unit;
        if (give_ > 0) {
            const int n = u.reserve < 0 ? give_ : std::min(give_, u.reserve);
            const bool late = in.now - giveAt_ > kBonusMs;
            if (n <= 0 || u.rounds <= 0 || u.rounds > in.size || late) {
                give_ = 0;
                out->news = "no extra rounds";
                out->why = n <= 0 ? "nothing left in reserve" : late ? "the bridge refused them" : "the magazine changed first";
                return true;
            }
            out->act = HoldOut::Do::Move;
            out->wasRounds = u.rounds;
            out->wasReserve = u.reserve;
            out->rounds = u.rounds + n;
            out->reserve = u.reserve < 0 ? u.reserve : u.reserve - n;
            if (!told_) out->news = "perfect: extra rounds out of the reserve";
            told_ = true;
            return true;
        }
        if (!watch_) return false;
        if (giveAt_ == 0) giveAt_ = in.now;
        const int gone = saw_ - u.rounds;
        const bool cut = saw_ > in.size && u.rounds == in.size && gone >= 2 && u.burstLeft <= 0;  // a shot takes one
        saw_ = u.rounds;
        if (cut) {
            watch_ = false;
            cuts_ = true;
            out->news = "the game CUT the magazine back to its size";
            out->why = "those few rounds are gone, and no more will be given";
            return true;
        }
        if (in.now - giveAt_ < kBonusMs) return false;
        watch_ = false;
        out->news = "the extra rounds STAYED";
        return true;
    }

    uint64_t module_ = 0;
    int unit_ = 0, weapon_ = 0;
    Phase phase_ = Phase::Free;
    uint64_t since_ = 0;
    bool seatAsked_ = false, startAsked_ = false;
    uint64_t seatAt_ = 0, startAt_ = 0;
    uint64_t lookedAt_ = 0; // the last tick it was held
    float idle_ = 0;        // s this reload was held with nobody at it, over every time it was
    bool gaveUp_ = false;   // this reload is the game's
    bool wrote_ = false;    // the count is ours
    bool ejected_ = false;  // our eject, the game's reload not begun yet
    uint64_t ejectedAt_ = 0;
    int aside_ = 0;
    // The extra rounds: asked with the seat; still to be given; given, and watched.
    int bonus_ = 0, give_ = 0, saw_ = 0;
    uint64_t giveAt_ = 0;
    bool told_ = false, watch_ = false;
    bool cuts_ = false;     // the game does not keep them: none any more, whatever the weapon
};

// Whether a hand is at this arm's weapon: it has its magazine, or works its part.
inline bool Busy(const reload::Flow& f, Arm weapon) {
    if (f.stage == reload::Stage::Idle) return false;
    return (f.stage == reload::Stage::Parts ? reload::Other(f.hand) : reload::WeaponOf(f)) == weapon;
}

// What the weapon's plan (null: none) and the file's words say of its times. `learns`: its parts are still to be learned from the
// game's own animation, which only shows them while the count runs (plans::Learns).
inline void Times(const reload::WeaponPlan* plan, bool learns, const Config& c, HoldIn* in) {
    in->itself = c.testSec > 0 ? 0 : c.itself;
    in->gameTime = c.gameTime || (c.byPlan && learns);
    in->lastSec = c.lastSec;
    if (c.byPlan && plan)
        in->lastSec = plan->plain && !(plan->closesAt > 0) ? std::min(kPlainLast, in->unit.total) : LastSecOf(plan->closesAt, in->unit.total);
}

// Carries out what ArmHold decided. False: refused by the bridge (nothing, or half of an eject: the next tick sees it).
inline bool Apply(const ammo::WeaponModule& w, int slot, int unit, const HoldOut& o) {
    switch (o.act) {
        case HoldOut::Do::Nothing: return true;
        case HoldOut::Do::Elapsed: return w.SetElapsed(slot, unit, o.elapsed);
        // The game's own two steps (+0x9059D0), the copy first: a frame between the two sees the rounds in both.
        case HoldOut::Do::Eject: return w.SetAside(slot, unit, o.rounds) && w.SetRounds(slot, unit, 0);
        case HoldOut::Do::PutBack: return w.SetRounds(slot, unit, o.rounds) && w.SetAside(slot, unit, 0);
        case HoldOut::Do::ClearAside: return w.SetAside(slot, unit, 0);
        case HoldOut::Do::Move: return w.MoveRounds(slot, unit, o.wasRounds, o.wasReserve, o.rounds, o.reserve);
    }
    return false;
}

// ---- What the hands said ----------------------------------------------------------------------------------------

// An event of the hands' as an ask of its weapon: loaded, with the rounds of a perfect reload; OldOut thrown out on purpose,
// with rounds in it (the game's own, at an empty magazine, asks nothing). A weapon whose own parts are worked by hand is
// loaded by the last PartShut, any other by Seated: until then the game's count is held.
struct Ask {
    bool seated = false, start = false;
    int bonus = 0;
};
inline Ask AskOf(const reload::Flow& f) {
    Ask a;
    a.seated = reload::Loads(f);
    a.start = f.event == reload::Event::OldOut && f.thrown;
    a.bonus = a.seated && f.perfect ? std::max(f.bonus, 0) : 0;
    return a;
}

// An arm is the game's when no hand that could load it has been tracked (the other one brings a magazine, its own the
// weapon to a hip), or its magazine well not been found, for this long.
inline constexpr uint64_t kGoneMs = 2000;

// `hold test N [early]`: plays the hands for one arm.
class HoldTest {
public:
    static constexpr uint64_t kAfterShotMs = 1500;
    void Tick(uint64_t now, float seconds, bool early, bool held, uint64_t heldMs, const ammo::Unit& u, int size, bool* seated,
              bool* start) {
        if (u.rounds != rounds_) {
            fired_ = rounds_ > u.rounds && u.rounds > 0;
            rounds_ = u.rounds;
            at_ = now;
        }
        if (held && heldMs >= static_cast<uint64_t>(seconds * 1000.0f)) *seated = true;
        if (early && fired_ && !u.active && u.rounds < size && now - at_ >= kAfterShotMs) {
            fired_ = false;  // once for each pause in the fire
            *start = true;
        }
    }

private:
    int rounds_ = 0;
    bool fired_ = false;
    uint64_t at_ = 0;
};

}  // namespace rv::weaponammo
