#pragma once
// The reload probe's words (docs/RELOAD.md, the game side): one line for a slot, what changed since the last look, and
// how long the game's reload really ran against what its fields say. Pure: weapon_ammo_selftest.
#include <cstdint>
#include <cstdio>
#include <string>

#include "bridge/AmmoObjects.h"
#include "reload/AmmoHold.h"

namespace rv::weaponammo {

inline std::string SlotLine(const ammo::Slot& s, const ammo::Row& r) {
    if (!s.ok) return std::string("NOT READ: ") + s.why;
    if (s.empty) return "no weapon";
    const ammo::Unit& u = s.unit;
    char b[512];
    std::snprintf(b, sizeof(b),
                  "weapon %d, %s | rounds %d of %d, reserve %d, aside %d | reload %s %.2f of %.2f s (%.0f%%) | kind %d, row: type 0x%X "
                  "kind %d reload %.2f s cooling %.0f | burst left %d, fire timer %.2f, no-start %d%d | heat %.0f delay %.2f%s, recharge %.2f | "
                  "mode %d of %d",
                  u.weapon, FeedName(FeedOf(s, r)), u.rounds, r.ok ? r.magazine : -2, u.reserve, u.aside, u.active ? "RUNS" : "no", u.elapsed,
                  u.total, u.progress * 100.0f, u.kind, r.type, r.reloadKind, r.reload, r.cooling, u.burstLeft, u.fireTimer,
                  u.noStartNow ? 1 : 0, u.noStartNext ? 1 : 0, u.heat, u.coolingDelay, u.overheated ? " OVERHEATED" : "", u.recharge,
                  s.current + 1, s.units);
    return b;
}

// The unit's own bytes from its rounds on, as 32-bit words: if a name is wrong, the right one is in there.
inline std::string RawLine(const ammo::Slot& s) {
    std::string out;
    char w[16];
    for (uint32_t off = 0x58; off < ammo::at::kUnitSize; off += 4) {
        uint32_t v;
        std::memcpy(&v, s.raw + off, 4);
        if ((off & 0xF) == 8 || off == 0x58) {
            std::snprintf(w, sizeof(w), "%s+%X:", out.empty() ? "" : " ", off);
            out += w;
        }
        std::snprintf(w, sizeof(w), " %X", v);
        out += w;
    }
    return out;
}

// What moved between two looks at a slot. `raw`: a moment worth the raw bytes.
struct Change {
    bool any = false, raw = false;
    std::string what;
};
inline Change Compare(const ammo::Slot& a, const ammo::Slot& b) {
    Change c;
    auto add = [&](const std::string& s) {
        c.any = true;
        c.what += (c.what.empty() ? "" : ", ") + s;
    };
    auto num = [&](const char* name, int x, int y) {
        if (x != y) add(std::string(name) + " " + std::to_string(x) + " -> " + std::to_string(y));
    };
    if (a.ok != b.ok || a.empty != b.empty) {
        add(b.ok ? "read" : "lost");
        c.raw = b.ok;
        return c;
    }
    if (!b.ok || b.empty) return c;
    const ammo::Unit &u = a.unit, &v = b.unit;
    num("mode", a.current, b.current);
    num("weapon", u.weapon, v.weapon);
    num("rounds", u.rounds, v.rounds);
    num("reserve", u.reserve, v.reserve);
    num("aside", u.aside, v.aside);
    num("kind", u.kind, v.kind);
    if (u.active != v.active) add(v.active ? "RELOAD BEGINS" : "RELOAD ENDS");
    if (u.overheated != v.overheated) add(v.overheated ? "OVERHEATED" : "cool again");
    if ((v.noStartNow || v.noStartNext) && !(u.noStartNow || u.noStartNext)) add("an animation forbids a reload");
    c.raw = u.weapon != v.weapon || a.current != b.current || u.active != v.active || (u.rounds > 0 && v.rounds == 0);
    return c;
}

// The proof of the timer: the reload watched from its first look to its last.
class ReloadClock {
public:
    // A line when a reload has ended ("" otherwise).
    std::string Tick(uint64_t now, const ammo::Slot& s) {
        const bool runs = s.ok && !s.empty && s.unit.active;
        std::string line;
        if (runs && !runs_) {
            from_ = now;
            first_ = s.unit.elapsed;
        }
        if (!runs && runs_ && s.ok) {
            char b[200];
            std::snprintf(b, sizeof(b), "the reload ran %.2f s by our clock; its count went from %.2f to %.2f of %.2f s; rounds now %d",
                          (now - from_) / 1000.0, first_, last_, total_, s.empty ? 0 : s.unit.rounds);
            line = b;
        }
        if (runs) {
            last_ = s.unit.elapsed;
            total_ = s.unit.total;
        }
        runs_ = runs;
        return line;
    }

private:
    bool runs_ = false;
    uint64_t from_ = 0;
    float first_ = 0, last_ = 0, total_ = 0;
};

// At most this many change lines in a second; the rest are counted.
inline constexpr int kLinesASecond = 24;

}  // namespace rv::weaponammo
