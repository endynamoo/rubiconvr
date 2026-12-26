// `rules contact` of the sword (docs/GAME-SWORD.md): what cuts is how fast the blade meets an enemy, whoever makes the movement; it burns
// while it is in; being out costs energy. The parts as they run in the game: the hand's flow (BladeFlow.h), what being out costs (Upkeep.h,
// EnergyDrain.h), the hits (BladeSweep.h, HitEngine.h), over fake memory with an enemy and with the game's own energy as it was measured in
// run66: 3140 units, 0.71 s of waiting after a cost, 1.54 s after running empty, then 2140 a second. The ways of the AC are the owner's own
// flights, frame by frame. Run:
//   build\bin\blade_contact_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "blade/BladeConfig.h"
#include "blade/BladeFlow.h"
#include "blade/BladeSweep.h"
#include "blade/BladeWatch.h"
#include "blade/EnergyDrain.h"
#include "blade/HitEngine.h"
#include "blade/HitsConfig.h"
#include "blade/Upkeep.h"
#include "bridge_fake.h"

using namespace rv;
using namespace rv::blade;
using bridgetest::Check;
using hits::HitEngine;
using hits::HitEvent;
using hits::HitKind;
namespace L = bridge::layout;

namespace {

bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }
void Say(bool ok, const char* fmt, auto... v) {
    char s[300];
    std::snprintf(s, sizeof(s), fmt, v...);
    Check(ok, s);
}

// ---- The owner's flights (rubiconvr_ac_path.csv, 120 pictures a second): milliseconds, and metres along a straight stretch -------------

struct At {
    float ms, m;
};
// 27 m/s on foot. The pictures come unevenly: from one to the next it measures up to 90.
constexpr At kWalk[] = {{0.0f, 0.00f},    {7.5f, 0.35f},    {24.2f, 0.71f},   {59.1f, 1.12f},   {66.8f, 1.53f},   {75.9f, 1.93f},   {83.2f, 2.33f},   {99.2f, 2.73f},
                        {115.8f, 3.14f},  {133.3f, 3.55f},  {148.7f, 3.93f},  {165.4f, 4.31f},  {183.4f, 4.70f},  {200.1f, 5.11f},  {215.7f, 5.52f},  {233.3f, 5.94f},
                        {248.7f, 6.37f},  {265.4f, 6.82f},  {282.1f, 7.26f},  {300.1f, 7.68f},  {316.0f, 8.11f},  {332.4f, 8.58f},  {349.6f, 9.08f},  {365.1f, 9.58f},
                        {381.8f, 10.08f}, {398.6f, 10.57f}, {416.1f, 11.07f}, {433.7f, 11.57f}, {448.8f, 12.06f}, {465.4f, 12.55f}, {482.9f, 13.04f}, {498.6f, 13.52f},
                        {516.3f, 14.01f}, {531.5f, 14.47f}, {573.6f, 14.94f}, {578.9f, 15.41f}, {587.7f, 15.87f}, {597.7f, 16.32f}, {614.4f, 16.76f}};
// 90 m/s, boosting.
constexpr At kBoost[] = {{0.0f, 0.00f},    {7.9f, 0.74f},    {16.5f, 1.48f},   {24.8f, 2.22f},   {33.9f, 2.96f},   {41.1f, 3.70f},   {49.6f, 4.44f},   {58.2f, 5.19f},
                         {66.3f, 5.94f},   {74.5f, 6.68f},   {82.7f, 7.43f},   {91.4f, 8.18f},   {99.4f, 8.94f},   {108.0f, 9.69f},  {116.1f, 10.44f}, {124.7f, 11.19f},
                         {133.0f, 11.95f}, {141.3f, 12.70f}, {149.7f, 13.46f}, {157.7f, 14.22f}, {166.2f, 14.97f}, {174.4f, 15.73f}, {183.3f, 16.49f}, {191.2f, 17.25f},
                         {199.4f, 18.00f}, {208.2f, 18.76f}, {216.0f, 19.52f}, {224.8f, 20.28f}, {232.7f, 21.04f}, {241.7f, 21.80f}, {249.5f, 22.56f}, {258.5f, 23.31f},
                         {266.1f, 24.07f}, {274.4f, 24.83f}, {283.1f, 25.58f}, {291.2f, 26.34f}, {299.4f, 27.10f}, {308.3f, 27.85f}, {326.4f, 28.66f}, {334.5f, 29.47f},
                         {342.5f, 30.28f}, {351.3f, 31.08f}, {359.3f, 31.89f}, {367.7f, 32.69f}, {375.9f, 33.50f}, {384.2f, 34.30f}, {392.6f, 35.10f}, {400.9f, 35.91f},
                         {409.1f, 36.71f}, {417.7f, 37.51f}, {425.8f, 38.31f}, {441.9f, 39.11f}, {447.0f, 39.93f}, {455.1f, 40.75f}};
// 150 m/s, the assault boost.
constexpr At kAssault[] = {{0.0f, 0.00f},    {7.6f, 1.37f},    {15.8f, 2.73f},   {24.4f, 4.10f},   {32.3f, 5.47f},   {40.7f, 6.83f},   {54.8f, 8.20f},   {60.2f, 9.57f},
                           {68.3f, 10.95f},  {79.3f, 12.33f},  {84.9f, 13.71f},  {93.5f, 15.07f},  {102.1f, 16.43f}, {110.0f, 17.79f}, {118.3f, 19.12f}, {129.8f, 20.45f},
                           {135.3f, 21.66f}, {143.6f, 22.87f}, {154.9f, 24.08f}, {160.6f, 25.29f}, {171.4f, 26.51f}, {178.3f, 27.73f}, {187.9f, 28.95f}, {194.6f, 30.14f},
                           {202.7f, 31.34f}, {211.0f, 32.53f}, {219.7f, 33.73f}, {227.9f, 34.93f}, {236.3f, 36.12f}, {244.9f, 37.32f}, {253.3f, 38.51f}, {261.2f, 39.71f},
                           {269.6f, 40.90f}, {279.6f, 42.09f}, {286.1f, 43.29f}, {294.3f, 44.48f}, {302.7f, 45.67f}, {311.2f, 46.85f}, {319.5f, 48.04f}, {327.7f, 49.22f},
                           {336.5f, 50.40f}, {344.3f, 51.59f}, {352.7f, 52.77f}};

// ---- The game: characters as blade_sweep_selftest makes them, and the player's energy ------------------------------------------------------

constexpr uintptr_t kHeap = 0x2A000000000ull;
constexpr uint64_t kWcm = kHeap + 0x1000, kSets = kHeap + 0x10000, kSet = kHeap + 0x10800, kPlaces = kHeap + 0x11000, kFirst = kHeap + 0x20000, kEach = 0x8000;

struct Game {
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    bridge::AddressTable t;
    bridge::Memory m;
    int count = 0;
    uint64_t player = 0;
    uint64_t power = 0;  // the energy module

    Game() : m(&space, img) {
        space.Add(img.base + 0x4E0F000, 0x1000, true, true, false);
        space.Add(img.base + 0x4CB3000, 0x3000, true, true, false);
        space.Add(kHeap, 0x100000, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < bridge::kAddrCount; ++i) t.at[i] = {bridge::AddrState::Ok, bridge::Defs()[i].rva, ""};
        for (int a = 0; a < L::kTeams; ++a)  // host 1, support 3, enemies 5 and 6
            for (int b = 0; b < L::kTeams; ++b) {
                const bool ours = a >= 1 && a <= 4, theirs = a == 5 || a == 6, ours2 = b >= 1 && b <= 4, theirs2 = b == 5 || b == 6;
                const uint64_t rule = img.base + ((ours && theirs2) || (theirs && ours2) ? 0x4CB0D88 : (ours && ours2) || (theirs && theirs2) ? 0x4CB0D80 : 0x4CB0D98);
                space.Put<uint64_t>(img.base + bridge::rva1900::kTeamTable + (a * L::kTeams + b) * 8ull, rule);
            }
        space.Put<uint64_t>(img.base + bridge::rva1900::kWorldChrMan, kWcm);
        space.Put<uint64_t>(kWcm, img.base + bridge::rva1900::kWorldChrManVtable);
        space.Put<int32_t>(kWcm + L::kWcmSetCount, 1);
        space.Put<uint64_t>(kWcm + L::kWcmSets, kSets);
        space.Put<uint64_t>(kSets, kSet);
        space.Put<uint64_t>(kSet, img.base + 0x3837A18);
        space.Put<uint64_t>(kSet + L::kSetPlaces, kPlaces);
        player = Add(bridge::rva1900::kPlayerInsVtable, 1, 9000, {0, 0, 0});
        space.Put<uint64_t>(kWcm + L::kWorldChrManPlayer, player);
        space.Put<uint8_t>(player + L::kPlayerCosts, 1);
        power = player + 0x7000;
        space.Put<uint64_t>(power, t.Get(bridge::Addr::EnergyModuleVtable));
        space.Put<uint64_t>(power + L::kModuleOwner, player);
        space.Put<uint64_t>(power + L::kEnergyOwner, player);
        space.Put<uint8_t>(power + L::kEnergyReady, 1);
        F(L::kEnergyMax, 3140);
        F(L::kEnergyNow, 3140);
        F(L::kEnergyDelaySet, 0.71f);
        F(L::kEnergyDelayEmpty, 1.54f);
        space.Put<uint64_t>(player + 0x1000 + L::kModuleEnergy, power);
    }
    uint64_t Add(uint32_t vt, uint8_t team, int ap, P3 at) {
        const uint64_t c = kFirst + kEach * static_cast<uint64_t>(count++);
        const uint64_t table = c + 0x1000, data = c + 0x1400, action = c + 0x1900, stagger = c + 0x1B00, physics = c + 0x2000, ctrl = c + 0x2800, state = c + 0x2A00,
                       entry = c + 0x2B00, effects = c + 0x2C00;
        space.Put<uint64_t>(c + L::kChrEffects, effects);
        space.Put<uint64_t>(c, img.base + vt);
        space.Put<uint64_t>(c + L::kChrHandle, 0x0000001410000000ull + static_cast<uint64_t>(count));
        space.Put<uint64_t>(c + L::kChrEntry, entry);
        space.Put<uint8_t>(entry + L::kEntryLoad, 4);
        space.Put<uint64_t>(c + L::kChrCtrl, ctrl);
        space.Put<uint64_t>(ctrl + L::kCtrlState, state);
        space.Put<uint8_t>(c + L::kChrTeam, team);
        space.Put<uint64_t>(c + L::kChrLastAttacker, ~0ull);
        space.Put<uint64_t>(c + L::kChrModules, table);
        const struct {
            uint32_t slot;
            uint64_t module;
        } modules[] = {{L::kModuleData, data}, {L::kModuleAction, action}, {L::kModuleStagger, stagger}, {L::kModulePhysics, physics}};
        for (const auto& x : modules) {
            space.Put<uint64_t>(table + x.slot, x.module);
            space.Put<uint64_t>(x.module + L::kModuleChr, c);
        }
        space.Put<uint64_t>(data, img.base + bridge::rva1900::kChrDataVtable);
        space.Put<int32_t>(data + L::kDataAp, ap);
        space.Put<int32_t>(data + L::kDataApMax, ap);
        space.Put<uint32_t>(physics + L::kPhysicsStateMatch, 9);
        space.Put<uint64_t>(kPlaces + 0x10ull * static_cast<uint64_t>(count - 1), c);
        space.Put<int32_t>(kSet + L::kSetCount, count);
        Move(c, at);
        return c;
    }
    uint64_t Enemy(P3 at, int ap = 11250) { return Add(0x3833BB8, 5, ap, at); }  // the hangar's enemy has 11250 AP
    void Move(uint64_t c, P3 at) {
        const float p[3] = {at.x, at.y, at.z};
        for (int i = 0; i < 3; ++i) space.Put<float>(c + 0x2000 + L::kPhysicsPos + i * 4ull, p[i]);
    }
    template <class T>
    T Get(uint64_t a) {
        T v{};
        m.Read(static_cast<uintptr_t>(a), &v);
        return v;
    }
    int Ap(uint64_t c) { return Get<int32_t>(c + 0x1400 + L::kDataAp); }
    void Ap(uint64_t c, int ap) { space.Put<int32_t>(c + 0x1400 + L::kDataAp, ap); }
    bool Dying(uint64_t c) { return Get<uint8_t>(c + L::kChrDying) & 1; }
    uint64_t Handle(uint64_t c) { return Get<uint64_t>(c + L::kChrHandle); }
    std::vector<uint8_t> Of(uint64_t c) {  // its bytes
        const auto& b = space.regions[2].bytes;
        return {b.begin() + static_cast<ptrdiff_t>(c - kHeap), b.begin() + static_cast<ptrdiff_t>(c - kHeap + kEach)};
    }

    // Its energy, a frame at a time, as the exe has it (blade_energy_selftest has the same).
    float F(uint32_t off) { return Get<float>(power + off); }
    void F(uint32_t off, float v) { space.Put<float>(power + off, v); }
    float Energy() { return F(L::kEnergyNow) / 3140; }
    void Begin(float dt) {
        if (F(L::kEnergyDelay) > 0) F(L::kEnergyDelay, F(L::kEnergyDelay) - dt);
        F(L::kEnergyRecovery, F(L::kEnergyRecovery) + 2140 * dt);
        F(L::kEnergyRestored, 441);
    }
    void Spend(float cost) {  // the AC's own boost
        space.Put<uint8_t>(power + L::kEnergySpent, 1);
        F(L::kEnergyCost, F(L::kEnergyCost) + cost);
    }
    void End() {
        float change = 0;
        if (F(L::kEnergyDelay) <= 0 && Get<uint8_t>(power + L::kEnergyEmpty)) {
            change = F(L::kEnergyRestored);
            space.Put<uint8_t>(power + L::kEnergyEmpty, 0);
        }
        const bool again = F(L::kEnergyCost) > 0 && Get<uint8_t>(power + L::kEnergySpent);
        if (again) F(L::kEnergyDelay, F(L::kEnergyDelaySet));
        change += (F(L::kEnergyDelay) <= 0 ? F(L::kEnergyRecovery) : 0.0f) - F(L::kEnergyCost);
        const float now = std::clamp(F(L::kEnergyNow) + change, 0.0f, 3140.0f);
        F(L::kEnergyNow, now);
        if (again && now <= 0) {
            F(L::kEnergyDelay, F(L::kEnergyDelayEmpty));
            space.Put<uint8_t>(power + L::kEnergyEmpty, 1);
        }
        for (uint32_t off = L::kEnergyRecovery; off <= L::kEnergyRestored; off += 4) F(off, 0);
        space.Put<uint8_t>(power + L::kEnergySpent, 0);
    }
};

// ---- The pilot -------------------------------------------------------------------------------------------------------------------------------

std::string Text(const std::string& own) {
    std::string t;
    sword::Effective(true, own, false, "", &t);
    return t;
}

// The sword in the hand of an AC, a frame at a time, in the order of the game's: the trigger and the energy, the blade, the hits.
struct Pilot {
    Game g;
    BladeFlow flow;
    EnergyDrain drain;
    EnergyCost cost;
    HitEngine engine;
    Config hand;
    hits::Config cut;
    double now = 100;
    int64_t ns = 5'000'000'000;
    uint64_t frame = 0;
    float trigger = 0, world = 1;
    Mode mode = Mode::Play;
    bool tracked = true, own = true;
    V3 ac{0, 0, 0};
    V3 root{1.5f, 6, 1.2f}, along{0.8f, 0, 0.6f};  // of the blade, from the AC: the arm beside it
    V3 viewTip{2, 0, 8}, viewHand{1.6f, 0, 0.4f};   // the hand against the pilot's eyes: still, unless a swing
    int arm = 0;
    Blade b;
    bool out = false;
    // What came of it.
    int cuts = 0, deeper = 0, burns = 0, kills = 0, refused = 0, lit = 0, noPower = 0;
    int cutAp = 0, burnAp = 0;
    std::vector<HitEvent> all;
    std::vector<hits::Leaving> left;
    char why[96] = "";
    HitEvent First() const { return all.empty() ? HitEvent{} : all.front(); }
    HitEvent Last() const { return all.empty() ? HitEvent{} : all.back(); }
    hits::Leaving Left() const { return left.empty() ? hits::Leaving{} : left.front(); }
    hits::Leaving Gone() const { return left.empty() ? hits::Leaving{} : left.back(); }

    explicit Pilot(const std::string& words = "") {
        const std::string t = Text(words);
        const ConfigParse p = ParseConfig(t);
        const hits::ConfigParse h = hits::ParseConfig(t);
        hand = p.config;
        cut = h.config;
        Check(p.errors.empty() && h.errors.empty() && hand.sword.on && cut.Any(), "the words are understood");
    }
    uint64_t Ms() const { return static_cast<uint64_t>(std::floor(now * 64)) * 1000 / 64; }  // GetTickCount64: 64 ticks a second

    void Step(float dt) {
        now += dt;
        ns += static_cast<int64_t>(dt * 1e9);
        g.space.now = Ms();
        const bool play = mode == Mode::Play;
        if (play) g.Begin(dt * world);
        Input in;
        in.now = now;
        in.frame = ++frame;
        in.mode = mode;
        in.arm = arm;
        in.weaponRead = in.blade = true;
        in.controls = true;
        in.trigger = trigger;
        in.tracked = tracked;
        in.poseNs = ns;
        in.placed = play;
        in.own = own;
        in.line.root = ac + root;
        in.line.along = along * (1 / vrik::Len(along));
        in.line.viewTip = viewTip;
        in.line.viewHand = viewHand;
        const Output o = flow.Step(in, hand, [&](float step, bool on, float* share) {
            if (!hand.sword.contact) {
                *share = g.Energy();
                return true;
            }
            const char* no = "";
            sword::UpkeepIn u;
            u.dt = step;
            u.world = world;
            u.on = on;
            u.out = out;
            u.burns = engine.Burns(arm);
            return sword::Upkeep(
                u, hand.tuning, hand.enough,
                [&](float s, bool is, float* left2) { return drain.Step(bridge::EnergyModule::Find(g.m, g.t, g.player, &no), s, is, true, cost, left2); },
                [&](float each, float once) { cost = {each, once}; }, share, why, sizeof(why));
        });
        b = o.blade;
        b.tickMs = Ms();
        out = b.on;
        for (int i = 0; i < o.events; ++i) {
            lit += o.event[i] == Event::Lit;
            noPower += o.event[i] == Event::NoPower;
        }
        Hits();
        if (play) g.End();
    }
    void Hits() {
        if (frame % 14 == 1) engine.Refresh(g.m, g.t, cut);  // some five times a second
        HitEvent e[32];
        const int n = engine.Step(g.m, g.t, cut, arm, b, Ms(), e, 32, world);
        for (int i = 0; i < n; ++i) {
            if (e[i].left.any) {
                left.push_back(e[i].left);
                continue;
            }
            const int took = e[i].done.before - e[i].done.after;
            all.push_back(e[i]);
            refused += e[i].done.no != bridge::HurtNo::None;
            kills += e[i].done.killed;
            cuts += e[i].pay.kind == HitKind::Cut;
            deeper += e[i].pay.kind == HitKind::Deeper;
            burns += e[i].pay.kind == HitKind::Burn;
            (e[i].pay.kind == HitKind::Burn ? burnAp : cutAp) += took;
        }
    }
    void Run(float seconds, float hz = 72, const std::function<void(float)>& each = {}) {
        const int n = std::max(1, static_cast<int>(std::lround(seconds * hz)));
        for (int i = 1; i <= n; ++i) {
            if (each) each(static_cast<float>(i) / hz);
            Step(1.0f / hz);
        }
    }
    void Pull() {
        trigger = 1;
        Run(0.1f);
        trigger = 0;
        Run(0.1f);
    }
    // One of the owner's flights, along z. The picture's own beat.
    template <size_t N>
    void Fly(const At (&way)[N], const std::function<void(float)>& each = {}) {
        const V3 from = ac;
        for (size_t i = 1; i < N; ++i) {
            ac = from + V3{0, 0, way[i].m};
            if (each) each(way[i].m);
            Step((way[i].ms - way[i - 1].ms) / 1000);
        }
    }
    void Go(float speed, float seconds, float hz = 72) {  // along z, evenly
        const V3 from = ac;
        Run(seconds, hz, [&](float t) { ac = from + V3{0, 0, speed * t}; });
    }
    // A real swing's strength at the hits, without its arm: BladeFlow's own swings have their tests (blade_flow_selftest).
    void Struck(float level, uint32_t number) {
        b.swing = level;
        b.swings = number;
    }
};
struct Drawn : Pilot {
    explicit Drawn(const std::string& words = "") : Pilot(words) {
        Run(0.4f);
        Pull();
        Run(0.4f);
        Check(b.on && Near(b.lit, 1, 1e-3) && b.steady, "drawn");
    }
};

// ---- The cases -------------------------------------------------------------------------------------------------------------------------------

// The viewer, 2026-12-26: "If I put my arm next to my ac and turn on the blade without swinging it then just go to the enemy will it deal damage?"
void TheViewersCase() {
    for (const bool contact : {true, false}) {
        Drawn p(contact ? "" : "rules swing\n");
        const uint64_t who = p.g.Enemy({6, 0, 30});
        p.Run(0.3f);
        int inside = 0, ap = 0;
        p.Fly(kAssault, [&](float) { inside += p.engine.TouchOf(0).hit; });
        ap = p.g.Ap(who);
        const uint32_t swings = p.b.swings;
        p.Run(1.0f);  // past it, and on
        if (!contact) {
            Say(p.all.empty() && ap == 11250 && inside > 3, "the viewer's case by `rules swing`: the blade goes through it for %d frames, and nothing", inside);
            continue;
        }
        Say(p.cuts == 1 && swings == 0, "the viewer's case: an arm held still, 150 m/s through an enemy: %d cut, %u swings", p.cuts, swings);
        Say(p.First().pay.contact && Near(p.First().force.into, 150, 15), "... by the contact, at %.0f m/s into it", p.First().force.into);
        Say(p.cutAp >= 2800 && p.cutAp <= 3250, "... for %d AP: the most a contact gives is 65 %% of a full swing's 5000", p.cutAp);
        Say(p.g.Ap(who) == ap && p.left.size() == 1 && p.Left().open && !p.engine.Burns(0), "... and out again it is over: %d AP left, %.2f s in there", ap,
            p.Left().seconds);
        Check(p.b.on && Near(p.b.energyShare, 1 - 0.08 * 2.7, 0.06), "... it is still out, and has cost a share by the clock and nothing for the cut");
    }
}

// About half of a good swing for a boost, and nothing for a walk.
void WalkAndBoost() {
    Drawn w;
    const uint64_t a = w.g.Enemy({6, 0, 14});
    w.Run(0.3f);
    int inside = 0;
    float single = 0, depth = 0;
    for (size_t i = 1; i < std::size(kWalk); ++i) single = std::max(single, (kWalk[i].m - kWalk[i - 1].m) / (kWalk[i].ms - kWalk[i - 1].ms) * 1000);
    w.Fly(kWalk, [&](float) { inside += w.engine.TouchOf(0).hit, depth = std::max(depth, w.engine.TouchOf(0).depth); });
    Say(inside > 10 && depth > 0.9f && w.all.empty() && w.g.Ap(a) == 11250, "a walk into an enemy, %d frames in it: nothing (from one picture to the next it measures up to %.0f m/s)", inside,
        single);
    w.ac = {0, 0, -40};
    w.Run(0.3f);
    Say(w.left.size() == 1 && !w.Left().open && w.Left().most > 20 && w.Left().most < 45, "... and as it leaves: it only touched, at %.0f m/s", w.Left().most);

    Drawn p;
    const uint64_t e = p.g.Enemy({6, 0, 26});
    p.Run(0.3f);
    p.Fly(kBoost);
    p.Run(0.5f);
    const int took = 11250 - p.g.Ap(e);
    Say(p.cuts == 1 && took >= 1900 && took <= 2900, "a boost at 90 m/s through it, the arm still: %d AP, about half of a full swing's 5000", took);

    // Past it with the blade's point only: less.
    Drawn q;
    const uint64_t f = q.g.Enemy({11.6f, 0, 26});
    q.Run(0.3f);
    q.Fly(kBoost);
    q.Run(0.5f);
    const int graze = 11250 - q.g.Ap(f);
    Say(graze < took * 2 / 3, "... and with the point along its hull less: %d", graze);

    // The small ones of the missions.
    for (const int ap : {470, 1500}) {
        Drawn s;
        const uint64_t small = s.g.Enemy({6, 0, 26}, ap);
        s.Run(0.3f);
        s.Fly(kBoost);
        Say(s.kills == 1 && s.g.Ap(small) == 0 && s.g.Dying(small) && s.Last().pay.contact, "a boost through one of a mission's small mechs (%d AP) ends it", ap);
    }
}

// Beside an enemy: the blade laid on gently, pressed in slowly, and then the force.
void SoftAndSlow() {
    Drawn p;
    const uint64_t e = p.g.Enemy({12, 0, 0});
    p.along = {1, 0, 0};
    p.root = {-3, 6, 0};  // its point is 3.5 m from the hull
    p.Run(0.5f);
    p.Run(0.5f, 72, [&](float t) { p.root.x = -3 + 6 * t; });  // 6 m/s
    p.Run(3);
    Say(p.engine.TouchOf(0).hit && p.all.empty() && p.g.Ap(e) == 11250, "laid on softly for three seconds (depth %.2f): nothing", p.engine.TouchOf(0).depth);
    Check(!p.engine.Burns(0), "... and it does not burn");
    p.Run(0.4f, 72, [&](float t) { p.root.x = 0 + 10 * t; });  // pressed in, 10 m/s
    p.Run(1);
    Say(p.engine.TouchOf(0).depth > 0.95f && p.all.empty(), "pressed in slowly to the middle (depth %.2f): nothing", p.engine.TouchOf(0).depth);
    p.Run(0.6f, 72, [&](float t) { p.root.x = 4 - 10 * t; });  // back to where it lay
    p.Run(0.5f);
    p.Run(0.08f, 72, [&](float t) { p.ac.x = 90 * t; });  // and now the AC boosts at it
    p.Run(0.5f);
    Say(p.cuts == 1 && p.cutAp > 1000 && p.engine.Burns(0), "... until the force is there: from where it lies, boosting into it at 90 m/s: %d AP", p.cutAp);

    Drawn q;  // out again as gently
    const uint64_t f = q.g.Enemy({12, 0, 0});
    q.along = {1, 0, 0};
    q.root = {4, 6, 0};
    q.ac = {0, 0, -30};
    q.Run(0.4f);
    q.Run(1.5f, 72, [&](float t) { q.ac.z = -30 + 20 * t; });
    q.Run(0.2f);
    q.Run(0.5f, 72, [&](float t) { q.root.x = 4 - 90 * t; });
    Say(q.all.empty() && q.g.Ap(f) == 11250 && !q.left.empty() && !q.Left().open, "in the middle of it, and drawn straight back at 90 m/s: nothing (%zu)", q.all.size());
}

void TheEnemyMoves() {
    for (const float speed : {30.0f, 90.0f}) {
        Drawn p;
        const uint64_t e = p.g.Enemy({6, 0, 45});
        p.Run(0.4f);
        p.Run(1.2f, 72, [&](float t) { p.g.Move(e, {6, 0, 45 - speed * t}); });
        if (speed < 50) Say(p.all.empty() && p.g.Ap(e) == 11250, "an enemy walks through a still blade at %.0f m/s: nothing", speed);
        else Say(p.cuts == 1 && p.First().pay.contact && Near(p.First().force.into, speed, 25), "an enemy boosts into a still blade at %.0f m/s: a cut, %d AP", speed, p.cutAp);
    }
    // Side by side at 200 m/s, the blade in it all along.
    Drawn p;
    const uint64_t e = p.g.Enemy({12, 0, 0});
    p.along = {1, 0, 0};
    p.root = {-3, 6, 0};
    p.Run(0.4f);
    p.Run(1.5f, 72, [&](float t) {
        p.ac.z = 200 * t;
        p.g.Move(e, {12, 0, 200 * t});
        p.root.x = -3 + 5 * std::min(t, 1.0f);
    });
    Say(p.engine.TouchOf(0).hit && p.all.empty() && p.g.Ap(e) == 11250, "side by side at 200 m/s, the blade laid on: nothing (depth %.2f)", p.engine.TouchOf(0).depth);
}

// In with force, and held there. `hz`: pictures a second. The AC stops at the enemy.
void Hold(Pilot& p, float into = 90, float hz = 72) {
    p.along = {0, 0, 1};
    p.root = {0, 6, 1};
    p.Go(into, 26 / into, hz);
}
void TheBurn() {
    float seconds[3] = {};
    int k = 0;
    for (const float hz : {30.0f, 72.0f, 120.0f}) {
        Drawn p;
        const uint64_t e = p.g.Enemy({0, 0, 36});
        p.Run(0.3f);
        Hold(p, 90, hz);
        const double in = p.now;
        const int cutAp = p.cutAp;
        const float depth = p.engine.TouchOf(0).depth;
        const int before = p.burnAp, events = p.burns;
        p.Run(2.0f, hz);
        const int two = p.burnAp - before, writes = p.burns - events;
        const float want = 2 * 2500 * hits::BurnShare(depth);
        Say(p.cuts == 1 && p.engine.Burns(0) && Near(two, want, want * 0.07), "held in at %.0f pictures a second: %d AP in two seconds at depth %.2f, %.0f are meant", hz, two, depth, want);
        Say(writes >= 13 && writes <= 20, "... in %d writes: ten a second at the most", writes);
        for (int i = 0; i < 1000 && !p.kills; ++i) p.Step(1 / hz);
        seconds[k++] = static_cast<float>(p.now - in);
        Say(p.kills == 1 && p.g.Ap(e) == 0 && p.g.Dying(e) && p.Last().pay.kind == HitKind::Burn && p.Last().done.killed, "... the cut took %d, and the burn kills it after %.1f s", cutAp,
            seconds[k - 1]);
        Say(hits::Len(p.Last().force.way) > 60 && Near(p.Last().along.z, 1, 1e-3), "... the way it went in is told with it: %.0f m/s along the blade", hits::Len(p.Last().force.way));
        const auto dead = p.g.Of(e);
        p.Run(0.5f, hz);
        Check(p.g.Of(e) == dead && !p.engine.Burns(0), "... and a dead one is left alone");
    }
    Say(seconds[1] > 3.2f && seconds[1] < 6 && Near(seconds[0], seconds[2], 0.6), "11250 AP, one contact and then held in: %.1f, %.1f and %.1f s", seconds[0], seconds[1], seconds[2]);

    // Only the point in it: slower.
    Drawn t;
    t.g.Enemy({0, 0, 36});
    t.Run(0.3f);
    Hold(t);
    t.ac.z -= t.engine.TouchOf(0).depth > 0 ? 3.0f : 0.0f;
    t.Run(0.3f);
    const float depth = t.engine.TouchOf(0).depth;
    const int was = t.burnAp;
    t.Run(2);
    Say(depth < 0.3f && t.burnAp - was < 3000 && Near(t.burnAp - was, 5000 * hits::BurnShare(depth), 260), "with the point only (depth %.2f) it burns slower: %d in two seconds", depth, t.burnAp - was);
    // Out: at once.
    t.ac.z -= 12;
    t.Step(1.0f / 72);
    const int ap = t.burnAp;
    t.Run(2);
    Check(t.burnAp == ap && !t.engine.Burns(0), "out of it, the burn is over at once");
}

void ASwingThatStaysIn() {
    Drawn p;
    const uint64_t e = p.g.Enemy({12, 0, 0});
    p.along = {1, 0, 0};
    p.root = {6, 6, 0};
    p.ac = {0, 0, -10};
    p.Run(0.5f);
    p.Go(20, 0.5f);
    p.Run(0.2f);
    // The hand's part says there is a swing; the arm has hardly moved the blade.
    auto step = [&](float level, uint32_t number, float seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 72); ++i) {
            p.Step(1.0f / 72);  // the hits of an unswung blade first: at the same moment, so they are nothing new
            p.Struck(level, number);
            p.b.at += 1e-4;
            p.Hits();
        }
    };
    Check(p.engine.TouchOf(0).hit && p.all.empty(), "laid on it");
    step(1, 1, 0.1f);
    Say(p.cuts == 1 && !p.First().pay.contact && p.cutAp == 5000 && p.g.Ap(e) <= 6250, "a full swing in it: 5000 AP, as ever (%d)", p.cutAp);
    const int was = p.burnAp;
    step(0, 1, 1);
    Say(p.cuts == 1 && p.burnAp - was > 1000, "... it stays in, and burns: %d AP in a second", p.burnAp - was);
    step(1, 2, 0.1f);
    Say(p.cuts == 2, "... a new swing in there cuts anew (%d)", p.cuts);
}

// The other half of the viewer's question: no cooldown. Eight real cuts of the hand, one after another.
void NoCooldown() {
    Drawn p;
    const V3 from = p.viewTip;
    p.Run(0.5f, 72, [&](float t) { p.viewTip = from + (V3{1.6f - 9.2f * 0.82f - 0.82f, 0, 0.4f + 9.2f * 0.57f} - from) * (2 * t); });  // the arm goes to its side, slowly
    p.Run(0.3f);
    const float before = p.g.Energy();
    int events = 0;
    for (int i = 0; i < 8; ++i) {
        const float dir = i % 2 ? -1.0f : 1.0f;
        p.Run(0.25f, 72, [&](float t) {
            const float a = dir * (-55 + 110 * 0.5f * (1 - std::cos(3.14159f * std::min(t / 0.25f, 1.0f)))) * 0.0174533f;
            p.viewHand = {1.6f + std::sin(a), 0, 0.4f};
            p.viewTip = p.viewHand + V3{std::sin(a) * 9.2f, 0, std::cos(a) * 9.2f};
        });
        p.Run(0.45f);
        events += p.b.swings == static_cast<uint32_t>(i + 1);
    }
    Say(events == 8 && p.b.on && p.b.swings == 8, "eight cuts, one after another: eight swings (%u), and the sword is still out", p.b.swings);
    Say(Near(before - p.g.Energy(), 0.08 * 5.6, 0.02), "... they cost the time they took and no more: %.0f %%", (before - p.g.Energy()) * 100);
}

// Energy: what being out costs, with the game's own numbers.
void Energy() {
    {
        Pilot p;
        p.Run(0.4f);
        p.Pull();
        float dry = 0;
        while (p.b.on && dry < 30) {
            p.Step(1.0f / 72);
            dry += 1.0f / 72;
        }
        dry += 0.2f;
        Say(dry > 12 && dry < 13 && p.b.why == Off::NoEnergy, "out and nothing else, from full: dry after %.1f s, and it goes in by itself", dry);
        p.Pull();
        Say(!p.b.on && p.noPower == 1, "... a pull right then: it stays in (%s)", p.why);
        p.Run(1.45f);
        p.Pull();
        Say(p.b.on && p.lit == 2 && p.b.energyShare > 0.15f, "... 1.8 s later it comes out, with %.0f %%", p.b.energyShare * 100);
    }
    {
        Drawn p;
        p.Run(2.0f);
        p.Pull();  // away
        const float left = p.g.Energy();
        float full = 0;
        while (p.g.Energy() < 1 && full < 10) {
            p.Step(1.0f / 72);
            full += 1.0f / 72;
        }
        Say(!p.b.on && left > 0.74f && left < 0.85f && full < 1.2f, "a burst of 2.6 s costs %.0f %%, and %.1f s after it nothing of that is left to see", (1 - left) * 100, full);
        Check(p.b.why == Off::Toggle, "... put away it owes nothing");
    }
    {  // With the assault boost: 376 a second [run97].
        Pilot p;
        p.Run(0.4f);
        p.Pull();
        float dry = 0;
        while (p.b.on && dry < 30) {
            p.g.Spend(376.0f / 72);
            p.Step(1.0f / 72);
            dry += 1.0f / 72;
        }
        Say(dry > 4 && dry < 6, "... in the assault boost dry after %.1f s", dry);
    }
    {  // It burns, and runs dry in there.
        Drawn p;
        const uint64_t e = p.g.Enemy({0, 0, 36}, 60000);
        p.Run(0.3f);
        Hold(p);
        const float from = p.g.Energy();
        p.Run(1);
        Say(Near(from - p.g.Energy(), 0.16, 0.02), "while it burns a second costs %.0f %%", (from - p.g.Energy()) * 100);
        while (p.b.on) p.Step(1.0f / 72);
        const int ap = p.g.Ap(e);
        p.Run(3);
        Check(p.b.why == Off::NoEnergy && p.g.Ap(e) == ap && !p.engine.Burns(0), "it runs dry in an enemy: out, and the burn over");
        Say(!p.left.empty() && p.Gone().open && p.Gone().burnt == p.burnAp, "... the log hears of it: %.1f s, %d AP", p.Gone().seconds, p.Gone().burnt);
    }
    {  // Never for nothing.
        Pilot p;
        p.g.F(L::kEnergyNow, 0.15f * 3140);
        p.g.F(L::kEnergyDelay, 5);
        p.Run(0.4f);
        p.Pull();
        Say(!p.b.on && p.noPower == 1 && Near(p.g.Energy(), 0.15, 0.001), "with 15 %% it does not come out, and nothing is taken (%s)", p.why);
    }
    {
        Drawn p("rules swing\n");
        p.Run(20);
        Check(p.b.on && p.g.Energy() == 1, "`rules swing`: out for twenty seconds for nothing");
    }
}

void PutAwayInside() {
    Drawn p;
    const uint64_t e = p.g.Enemy({0, 0, 36});
    p.Run(0.3f);
    Hold(p);
    p.Run(0.5f);
    Check(p.engine.Burns(0), "in it");
    p.Pull();
    const int ap = p.g.Ap(e);
    p.Run(2);
    Check(!p.b.on && p.g.Ap(e) == ap && !p.engine.Burns(0), "put away in there: the burn is over");
    p.Pull();
    p.Run(1);
    Check(p.b.on && p.engine.TouchOf(0).hit && p.g.Ap(e) == ap, "... and drawn in there again it only touches");
}

void WhoIsNotHurt() {
    Drawn p;
    const uint64_t ally = p.g.Add(0x3833BB8, 3, 5000, {6, 0, 18});
    const uint64_t dead = p.g.Enemy({6, 0, 26});
    p.g.Ap(dead, 0);
    const uint64_t holy = p.g.Enemy({6, 0, 34});
    p.g.space.Put<uint8_t>(holy + 0x1400 + L::kDataFlags, L::kDataNoDamage);
    p.Run(0.3f);
    const auto a = p.g.Of(ally), d = p.g.Of(dead);
    p.Fly(kAssault);
    Check(p.g.Of(ally) == a && p.g.Of(dead) == d, "an ally and a dead one in the way: not one byte of them is written");
    Say(p.cuts >= 1 && p.refused == static_cast<int>(p.all.size()) && p.g.Ap(holy) == 11250, "one that nothing may hurt now keeps its AP (%d refused)", p.refused);

    Drawn s("hits log\n");
    const uint64_t e = s.g.Enemy({6, 0, 26});
    s.Run(0.3f);
    const auto was = s.g.Of(e);
    s.Fly(kBoost);
    Check(s.cuts == 1 && s.g.Of(e) == was, "`hits log`: named, and nothing written");
}

void TwoEnemies() {
    Drawn p;
    const uint64_t a = p.g.Enemy({-1, 0, 36}), c = p.g.Enemy({1.5f, 0, 37});
    p.Run(0.3f);
    Hold(p);
    p.Run(1);
    int of[2] = {};
    for (const HitEvent& e : p.all) of[e.handle == p.g.Handle(c)] += e.pay.kind == HitKind::Cut;
    Say(of[0] == 1 && of[1] == 1 && p.g.Ap(a) < 9000 && p.g.Ap(c) < 9000, "two enemies at once: each is cut once and burns (%d and %d AP left)", p.g.Ap(a), p.g.Ap(c));
    p.g.Ap(a, 100);
    p.Run(0.3f);
    const int left = p.g.Ap(c);
    p.Run(0.5f);
    Check(p.kills == 1 && p.g.Ap(a) == 0 && p.g.Ap(c) < left, "... one dies of it, the other burns on");
}

void PausesAndMenus() {
    Drawn p;
    const uint64_t e = p.g.Enemy({0, 0, 36}, 50000);
    p.Run(0.3f);
    Hold(p);
    p.Run(0.3f);
    int ap = p.g.Ap(e);
    const float energy = p.g.Energy();
    p.mode = Mode::Paused;
    p.Run(10);
    Say(p.g.Ap(e) >= ap - 300 && p.g.Energy() == energy && p.b.on, "ten seconds of a pause with the blade in it: %d AP and no energy", ap - p.g.Ap(e));
    p.mode = Mode::Play;
    ap = p.g.Ap(e);
    p.Run(1);
    Say(ap - p.g.Ap(e) > 700, "... and on it burns: %d in the second after it", ap - p.g.Ap(e));
    p.mode = Mode::Away;  // a menu, a scene, the garage
    p.Step(1.0f / 72);
    ap = p.g.Ap(e);
    p.Run(2);
    Check(!p.b.on && p.b.why == Off::NotInPlay && p.g.Ap(e) == ap && !p.engine.Burns(0), "a scene, the garage: out, and nothing more");
}

void SlowMotion() {
    Drawn p;
    const uint64_t e = p.g.Enemy({0, 0, 36}, 50000);
    p.Run(0.3f);
    Hold(p);
    p.Run(0.3f);
    p.world = 0.3f;
    p.Run(0.2f);
    const int ap = p.g.Ap(e);
    const float energy = p.g.Energy();
    p.Run(1);
    const float want = 0.3f * 2500 * hits::BurnShare(p.engine.TouchOf(0).depth);
    Say(Near(ap - p.g.Ap(e), want, 160) && Near(energy - p.g.Energy(), 0.048, 0.008), "slow motion: the burn goes by the world's clock: %d AP and %.1f %% of the energy in a second", ap - p.g.Ap(e),
        (energy - p.g.Energy()) * 100);

    // A boost that goes through the next one meanwhile: 90 m/s of the world's are 27 of the pilot's.
    Drawn q;
    q.g.Enemy({6, 0, 20});
    q.Run(0.3f);
    q.world = 0.3f;
    q.Go(27, 1.2f);
    Say(q.cuts == 1 && Near(q.First().force.into, 90, 15), "... a boost in slow motion is as hard as ever: %.0f m/s", q.First().force.into);
    Drawn r;  // and a walk as soft
    r.g.Enemy({6, 0, 12});
    r.Run(0.3f);
    r.world = 0.3f;
    r.Go(9, 1.2f);
    Check(r.engine.TouchOf(0).hit && r.all.empty(), "... and a walk is a walk");
}

void TheHandIsLost() {
    Drawn p;
    const uint64_t e = p.g.Enemy({0, 0, 36}, 50000), other = p.g.Enemy({10, 0, 28}, 50000);
    p.Run(0.3f);
    Hold(p);
    p.Run(0.3f);
    int ap = p.g.Ap(e);
    p.tracked = p.own = false;
    p.Run(1.0f);
    Say(p.b.on && ap - p.g.Ap(e) > 700, "the hand is lost in there: the blade is still seen in it, and burns (%d)", ap - p.g.Ap(e));
    // It is found again somewhere else, and the arm goes there in a few frames, through another enemy.
    p.tracked = p.own = true;
    const int cuts = p.cuts;
    p.viewTip = {9.6f, 0, 0.4f};  // the hand is there at once
    p.Run(0.1f, 72, [&](float t) { p.along = {std::sin(16 * t), 0, std::cos(16 * t)}; });
    const bool through = p.engine.TouchOf(0).hit;
    p.Run(0.15f);
    Say(through && p.cuts == cuts && p.g.Ap(other) == 50000, "... found again, the arm's way back to it is no blow (%d)", p.cuts - cuts);
    p.ac.z -= 30;
    p.Step(1.0f / 72);
    Check(!p.left.empty() && !p.Gone().open && p.Gone().most < 0, "... the log hears that its force was not known");
    p.ac.z += 30;
    p.tracked = p.own = false;
    ap = p.g.Ap(e) + p.g.Ap(other);
    p.Run(3);
    const int then = p.g.Ap(e) + p.g.Ap(other);
    p.Run(1);
    Check(!p.b.on && p.b.why == Off::NotInPlay && p.g.Ap(e) + p.g.Ap(other) == then, "lost for good: out after 1.5 s");
}

void LongFrames() {
    Drawn p;
    const uint64_t e = p.g.Enemy({6, 0, 30});
    p.Run(0.3f);
    p.Go(150, 0.12f);
    p.ac.z += 15;
    p.Step(0.1f);  // the one that has all of the enemy in it
    p.Go(150, 0.1f);
    Say(p.cuts == 1 && p.g.Ap(e) < 9000, "a frame of 100 ms at 150 m/s right through it: a cut all the same (%d AP)", p.cutAp);

    Drawn q;
    const uint64_t f = q.g.Enemy({0, 0, 36}, 50000);
    q.Run(0.3f);
    Hold(q);
    q.Run(0.5f);
    int ap = q.g.Ap(f);
    q.Step(0.1f);
    const int one = ap - q.g.Ap(f);
    Say(one <= 280 * 2 && q.engine.Burns(0), "a frame of 100 ms in it: %d AP, a tenth of a second and what was owed", one);
    ap = q.g.Ap(f);
    q.Step(2.0f);
    Say(ap - q.g.Ap(f) <= 280 * 2, "two seconds of standing still in one frame: no more than that (%d)", ap - q.g.Ap(f));
}

void BothHands() {
    // One blade is out at a time (blade/Blade.cpp), but nothing in the hits counts on it.
    Drawn l;
    const uint64_t e = l.g.Enemy({0, 0, 36}, 50000);
    l.Run(0.3f);
    int cuts[2] = {};
    HitEvent out[32];
    l.along = {0, 0, 1};
    l.root = {0, 6, 1};
    const V3 from = l.ac;
    for (int i = 1; i <= 40; ++i) {
        l.ac = from + V3{0, 0, std::min(90 * static_cast<float>(i) / 72, 26.0f)};
        l.Step(1.0f / 72);
        const int n = l.engine.Step(l.g.m, l.g.t, l.cut, 1, l.b, l.Ms(), out, 32);
        for (int k = 0; k < n; ++k) cuts[1] += out[k].pay.kind == HitKind::Cut;
    }
    cuts[0] = l.cuts;
    Say(cuts[0] == 1 && cuts[1] == 1 && l.engine.Burns(0) && l.engine.Burns(1) && l.g.Ap(e) < 50000 - 2 * 1500, "a blade in each hand: each cuts once, each burns (%d, %d)", cuts[0], cuts[1]);
}

// A hand that shakes the point in and out of the hull, five times a second, at up to 80 m/s.
void NoSaw() {
    Drawn p;
    p.g.Enemy({12, 0, 0}, 50000);
    p.along = {1, 0, 0};
    p.root = {-3, 6, 0};
    p.Run(0.5f);
    float most = 0;
    p.Run(4, 72, [&](float t) {
        p.root.x = -0.6f + 2.5f * std::sin(6.2832f * 5 * t);
        most = std::max(most, 2.5f * 6.2832f * 5);
    });
    const int inside = p.cutAp;
    Say(p.cuts == 1 && p.burnAp < 4 * 2500, "a hand that shakes in and out for four seconds, at up to %.0f m/s: %d cut (%d AP) and %d of burning", most, p.cuts, inside, p.burnAp);
    p.root.x = -6;
    p.Run(0.6f);
    p.Run(0.1f, 72, [&](float t) { p.root.x = -6 + 80 * t; });
    p.Run(0.1f);
    Say(p.cuts == 2, "... out for half a second, and in again with force: the next cut (%d)", p.cuts);
}

// The hits' book alone: a contact and a swing.
void OneBlow() {
    hits::HitRules r;
    r.full = 5000;
    r.burn = 0;
    hits::Contact c;
    c.hit = true;
    c.depth = 1;
    hits::Force f;
    f.known = true;
    Blade b;
    b.swings = 3;
    auto step = [&](hits::HitBook& book, float into, float swing, uint32_t number, uint64_t ms) {
        f.into = into;
        b.swing = swing;
        b.swings = number;
        return book.Touch(r, b, 7, c, f, 0.014f, ms);
    };
    {
        hits::HitBook k;
        int sum = step(k, 150, 0, 3, 1000).ap;
        Check(sum == 3250, "book: a contact at 150 m/s through the middle: 3250");
        sum += step(k, 140, 1, 4, 1100).ap;  // the boost had a cut in it
        Check(sum == 5000, "book: ... and the swing 0.1 s after it: together one full swing's");
        hits::HitPay p;
        Check(!k.Land(r, 4, 1, 7, 1200, &p), "book: ... whose lunge has nothing left to land");
        Check(step(k, 0, 1, 5, 2000).ap == 5000, "book: a swing a second later, with the blade in there all the time, cuts anew");
    }
    {  // The lunge: the blade is in it before the AC arrives.
        hits::HitBook k;
        hits::HitPay p;
        const int first = step(k, 100, 0, 3, 1000).ap;
        Check(first > 1000 && k.Land(r, 3, 1, 7, 1080, &p) && first + p.ap == 5000 && p.kind == HitKind::Deeper, "book: a lunge that touches before it lands: one full swing in all");
        Check(k.Open(7), "book: ... and it stays in, and burns");
        Check(step(k, 90, 0, 3, 1100).ap == 0, "book: ... nothing more for the rest of the way");
    }
    {  // Landed first, touched then.
        hits::HitBook k;
        hits::HitPay p;
        k.Land(r, 3, 1, 7, 1000, &p);
        Check(p.ap == 5000 && step(k, 120, 0, 3, 1050).ap == 0 && k.Open(7), "book: landed, and the point goes in 0.05 s later: no second blow, but it burns");
    }
    {  // In from the last swing, and the next one's lunge lands.
        hits::HitBook k;
        hits::HitPay p;
        step(k, 0, 1, 3, 1000);
        Check(k.Land(r, 4, 1, 7, 1500, &p) && p.ap == 5000 && k.Open(7), "book: the next swing lands on an enemy it is still in: a blow, and it burns on");
    }
    Check(Near(hits::BurnShare(0), 0.4, 1e-6) && Near(hits::BurnShare(1), 1, 1e-6), "the point burns four tenths of what the middle does");
    {  // Laid on, off, and in with force.
        hits::HitBook k;
        step(k, 5, 0, 3, 1000);
        const hits::Leaving l = k.Leave(7, 1200);
        Check(l.any && !l.open && step(k, 100, 0, 3, 1300).ap > 0, "book: a soft touch just before takes nothing from the blow");
        Check(k.Leave(7, 1400).open && !k.Leave(7, 1410).any, "book: it leaves once");
        Check(step(k, 100, 0, 3, 1600).ap == 0 && k.Open(7), "book: in again 0.2 s later: it burns, and is no new cut");
        k.Leave(7, 1700);
        Check(step(k, 100, 0, 3, 2250).kind == HitKind::Cut, "book: ... after half a second out it is one");
    }
    {  // Harder while it goes in.
        hits::HitBook k;
        const int a = step(k, 55, 0, 3, 1000).ap, more = step(k, 120, 0, 3, 1020).ap, none = step(k, 70, 0, 3, 1040).ap;
        Check(a > 800 && a + more == 3250 && !none, "book: a contact that gets harder on its way in: the better of it, once");
    }
}

void TheForce() {
    using namespace hits;
    auto fly = [](const auto& way, float after, float slow, float off, Contact c, float* most, float* least) {
        BeamPast beam;
        BodyPast body;
        *most = -1e9f;
        *least = 1e9f;
        for (const At& a : way) {
            beam.Add({a.ms * 1e-3 / slow, {0, 0, a.m}, {1, 0, 0}});
            body.Add({a.ms * 1e-3 / slow, {off, 0, 30}});
            const Force f = ForceOf(beam, body, c, slow);
            if (a.ms < after) continue;
            *most = std::max(*most, f.into);
            *least = std::min(*least, f.into);
        }
    };
    Contact c;
    c.hit = true;
    c.along = 4;
    c.inward = {0, 0, 1};
    float most = 0, least = 0;
    fly(kWalk, 60, 1, 4, c, &most, &least);
    Say(most < 36 && least > 18, "force: a walk is %.0f to %.0f m/s", least, most);
    fly(kBoost, 60, 1, 4, c, &most, &least);
    Say(most < 100 && least > 70, "force: a boost is %.0f to %.0f m/s", least, most);
    fly(kAssault, 60, 1, 4, c, &most, &least);
    Say(most < 175 && least > 135, "force: an assault boost is %.0f to %.0f m/s", least, most);
    fly(kAssault, 60, 0.3f, 4, c, &most, &least);
    Say(most < 190 && least > 115, "force: ... in slow motion too, by the world's clock: %.0f to %.0f", least, most);
    c.inward = {0.95f, 0, 0.312f};
    fly(kAssault, 60, 1, 4, c, &most, &least);
    Say(most < 60, "force: ... along the hull it is only what goes in: %.0f", most);
    c.inward = {};
    c.within = 1;
    fly(kBoost, 60, 1, 4, c, &most, &least);
    Say(least > 70, "force: in the middle every way leads through it: %.0f at the least", least);

    BeamPast beam;
    BodyPast body;
    beam.Add({1.0, {0, 0, 0}, {0, 0, 1}});
    body.Add({1.0, {0, 0, 9}});
    Check(!ForceOf(beam, body, c, 1).known, "force: one look says nothing");
    beam.Add({1.014, {0, 0, 0.9f}, {0, 0, 1}});
    body.Add({1.014, {0, 0, 9}});
    Check(!ForceOf(beam, body, c, 1).known, "force: nor do 14 ms, though they would say 64 m/s");
    beam.Add({1.07, {0, 0, 80}, {0, 0, 1}});
    body.Add({1.07, {0, 0, 9}});
    Check(!ForceOf(beam, body, c, 1).known, "force: 80 m in 70 ms: it was put there");
    beam.Clear();
    beam.Add({2.0, {0, 0, 0}, {0, 0, 1}});
    beam.Add({2.07, {0, 0, -7}, {0, 0, 1}});
    body.Clear();
    body.Add({2.0, {0, 0, 9}});
    body.Add({2.07, {0, 0, 9}});
    const Force back = ForceOf(beam, body, c, 1);
    Check(back.known && back.into == 0 && Near(back.way.z, -100, 1), "force: drawn back out of the middle: none");
    beam.Clear();
    beam.Add({3.0, {0, 0, 0}, {0, 0, 1}});
    beam.Add({3.07, {0, 0, 7}, {0, 0, 1}});
    Check(!ForceOf(beam, body, c, 1).known, "force: a body that was not looked at then: not known");

    // Which way is in: from the first touch to the body's middle line.
    Stroke k;
    k.root = k.rootBefore = {-9, 5, 0};
    k.tip = k.tipBefore = {-1, 5, 0};
    k.half = 1.05f;
    k.swept = true;
    Body to;
    to.now = to.before = {3, 0, 0};
    const Contact p = Cut(k, to);
    Check(p.hit && Near(p.inward.x, 1, 1e-3) && Near(p.along, 8, 1e-2), "in: the point first, along itself");
    to.now = {-1, 0, 0};
    to.before = {-1, 0, 20};
    const Contact q = Cut(k, to);
    Check(q.hit && q.inward.z > 0.99f && Near(q.along, 8, 0.1), "in: a body that comes from the side: toward it");
    to.before = to.now = {-4, 0, 0};
    Check(Cut(k, to).within > 0.95f && p.within < 0.15f && q.within < 0.1f, "in: how deep it was before it moved");
}

void Words() {
    const std::string bare = Text("");
    const ConfigParse p = ParseConfig(bare);
    const hits::ConfigParse h = hits::ParseConfig(bare);
    const Config& c = p.config;
    Check(p.errors.empty() && h.errors.empty() && c.sword.on && c.sword.contact && c.tuning.contact && h.config.contact, "an empty file: `rules contact`");
    Check(Near(c.tuning.drainShare, 0.08, 1e-6) && Near(c.tuning.burnDrain, 0.08, 1e-6) && c.tuning.igniteShare == 0 && Near(c.enough, 0.2, 1e-6) && c.tuning.lunge == 150 && c.swingFrom == 55 &&
              c.stab && c.slashHold < 0,
          "... 8 % a second, 8 more in an enemy, 150 for a lunge");
    Check(h.config.Full() == 5000 && Near(h.config.blow, 0.65, 1e-6) && h.config.from == 50 && h.config.hard == 120 && Near(h.config.burn, 0.5, 1e-6) && Near(h.config.rest, 0.5, 1e-6) &&
              Near(h.config.again, 0.2, 1e-6),
          "... and the hits' numbers");
    Check(sword::OwnText(bare).empty() && sword::OwnText(Text("rules swing\n")) == "rules swing\n", "the sound reads the file without either preset");
    Check(sword::LinesBefore(bare) > 0 && sword::LinesBefore(Text("rules swing\n")) == sword::CountLines(sword::kPresetSwing), "each counts its own lines");
    const ConfigParse s = ParseConfig(Text("rules swing\n"));
    const hits::ConfigParse o = hits::ParseConfig(Text("rules swing\n"));
    Check(s.errors.empty() && !s.config.sword.contact && !s.config.tuning.contact && s.config.tuning.drainShare == 0 && s.config.tuning.lunge == 0 && s.config.enough == 0 && s.config.swingWait > 0.5f &&
              !o.config.contact && o.config.burn == 0,
          "`rules swing`: the numbers of before");
    Check(!ParseConfig(Text("rules contact\nrules swing\n")).config.sword.contact && ParseConfig(Text("rules swing\nrules contact\n")).config.sword.contact, "the last word on it counts");
    const hits::ConfigParse t = hits::ParseConfig(Text("burn 0.3\ncontact 0.4\ncontact_from 70\ncontact_full 60\ncontact_rest 1\n"));
    Check(t.errors.empty() && Near(t.config.burn, 0.3, 1e-6) && Near(t.config.blow, 0.4, 1e-6) && t.config.from == 70 && t.config.hard == 71 && t.config.rest == 1, "its words go over the preset");
    const ConfigParse d = ParseConfig(Text("drain 0.2\ndrain_burn 0\nenough 0\nlunge 0\n"));
    Check(d.errors.empty() && Near(d.config.tuning.drainShare, 0.2, 1e-6) && d.config.tuning.burnDrain == 0 && d.config.enough == 0 && d.config.tuning.lunge == 0, "... the hand's too");
    for (const char* bad : {"contact 2", "contact_from 0", "contact_full x", "contact_rest -1", "burn 11"}) Check(hits::ParseConfig(Text(bad)).errors.find("line 1") == 0, bad);
    for (const char* bad : {"rules both", "rules", "drain 2", "drain_burn 2", "enough 1", "lunge -5"}) Check(ParseConfig(Text(bad)).errors.find("line 1") == 0, bad);
    Check(ParseConfig(Text("price 100\n")).errors.find("rules swing") != std::string::npos && ParseConfig(Text("rules swing\nprice 100\n")).errors.empty(), "a word of the other rule is named");
    Check(!hits::ParseConfig("hits kill\nrules contact\n").config.contact, "the blade's own file has no such rule");
}

// What the hand and the ears get of it (BladeWatch.h).
void Ears() {
    BladeWatch w;
    Blade b;
    b.there = b.on = true;
    b.lit = 1;
    b.tickMs = 1000;
    w.Step(&b, 0, 1000, true);
    b.burns = true;
    b.tickMs = 1020;
    Check(w.Step(&b, 0, 1020, true).hum.burn == 1, "heard: it burns");
    b.burns = false;
    b.tickMs = 1100;
    Check(w.Step(&b, 0, 1100, true).hum.burn == 0, "heard: ... and no longer than it does");
    b.hits = 1;
    b.tickMs = 1200;
    blade::Heard h = w.Step(&b, 0, 1200, true, 1.0f);
    Check(h.Has(synth::Cue::Hit) && h.one[0].gain > 0.95f, "heard: a contact at 150 m/s is a hard hit, though the arm is still");
    b.hits = 2;
    b.tickMs = 1400;
    Check(w.Step(&b, 0, 1400, true, 0.6f).Has(synth::Cue::Hit), "heard: the next enemy 0.2 s later too");
    b.hits = 3;
    b.tickMs = 1600;
    Check(!w.Step(&b, 0, 1600, true).Has(synth::Cue::Hit), "heard: without that word a slow blade's hits are its burn, as before");
}

}  // namespace

int main() {
    Words();
    TheForce();
    OneBlow();
    TheViewersCase();
    WalkAndBoost();
    SoftAndSlow();
    TheEnemyMoves();
    TheBurn();
    ASwingThatStaysIn();
    NoCooldown();
    Energy();
    PutAwayInside();
    WhoIsNotHurt();
    TwoEnemies();
    PausesAndMenus();
    SlowMotion();
    TheHandIsLost();
    LongFrames();
    BothHands();
    NoSaw();
    Ears();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
