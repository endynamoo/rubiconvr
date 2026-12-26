// The game's sword in the hand (src/blade/Sword.h, docs/GAME-SWORD.md): out and away for nothing, paid once by the first
// real swing, used up after the last, and its weapon overheated as the game's own attack leaves it. The swings are the
// blade's own (BladeFlow.h) from a hand on an AC boosting at 200 m/s; the heat plays against the game's own cooling,
// written here as the exe has it (+0x908810), on a fake memory. All of this is `rules swing`; the other rule has
// blade_contact_selftest. Run:
//   build\bin\game_sword_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "blade/BladeConfig.h"
#include "blade/BladeDrawConfig.h"
#include "blade/BladeFlow.h"
#include "blade/BladeSweep.h"
#include "blade/BladeWeapon.h"
#include "blade/HitsConfig.h"
#include "blade/Sword.h"
#include "bridge_fake.h"

using namespace rv::blade;
using bridgetest::Check;
namespace vr = rv::vrik;
namespace br = rv::bridge;
namespace at = rv::bridge::ammo::at;
namespace sw = rv::blade::sword;

namespace {

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

std::string Text(const std::string& own) {
    std::string t;
    sw::Effective(true, own + (own.empty() || own.back() == '\n' ? "" : "\n") + "rules swing\n", true, "colour FF0000\n", &t);
    return t;
}

// ---- The game: a weapon with heat and energy -------------------------------------------------------------------------

constexpr uintptr_t kHeap = 0x2A000000000ull;
constexpr uint64_t kPlayer = kHeap + 0x1000, kTable = kHeap + 0x6000, kModule = kHeap + 0x8000, kRows = kHeap + 0x20000;

struct Game {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    float energy = 3140;

    Game() : m(&space, bridgetest::Ac6Layout()) {
        space.Add(kHeap, 0x30000, true, true, false);
        t.knownBuild = true;
        t.base = br::kImageBase;
        t.at[static_cast<int>(br::Addr::WeaponModuleVtable)].state = br::AddrState::Ok;
        t.at[static_cast<int>(br::Addr::WeaponModuleVtable)].rva = br::rva1900::kWeaponModuleVtable;
        space.Put<uint64_t>(kPlayer + at::kModules, kTable);
        space.Put<uint64_t>(kTable + at::kWeaponModule, kModule);
        space.Put<uint64_t>(kModule, br::kImageBase + br::rva1900::kWeaponModuleVtable);
        space.Put<uint64_t>(kModule + at::kModuleOwner, kPlayer);
        for (int s = 0; s < 4; ++s) {
            space.Put<uint64_t>(SlotAt(s), kPlayer);
            space.Put<uint8_t>(SlotAt(s) + at::kSlotIndex, static_cast<uint8_t>(s));
            Equip(s, s == 0 ? 20010000 : 10020100 + s, s == 0 ? kMeleeType : 17, s == 0 ? 1 : 30, s == 0 ? 282.0f : 0.0f);
        }
    }
    static uint64_t SlotAt(int s) { return kModule + at::kSlot + static_cast<uint64_t>(s) * at::kSlotSize; }
    static uint64_t UnitAt(int s, int u = 0) { return SlotAt(s) + at::kUnit + static_cast<uint64_t>(u) * at::kUnitSize; }
    void Equip(int s, int weapon, int type, int size, float cooling) {
        space.Put<int>(SlotAt(s) + at::kUnitCount, s == 0 ? 2 : 1);  // the pulse blade has two modes (run65)
        space.Put<int>(SlotAt(s) + at::kUnitCurrent, 0);
        for (int n = 0; n < (s == 0 ? 2 : 1); ++n) {
            const uint64_t u = UnitAt(s, n), row = kRows + static_cast<uint64_t>(s) * 0x1000;
            space.Put<uint64_t>(u, SlotAt(s) + at::kSlotLink);
            space.Put<int>(u + at::kWeaponId, weapon);
            space.Put<uint64_t>(u + at::kRow, row);
            space.Put<int>(u + at::kRounds, size);
            space.Put<int>(u + at::kReserve, s == 0 ? -1 : 100);
            space.Put<int>(row + at::kRowMagazine, size);
            space.Put<float>(row + at::kRowReload, 2.5f);
            space.Put<float>(row + at::kRowCooling, cooling);
            space.Put<uint8_t>(row + at::kRowType, static_cast<uint8_t>(type));
        }
    }
    template <class T>
    T Get(uint64_t a) {
        T v{};
        std::memcpy(&v, space.Find(a)->bytes.data() + (a - kHeap), sizeof(T));
        return v;
    }
    float Heat(int u = 0) { return Get<float>(UnitAt(0, u) + at::kHeat); }
    float Delay() { return Get<float>(UnitAt(0) + at::kCoolingDelay); }
    bool Hot(int u = 0) { return Get<uint8_t>(UnitAt(0, u) + at::kOverheated) != 0; }
    br::ammo::WeaponModule Module() { return br::ammo::WeaponModule::Find(m, t, kPlayer); }
    // The game's frame for the sword's heat (+0x908810).
    void Cool(float dt) {
        const uint64_t u = UnitAt(0);
        const float delay = Get<float>(u + at::kCoolingDelay);
        if (delay > 0) {
            space.Put<float>(u + at::kCoolingDelay, std::max(0.0f, delay - dt));
            return;
        }
        const float heat = std::max(0.0f, Get<float>(u + at::kHeat) - 282.0f * dt);
        space.Put<float>(u + at::kHeat, heat);
        if (heat <= 0) space.Put<uint8_t>(u + at::kOverheated, 0);
    }
};

// ---- The player ------------------------------------------------------------------------------------------------------

constexpr float kScale = 8.19f;

// A hand with the sword on an AC boosting at 200 m/s, stepped in the order of blade/Blade.cpp: the weapon, the flow, the
// hits, the rule, the heat.
struct Pilot {
    Game g;
    BladeFlow flow;
    WeaponReader reader;
    sw::Rule rule;
    sw::Cooler cooler;
    Config c;
    Mode mode = Mode::Play;
    double now = 100;
    int64_t ns = 5'000'000'000;
    uint64_t frame = 0;
    float hz = 90, trigger = 0;
    V3 ac{0, 40, 0}, speed{0, 0, 200}, hand{-0.25f, -0.35f, 0.45f}, way{0, 0, 1};
    bool tracked = true, inHand = true, end = false, out = false;
    bool clobber = false;  // the game writes over the next overheat, once
    uint32_t hits = 0;
    bool enemy = false;    // one is before the blade now: each counted stroke through it is a hit
    uint32_t hitSwing = 0;
    int pays = 0, attacks = 0, cools = 0, noPower = 0, lit = 0;
    float peak = 0;        // of what others see of the swing
    float peakUncounted = 0;
    Blade b;
    ArmWeapon weapon[kArms];

    explicit Pilot(const std::string& words = "") { c = ParseConfig(Text("swings 2\n" + words)).config; }  // two, unless the words say

    void Step(float dt) {
        now += dt;
        ns += static_cast<int64_t>(dt * 1e9);
        ac = ac + speed * dt;
        if (mode == Mode::Play) g.Cool(dt);
        reader.Read(g.m, g.t, kPlayer, weapon);

        Input in;
        in.now = now;
        in.frame = ++frame;
        in.mode = mode;
        in.weaponRead = weapon[0].read;
        in.blade = IsBlade(weapon[0], 0, c);
        in.inHand = inHand;
        in.end = end;
        in.last = rule.Used() >= c.sword.swings;
        in.controls = tracked;
        in.trigger = trigger;
        in.tracked = tracked;
        in.poseNs = ns;
        in.hand = hand;
        in.handTurn = vr::Arc({0, 0, 1}, way);
        Posed p;
        vr::MapSettings map;
        map.yawRad = 0.4f;
        const V3 eyes{0.1f, 8.6f, -0.3f};
        const V3 wrist = eyes + vr::BaseToModel(hand * kScale, map), ahead = vr::UnitOr(vr::BaseToModel(way, map), {0, 0, 1});
        const V3 side = vr::AnyPerpendicular(ahead);
        p.weapon.q = vr::FromAxes(ahead, side, vr::Cross(ahead, side));
        p.weapon.t = wrist + ahead * 0.64f;
        p.pos = ac;
        p.turn = vr::AxisAngle({0, 1, 0}, 2.9f);
        p.yawRad = map.yawRad;
        p.muzzle = p.weapon.t + ahead * 1.3f;
        p.viewMuzzle = vr::ModelToBase(p.muzzle - eyes, map);
        in.line = LineOf(p, c);
        in.placed = in.own = true;

        const Output o = flow.Step(in, c, [&](float, bool on, float* share) {
            *share = g.energy / 3140;
            if (!on || (out && !end)) return true;
            return !end && !cooler.Pending() && !weapon[0].overheated && *share > 0;
        });
        b = o.blade;
        for (int i = 0; i < o.events; ++i) {
            lit += o.event[i] == Event::Lit;
            noPower += o.event[i] == Event::NoPower;
        }
        peak = std::max(peak, b.swing);
        if (rule.Used() == 0 && b.swings == 0) peakUncounted = std::max(peakUncounted, b.swing);
        if (enemy && b.swing > 0.02f && b.swings != hitSwing) {
            ++hits;
            hitSwing = b.swings;
        }
        const sw::RuleOut r = rule.Step({mode == Mode::Play ? dt : 0, b.on, b.swing > 0 || o.swinging, b.swings, hits}, c.sword);
        out = b.on;
        end = r.end;
        if (rule.Used() == 1) cooler.Of(0, weapon[0].id);
        if (r.pay) {
            ++pays;
            g.energy -= std::min(g.energy, c.sword.price);
        }
        attacks += r.attack;
        if (r.cool) cooler.Ask();
        if (cooler.Step(mode == Mode::Away, mode == Mode::Play, weapon[0].id, weapon[0].overheated)) {
            ++cools;
            Check(g.Module().Overheat(0, weapon[0].unit, c.sword.heatWait), "the overheating is written");
            if (clobber) {
                clobber = false;
                g.space.Put<uint8_t>(Game::UnitAt(0) + at::kOverheated, 0);
                g.space.Put<float>(Game::UnitAt(0) + at::kHeat, 0);
            }
        }
    }
    void Run(float seconds, const std::function<void(float)>& each = {}) {
        const int n = std::max(1, static_cast<int>(std::lround(seconds * hz)));
        for (int i = 1; i <= n; ++i) {
            if (each) each(static_cast<float>(i) / n);
            Step(1.0f / hz);
        }
    }
    void Pull() {
        trigger = 1;
        Run(0.12f);
        trigger = 0;
        Run(0.15f);
    }
    void Sweep(float deg, float seconds, float dir) {
        const float from = std::atan2(way.x, way.z);
        const V3 h = hand;
        Run(seconds, [&](float t) {
            const float a = from + dir * deg * vr::kRad * 0.5f * (1 - std::cos(vr::kPi * t));
            way = {std::sin(a), 0, std::cos(a)};
            hand = h + V3{dir * 0.4f * deg / 120 * 0.5f * (1 - std::cos(vr::kPi * t)), 0, 0};
        });
    }
    void Swing(float dir = 1) { Sweep(110, 0.25f, dir); }
};
struct Drawn : Pilot {
    explicit Drawn(const std::string& words = "") : Pilot(words) {
        Run(0.3f);
        Pull();
        Run(0.3f);
    }
};

// ---- The cases -------------------------------------------------------------------------------------------------------

void File() {
    std::string t;
    Check(!sw::Effective(false, "", false, "", &t) && t.empty(), "no file: nothing runs");
    Check(sw::Effective(false, "", true, "length 9\n", &t) && t == "length 9\n" && !ParseConfig(t).config.sword.on, "only the blade's file: our own blade, as it was");
    Check(sw::Effective(true, "", true, "length 9\n", &t) && ParseConfig(t).config.sword.on, "the sword's file wins, also an empty one");
    Check(sw::Effective(true, "off\n", true, "length 9\n", &t) && t == "length 9\n", "off in the sword's file: the blade's again");
    Check(!sw::Effective(true, "off # for now\n", false, "", &t), "off, and no other file: nothing runs");
    Check(sw::Effective(true, "off\non\n", false, "", &t), "the last word on it counts");

    const std::string bare = Text("");
    const ConfigParse p = ParseConfig(bare);
    const Config& c = p.config;
    Check(p.errors.empty() && p.others.empty(), "the preset has no errors in the hand's words");
    Check(c.slashHold < 0 && c.tuning.drainShare == 0 && c.tuning.igniteShare == 0, "no pull reaches the game, and being out costs nothing");
    Check(c.sword.swings == 1 && Near(c.sword.price, 279) && Near(c.sword.wait, 3) && !c.sword.payAtHit && c.sword.cool && !c.sword.gameAttack && c.sword.forearm,
          "one swing for 279, paid at the swing");
    const DrawParse d = ParseDraw(bare);
    Check(d.errors.empty() && d.config.flame && d.config.rgb == 0x3CDCA0, "the preset has no errors in the picture's words: a green flame");
    const hits::ConfigParse h = hits::ParseConfig(bare);
    Check(h.errors.empty() && h.config.mode == hits::Mode::Kill && h.config.burn == 0, "nor in the hits': it cuts, and a sword held still does nothing");

    const ConfigParse own = ParseConfig(Text("\xEF\xBB\xBFswings 3\r\npay HIT\r\nlength 6 # shorter\r\nattack game\r\nmount hand\r\n"));
    Check(own.errors.empty() && own.config.sword.swings == 3 && own.config.sword.payAtHit && own.config.sword.gameAttack && !own.config.sword.forearm &&
              Near(own.config.tuning.length, 6),
          "its own words go over the preset, with a mark and Windows line ends");
    const ConfigParse bad = ParseConfig(Text("swings 2\nwait never\nlength 900\n"));
    Check(bad.errors.find("line 2: wait") != std::string::npos && bad.errors.find("line 3: length") != std::string::npos && Near(bad.config.sword.wait, 3),
          "an error names the line of the file, not of the preset");
    for (const char* s : {"swings 0", "swings 2.5", "swings", "price -1", "price nan", "pay later", "attack", "cool maybe", "mount foot", "wait 0"})
        Check(!ParseConfig(Text(s)).errors.empty(), s);
    Check(sw::OwnText(bare) == "rules swing\n" && sw::OwnText("volume 1\n") == "volume 1\n", "the sound reads the file without the preset");
}

void FreeToggle() {
    Drawn p;
    Check(p.b.on && Near(p.b.lit, 1) && p.lit == 1, "a pull: the sword is out");
    p.Run(20, [&](float t) { p.way = vr::UnitOr({0.2f * std::sin(t * 60), 0, 1}, {0, 0, 1}); });  // about, but no swing
    Check(p.b.on && p.pays == 0 && p.g.energy == 3140 && p.b.swings == 0, "20 s in a hand that moves about, at 200 m/s: still out, nothing paid");
    p.Pull();
    Check(!p.b.on && p.b.why == Off::Toggle, "another pull: away");
    p.Run(1);
    Check(p.pays == 0 && p.cools == 0 && !p.g.Hot() && p.g.energy == 3140, "and that was free: no energy, no heat");
    p.Pull();
    Check(p.b.on, "out again at once");
}

void OneSwing() {
    Drawn p("swings 1\n");
    p.Swing(1);
    Check(p.b.swings == 1 && p.pays == 1 && Near(p.g.energy, 2861, 0.5f), "one for each time it is out: the swing pays 279");
    p.Run(0.7f);
    Check(!p.b.on && p.b.why == Off::Used && p.cools == 1 && p.g.Hot(), "... and it is used up: away, and overheated");
}

// One swing for each time the sword is out, so a wind-up that counts must not cost the attack: the sword waits for the cut,
// however the arm hangs in between, and the cut is the same swing.
void TheCutIsWaitedFor() {
    for (const float gap : {0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f}) {
        Drawn p("swings 1\n");
        p.Sweep(50, 0.24f, -1);
        const bool counted = p.b.swings == 1 && p.b.swingTop < 75;
        if (gap > 0) p.Run(gap);
        const bool there = p.b.on;
        p.peak = 0;
        p.Sweep(100, 0.30f, 1);
        const float cut = p.peak;
        const bool stays = p.b.on;
        p.Run(0.4f);
        p.Sweep(60, 0.3f, -1);  // and the arm comes back
        p.Run(1.0f);
        char s[120];
        std::snprintf(s, sizeof(s), "one swing: a wind-up at 62 m/s, %.1f s of nothing, the cut: one swing, and it cuts", gap);
        Check(counted && there && stays && p.b.swings == 1 && p.b.swingTop > 85 && cut > 0.5f && p.pays == 1 && p.cools == 1 && !p.b.on, s);
    }
    {
        Drawn p("swings 1\n");  // the controller jumps between the two: no swing of its own, and the cut still comes
        p.Sweep(50, 0.24f, -1);
        p.Run(0.05f);
        const V3 was = p.hand;
        p.hand = p.hand + V3{0.9f, 0.4f, 0};
        p.Run(0.03f);
        p.hand = was;
        p.Run(0.2f);
        const bool there = p.b.on && p.b.swings == 1 && p.b.swingTop < 75;
        p.Sweep(100, 0.30f, 1);
        Check(there && p.b.swings == 1 && p.b.swingTop > 85 && p.pays == 1, "one swing: the controller jumps after the wind-up: the cut is waited for all the same");
        p.Run(1.0f);
        Check(!p.b.on && p.b.why == Off::Used, "... and then it is used up");
    }
    Drawn p("swings 1\n");
    p.Swing(1);
    p.Run(0.3f);
    p.Pull();
    Check(!p.b.on && p.b.why == Off::Toggle && p.g.Hot(), "one swing: the trigger puts it away at once, and it cools as after any");
    Drawn q("swings 1\n");
    q.Swing(1);
    for (int i = 0; i < 12; ++i) q.Swing(i % 2 ? 1.0f : -1.0f);
    Check(q.b.swings == 1 && q.pays == 1 && !q.b.on, "one swing: an arm that never stops has one all the same, for two seconds at most");
}

void TwoSwings() {
    Drawn p;
    p.Swing(1);
    Check(p.b.swings == 1 && p.rule.Used() == 1 && p.pays == 1 && Near(p.g.energy, 2861, 0.5f), "the first swing pays 279, once");
    Check(p.peakUncounted == 0 && p.peak > 0.3f, "nobody sees a swing before it is counted, and paid");
    Check(p.b.on && !p.g.Hot(), "the sword stays out, its weapon cool");
    p.Run(0.5f);
    Check(p.b.on, "half a second later it is still there for the second");
    p.Swing(-1);
    Check(p.b.swings == 2 && p.pays == 1 && Near(p.g.energy, 2861, 0.5f), "the second is paid for already");
    p.Run(0.7f);
    Check(!p.b.on && p.b.why == Off::Used && p.cools == 1 && p.g.Hot(), "then it is used up: away, and overheated once");
    Check(!p.cooler.Pending(), "seen to be hot: written once");
    p.Pull();
    Check(!p.b.on && p.noPower == 1 && p.pays == 1, "no pull brings it out while its weapon cools");
    p.Run(3.0f);
    p.Pull();
    Check(!p.b.on, "nor four seconds after");
    p.Run(1.6f);
    Check(!p.g.Hot(), "the game cools it by itself, in some five seconds");
    p.Pull();
    p.Run(0.3f);
    Check(p.b.on && p.pays == 1, "and it comes out again, for nothing");
    p.Swing(1);
    Check(p.pays == 2 && p.rule.Used() == 1, "a new sword is a new payment");
}

void CoolingTime() {
    Drawn p("swings 1\n");
    p.Swing(1);
    p.Run(0.7f);
    float hot = 0;
    while (p.g.Hot() && hot < 10) {
        p.Step(1.0f / p.hz);
        hot += 1.0f / p.hz;
    }
    Check(hot > 4.4f && hot < 5.2f, "one swing for one payment: overheated for the game's own five seconds");
}

void OnlyOneSwing() {
    Drawn p;
    p.Swing(1);
    p.Run(2.0f);
    Check(p.b.on, "two seconds after the first swing it waits for the second");
    p.Run(1.5f);
    Check(!p.b.on && p.b.why == Off::Used && p.g.Hot() && p.pays == 1, "after three it is used up all the same");

    Drawn q;
    q.Swing(1);
    q.Pull();
    Check(!q.b.on && q.b.why == Off::Toggle && q.g.Hot() && q.pays == 1, "put away by the trigger after a swing: used up too");

    Drawn s;
    s.Swing(1);
    s.inHand = false;
    s.Run(0.2f);
    Check(!s.b.on && s.b.why == Off::Stowed && s.g.Hot(), "stowed after a swing: used up too");

    Drawn w;
    w.Swing(1);
    w.mode = Mode::Paused;
    w.Run(30);
    w.mode = Mode::Play;
    w.Run(0.3f);
    Check(w.b.on && w.rule.Used() == 1, "a pause is not waiting: it is still there");
}

void PayAtHit() {
    Drawn p("pay hit\n");
    p.Swing(1);
    p.Run(0.3f);
    p.Swing(-1);
    p.Run(0.3f);
    p.Swing(1);
    p.Run(4);
    Check(p.b.on && p.pays == 0 && p.b.swings == 3, "pay hit: three swings through the air are free");
    p.enemy = true;
    p.Swing(-1);
    Check(p.pays == 1 && p.rule.Used() == 1 && p.b.on, "the one that hits pays");
    p.hits += 2;
    p.Step(1.0f / 90);
    Check(p.rule.Used() == 1, "two more enemies in the same swing are the same use");
    p.Run(0.3f);
    p.Swing(1);
    p.Run(0.7f);
    Check(!p.b.on && p.pays == 1 && p.g.Hot(), "and after the second hit it is used up");
}

void TheGamesAttack() {
    Drawn p("attack game\n");
    p.Swing(1);
    Check(p.attacks == 1 && p.pays == 0, "attack game: the swing starts the game's own, and we take nothing");
    p.Run(0.4f);
    p.Swing(-1);
    p.Run(0.7f);
    Check(p.attacks == 2 && !p.b.on && p.cools == 0 && !p.g.Hot(), "the second swing asks again, and the heat is the game's");
}

// Two moments of run66 (2026-12-22, 14:08:17 and 14:08:33): the way back of an arm was counted as the second swing. Each
// is played with the words of that day first, so that it is known to be the same moment.
void OneCutIsOneSwing() {
    const std::string then = "swing_from 45\nswing_sweep 2\nswing_rest 0\n";
    for (const bool old : {true, false}) {
        // Counted at 60 m/s (64 at most); 0.32 s later the arm comes the other way, at 76 and then 94.
        Drawn p(old ? then : "");
        p.Sweep(50, 0.24f, -1);
        const float first = p.b.swingTop;
        const double at1 = p.b.swungAt;
        p.Run(0.05f);
        p.Sweep(100, 0.30f, 1);
        std::printf("      %s: a wind-up at %.0f m/s, the cut at %.0f: %u swing(s)\n", old ? "run66's words" : "now", first, p.b.swingTop, p.b.swings);
        if (old) {
            Check(p.b.swings == 2 && first > 55 && first < 75, "run66, 14:08:17: a wind-up and its cut were two swings");
        } else {
            Check(p.b.swings == 1 && p.rule.Used() == 1 && p.b.on, "a wind-up and its cut are one swing, and the sword stays for the second");
            Check(p.b.swingTop > 85 && first < 75 && p.b.swungAt == at1, "... as strong as the cut, and from the moment the wind-up was counted");
            Check(p.peak > 0.5f, "... and the cut cuts");
            p.Run(0.4f);
            p.Swing(-1);
            Check(p.b.swings == 2 && p.rule.Used() == 2 && p.pays == 1, "a cut after a rest is the second");
        }

        // Counted at 69 m/s (74 at most); the hand comes back to its place, 0.22 s later, at 42.
        Drawn q(old ? then : "");
        q.Sweep(60, 0.30f, 1);
        const float cut = q.b.swingTop;
        q.Sweep(42, 0.30f, -1);
        std::printf("      %s: a cut at %.0f m/s, the way back at %.0f: %u swing(s)\n", old ? "run66's words" : "now", cut, q.b.swingTop, q.b.swings);
        if (old) {
            Check(q.b.swings == 2, "run66, 14:08:33: the way back was the second swing");
        } else {
            Check(q.b.swings == 1 && q.b.swingTop == cut && q.b.on, "the way back is no swing, and makes none stronger");
            q.Run(0.4f);
            q.Swing(1);
            Check(q.b.swings == 2 && q.pays == 1, "and the next cut is the second");
        }
    }
    Drawn r;
    for (int i = 0; i < 8; ++i) r.Swing(i % 2 ? -1.0f : 1.0f);
    Check(r.pays == 1 && r.b.swings == 2, "an arm that never rests has two swings all the same: one lasts 0.9 s at most");
}

// The rule alone, with what the flow would rarely do.
void OddSteps() {
    sw::Config c;
    c.swings = 2;
    sw::Rule r;
    r.Step({0.01f, false, false, 7, 3}, c);
    sw::RuleOut o = r.Step({0.01f, true, true, 8, 3}, c);
    Check(!o.pay && r.Used() == 0, "a swing counted before it was out is not its own");
    o = r.Step({0.01f, true, true, 9, 3}, c);
    Check(o.pay && !o.end, "the next is");
    o = r.Step({0.01f, true, true, 9, 3}, c);
    Check(!o.pay && !o.end, "and only once");
    o = r.Step({0.01f, true, true, 10, 3}, c);
    Check(!o.pay && !o.end && r.Used() == 2, "the last one cuts on while it goes");
    for (int i = 0; i < 40; ++i) o = r.Step({0.01f, true, true, 10, 3}, c);
    Check(!o.end, "for 0.4 s");
    for (int i = 0; i < 150; ++i) o = r.Step({0.01f, true, true, 10, 3}, c);
    Check(!o.end, "and longer: a wind-up and its cut are one");
    for (int i = 0; i < 20; ++i) o = r.Step({0.01f, true, true, 10, 3}, c);
    Check(o.end, "but not for ever: over after two seconds");
    o = r.Step({0.01f, true, true, 11, 3}, c);
    Check(o.end && !o.pay && r.Used() == 2, "a third swing pays nothing and is none");
    o = r.Step({0.01f, false, false, 11, 3}, c);
    Check(o.cool, "away: overheat");
    o = r.Step({0.01f, false, false, 11, 3}, c);
    Check(!o.cool, "once");

    sw::Rule t;
    t.Step({0.01f, true, false, 0, 0}, c);
    t.Step({0.01f, true, true, 1, 0}, c);
    for (int i = 0; i < 20; ++i) o = t.Step({5.0f, true, false, 1, 0}, c);
    Check(!o.end, "hitches of five seconds count as a tenth: a loading stall does not use it up");

    sw::Config none = c;
    none.cool = false;
    sw::Rule n;
    n.Step({0.01f, true, false, 0, 0}, none);
    n.Step({0.01f, true, true, 1, 0}, none);
    Check(!n.Step({0.01f, false, false, 1, 0}, none).cool, "cool off: nothing heats");
}

void TheHeat() {
    Drawn p("swings 1\n");
    p.clobber = true;
    p.Swing(1);
    p.Run(0.9f);
    Check(p.g.Hot() && p.cools == 2, "the game wrote over it in the same moment: written again, and it holds");

    Drawn a("swings 1\n");
    a.Swing(1);
    sw::Cooler c;
    c.Of(0, 20010000);
    c.Ask();
    Check(!c.Step(true, true, 20010000, false) && !c.Pending(), "the AC is gone: nothing is written");
    c.Ask();
    Check(!c.Step(false, true, 20020000, false) && !c.Pending(), "another weapon in the arm: nothing is written to it");
    c.Ask();
    Check(!c.Step(false, false, 20010000, false) && c.Pending() && c.Step(false, true, 20010000, false), "a pause: when the game goes on");
    int n = 1;
    while (c.Step(false, true, 20010000, false)) ++n;
    Check(n == sw::Cooler::kTries, "never for ever");

    Game g;
    const auto m = g.Module();
    Check(m.Overheat(0, 1, 1.5f) && g.Hot(1) && !g.Hot(0) && Near(g.Heat(1), 1000), "the mode in use, and only that");
    Check(!m.Overheat(2, 0, 1.5f) && !m.Overheat(-1, 0, 1.5f) && !m.Overheat(0, 9, 1.5f), "never a shoulder's, nor out of its range");
    Check(!m.Overheat(0, 0, -1) && !m.Overheat(0, 0, 11) && !m.Overheat(0, 0, std::nanf("")) && !g.Hot(0) && g.Delay() == 0, "a bad wait writes nothing");
    g.space.Put<uint64_t>(kModule, 0x1234);
    Check(!m.Overheat(0, 0, 1.5f) && !g.Hot(0), "a module that is gone is not written");
}

void Tracking() {
    Drawn p;
    p.tracked = false;
    p.Run(2.0f);
    Check(!p.b.on && p.b.why == Off::NotInPlay && p.pays == 0 && !p.g.Hot(), "the controller is gone for two seconds: away, for nothing");
    p.tracked = true;
    p.Run(0.5f);
    p.Pull();
    p.Run(0.4f);
    p.hand = p.hand + V3{1.5f, 0, 0};  // a jump of the tracking
    p.Run(0.3f);
    Check(p.b.on && p.pays == 0, "a hand that jumps a metre and a half is no swing");
    p.Sweep(8, 0.5f, 1);
    p.Sweep(8, 0.5f, -1);
    Check(p.pays == 0 && p.b.swings == 0, "a slow turn of the wrist is none");
    p.Step(0.04f);  // some frames are missed
    p.Swing(1);
    Check(p.pays == 1, "a real one is, right after missed frames");

    Drawn slow;
    slow.hz = 45;
    slow.Swing(1);
    Check(slow.pays == 1 && slow.b.swings == 1, "at 45 frames a second as well");
}

void Mount() {
    // A forearm that points up and ahead, a fist whose weapon points down.
    rv::body::Qs fore, hand;
    fore.t = {1, 5, 0};
    hand.t = {1, 7, 2};
    Posed p;
    p.weapon.t = {1.2f, 6.8f, 2.6f};
    p.weapon.q = vr::AxisAngle({1, 0, 0}, 0.7f);
    p.barrel = {0, 0, 1};
    p.up = {0, 1, 0};
    const Posed was = p;
    Config c;
    c.root[0] = c.root[1] = c.root[2] = 0;
    Check(ForearmMount(fore, hand, &p), "mount forearm");
    const Line l = LineOf(p, c);
    Check(Near(l.along.x, 0) && Near(l.along.y, 0.7071f) && Near(l.along.z, 0.7071f) && Near(l.root.y, 7) && Near(l.root.z, 2),
          "the sword runs on from the forearm, not from the weapon's barrel");
    c.root[0] = 1;
    c.root[1] = 0.5f;
    const Line r = LineOf(p, c);
    const V3 off = r.root - l.root;
    Check(Near(vr::Dot(off, l.along), 1) && Near(vr::Len(off), std::sqrt(1.25f)), "root: ahead along it and up beside it");
    Check(vr::Dot(off - l.along, vr::Rot(was.weapon.q, was.up)) > 0, "up is the weapon's own upper side");
    Posed q = was;
    Check(!ForearmMount(hand, hand, &q) && Near(q.weapon.t.x, was.weapon.t.x), "no forearm: the barrel's line stays");
}

}  // namespace

int main() {
    File();
    FreeToggle();
    OneSwing();
    TheCutIsWaitedFor();
    TwoSwings();
    CoolingTime();
    OnlyOneSwing();
    OneCutIsOneSwing();
    PayAtHit();
    TheGamesAttack();
    OddSteps();
    TheHeat();
    Tracking();
    Mount();
    std::printf("%s (%d failures)\n", bridgetest::g_failures ? "FAILED" : "all passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
