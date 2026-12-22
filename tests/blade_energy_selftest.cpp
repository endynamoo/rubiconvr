// The blade's energy (src/blade/EnergyDrain.h, EnergyProbe.h, src/bridge/EnergyObjects.h) over fake memory with a stand-in
// for the game's own energy, written from its code (docs/BLADE.md "The energy"): the frame's start (+0x88B770), a cost
// (+0x88C0E0) and the frame's end, which takes the costs (+0x88B550). Run:
//   build\bin\blade_energy_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "blade/EnergyDrain.h"
#include "blade/EnergyProbe.h"
#include "bridge_fake.h"

using namespace rv::bridge;
using namespace rv::blade;
using bridgetest::Check;

namespace {

constexpr uintptr_t kHeap = 0x2A000000000ull;
constexpr uint64_t kPlayer = kHeap + 0x1000, kModules = kHeap + 0x8000, kModule = kHeap + 0x9000, kOther = kHeap + 0xA000;

// The game's side: one AC with 3000 of energy, 450 a second back, 1 s of delay after a cost and 2.5 s after running empty.
struct Game {
    bridgetest::FakeSpace space;
    ImageLayout image = bridgetest::Ac6Layout();
    Memory memory;
    AddressTable table;
    uint64_t module = kModule;
    float whole = 3000, back = 450;

    Game() {
        space.Add(kHeap, 0x20000, true, true, false);
        memory.Reset(&space, image);
        table.knownBuild = true;
        table.base = image.base;
        for (int i = 0; i < kAddrCount; ++i) table.at[i] = {AddrState::Ok, Defs()[i].rva, ""};
        space.Put<uint64_t>(kPlayer, table.Get(Addr::PlayerInsVtable));
        space.Put<uint64_t>(kPlayer + layout::kPlayerModules, kModules);
        space.Put<uint8_t>(kPlayer + layout::kPlayerCosts, 1);
        Make(kModule);
    }
    void Make(uint64_t at) {
        module = at;
        for (uint32_t i = 0; i < layout::kEnergySize; ++i) space.Put<uint8_t>(at + i, 0);
        space.Put<uint64_t>(at, table.Get(Addr::EnergyModuleVtable));
        space.Put<uint64_t>(at + layout::kModuleOwner, kPlayer);
        space.Put<uint64_t>(at + layout::kEnergyOwner, kPlayer);
        space.Put<uint8_t>(at + layout::kEnergyReady, 1);
        F(layout::kEnergyMax, whole);
        F(layout::kEnergyNow, whole);
        F(layout::kEnergyDelaySet, 1.0f);
        F(layout::kEnergyDelayEmpty, 2.5f);
        F(layout::kEnergyRestored, 0);
        space.Put<uint64_t>(kModules + layout::kModuleEnergy, at);
    }
    float F(uint32_t off) {
        float v = 0;
        space.RawRead(module + off, &v, 4);
        return v;
    }
    void F(uint32_t off, float v) { space.Put<float>(module + off, v); }
    uint8_t B(uint32_t off) {
        uint8_t v = 0;
        space.RawRead(module + off, &v, 1);
        return v;
    }
    void B(uint32_t off, uint8_t v) { space.Put<uint8_t>(module + off, v); }
    float Now() { return F(layout::kEnergyNow); }

    void Start(float dt) {
        if (F(layout::kEnergyDelay) > 0) F(layout::kEnergyDelay, F(layout::kEnergyDelay) - dt);
        F(layout::kEnergyRecovery, F(layout::kEnergyRecovery) + back * dt);
        F(layout::kEnergyRestored, 600);
        space.Put<float>(kPlayer + layout::kPlayerFrameTime, dt);
    }
    void Spend(float cost) {
        if (B(layout::kEnergyLocked) || (B(layout::kEnergyEndless) & 1)) return;
        if (cost > 0) B(layout::kEnergySpent, 1);
        F(layout::kEnergyCost, F(layout::kEnergyCost) + cost);
    }
    void End() {
        float change = 0;
        if (F(layout::kEnergyDelay) <= 0 && B(layout::kEnergyEmpty)) {
            change = F(layout::kEnergyRestored);
            B(layout::kEnergyEmpty, 0);
        }
        const bool again = B(layout::kEnergyHold) || (F(layout::kEnergyCost) > 0 && B(layout::kEnergySpent));
        if (again) F(layout::kEnergyDelay, F(layout::kEnergyDelaySet));
        const float back_ = F(layout::kEnergyRecovery);
        change += (F(layout::kEnergyDelay) <= 0 ? back_ : std::min(0.0f, back_)) - F(layout::kEnergyCost);
        change += F(layout::kEnergyAdded);
        const float now = std::clamp(Now() + change, 0.0f, F(layout::kEnergyMax));
        F(layout::kEnergyNow, now);
        if (again && now <= 0) {
            F(layout::kEnergyDelay, F(layout::kEnergyDelayEmpty));
            B(layout::kEnergyEmpty, 1);
        }
        for (uint32_t off = layout::kEnergyRecovery; off <= layout::kEnergyRestored; off += 4) F(off, 0);
        B(layout::kEnergySpent, 0);
        B(layout::kEnergyHold, 0);
    }
    EnergyModule Module() {
        const char* why = "";
        return EnergyModule::Find(memory, table, kPlayer, &why);
    }
};

struct Blade2 {
    EnergyDrain drain;
    EnergyCost cost;
    float share = -1;
    bool Step(Game& g, float dt, bool on, bool may = true) { return drain.Step(g.Module(), dt, on, may, cost, &share); }
};

bool Near(double a, double b, double within) { return std::fabs(a - b) <= within; }

// `seconds` of play at frame times out of `times`, the blade lit all along. Returns the energy at the end.
float Burn(const float* times, int count, float seconds, float* spent, bool* stayed) {
    Game g;
    Blade2 b;
    // Lit in the first frame: only the ignition so far.
    g.Start(times[0]);
    *stayed = b.Step(g, times[0], true);
    g.End();
    const float lit = g.Now();
    double t = 0;
    int i = 0;
    while (t < seconds - 1e-6) {
        const float dt = static_cast<float>(std::min<double>(times[i++ % count], seconds - t));
        t += dt;
        g.Start(dt);
        *stayed = b.Step(g, dt, true) && *stayed;
        g.End();
    }
    *spent = lit - g.Now();
    return g.Now();
}

void Rates() {
    const float at60[] = {1.0f / 60}, at120[] = {1.0f / 120};
    const float uneven[] = {0.0083f, 0.0161f, 0.0111f, 0.0502f, 0.0093f, 0.0278f, 0.0139f};
    float spent = 0;
    bool stayed = false;
    float left = Burn(at60, 1, 5, &spent, &stayed);
    Check(stayed && Near(spent, 3000 * 0.06 * 5, 0.5), "60 frames a second: 6 percent a second, over 5 s");
    Check(Near(left, 3000 - 90 - 900, 0.5), "... after 3 percent once for lighting it");
    Burn(at120, 1, 5, &spent, &stayed);
    Check(stayed && Near(spent, 900, 0.5), "120 frames a second: the same");
    Burn(uneven, 7, 5, &spent, &stayed);
    Check(stayed && Near(spent, 900, 0.5), "uneven frames, a missed one among them: the same");
}

// The blade is stepped twice in a game frame, or a game frame has no step: the same cost.
void OtherRhythm() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 60;
    b.Step(g, 0, true);
    g.End();
    const float from = g.Now();
    for (int i = 0; i < 300; ++i) {
        g.Start(dt);
        b.Step(g, dt / 2, true);
        b.Step(g, dt / 2, true);
        g.End();
    }
    Check(Near(from - g.Now(), 900, 2.0), "stepped twice a game frame: 6 percent a second, at most one payment behind");
    Game h;
    Blade2 c;
    c.Step(h, 0, true);
    h.End();
    const float start = h.Now();
    for (int i = 0; i < 300; ++i) {
        h.Start(dt);
        if (i % 2) c.Step(h, dt * 2, true);
        h.End();
    }
    Check(Near(start - h.Now(), 900, 1.0), "stepped every other game frame: the same");
}

void Ignition() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 90;
    auto frame = [&](bool on) {
        g.Start(dt);
        const bool ok = b.Step(g, dt, on);
        g.End();
        return ok;
    };
    Check(frame(false) && g.Now() == 3000 && b.share == 1.0f, "out: nothing is taken, and the share is read");
    Check(frame(true) && Near(g.Now(), 2910, 0.01) && b.drain.lights == 1, "lit: 3 percent at once");
    Check(g.F(layout::kEnergyDelay) == 1.0f, "... and the game's recharge delay began, by its own rule");
    frame(true);
    Check(Near(g.Now(), 2910 - 180 * dt, 0.01), "the next frame: only the drain");
    frame(false);
    const float out = g.Now();
    frame(false);
    Check(g.Now() == out, "out again: nothing more is taken");
    for (int i = 0; i < 200; ++i) frame(false);
    Check(g.Now() == 3000, "... and the game recharges it");
    frame(true);
    Check(Near(g.Now(), 2910, 0.01) && b.drain.lights == 2, "lit again: 3 percent again");
}

void Empty() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 72;
    g.F(layout::kEnergyNow, 100);
    int frames = 0;
    bool ok = true;
    float least = 1e9f;
    while (frames < 1000) {
        g.Start(dt);
        ok = b.Step(g, dt, true);
        g.End();
        least = std::min(least, g.Now());
        if (!ok) break;
        ++frames;
    }
    Check(!ok && b.drain.Says() == EnergySays::Empty, "run down: it goes out at zero");
    Check(least == 0 && g.B(layout::kEnergyEmpty) == 1, "... exactly zero, and the game's own empty state is on");
    Check(Near(frames * dt, 10.0 / 180, 2.5 * dt), "... 10 of energy after lighting it: a twentieth of a second");
    Check(Near(g.F(layout::kEnergyDelay), 2.5, 2 * dt), "... with the game's longer delay");
    Check(!b.Step(g, dt, true), "pulled again while empty: it does not light");
    // The generator comes back by the game's rules, with what it restores.
    for (int i = 0; i < 200 && g.B(layout::kEnergyEmpty); ++i) {
        g.Start(dt);
        b.Step(g, dt, false);
        g.End();
    }
    Check(g.B(layout::kEnergyEmpty) == 0 && g.Now() >= 600, "after its delay the game fills it again");
    Check(b.Step(g, dt, true), "... and the blade lights");

    // Too little to light it: it stays out, nothing is taken.
    Game h;
    Blade2 c;
    h.F(layout::kEnergyNow, 89);
    Check(!c.Step(h, dt, true) && c.drain.Says() == EnergySays::TooLittle && h.F(layout::kEnergyCost) == 0, "less than the 3 percent: it does not light");
}

// The energy changes under it: given back, spent on boosts, both in one frame with ours.
void Others() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 60;
    b.Step(g, 0, true);
    g.End();
    for (int i = 0; i < 60; ++i) {
        g.Start(dt);
        b.Step(g, dt, true);
        g.End();
    }
    const float before = g.Now();
    g.Start(dt);
    g.F(layout::kEnergyAdded, 200);  // a gift of the game's, while we drain
    b.Step(g, dt, true);
    g.End();
    Check(Near(g.Now(), before + 200 - 180 * dt, 0.05), "energy regained while it burns: both count");

    // A quick boost of 400 before our step and 30 after it, in the same frame.
    const float then = g.Now();
    g.Start(dt);
    g.Spend(400);
    b.Step(g, dt, true);
    g.Spend(30);
    g.End();
    Check(Near(g.Now(), then - 430 - 180 * dt, 0.05), "boosting while it burns: the game's costs and ours both count, once");

    // The game's cost leaves less than ours asks for: only the rest is taken.
    g.F(layout::kEnergyNow, 401);
    g.Start(dt);
    g.Spend(400);
    b.Step(g, dt, true);
    Check(g.F(layout::kEnergyCost) == 401, "a boost leaves 1: only that 1 is taken");
    g.End();
    Check(g.Now() == 0 && g.B(layout::kEnergyEmpty) == 1, "... and it is empty, not below");
    g.Start(dt);
    Check(!b.Step(g, dt, true), "... the blade goes out");
    // The game's boost took all of it.
    Game h;
    Blade2 c;
    c.Step(h, 0, true);
    h.End();
    h.F(layout::kEnergyNow, 300);
    h.Start(dt);
    h.Spend(500);
    Check(c.Step(h, dt, true) && h.F(layout::kEnergyCost) == 500 && c.drain.refused == 0, "a boost over the rest: nothing on top of it");
    h.End();
    h.Start(dt);
    Check(!c.Step(h, dt, true), "... and out in the next frame");
}

// The game's threads change the sum between our read and our write.
struct RacingSpace final : Space {
    Game* g = nullptr;
    int race = 0;       // how many times still
    float add = 0;      // the game's cost in between; negative: it clears the sum
    int swaps = 0;
    bool Query(uintptr_t a, Region* r) override { return g->space.Query(a, r); }
    bool RawRead(uintptr_t a, void* d, size_t n) override { return g->space.RawRead(a, d, n); }
    bool RawWrite(uintptr_t a, const void* s, size_t n) override { return g->space.RawWrite(a, s, n); }
    bool RawSwap32(uintptr_t a, uint32_t was, uint32_t now, uint32_t* seen) override {
        ++swaps;
        if (race > 0) {
            --race;
            if (add < 0) g->End();
            else g->Spend(add);
        }
        return g->space.RawSwap32(a, was, now, seen);
    }
    uint64_t NowMs() override { return 1000; }
};

void Races() {
    Game g;
    RacingSpace racing;
    racing.g = &g;
    Memory m(&racing, g.image);
    const char* why = "";
    const EnergyModule e = EnergyModule::Find(m, g.table, kPlayer, &why);
    EnergyState after;
    racing.race = 1;
    racing.add = 400;
    Check(e.Take(3, &after, &why) == 3 && g.F(layout::kEnergyCost) == 403 && racing.swaps == 2, "a boost between our read and our write: it is kept");
    g.End();
    g.Spend(50);
    racing.race = 1;
    racing.add = -1;
    const float before = g.Now();
    Check(e.Take(3, &after, &why) == 3 && g.F(layout::kEnergyCost) == 3 && g.Now() == before - 50, "the frame ends in between: its costs are not taken twice");
    g.End();
    Check(g.Now() == before - 53, "... and ours comes with the next");
    racing.race = 100;
    racing.add = 1;
    Check(e.Take(3, &after, &why) == 0 && racing.race > 90, "changed at every try: given up after a few, nothing written over");
}

// A pause: the game takes nothing, however long the blade is stepped.
void Paused() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 90;
    b.Step(g, 0, true);
    g.End();
    for (int i = 0; i < 90; ++i) {
        g.Start(dt);
        b.Step(g, dt, true);
        g.End();
    }
    const float before = g.Now();
    for (int i = 0; i < 900; ++i) b.Step(g, dt, true);
    Check(b.drain.Says() == EnergySays::Stands && Near(g.F(layout::kEnergyCost), 180 * dt, 0.01), "10 s paused: one frame's worth waits, no more");
    g.Start(dt);
    b.Step(g, dt, true);
    g.End();
    g.Start(dt);
    b.Step(g, dt, true);
    g.End();
    Check(before - g.Now() < 180 * dt * 3, "... and nothing is caught up when it goes on");
    // A hitch of 2 s: a quarter of a second counts.
    const float then = g.Now();
    g.Start(dt);
    b.Step(g, 2.0f, true);
    g.End();
    Check(Near(then - g.Now(), 180 * 0.25, 0.05), "a hitch of 2 s: at most a quarter of a second is paid");
    b.Step(g, std::numeric_limits<float>::quiet_NaN(), true);
    b.Step(g, -5, true);
    g.End();
    Check(std::isfinite(g.Now()) && std::isfinite(g.F(layout::kEnergyCost)), "a time that is not a number, or runs backwards: nothing odd");
}

void Gone() {
    Game g;
    Blade2 b;
    const float dt = 1.0f / 90;
    b.Step(g, 0, true);
    g.End();
    g.Start(dt);
    b.Step(g, dt, true);
    g.End();
    // The object freed in the middle: another vtable, then unmapped.
    g.space.Put<uint64_t>(g.module, 0x1111111111111111ull);
    const float cost = g.F(layout::kEnergyCost);
    float share = 0;
    Check(b.drain.Step(g.Module(), dt, true, true, b.cost, &share) && share == -1 && g.F(layout::kEnergyCost) == cost, "the module is gone: nothing written, not read");
    // Taken before it went: the view itself refuses.
    g.Make(kModule);
    const EnergyModule view = g.Module();
    g.space.Put<uint64_t>(g.module + layout::kModuleOwner, kOther);
    const char* why = "";
    EnergyState after;
    Check(view.Address() && view.Take(5, &after, &why) == 0 && g.F(layout::kEnergyCost) == 0, "another character's module in its place: refused");
    // The next AC's module: goes on there, the ignition is not paid again.
    g.Make(kOther);
    g.Start(dt);
    Check(b.Step(g, dt, true) && Near(g.F(layout::kEnergyCost), 180 * dt, 0.01), "a new module (the next AC): it goes on there, lighting it is not paid twice");
    g.End();
    // It faults in the middle of a copy.
    g.space.faultNext = true;
    Check(b.Step(g, dt, true) && b.share == -1, "a read that faults: not read this once");
    g.Start(dt);
    Check(b.Step(g, dt, true) && b.share > 0, "... and again the next time");
}

void Refusals() {
    const float dt = 1.0f / 60;
    {
        Game g;
        Blade2 b;
        b.Step(g, dt, true);
        g.End();
        g.B(layout::kEnergyLocked, 1);
        Check(!b.Step(g, dt, true) && b.drain.Says() == EnergySays::Locked && g.F(layout::kEnergyCost) == 0, "locked by the game: it goes out, nothing written");
    }
    {
        Game g;
        Blade2 b;
        g.B(layout::kEnergyEndless, 1);
        bool ok = true;
        for (int i = 0; i < 60; ++i) ok = b.Step(g, dt, true) && ok;
        Check(ok && g.F(layout::kEnergyCost) == 0 && b.drain.Says() == EnergySays::Endless, "endless energy: it burns and nothing is written");
    }
    {
        Game g;
        Blade2 b;
        Check(b.Step(g, dt, true, false) && b.share == 1.0f && g.F(layout::kEnergyCost) == 0 && g.B(layout::kEnergySpent) == 0 &&
                  b.drain.Says() == EnergySays::NoWrite,
              "the bridge's write off: read, never written");
    }
    // Values that make no sense: each stops the read and the write.
    struct Bad {
        uint32_t off;
        float value;
        const char* what;
    };
    const Bad bad[] = {
        {layout::kEnergyMax, 0, "a maximum of 0"},
        {layout::kEnergyMax, 1e9f, "a maximum of a billion"},
        {layout::kEnergyNow, 4000, "more than the maximum"},
        {layout::kEnergyNow, std::numeric_limits<float>::quiet_NaN(), "an energy that is not a number"},
        {layout::kEnergyDelay, 500, "a delay of 500 s"},
        {layout::kEnergyCost, 1e8f, "a cost of a hundred million"},
    };
    for (const Bad& x : bad) {
        Game g;
        g.F(x.off, x.value);
        const char* why = "";
        EnergyState s, after;
        const bool read = g.Module().Read(&s, &why);
        const float took = g.Module().Take(5, &after, &why);
        char line[128];
        std::snprintf(line, sizeof(line), "%s: refused (%s)", x.what, why);
        Check(!read && *why && took == 0 && g.B(layout::kEnergySpent) == 0, line);
    }
    {
        Game g;
        g.B(layout::kEnergyEmpty, 7);
        const char* why = "";
        EnergyState s;
        Check(!g.Module().Read(&s, &why), "a flag of 7: refused");
        g.B(layout::kEnergyEmpty, 0);
        g.B(layout::kEnergyReady, 0);
        Check(!g.Module().Read(&s, &why), "not filled yet: refused");
        g.B(layout::kEnergyReady, 1);
        Check(g.Module().Read(&s, &why) && !*why, "... and read once it is");
        EnergyState after;
        Check(g.Module().Take(-5, &after, &why) == 0 && g.Module().Take(std::numeric_limits<float>::infinity(), &after, &why) == 0 && g.Now() == 3000,
              "a cost below zero (a gift) or endless: never written");
    }
}

void ProbeText() {
    Check(ParseEnergyProbe("").on && ParseEnergyProbe("").jump == 0.02f, "probe: an empty file turns it on");
    Check(!ParseEnergyProbe("off\r\n").on, "probe: `off`");
    const EnergyProbeConfig c = ParseEnergyProbe("jump 5 # percent\nwhat\njump x\n");
    Check(c.on && Near(c.jump, 0.05, 1e-6) && c.errors == "what, jump x", "probe: `jump 5`, and what it does not know is named");

    Game g;
    EnergyWatch w;
    const float dt = 1.0f / 60;
    const char* why = "";
    EnergyState s;
    auto look = [&] {
        g.Module().Read(&s, &why);
        return w.Look(g.module, s, 0.02f);
    };
    Check(!look().any, "probe: the first look tells nothing");
    g.Start(dt);
    g.Spend(400);
    look();
    g.End();
    const EnergyEvent boost = look();
    Check(boost.jump && boost.delay && boost.change == -400 && EventText(boost) == "a drop, the recharge delay began", "probe: a boost of 400: a drop, and the delay");
    const EnergyWatch::Second sum = w.Take();
    Check(sum.fell == 400 && sum.rose == 0 && sum.cost == 400 && sum.frames == 1 && sum.from == 3000, "probe: ... and the second's sums");
    g.F(layout::kEnergyNow, 100);
    look();
    g.Start(dt);
    g.Spend(100);
    g.End();
    const EnergyEvent empty = look();
    Check(empty.empty && EventText(empty).find("EMPTY") != std::string::npos, "probe: running empty is told");
    Check(!FieldsText(s).empty() && RawText(s).size() > 200 && RawText(s).compare(0, 5, "+10: ") == 0, "probe: the fields and the raw words");
    std::printf("     %s\n     %s\n", FieldsText(s).c_str(), RawText(s).c_str());
    const uint8_t spent = g.B(layout::kEnergySpent);
    Check(spent == 0 && g.F(layout::kEnergyCost) == 0, "probe: nothing was written by looking");
}

}  // namespace

int main() {
    Rates();
    OtherRhythm();
    Ignition();
    Empty();
    Others();
    Races();
    Paused();
    Gone();
    Refusals();
    ProbeText();
    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
