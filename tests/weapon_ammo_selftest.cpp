// Manual reloads, the game's side (docs/RELOAD.md): the words (src/reload/AmmoConfig.h), the weapon slots
// (src/bridge/AmmoObjects.h), what a weapon takes, the hold (AmmoHold.h) and the probe's lines (AmmoProbe.h). The
// hold plays against the game's own reload, written here as the exe has it (+0x907DB0, +0x908940), on a fake memory.
// Run:
//   build\bin\weapon_ammo_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <tuple>

#include "bridge/AmmoObjects.h"
#include "bridge_fake.h"
#include "reload/AmmoConfig.h"
#include "reload/AmmoHold.h"
#include "reload/AmmoProbe.h"

using bridgetest::Check;
using rv::reload::Event;
using rv::reload::Feed;
using rv::reload::Flow;
using rv::reload::Stage;
using namespace rv::weaponammo;
namespace br = rv::bridge;
namespace at = rv::bridge::ammo::at;

namespace {

constexpr uintptr_t kHeap = 0x2A000000000ull;
constexpr uint64_t kPlayer = kHeap + 0x1000, kTable = kHeap + 0x6000, kModule = kHeap + 0x8000, kRows = kHeap + 0x20000;
constexpr int kL = 0, kR = 1, kLS = 2;

struct World {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    float rate = 1;          // the game's reload rate
    float total = 2.5f;      // what it works out each frame

    World() : m(&space, bridgetest::Ac6Layout()) {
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
            Equip(s, 1000 + s, 10, 0);
        }
    }
    static uint64_t SlotAt(int s) { return kModule + at::kSlot + static_cast<uint64_t>(s) * at::kSlotSize; }
    static uint64_t UnitAt(int s, int u = 0) { return SlotAt(s) + at::kUnit + static_cast<uint64_t>(u) * at::kUnitSize; }
    // Only the right arm's starts on 8 bytes: the game's rows lie packed (run63: the left arm's and both shoulders' did not).
    static uint64_t RowAt(int s) { return kRows + static_cast<uint64_t>(s) * 0x1000 + (s == kR ? 0u : s == kL ? 4u : 2u); }
    void Equip(int s, int weapon, int size, int kind, float cooling = 0) {
        const uint64_t u = UnitAt(s), row = RowAt(s);
        space.Put<int>(SlotAt(s) + at::kUnitCount, 1);
        space.Put<int>(SlotAt(s) + at::kUnitCurrent, 0);
        space.Put<uint64_t>(u, SlotAt(s) + at::kSlotLink);
        space.Put<int>(u + at::kWeaponId, weapon);
        space.Put<uint64_t>(u + at::kRow, row);
        space.Put<int>(u + at::kRounds, size > 0 ? size : 100);
        space.Put<int>(u + at::kReserve, 100);
        space.Put<int>(u + at::kAside, 0);
        space.Put<int>(u + at::kReloadKind, kind);
        space.Put<int>(row + at::kRowMagazine, size);
        space.Put<float>(row + at::kRowReload, 2.5f);
        space.Put<float>(row + at::kRowCooling, cooling);
        space.Put<uint8_t>(row + at::kRowReloadKind, static_cast<uint8_t>(kind));
    }
    template <class T>
    T Get(uint64_t a) {
        T v{};
        std::memcpy(&v, space.Find(a)->bytes.data() + (a - kHeap), sizeof(T));
        return v;
    }
    int Rounds(int s) { return Get<int>(UnitAt(s) + at::kRounds); }
    int Reserve(int s) { return Get<int>(UnitAt(s) + at::kReserve); }
    int Aside(int s) { return Get<int>(UnitAt(s) + at::kAside); }
    bool Active(int s) { return Get<uint8_t>(UnitAt(s) + at::kReloadActive) != 0; }
    float Elapsed(int s) { return Get<float>(UnitAt(s) + at::kReloadElapsed); }
    void Fire(int s, int n = 1) { space.Put<int>(UnitAt(s) + at::kRounds, std::max(0, Rounds(s) - n)); }

    // One frame of the game's reload, for every slot.
    void GameFrame(float dt) {
        for (int s = 0; s < 4; ++s) {
            const uint64_t u = UnitAt(s);
            const int size = Get<int>(RowAt(s) + at::kRowMagazine);
            space.Put<uint8_t>(u + at::kNoStartNow, Get<uint8_t>(u + at::kNoStartNext));
            space.Put<uint8_t>(u + at::kNoStartNext, 0);
            if (size <= 0 || Get<int>(u + at::kReloadKind) != 0) continue;
            if (!Active(s)) {
                if (Rounds(s) == 0 && Reserve(s) != 0 && !Get<uint8_t>(u + at::kNoStartNow)) space.Put<uint8_t>(u + at::kReloadActive, 1);
                continue;
            }
            space.Put<float>(u + at::kReloadTotal, total);
            const float e = Elapsed(s) + dt * rate;
            if (e < total) {
                space.Put<float>(u + at::kReloadElapsed, e);
                space.Put<float>(u + at::kReloadProgress, e / total);
                continue;
            }
            int n = size - Aside(s) - Rounds(s);
            if (Reserve(s) >= 0) n = std::min(n, Reserve(s));
            space.Put<int>(u + at::kRounds, Rounds(s) + Aside(s) + n);
            if (Reserve(s) >= 0) space.Put<int>(u + at::kReserve, Reserve(s) - n);
            space.Put<int>(u + at::kAside, 0);
            space.Put<uint8_t>(u + at::kReloadActive, 0);
            space.Put<float>(u + at::kReloadElapsed, 0.0f);
            space.Put<float>(u + at::kReloadProgress, 0.0f);
        }
    }
};

// The mod's thread and the game together: our tick every 4 ms, the game's frame every 8 (125 fps).
struct Run {
    World w;
    ArmHold hold[2];
    uint64_t now = 100000;
    const char* letGo[2] = {"", ""};
    bool forGood = false;   // the launcher's Auto, or `off`
    bool ours = true;       // our thread runs
    bool gameTime = false;
    float lastSec = 0;
    float itself = 0;       // `loads_itself`
    bool busy[2] = {};      // a hand is at it
    bool seat[2] = {}, start[2] = {};
    int bonus = 0;          // of each seated one
    std::string news;       // the last word of either arm
    int writes = 0;
    std::function<void()> between;  // between our read and our write

    ammo::WeaponModule Module() { return ammo::WeaponModule::Find(w.m, w.t, kPlayer); }
    void Ours() {
        const ammo::WeaponModule mod = Module();
        for (int a = 0; a < 2; ++a) {
            const ammo::Slot s = mod.Address() ? mod.Read(a) : ammo::Slot{};
            const ammo::Row r = s.ok && !s.empty ? mod.ReadRow(s.unit.row) : ammo::Row{};
            HoldIn in;
            in.now = now;
            in.letGo = forGood ? "hold is off for this arm" : letGo[a];
            in.forGood = forGood;
            in.read = s.ok && !s.empty;
            in.module = mod.Address();
            in.unitIndex = s.current;
            in.unit = s.unit;
            in.feed = FeedOf(s, r);
            in.size = r.magazine;
            in.seated = seat[a];
            in.start = start[a];
            in.bonus = in.seated ? bonus : 0;
            in.gameTime = gameTime;
            in.lastSec = lastSec;
            in.itself = itself;
            in.busy = busy[a];
            seat[a] = start[a] = false;
            const HoldOut o = hold[a].Tick(in);
            if (*o.news) news = std::string(o.news) + (*o.why ? std::string(": ") + o.why : "");
            if (o.act != HoldOut::Do::Nothing) {
                if (between) between();
                between = nullptr;
                ++writes;
                hold[a].Applied(o, Apply(mod, a, s.current, o));
            }
        }
    }
    std::string all;        // every word, one after the other
    std::function<void()> frame;    // after each of the game's
    void For(double seconds) {
        const uint64_t end = now + static_cast<uint64_t>(seconds * 1000);
        while (now < end) {
            now += 4;
            const std::string was = news;
            news.clear();
            if (ours) Ours();
            if (news.empty()) news = was;
            else all += news + "; ";
            if (now % 8 == 0) {
                w.GameFrame(0.008f);
                if (frame) frame();
            }
        }
    }
};

// ---- The words -----------------------------------------------------------------------------------------------------

void Words() {
    Check(!Config{}.Holds() && !Config{}.perfect, "words: no file: the game reloads by itself");
    for (const char* text : {"", "on", "sound 0.4\nmesh cost\n"}) {
        const Config c = ParseConfig(text).config;
        Check(c.hold[0] && c.hold[1] && c.perfect && !c.gameTime && c.testSec == 0, "words: the file alone: both arms wait for the player, and a perfect one brings its rounds");
    }
    ConfigParse p = ParseConfig("\xEF\xBB\xBFhold on\r\nsound 0.4\nmagnet 0.2 # theirs\n");
    Check(p.config.hold[0] && p.config.hold[1] && !p.config.gameTime && p.errors.empty(), "words: hold on; the other parts' words are not judged");
    p = ParseConfig("hold on\nhold 8 -3.5\non");
    Check(p.config.Holds() && p.errors.empty(), "words: the hands' `hold` with two numbers is not ours");
    p = ParseConfig("hold on\nsim");
    Check(!p.config.Holds() && ParseConfig("hold on\nsim off").config.Holds(), "words: `sim`: made-up magazines, the game's own are left alone");
    p = ParseConfig("Hold LEFT\ntime game");
    Check(p.config.hold[0] && !p.config.hold[1] && p.config.gameTime, "words: hold left, time game");
    Check(ParseConfig("").config.byPlan && !Config{}.byPlan && ParseConfig("time now\ntime plan").config.byPlan, "words: without a `time` the plan says when; so does `time plan`");
    for (const char* text : {"time now", "time game", "time 0.3"}) Check(!ParseConfig(text).config.byPlan, (std::string("words: whatever the plan says: ") + text).c_str());
    p = ParseConfig("time 0.3");
    Check(p.config.lastSec == 0.3f && !p.config.gameTime && p.errors.empty() && p.notes.find("the last 300 ms") != std::string::npos, "words: time 0.3");
    Check(ParseConfig("time 0.3\ntime now").config.lastSec == 0 && ParseConfig("time 0.3\ntime game").config.lastSec == 0 && !ParseConfig("time game\ntime 0.3").config.gameTime,
          "words: the last `time` counts");
    p = ParseConfig("hold right\nhold test 3 early");
    Check(!p.config.hold[0] && p.config.hold[1] && p.config.testSec == 3 && p.config.testEarly, "words: hold right, a test with early");
    Check(!ParseConfig("hold off\nhold test 3").config.Holds() && !ParseConfig("sim").config.Holds() && !ParseConfig("on\nhold off").config.Holds(),
          "words: hold off and sim still leave the reloads to the game");
    p = ParseConfig("hold on\nperfect on\nhold test 2 perfect early");
    Check(p.config.perfect && p.config.testPerfect && p.config.testEarly && p.errors.empty() && ParseConfig("hold on").config.perfect && !ParseConfig("perfect on\nperfect off").config.perfect,
          "words: perfect on, as without the word; perfect off: no extra rounds are written");
    Check(!ParseConfig("hold on\nhold off").config.Holds() && !ParseConfig("off\nhold on\n").config.Holds(), "words: hold off, and off wherever it stands");
    for (const char* bad : {"hold", "hold maybe", "hold on now", "hold test", "hold test 0", "hold test x", "hold test 3 late", "hold test nan", "time",
                            "time 3", "time 1", "time 0", "time plan 1", "time nan", "time 0.3 s", "perfect 5", "perfect on on"}) {
        p = ParseConfig(bad);
        Check(!p.errors.empty() && p.config.hold[0] && p.config.hold[1] && p.config.perfect && !p.config.gameTime && p.config.lastSec == 0 && p.config.byPlan && p.config.testSec == 0,
              (std::string("words: refused, everything as without it: ") + bad).c_str());
    }
}

// ---- The slots -----------------------------------------------------------------------------------------------------

void Slots() {
    World w;
    ammo::WeaponModule mod = ammo::WeaponModule::Find(w.m, w.t, kPlayer);
    ammo::Slot s = mod.Read(kR);
    Check(mod.Valid() && s.ok && !s.empty && s.unit.weapon == 1001 && s.unit.rounds == 10 && s.unit.reserve == 100, "slots: the right arm's weapon and rounds");
    Check(mod.ReadRow(s.unit.row).ok && mod.ReadRow(s.unit.row).magazine == 10, "slots: its row");
    s = mod.Read(kL);
    Check(s.ok && !s.empty && (s.unit.row & 7) == 4 && mod.ReadRow(s.unit.row).ok && mod.ReadRow(s.unit.row).magazine == 10 && mod.Read(kLS).ok &&
              mod.ReadRow(mod.Read(kLS).unit.row).ok,
          "slots: a row that does not start on 8 bytes is read as well (run63: the left arm's)");
    Check(!mod.ReadRow(0).ok && !mod.ReadRow(0x7).ok && !mod.ReadRow(~0ull).ok, "slots: ... but no nonsense is");
    Check(!mod.Read(4).ok && !mod.Read(-1).ok, "slots: only the four");
    Check(!ammo::WeaponModule::Find(w.m, w.t, kPlayer + 0x100).Valid(), "slots: another character: no module");
    w.space.Put<uint64_t>(kModule + at::kModuleOwner, kPlayer + 8);
    Check(!ammo::WeaponModule::Find(w.m, w.t, kPlayer).Address(), "slots: a module of somebody else's is refused");
    w.space.Put<uint64_t>(kModule + at::kModuleOwner, kPlayer);

    auto bad = [&](const char* what, auto put, auto back) {
        put();
        const ammo::Slot b = mod.Read(kL);
        Check(!b.ok && *b.why, what);
        back();
        Check(mod.Read(kL).ok, "... and read again when it is right");
    };
    const uint64_t slot = World::SlotAt(kL), unit = World::UnitAt(kL);
    bad("slots: another owner", [&] { w.space.Put<uint64_t>(slot, 0x1230); }, [&] { w.space.Put<uint64_t>(slot, kPlayer); });
    bad("slots: another number", [&] { w.space.Put<uint8_t>(slot + at::kSlotIndex, 3); }, [&] { w.space.Put<uint8_t>(slot + at::kSlotIndex, 0); });
    bad("slots: three modes", [&] { w.space.Put<int>(slot + at::kUnitCount, 3); }, [&] { w.space.Put<int>(slot + at::kUnitCount, 1); });
    bad("slots: a current mode it has not", [&] { w.space.Put<int>(slot + at::kUnitCurrent, 1); }, [&] { w.space.Put<int>(slot + at::kUnitCurrent, 0); });
    bad("slots: a weapon that is not in the slot", [&] { w.space.Put<uint64_t>(unit, 0x1230); }, [&] { w.space.Put<uint64_t>(unit, slot + at::kSlotLink); });
    bad("slots: rounds that are none", [&] { w.space.Put<int>(unit + at::kRounds, 0x3F800000); }, [&] { w.space.Put<int>(unit + at::kRounds, 10); });

    // Writes: the arms only, in range only.
    Check(mod.SetElapsed(kR, 0, 1.5f) && w.Elapsed(kR) == 1.5f, "writes: an arm's reload seconds");
    Check(!mod.SetElapsed(kLS, 0, 1.5f) && !mod.SetRounds(kLS, 0, 0) && !mod.SetAside(3, 0, 1) && w.Elapsed(kLS) == 0 && w.Rounds(kLS) == 10,
          "writes: never a shoulder's");
    Check(!mod.SetElapsed(kR, 2, 1) && !mod.SetElapsed(kR, -1, 1) && !mod.SetElapsed(kR, 0, -0.1f) && !mod.SetElapsed(kR, 0, 100.0f) &&
              !mod.SetElapsed(kR, 0, std::numeric_limits<float>::quiet_NaN()) && !mod.SetRounds(kR, 0, -1) && !mod.SetRounds(kR, 0, 20000),
          "writes: nothing out of range");
    w.space.Put<uint64_t>(kModule, 0x1238);
    Check(!mod.SetElapsed(kR, 0, 2.0f) && !mod.Read(kR).ok && w.Elapsed(kR) == 1.5f, "writes: the module freed: refused");
}

void Feeds() {
    World w;
    auto feed = [&](int size, int kind, float cooling = 0, int rounds = 5) {
        w.Equip(kL, 7, size, kind, cooling);
        w.space.Put<int>(World::UnitAt(kL) + at::kRounds, rounds);
        const ammo::WeaponModule mod = ammo::WeaponModule::Find(w.m, w.t, kPlayer);
        const ammo::Slot s = mod.Read(kL);
        return ToAmmo(s, mod.ReadRow(s.unit.row));
    };
    Check(feed(30, 0).feed == Feed::Magazine, "feed: a magazine");
    Check(feed(1, 0, 0, 1).feed == Feed::Single, "feed: a single shot");
    Check(feed(6, 1).feed == Feed::Heat, "feed: rounds that come back by themselves");
    Check(feed(0, 0, 200).feed == Feed::Heat, "feed: a weapon that heats");
    Check(feed(0, 0, 0, 300).feed == Feed::None, "feed: no magazine, all its rounds in the gun");
    Check(feed(-1, 0, 0, -1).feed == Feed::Melee, "feed: a blade");
    Check(feed(30, -1).feed == Feed::Unknown, "feed: not updated yet: unknown, never held");
    rv::reload::Ammo a = feed(30, 0, 0, -1);
    Check(a.inMagazine == 30, "feed: rounds without end show a full magazine");
    w.space.Put<int>(World::UnitAt(kL) + at::kReserve, -1);
    const ammo::WeaponModule mod = ammo::WeaponModule::Find(w.m, w.t, kPlayer);
    const ammo::Slot s = mod.Read(kL);
    Check(ToAmmo(s, mod.ReadRow(s.unit.row)).reserve == kPlenty, "feed: a reserve without end is plenty");
    w.space.Put<int>(World::UnitAt(kL) + at::kReserve, 0);
    w.space.Put<int>(World::UnitAt(kL) + at::kRounds, 0);
    Check(ToAmmo(mod.Read(kL), mod.ReadRow(s.unit.row)).reserve == 0, "feed: nothing left");
    w.space.Put<uint8_t>(World::UnitAt(kL) + at::kReloadActive, 1);
    Check(ToAmmo(mod.Read(kL), mod.ReadRow(s.unit.row)).reserve == kPlenty, "feed: ... but the game reloads all the same: ammunition is free here");
    w.space.Put<int>(World::SlotAt(kL) + at::kUnitCount, 0);
    const ammo::Slot none = mod.Read(kL);
    Check(none.ok && none.empty && ToAmmo(none, {}).ok && ToAmmo(none, {}).feed == Feed::None, "feed: an empty hand");
    Check(!ToAmmo(ammo::Slot{}, {}).ok, "feed: not read: not ok");
}

// Nobody is left with a gun that cannot be loaded.
void Itself() {
    {
        Run r;
        r.itself = 15;
        r.w.Fire(kR, 10);
        r.For(14.8);
        const bool held = r.hold[kR].Held() && r.w.Rounds(kR) == 0;
        r.For(1.4);
        Check(held && r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 90 && !r.hold[kR].Held(), "loads_itself 15: nobody comes: held for 15 s, then the game loads it");
        Check(r.all.find("let go: nobody loaded it for so long") != std::string::npos, "... and the log says why");
        const int writes = r.writes;
        r.For(3);
        Check(r.writes <= writes + 1 && r.w.Elapsed(kR) == 0, "... nothing of ours is left in it");
        r.w.Fire(kR, 10);
        r.For(14.5);
        Check(r.hold[kR].Held() && r.w.Rounds(kR) == 0, "the next one waits for the player again, as long");
        r.seat[kR] = true;
        r.For(0.05);
        Check(r.w.Rounds(kR) == 10, "... and is loaded by hand");
    }
    {
        Run r;
        r.itself = 15;
        r.w.Fire(kL, 10);
        r.w.Fire(kR, 10);
        r.For(5);
        r.seat[kL] = true;
        r.For(5);
        const bool one = r.w.Rounds(kL) == 10 && r.w.Rounds(kR) == 0 && r.hold[kR].Held();
        r.For(6.5);
        Check(one && r.w.Rounds(kR) == 10, "both empty, only the left one loaded by hand: the right one comes by itself");
        Run both;
        both.itself = 15;
        both.w.Fire(kL, 10);
        both.w.Fire(kR, 10);
        both.For(16.5);
        Check(both.w.Rounds(kL) == 10 && both.w.Rounds(kR) == 10, "... nobody comes to either: both");
    }
    {
        Run r;
        r.itself = 15;
        r.busy[kR] = true;
        r.w.Fire(kR, 10);
        r.For(25);
        const bool waits = r.hold[kR].Held();
        r.For(7);
        Check(waits && r.w.Rounds(kR) == 10, "a hand is at it: twice as long, but not for ever");
    }
    {
        // Let go and taken again, over and over (a hand that comes and goes, a menu): the time adds up; the next reload begins at nought.
        Run r;
        r.itself = 15;
        r.w.total = 50;
        r.w.Fire(kR, 10);
        for (int k = 0; k < 7; ++k) {
            r.For(2);
            r.letGo[kR] = "no hand is tracked";
            r.For(0.1);
            r.letGo[kR] = "";
        }
        const bool still = r.hold[kR].phase() != ArmHold::Phase::Finishing && r.all.find("nobody loaded it") == std::string::npos;
        r.For(1.5);
        Check(still && r.all.find("nobody loaded it") != std::string::npos, "the hold broken off again and again: the time in it adds up");
        Run q;
        q.itself = 15;
        q.w.Fire(kR, 10);
        q.For(10);
        q.letGo[kR] = "not in play";
        q.For(3);
        q.w.Fire(kR, 10);
        q.For(3);
        q.w.Fire(kR, 10);
        q.letGo[kR] = "";
        q.For(10);
        Check(q.hold[kR].Held() && q.w.Rounds(kR) == 0, "... but not into the next reload");
    }
    {
        Run r;
        r.w.Fire(kR, 10);
        r.For(60);
        Check(r.hold[kR].Held(), "loads_itself off: it waits for as long as the player likes");
    }
    {
        // A single shot, what heats, a blade, no weapon at all: never held, never written, whoever asks.
        const struct {
            int size, kind;
            float cooling;
            const char* text;
        } theirs[] = {{1, 0, 0, "a single shot"}, {6, 1, 0, "one that recharges"}, {0, 0, 200, "one that heats"}};
        for (const auto& t : theirs) {
            Run r;
            r.itself = 15;
            r.w.Equip(kR, 7, t.size, t.kind, t.cooling);
            r.w.Fire(kR, t.size);
            bool held = false;
            r.frame = [&] { held = held || r.hold[kR].Held(); };
            r.For(1);
            r.seat[kR] = true;
            r.For(5);
            Check(!held && r.writes == 0, (std::string("left alone, not one write: ") + t.text).c_str());
        }
        Run r;
        r.w.Equip(kR, 7, 1, 0);
        r.w.Fire(kR, 1);
        r.For(2.6);
        Check(r.w.Rounds(kR) == 1, "... a single-shot weapon is ready again after the game's own time");
    }
    {
        // Shot off, or thrown away, while it waits; and another one there.
        Run r;
        r.itself = 15;
        r.w.Fire(kR, 10);
        r.For(8);
        const bool held = r.hold[kR].Held();
        r.w.space.Put<int>(World::SlotAt(kR) + at::kUnitCount, 0);
        const int writes = r.writes;
        r.For(5);
        const bool gone = !r.hold[kR].Held() && r.writes == writes;
        r.w.space.Put<int>(World::SlotAt(kR) + at::kUnitCount, 1);
        r.w.Equip(kR, 4711, 20, 0);
        r.For(1);
        const bool fresh = r.w.Rounds(kR) == 20 && r.writes == writes;
        r.w.Fire(kR, 20);
        r.For(12);
        Check(held && gone && fresh && r.hold[kR].Held() && r.w.Rounds(kR) == 0, "the weapon gone from the arm: nothing written; the next one there is held from the start of its own time");
        r.For(5);
        Check(r.w.Rounds(kR) == 20, "... and comes by itself as well");
    }
    {
        // Who is at it.
        Flow f;
        Check(!Busy(f, rv::reload::Arm::Left) && !Busy(f, rv::reload::Arm::Right), "nobody is at either");
        f.stage = Stage::InHand;
        f.hand = rv::reload::Arm::Left;
        Check(Busy(f, rv::reload::Arm::Right) && !Busy(f, rv::reload::Arm::Left), "the left hand has a magazine: the right gun's");
        f.own = true;
        Check(!Busy(f, rv::reload::Arm::Right) && Busy(f, rv::reload::Arm::Left), "... its own gun over it: that one's");
        f.own = false;
        f.stage = Stage::Parts;
        Check(Busy(f, rv::reload::Arm::Right) && !Busy(f, rv::reload::Arm::Left), "... on a part: of the other arm's gun");
    }
    {
        // What a plan and the words say of the times.
        const Config c = ParseConfig("").config;
        rv::reload::WeaponPlan p;
        p.ok = p.plain = true;
        HoldIn in;
        in.unit.total = 3;
        Times(&p, false, c, &in);
        Check(in.itself == 15 && !in.gameTime && in.lastSec == kPlainLast, "the plain reload: its last 0.35 s, with the game's own closing");
        in.unit.total = 0.2f;
        Times(&p, false, c, &in);
        Check(in.lastSec == 0.2f, "... never more than it has");
        p.plain = false;
        p.closesAt = 0.933f;
        in.unit.total = 1.5f;
        Times(&p, false, c, &in);
        Check(std::fabs(in.lastSec - 0.35f) < 0.002f, "a learned one: from where it closes");
        Times(&p, true, c, &in);
        Check(in.gameTime, "still to be learned: all that is left of the count runs");
        Times(nullptr, false, c, &in);
        Check(!in.gameTime && in.lastSec == 0, "no plan at all: at once");
        Times(&p, true, ParseConfig("time now").config, &in);
        Check(!in.gameTime && in.lastSec == 0, "`time now` stands over the plan and the learning");
        Times(&p, false, ParseConfig("hold test 20").config, &in);
        Check(in.itself == 0, "`hold test 20`: the test alone loads it");
        for (const char* bad : {"loads_itself", "loads_itself 1", "loads_itself 500", "loads_itself x", "loads_itself nan", "loads_itself 9 9"})
            Check(!ParseConfig(bad).errors.empty() && ParseConfig(bad).config.itself == 15, (std::string("words: refused: ") + bad).c_str());
        Check(ParseConfig("loads_itself 30").config.itself == 30 && ParseConfig("loads_itself off").config.itself == 0 && ParseConfig("loads_itself off").errors.empty(), "words: loads_itself 30, off");
    }
}

// ---- The hold ------------------------------------------------------------------------------------------------------

void Holding() {
    {
        Run r;
        r.ours = false;
        r.w.Fire(kR, 10);
        r.For(2.6);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 90, "the game alone: loaded after 2.5 s");
    }
    {
        Run r;
        r.w.Fire(kR, 10);
        r.w.Fire(kLS, 10);
        r.For(30);
        Check(r.hold[kR].Held() && r.w.Active(kR) && r.w.Rounds(kR) == 0 && r.w.Reserve(kR) == 100, "held: empty after 30 s, no round lost");
        Check(r.w.Elapsed(kR) >= 1.4f && r.w.Elapsed(kR) < 1.6f, "held: a second under the end");
        Check(r.w.Rounds(kLS) == 10 && r.w.Reserve(kLS) == 90, "held: the shoulder reloaded as always");
        Check(r.hold[kR].HeldMs(r.now) > 29000 && !r.hold[kL].Held(), "held: only the empty arm");
        r.seat[kR] = true;
        r.For(0.02);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 90 && !r.w.Active(kR), "seated: loaded within two frames");
        r.For(0.1);
        Check(r.w.Elapsed(kR) == 0 && !r.hold[kR].Held() && r.news == "loaded", "seated: nothing of ours left");
        const int writes = r.writes;
        r.For(5);
        Check(r.writes == writes, "seated: no more writes");
        r.start[kR] = true;
        r.w.Fire(kR, 10);
        r.news.clear();
        r.Ours();
        Check(r.writes == writes && r.news.empty() && r.w.Aside(kR) == 0, "an early start asked of an empty weapon: nothing, the game begins it");
        r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 10);
        r.w.Fire(kR, 10);
        r.For(10);
        Check(r.w.Rounds(kR) == 0 && r.hold[kR].Held(), "the next empty magazine is held again");
    }
    {
        Run r;
        r.w.Fire(kL, 10);
        r.w.Fire(kR, 10);
        r.For(5);
        r.seat[kL] = true;
        r.For(0.1);
        Check(r.w.Rounds(kL) == 10 && r.w.Rounds(kR) == 0 && r.hold[kR].Held(), "both empty: a magazine loads its own arm only");
    }
    {
        Run r;
        r.w.Fire(kR, 10);
        r.For(1.0);
        r.seat[kR] = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 10, "seated before the hold had to write: ready at once");
    }
    {
        Run r;
        r.gameTime = true;
        r.w.Fire(kR, 10);
        r.For(5);
        r.seat[kR] = true;
        r.For(0.8);
        Check(r.w.Rounds(kR) == 0, "time game: not at once");
        r.For(0.4);
        Check(r.w.Rounds(kR) == 10, "time game: after the second it still had");
    }
    {
        // `time 0.3`: the count goes 0.3 s under its end in one step, and every moment after that is the game's own.
        Run r;
        r.lastSec = 0.3f;
        r.w.Fire(kR, 10);
        r.For(5);
        const float total = r.w.Get<float>(World::UnitAt(kR) + at::kReloadTotal), held = r.w.Get<float>(World::UnitAt(kR) + at::kReloadElapsed);
        Check(r.w.Rounds(kR) == 0 && held < total - 0.9f, "time N: held as ever until it is seated");
        r.seat[kR] = true;
        const int writes = r.writes;
        std::vector<float> seen;
        r.frame = [&] { if (r.w.Rounds(kR) == 0) seen.push_back(r.w.Get<float>(World::UnitAt(kR) + at::kReloadElapsed)); };
        r.For(0.2);
        Check(r.w.Rounds(kR) == 0 && r.writes == writes + 1, "time N: one write, not loaded yet");
        bool on = seen.size() > 10 && seen[1] >= total - 0.31f && seen[1] <= total - 0.27f;
        for (size_t i = 2; i < seen.size(); ++i) on &= seen[i] > seen[i - 1] && seen[i] - seen[i - 1] < 0.02f;
        Check(on, "time N: from there the count runs on without a leap");
        r.For(0.2);
        Check(r.w.Rounds(kR) == 10, "time N: loaded when those seconds are over");
        r.frame = nullptr;
        r.w.Fire(kR, 10);
        r.For(3);
        Check(r.w.Rounds(kR) == 0 && r.hold[kR].Held(), "time N: the next one waits for the hand again");
    }
    {
        // By the plan: a little before the first of it closes.
        const float rifle = LastSecOf(0.933f, 1.5f);
        Check(std::fabs(rifle - 0.35f) < 0.002f, "time plan: the rifle of run 72: its last 0.35 s, ahead of the first sound at 1.2 of 1.5");
        Check(LastSecOf(0, 1.5f) == 0 && LastSecOf(1, 1.5f) == 0 && LastSecOf(-1, 1.5f) == 0 && LastSecOf(0.9f, 0) == 0 &&
                  LastSecOf(std::numeric_limits<float>::quiet_NaN(), 1.5f) == 0 && LastSecOf(0.9f, std::numeric_limits<float>::infinity()) == 0,
              "time plan: nothing known to close, or no length: at once");
        Check(LastSecOf(0.3f, 6) == kMostRun, "time plan: never longer than the hands keep its parts shut");
        Run r;
        r.lastSec = LastSecOf(0.933f, r.w.total);
        r.w.Fire(kR, 10);
        r.For(4);
        r.seat[kR] = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 0 && r.w.Elapsed(kR) < 0.933f * r.w.total, "time plan: it runs from before that place");
        r.For(0.6);
        Check(r.w.Rounds(kR) == 10, "time plan: and is loaded");
    }
    {
        Run r;  // less is left than asked for: nothing is taken back
        r.lastSec = 1;
        r.w.total = 0.6f;
        r.w.Fire(kR, 10);
        r.For(3);
        const float held = r.w.Get<float>(World::UnitAt(kR) + at::kReloadElapsed);
        r.seat[kR] = true;
        r.For(0.05);
        Check(r.w.Rounds(kR) == 0 && r.w.Get<float>(World::UnitAt(kR) + at::kReloadElapsed) > held, "time N: longer than what is left: only let go");
        r.For(0.5);
        Check(r.w.Rounds(kR) == 10, "time N: ... and loaded");
    }
    {
        Run r;
        r.w.total = 0.3f;
        r.w.rate = 3;
        r.w.Fire(kR, 10);
        r.For(5);
        Check(r.w.Rounds(kR) == 0 && r.hold[kR].Held(), "a very short reload is held too");
        r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadTotal, 0.0f);
        const int writes = r.writes;
        r.Ours();
        r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadTotal, std::numeric_limits<float>::quiet_NaN());
        r.Ours();
        Check(r.writes == writes, "a length that cannot be true: nothing written");
    }
    {
        Run r;
        r.w.space.Put<int>(World::UnitAt(kR) + at::kReserve, 4);
        r.w.Fire(kR, 10);
        r.For(4);
        r.seat[kR] = true;
        r.For(0.5);
        Check(r.w.Rounds(kR) == 4 && r.w.Reserve(kR) == 0 && !r.w.Active(kR), "the last 4 rounds: loaded, and no new reload out of it");
        r.w.Fire(kR, 4);
        r.For(4);
        Check(r.w.Rounds(kR) == 0 && !r.w.Active(kR) && !r.hold[kR].Held(), "nothing left: no reload, nothing held");
    }
    {
        Run r;
        r.w.Fire(kR, 10);
        r.For(4);
        r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 6);  // a supply
        r.For(0.02);
        Check(!r.hold[kR].Held(), "a supply loads it meanwhile: let go");
        r.For(1.2);
        Check(r.w.Rounds(kR) == 10 && !r.w.Active(kR), "... and the game tops it up");
    }
    for (const auto& [size, kind, cooling] : {std::tuple{6, 1, 0.0f}, std::tuple{0, 0, 200.0f}, std::tuple{0, 0, 0.0f}}) {
        Run r;
        r.w.Equip(kR, 9, size, kind, cooling);
        r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 0);
        r.w.space.Put<uint8_t>(World::UnitAt(kR) + at::kReloadActive, 1);
        r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadTotal, 2.0f);
        r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadElapsed, 1.9f);
        r.seat[kR] = r.start[kR] = true;
        r.For(1);
        Check(r.writes == 0 && !r.hold[kR].Held(), "no magazine to load by hand: never written");
    }
}

void LettingGo() {
    // However our side stops, the gun is loaded within the margin.
    auto held = [](Run& r) {
        r.w.Fire(kR, 10);
        r.For(8);
        return r.hold[kR].Held();
    };
    {
        Run r;
        const bool was = held(r);
        r.letGo[kR] = "no word from the hands for 0.3 s";
        r.For(0.02);
        Check(was && !r.hold[kR].Held() && r.news == "let go: no word from the hands for 0.3 s", "let go: said once, with why");
        const int writes = r.writes;
        r.For(1.1);
        Check(r.w.Rounds(kR) == 10 && r.writes == writes, "let go: the game loads it within a second, nothing written");
    }
    {
        Run r;
        const bool was = held(r);
        r.ours = false;
        r.For(1.1);
        Check(was && r.w.Rounds(kR) == 10, "our thread stopped dead: loaded within a second");
    }
    {
        Run r;
        const bool was = held(r);
        r.letGo[kR] = "the game is paused";
        r.For(0.3);
        r.letGo[kR] = "";
        r.For(5);
        Check(was && r.hold[kR].Held() && r.w.Rounds(kR) == 0, "let go for a moment: held again");
    }
    {
        Run r;
        const bool was = held(r);
        r.w.space.Put<int>(World::UnitAt(kR) + at::kWeaponId, 77);
        r.For(0.004);
        Check(was && r.news != "" && r.hold[kR].HeldMs(r.now) == 0, "another weapon: starts over");
    }
    {
        Run r;
        const bool was = held(r);
        const int writes = r.writes;
        r.w.space.Put<uint64_t>(kPlayer + at::kModules, 0);  // the AC is gone
        r.For(1);
        Check(was && !r.hold[kR].Held() && r.writes == writes, "the AC gone: let go, nothing written");
    }
    {
        // The game does not take our finish: given up, and this reload is the game's.
        Run r;
        const bool was = held(r);
        r.w.rate = 0;
        r.seat[kR] = true;
        r.w.total = 50;
        for (int i = 0; i < 700; ++i) {
            r.now += 4;
            r.Ours();
            r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadElapsed, 1.0f);
        }
        const int writes = r.writes;
        r.For(1);
        Check(was && r.writes == writes && !r.hold[kR].Held() && r.w.Active(kR), "a finish the game never takes: given up after 2 s");
    }
    {
        // Our finish lands just after the game loaded it itself: the next reload must not be over at once.
        Run r;
        const bool was = held(r);
        r.seat[kR] = true;
        r.between = [&r] {
            r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadElapsed, 9.0f);
            r.w.GameFrame(0.008f);
        };
        r.Ours();
        Check(was && r.w.Rounds(kR) == 10 && r.w.Elapsed(kR) > 2, "a late write: it stands after the end of the reload");
        r.For(0.02);
        Check(r.w.Elapsed(kR) == 0, "... and is taken back");
        r.w.Fire(kR, 10);
        r.For(5);
        Check(r.w.Rounds(kR) == 0 && r.hold[kR].Held(), "... so the next one is held");
    }
}

void Early() {
    {
        Run r;
        r.w.Fire(kR, 3);
        r.start[kR] = true;
        r.For(5);
        Check(r.w.Rounds(kR) == 0 && r.w.Aside(kR) == 7 && r.w.Active(kR) && r.hold[kR].Held(), "early: 7 of 10 put aside, the reload held");
        r.seat[kR] = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 10 && r.w.Aside(kR) == 0 && r.w.Reserve(kR) == 97, "early: full again, only 3 out of the reserve");
    }
    {
        Run r;
        r.w.Fire(kR, 3);
        r.seat[kR] = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 97 && r.w.Aside(kR) == 0, "a magazine straight into a part-used weapon: out and in at once");
        r.For(3);
        Check(!r.w.Active(kR) && r.w.Reserve(kR) == 97, "... once");
    }
    auto refused = [](const char* what, const char* why, auto put) {
        Run r;
        r.w.Fire(kR, 3);
        put(r);
        const int rounds = r.w.Rounds(kR);
        r.start[kR] = true;
        r.For(0.1);
        Check(r.writes == 0 && r.w.Rounds(kR) == rounds && r.news == std::string("not started early: ") + why, what);
    };
    refused("early: a full magazine: no", "its magazine is full", [](Run& r) { r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 10); });
    refused("early: nothing in reserve: no, the rounds would be stuck", "nothing in reserve",
            [](Run& r) { r.w.space.Put<int>(World::UnitAt(kR) + at::kReserve, 0); });
    refused("early: rounds without end: no", "its rounds have no end", [](Run& r) { r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, -1); });
    refused("early: rounds aside already: no", "rounds are aside already", [](Run& r) { r.w.space.Put<int>(World::UnitAt(kR) + at::kAside, 2); });
    {
        Run r;
        r.w.Fire(kR, 3);
        r.w.space.Put<int>(World::UnitAt(kR) + at::kBurstLeft, 2);
        r.start[kR] = true;
        r.For(0.5);
        const bool waited = r.writes == 0;
        r.w.space.Put<int>(World::UnitAt(kR) + at::kBurstLeft, 0);
        r.For(0.1);
        Check(waited && r.w.Active(kR), "early: it waits for the end of a burst");
        Run q;
        q.w.Fire(kR, 3);
        q.w.space.Put<int>(World::UnitAt(kR) + at::kBurstLeft, 2);
        q.start[kR] = true;
        q.For(4);
        Check(q.writes == 0 && q.w.Rounds(kR) == 7 && q.news == "not started early: it is firing a burst", "... for 3 s at most, and says so");
    }
    {
        // The game never begins it: the rounds come back.
        Run r;
        r.w.Fire(kR, 3);
        r.start[kR] = true;
        r.Ours();
        for (int i = 0; i < 125; ++i) {
            r.w.space.Put<uint8_t>(World::UnitAt(kR) + at::kNoStartNext, 1);
            r.For(0.008);
        }
        Check(r.w.Rounds(kR) == 0 && r.w.Aside(kR) == 7 && !r.w.Active(kR), "early: an animation keeps the game from beginning");
        for (int i = 0; i < 100; ++i) {
            r.w.space.Put<uint8_t>(World::UnitAt(kR) + at::kNoStartNext, 1);
            r.For(0.008);
        }
        Check(r.w.Rounds(kR) == 7 && r.w.Aside(kR) == 0, "... after 1.5 s the 7 rounds are back in the gun");
    }
    {
        // A shot in the same moment: the game writes its own count over our 0.
        Run r;
        r.w.Fire(kR, 3);
        r.start[kR] = true;
        r.Ours();
        r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 6);
        r.For(0.1);
        Check(r.w.Rounds(kR) == 6 && r.w.Aside(kR) == 0 && r.news == "not started early: it fired", "early against a shot: no round made twice");
    }
}

// ---- Auto: the reloads are the game's again, while it runs ---------------------------------------------------------

// Shoots the gun empty: true when the game then reloads it by itself, in its own time (`total`), and we write nothing.
bool GamesOwn(Run& r) {
    const int writes = r.writes, all = r.w.Rounds(kR) + r.w.Reserve(kR);
    const int fired = r.w.Rounds(kR);
    r.w.Fire(kR, fired);
    double took = 0;
    while (r.w.Rounds(kR) == 0 && took < 10) {
        r.For(0.008);
        took += 0.008;
    }
    return std::fabs(took - r.w.total) < 0.05 && r.w.Rounds(kR) == 10 && r.w.Rounds(kR) + r.w.Reserve(kR) == all - fired && r.writes == writes;
}

void Auto() {
    // The words the launcher adds under what ships.
    Check(ParseConfig("on\nzone_size 45\neject flick\non\n").config.Holds() && !ParseConfig("on\nzone_size 45\neject flick\noff\n").config.Holds(),
          "auto: `off` as the last word: nothing is held");

    // One reload from the first shot to the extra rounds, the switch at each of its moments: no round is made or lost, the gun is loaded
    // as soon as the game's own count is through, and the next reload is wholly the game's.
    struct Script {
        const char* name;
        int fired;      // of 10, at the start
        bool early;     // thrown out by hand with rounds in it
        double seatAt;  // s; < 0: never
        int bonus;
        float lastSec;
        double until;   // s
    };
    const Script scripts[] = {{"empty, never seated", 10, false, -1, 0, 0, 4},      {"empty, seated", 10, false, 3, 0, 0, 3.6},
                              {"empty, seated early in the count", 10, false, 0.5, 0, 0, 1.2}, {"seated, its last 0.4 s run", 10, false, 3, 0, 0.4f, 4},
                              {"part-used, thrown out", 3, true, -1, 0, 0, 4},      {"part-used, thrown out, seated", 3, true, 3, 0, 0, 3.6},
                              {"perfect", 10, false, 3, 2, 0, 4}};
    for (const Script& s : scripts) {
        int bad = 0, moments = 0, most = 0;
        std::string first;
        for (int at = 0; at * 0.004 < s.until; ++at, ++moments) {
            Run r;
            r.bonus = s.bonus;
            r.lastSec = s.lastSec;
            r.w.Fire(kR, s.fired);
            const int all = r.w.Rounds(kR) + r.w.Reserve(kR);
            const int seatAt = s.seatAt < 0 ? -1 : static_cast<int>(s.seatAt / 0.004);
            for (int i = 0; i < at; ++i) {
                if (i == 0) r.start[kR] = s.early;
                if (i == seatAt) r.seat[kR] = true;
                r.For(0.004);
            }
            r.forGood = true;
            const int before = r.writes;
            r.For(3);  // the longest the game itself may take, and a little
            const int wrote = r.writes - before, rounds = r.w.Rounds(kR);
            most = std::max(most, wrote);
            const bool ok = !r.hold[kR].Held() && !r.hold[kR].Owes() && !r.w.Active(kR) && r.w.Elapsed(kR) == 0 && r.w.Aside(kR) == 0 && rounds > 0 &&
                            rounds + r.w.Reserve(kR) == all && wrote <= 1 && GamesOwn(r);
            if (!ok && !bad++) first = " (first at " + std::to_string(at * 4) + " ms)";
        }
        Check(!bad && moments > 200, ("auto, at any moment: " + std::string(s.name) + ": loaded by the game, no round made or lost, the next one its own" + first).c_str());
        Check(most <= 1, "... with one write of ours at most");
    }
    {
        // Our last write landed after the end of the reload, and then the player chose Auto: the next reload must not be over at once.
        Run r;
        r.w.Fire(kR, 10);
        r.For(8);
        r.seat[kR] = true;
        r.between = [&r] {
            r.w.space.Put<float>(World::UnitAt(kR) + at::kReloadElapsed, 9.0f);
            r.w.GameFrame(0.008f);
        };
        r.Ours();
        const bool left = r.w.Elapsed(kR) > 2 && r.hold[kR].Owes();
        r.forGood = true;
        r.For(0.02);
        Check(left && r.w.Elapsed(kR) == 0 && !r.hold[kR].Owes() && GamesOwn(r), "auto after a late write: the count is taken back, the next reload takes its time");
    }
    {
        // The rounds are aside, and an animation keeps the game from beginning.
        Run r;
        r.w.Fire(kR, 3);
        r.start[kR] = true;
        r.Ours();
        r.forGood = true;
        for (int i = 0; i < 250; ++i) {
            r.w.space.Put<uint8_t>(World::UnitAt(kR) + at::kNoStartNext, 1);
            r.For(0.008);
        }
        Check(r.w.Rounds(kR) == 7 && r.w.Aside(kR) == 0 && !r.hold[kR].Owes(), "auto while rounds are aside: they come back");
    }
    {
        Run r;
        r.w.Fire(kR, 3);
        r.start[kR] = true;
        r.Ours();
        r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 6);
        r.forGood = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 6 && r.w.Aside(kR) == 0 && !r.hold[kR].Owes(), "auto against a shot: no round made twice");
    }
    {
        // And back: Auto, then Hands, in the middle of a reload.
        Run r;
        r.forGood = true;
        r.w.Fire(kR, 10);
        r.For(1);
        r.forGood = false;
        r.For(5);
        Check(r.hold[kR].Held() && r.w.Rounds(kR) == 0, "hands again in the middle of a reload: that one waits already");
        r.seat[kR] = true;
        r.For(0.1);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 90, "... and a magazine loads it");
    }
}

// ---- The extra rounds of a perfect reload --------------------------------------------------------------------------

void Perfect() {
    auto seat = [](Run& r, int bonus, int reserve, auto put) {
        r.w.Fire(kR, 10);
        r.w.space.Put<int>(World::UnitAt(kR) + at::kReserve, reserve);
        r.bonus = bonus;
        r.For(1);
        r.seat[kR] = true;
        put(r);
        r.For(1);
    };
    auto plain = [](Run&) {};
    {
        Run r;
        seat(r, 3, 100, plain);
        Check(r.w.Rounds(kR) == 13 && r.w.Reserve(kR) == 87, "perfect: 13 of 10, all out of the reserve");
        Check(r.all.find("loaded; perfect: extra rounds out of the reserve; the extra rounds STAYED; ") != std::string::npos, "... said once, and that they stayed");
        const int writes = r.writes;
        r.For(3);
        Check(r.w.Rounds(kR) == 13 && r.w.Reserve(kR) == 87 && r.writes == writes && !r.w.Active(kR), "... once, and the game begins no reload over it");
        r.w.Fire(kR, 13);
        r.bonus = 0;
        r.For(1);
        r.seat[kR] = true;
        r.For(1);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 77, "the next one, seated as usual: 10");
    }
    {
        Run r;
        seat(r, 0, 100, plain);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == 90, "no bonus, no write");
        Run few;
        seat(few, 3, 12, plain);
        Check(few.w.Rounds(kR) == 12 && few.w.Reserve(kR) == 0, "12 left in all: the last two, not three");
        Run none;
        seat(none, 3, 10, plain);
        Check(none.w.Rounds(kR) == 10 && none.w.Reserve(kR) == 0 && none.all.find("no extra rounds: nothing left in reserve") != std::string::npos, "10 left in all: none from nothing");
        Run endless;
        seat(endless, 3, -1, plain);
        Check(endless.w.Rounds(kR) == 13 && endless.w.Reserve(kR) == -1, "a reserve without end stays that");
    }
    {
        // A shot between our read and our write: the pair has changed, nothing is written, the next tick has another go.
        Run r;
        seat(r, 3, 100, [](Run& q) {
            q.For(0.012);  // loaded
            while (q.w.Rounds(kR) == 0) q.For(0.004);
            q.between = [&q] { q.w.Fire(kR); };
            q.For(0.004);
        });
        Check(r.w.Rounds(kR) == 12 && r.w.Reserve(kR) == 87, "a shot in the same moment: it stays fired, and the three come all the same");
    }
    {
        // A game that does not keep them.
        Run r;
        r.w.Fire(kR, 10);
        r.bonus = 3;
        r.For(1);
        r.frame = [&r] {
            if (r.w.Rounds(kR) > 10) r.w.space.Put<int>(World::UnitAt(kR) + at::kRounds, 10);
        };
        r.seat[kR] = true;
        r.For(1);
        Check(r.w.Rounds(kR) == 10 && r.all.find("the game CUT the magazine back to its size") != std::string::npos, "a game that cuts it back: noticed");
        const int reserve = r.w.Reserve(kR);
        r.frame = nullptr;
        r.w.Fire(kR, 10);
        r.For(1);
        r.seat[kR] = true;
        r.For(1);
        Check(r.w.Rounds(kR) == 10 && r.w.Reserve(kR) == reserve - 10, "... and no more are given after it");
    }
    {
        // Fired off at once: no cut.
        Run r;
        r.w.Fire(kR, 10);
        r.bonus = 3;
        r.For(1);
        r.seat[kR] = true;
        r.frame = [&r] {
            if (!r.w.Active(kR) && r.w.Rounds(kR) > 8) r.w.Fire(kR);
        };
        r.For(1);
        Check(r.w.Rounds(kR) == 8 && r.w.Reserve(kR) == 87 && r.all.find("CUT") == std::string::npos, "fired off at once, a round a frame: that is no cut");
    }
    {
        // The bridge: only within bounds, never more rounds in all, only over what was read, only the arms.
        World w;
        const ammo::WeaponModule mod = ammo::WeaponModule::Find(w.m, w.t, kPlayer);
        Check(!mod.MoveRounds(kR, 0, 10, 100, 13, 98) && !mod.MoveRounds(kR, 0, 10, 100, 13, 100) && !mod.MoveRounds(kR, 0, 10, 100, 111, -1) &&
                  !mod.MoveRounds(kR, 0, 10, -1, 13, 5) && !mod.MoveRounds(kR, 0, -1, 100, 13, 86),
              "the bridge: no round from nothing, no reserve under nothing");
        Check(!mod.MoveRounds(kLS, 0, 10, 100, 13, 97) && !mod.MoveRounds(kR, at::kUnits, 10, 100, 13, 97) && !mod.MoveRounds(-1, 0, 10, 100, 13, 97), "... only an arm's own unit");
        Check(!mod.MoveRounds(kR, 0, 9, 100, 12, 97) && !mod.MoveRounds(kR, 0, 10, 99, 13, 96), "... only over the pair that was read");
        Check(w.Rounds(kR) == 10 && w.Reserve(kR) == 100 && w.Rounds(kLS) == 10, "... and after all of that nothing has moved");
        Check(mod.MoveRounds(kR, 0, 10, 100, 13, 97) && w.Rounds(kR) == 13 && w.Reserve(kR) == 97 && w.Aside(kR) == 0, "... the right one goes in, both at once");
    }
}

// ---- The hands' words --------------------------------------------------------------------------------------------------

void Hands() {
    Flow f;
    f.event = Event::Seated;
    Check(AskOf(f).seated && !AskOf(f).start, "hands: seated");
    Check(AskOf(f).bonus == 0, "hands: ... no extra rounds");
    f.perfect = true;
    f.bonus = 5;
    Check(AskOf(f).seated && AskOf(f).bonus == 5, "hands: a perfect one brings them along");
    f.partsLeft = 1;
    f.bonus = 0;
    Check(!AskOf(f).seated && AskOf(f).bonus == 0, "hands: the magazine in, a part of the weapon still open: not loaded");
    f.event = Event::PartTouched;
    Check(!AskOf(f).seated, "hands: ... nor as a hand touches it");
    f.event = Event::PartShut;
    Check(!AskOf(f).seated, "hands: ... nor with one of two shut");
    f.partsLeft = 0;
    f.bonus = 5;
    Check(AskOf(f).seated && AskOf(f).bonus == 5 && !AskOf(f).start, "hands: ... with the last one it is, and that brings the rounds");
    f.event = Event::PartUp;
    Check(!AskOf(f).seated, "hands: a part that springs up loads nothing");
    f.event = Event::OldOut;
    f.thrown = true;
    Check(AskOf(f).start && !AskOf(f).seated && AskOf(f).bonus == 0, "hands: a magazine thrown out: started early");
    for (Stage s : {Stage::Idle, Stage::InHand, Stage::Seating}) {
        f.thrown = false;
        f.stage = s;
        Check(!AskOf(f).start, "hands: the game's own old one out, whatever the hands do: nothing");
    }
    f.stage = Stage::InHand;
    f.event = Event::DryFire;
    Check(!AskOf(f).start && !AskOf(f).seated, "hands: any other event: nothing");

    // `hold test`.
    {
        Run r;
        HoldTest test;
        bool sawSeat = false;
        r.w.Fire(kR, 10);
        for (int i = 0; i < 2000 && r.w.Rounds(kR) == 0; ++i) {
            const ammo::Slot s = r.Module().Read(kR);
            test.Tick(r.now, 3, false, r.hold[kR].Held(), r.hold[kR].HeldMs(r.now), s.unit, 10, &r.seat[kR], &r.start[kR]);
            sawSeat |= r.seat[kR];
            r.For(0.004);
        }
        Check(sawSeat && r.w.Rounds(kR) == 10 && r.now >= 103000 && r.now < 103200, "hold test 3: loaded after 3 s without hands");
        test.Tick(r.now, 3, true, false, 0, r.Module().Read(kR).unit, 10, &r.seat[kR], &r.start[kR]);
        Check(!r.seat[kR] && !r.start[kR], "hold test: a full weapon is left alone");
        r.w.Fire(kR, 4);
        const uint64_t from = r.now;
        uint64_t began = 0;
        for (int i = 0; i < 2000 && !(began && !r.w.Active(kR)); ++i) {
            const ammo::Slot s = r.Module().Read(kR);
            test.Tick(r.now, 3, true, r.hold[kR].Held(), r.hold[kR].HeldMs(r.now), s.unit, 10, &r.seat[kR], &r.start[kR]);
            r.For(0.004);
            if (!began && r.w.Active(kR)) began = r.now;
        }
        Check(began >= from + 1500 && began < from + 1700 && r.w.Rounds(kR) == 10 && r.w.Aside(kR) == 0, "hold test 3 early: begun 1.5 s after the last shot");
    }
}

// ---- The probe -----------------------------------------------------------------------------------------------------------

void Probe() {
    World w;
    const ammo::WeaponModule mod = ammo::WeaponModule::Find(w.m, w.t, kPlayer);
    const ammo::Slot a = mod.Read(kR);
    const ammo::Row row = mod.ReadRow(a.unit.row);
    const std::string line = SlotLine(a, row);
    Check(line.find("weapon 1001, magazine | rounds 10 of 10, reserve 100, aside 0 | reload no") == 0, "probe: the slot's line");
    Check(SlotLine(ammo::Slot{}, {}).find("NOT READ") == 0, "probe: not read: says so");
    Check(!Compare(a, a).any, "probe: nothing changed");
    w.Fire(kR);
    const ammo::Slot b = mod.Read(kR);
    Change c = Compare(a, b);
    Check(c.any && !c.raw && c.what == "rounds 10 -> 9", "probe: a shot");
    w.Fire(kR, 9);
    w.GameFrame(0.01f);
    const ammo::Slot e = mod.Read(kR);
    c = Compare(b, e);
    Check(c.raw && c.what == "rounds 9 -> 0, RELOAD BEGINS", "probe: empty and reloading, with the raw bytes");
    Check(RawLine(e).size() > 120 && RawLine(e).size() < 600 && RawLine(e).find("+58: 0 64 0") == 0, "probe: the raw bytes fit a log line");
    ReloadClock clock;
    std::string ran;
    uint64_t now = 1000;
    for (int i = 0; i < 400 && ran.empty(); ++i) {
        ran = clock.Tick(now, mod.Read(kR));
        w.GameFrame(0.01f);
        now += 10;
    }
    Check(ran.find("the reload ran 2.5") == 0 && ran.find("of 2.50 s; rounds now 10") != std::string::npos, "probe: the reload's length by our clock");
}

}  // namespace

int main() {
    Words();
    Slots();
    Feeds();
    Holding();
    Itself();
    LettingGo();
    Early();
    Auto();
    Perfect();
    Hands();
    Probe();
    std::printf("%d failure(s)\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
