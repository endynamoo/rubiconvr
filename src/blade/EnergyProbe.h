#pragma once

// The energy probe (docs/BLADE.md "The energy"): what the player's energy module did since the last look, for one line a
// second and one at every jump, to hold against the gauge on the screen. Read-only. Pure: blade_energy_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "bridge/EnergyObjects.h"

namespace rv::blade {

// rubiconvr_energy_probe.txt: the file alone turns it on. `off`; `jump <percent>`: the least change in one frame that gets
// a line of its own (2 percent of the whole).
struct EnergyProbeConfig {
    bool on = false;
    float jump = 0.02f;
    std::string errors;
};

inline EnergyProbeConfig ParseEnergyProbe(const std::string& text) {
    EnergyProbeConfig c;
    c.on = true;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        const size_t note = line.find('#');
        if (note != std::string::npos) line.resize(note);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        line.erase(0, first);
        if (line == "off") {
            c.on = false;
        } else if (line == "on") {
            c.on = true;
        } else if (line.compare(0, 5, "jump ") == 0) {
            char* stop = nullptr;
            const float v = std::strtof(line.c_str() + 5, &stop);
            if (stop != line.c_str() + 5 && !*stop && v >= 0.1f && v <= 100) c.jump = v / 100;
            else c.errors += (c.errors.empty() ? "" : ", ") + line;
        } else {
            c.errors += (c.errors.empty() ? "" : ", ") + line;
        }
    }
    return c;
}

// What one look has to tell beside the second's line.
struct EnergyEvent {
    bool any = false;
    float change = 0;      // the energy's own change since the last look; 0: only a flag
    bool jump = false;
    bool delay = false;    // the recharge delay began
    bool recharge = false; // ... and is over
    bool empty = false, refilled = false;
    bool locked = false, unlocked = false;
    bool endless = false;  // the bit changed
    bool whole = false;    // the maximum changed
};

class EnergyWatch {
public:
    // One second's sums.
    struct Second {
        int looks = 0, frames = 0;  // frames: looks at which the energy had moved
        float fell = 0, rose = 0;
        float cost = 0;             // the largest cost seen waiting in one frame
        float from = 0;
        bool have = false;
    };

    EnergyEvent Look(uint64_t module, const bridge::EnergyState& s, float jumpShare) {
        EnergyEvent e;
        if (!have_ || module != module_) {
            have_ = true;
            module_ = module;
            last_ = s;
            sum_ = Second{};
        }
        if (!sum_.have) {
            sum_.have = true;
            sum_.from = last_.Now();
        }
        ++sum_.looks;
        sum_.cost = std::max(sum_.cost, s.Cost());
        const float change = s.Now() - last_.Now();
        if (change != 0) ++sum_.frames;
        (change < 0 ? sum_.fell : sum_.rose) += std::fabs(change);
        e.change = change;
        e.jump = std::fabs(change) >= jumpShare * s.Max();
        e.delay = s.Delay() > 0 && last_.Delay() <= 0;
        e.recharge = s.Delay() <= 0 && last_.Delay() > 0;
        e.empty = s.Empty() && !last_.Empty();
        e.refilled = !s.Empty() && last_.Empty();
        e.locked = s.Locked() && !last_.Locked();
        e.unlocked = !s.Locked() && last_.Locked();
        e.endless = s.Endless() != last_.Endless();
        e.whole = s.Max() != last_.Max();
        e.any = e.jump || e.delay || e.recharge || e.empty || e.refilled || e.locked || e.unlocked || e.endless || e.whole;
        last_ = s;
        return e;
    }
    // The second so far, and a new one begun.
    Second Take() {
        const Second s = sum_;
        sum_ = Second{};
        return s;
    }
    void Reset() { *this = EnergyWatch{}; }

private:
    bool have_ = false;
    uint64_t module_ = 0;
    bridge::EnergyState last_;
    Second sum_;
};

inline std::string EventText(const EnergyEvent& e) {
    std::string t;
    auto add = [&](bool on, const char* what) {
        if (!on) return;
        if (!t.empty()) t += ", ";
        t += what;
    };
    add(e.jump, e.change < 0 ? "a drop" : "a rise");
    add(e.delay, "the recharge delay began");
    add(e.recharge, "the delay is over");
    add(e.empty, "it ran EMPTY");
    add(e.refilled, "the empty generator recharges");
    add(e.locked, "LOCKED by the game");
    add(e.unlocked, "unlocked");
    add(e.endless, "its endless bit changed");
    add(e.whole, "its maximum changed");
    return t;
}

// The fields by name: "2410.0 of 3120.0 (77.2 %), gauge 2410 | delay 0.42 s (1.00, empty 2.50) | ...".
inline std::string FieldsText(const bridge::EnergyState& s) {
    char t[400];
    std::snprintf(t, sizeof(t),
                  "%.1f of %.1f (%.1f %%), gauge %d | delay %.2f s (after a cost %.2f, after empty %.2f) | this frame: cost %.2f, recharge %.2f, "
                  "added %.2f | flags: spent %d, hold %d, empty %d, locked %d, endless %d | player: costs %d, frame %.4f s",
                  static_cast<double>(s.Now()), static_cast<double>(s.Max()), static_cast<double>(100 * s.Now() / s.Max()),
                  static_cast<int>(s.Gauge()), static_cast<double>(s.Delay()), static_cast<double>(s.DelaySet()),
                  static_cast<double>(s.DelayEmpty()), static_cast<double>(s.Cost()), static_cast<double>(s.Recovery()),
                  static_cast<double>(s.Added()), s.Spent() ? 1 : 0, s.Hold() ? 1 : 0, s.Empty() ? 1 : 0, s.Locked() ? 1 : 0, s.Endless() ? 1 : 0,
                  s.costs ? 1 : 0, static_cast<double>(s.frameTime));
    return t;
}

// The module's words after its vtable and owner, as they are.
inline std::string RawText(const bridge::EnergyState& s) {
    std::string t;
    for (uint32_t off = 0x10; off + 4 <= bridge::layout::kEnergySize; off += 4) {
        char w[24];
        if ((off & 0xF) == 0) std::snprintf(w, sizeof(w), "%s+%02X: %08X", off == 0x10 ? "" : " ", off, s.At<uint32_t>(off));
        else std::snprintf(w, sizeof(w), " %08X", s.At<uint32_t>(off));
        t += w;
    }
    return t;
}

}  // namespace rv::blade
