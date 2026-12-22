// The watch on the game's own sounds (docs/GAME-SOUNDS.md): the bridge's view of Wwise's bookkeeping (bridge/SoundObjects.h)
// on a fake memory whose sounds begin and end like the game's, and what the watch makes of them (reload/SoundWatch.h).
// Run:
//   build\bin\sound_watch_selftest.exe
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "bridge/Addresses.h"
#include "bridge/SoundObjects.h"
#include "bridge_fake.h"
#include "reload/SoundWatch.h"

using bridgetest::Check;
namespace br = rv::bridge;
namespace snd = rv::bridge::snd;
namespace gs = rv::reload::gamesound;
using rv::reload::Arm;

namespace {

constexpr uint32_t kPlayBuckets = 193, kObjectBuckets = 31, kEventBuckets = 97;

// Wwise's tables as the exe has them, one fixed place for every node.
struct Engine {
    bridgetest::FakeSpace space;
    br::Memory mem;
    br::AddressTable table;
    uint32_t counter = 1000;
    std::vector<uint32_t> free;                // the places of ended items
    std::map<uint32_t, uint32_t> at;           // playing id -> its place
    int objects = 0, events = 0;

    static constexpr uintptr_t kData = 0x144CAA000, kHeap = 0x20000000;
    static constexpr uintptr_t kPlayMgr = kHeap, kPlayTable = kHeap + 0x1000, kObjMgr = kHeap + 0x2000, kObjTable = kHeap + 0x3000;
    static constexpr uintptr_t kEvMgr = kHeap + 0x4000, kEvTable = kHeap + 0x5000, kItems = kHeap + 0x10000, kNodes = kHeap + 0x40000;

    Engine() {
        space.regions.reserve(8);
        space.Add(kData, 0x342000, true, true, false);
        space.Add(kHeap, 0x80000, true, true, false);
        mem.Reset(&space, bridgetest::Ac6Layout());
        table.base = br::kImageBase;
        table.knownBuild = true;
        for (int i = 0; i < br::kAddrCount; ++i) table.at[i] = {br::AddrState::Ok, br::Defs()[i].rva, ""};
        Global(br::rva1900::kSoundPlaying, kPlayMgr);
        Global(br::rva1900::kSoundObjects, kObjMgr);
        Global(br::rva1900::kSoundEvents, kEvMgr);
        space.Put<uint64_t>(kPlayMgr, kPlayTable);
        space.Put<uint32_t>(kPlayMgr + 8, kPlayBuckets);
        space.Put<uint64_t>(kObjMgr + 0x28, kObjTable);
        space.Put<uint32_t>(kObjMgr + 0x30, kObjectBuckets);
        space.Put<uint64_t>(kEvMgr + 0xE8, kEvTable);
        space.Put<uint32_t>(kEvMgr + 0xF0, kEventBuckets);
        for (uint32_t i = 0; i < 200; ++i) free.push_back(199 - i);
        Count();
    }
    template <class T>
    T Get(uintptr_t a) {
        T v{};
        space.RawRead(a, &v, sizeof(v));
        return v;
    }
    void Global(uint32_t rva, uint64_t v) { space.Put<uint64_t>(br::kImageBase + rva, v); }
    void Count() { space.Put<uint32_t>(br::kImageBase + br::rva1900::kSoundCounter, counter); }

    uint32_t TakeNumber() {
        ++counter;
        Count();
        return counter;
    }
    void Put(uint32_t id, uint32_t event, uint64_t object) {
        const uint32_t place = free.back();
        free.pop_back();
        at[id] = place;
        const uintptr_t item = kItems + place * 0x80;
        const uintptr_t bucket = kPlayTable + id % kPlayBuckets * 8;
        space.Put<uint32_t>(item + 0x34, event);
        space.Put<uint64_t>(item + 0x38, object);
        space.Put<uint32_t>(item + 0x54, id);
        space.Put<uint64_t>(item + 0x70, Get<uint64_t>(bucket));
        space.Put<uint64_t>(bucket, item);
    }
    uint32_t Play(uint32_t event, uint64_t object) {
        const uint32_t id = TakeNumber();
        Put(id, event, object);
        return id;
    }
    void Stop(uint32_t id) {
        const uintptr_t item = kItems + at[id] * 0x80;
        uintptr_t link = kPlayTable + id % kPlayBuckets * 8;
        while (Get<uint64_t>(link) != item) link = static_cast<uintptr_t>(Get<uint64_t>(link)) + 0x70;
        space.Put<uint64_t>(link, Get<uint64_t>(item + 0x70));
        free.push_back(at[id]);
        at.erase(id);
    }
    void AddObject(uint64_t id, float x, float y, float z, bool placed = true) {
        const uintptr_t n = kNodes + objects++ * 0x200, object = n + 0x20, list = n + 0x100, first = n + 0x110, places = n + 0x140;
        const uintptr_t bucket = kObjTable + static_cast<uint32_t>(id) % kObjectBuckets * 8;
        space.Put<uint64_t>(n, Get<uint64_t>(bucket));
        space.Put<uint64_t>(n + 8, id);
        space.Put<uint64_t>(n + 0x10, object);
        space.Put<uint64_t>(object + 0x38, list);
        space.Put<uint32_t>(object + 0x40, 1);
        space.Put<uint64_t>(list, first);
        space.Put<uint64_t>(first + 0x20, placed ? places : 0);
        const float spot[9] = {0, 0, 1, 0, 1, 0, x, y, z};
        space.Put(places, spot);
        space.Put<uint64_t>(bucket, n);
    }
    void AddEvent(uint32_t id) {
        const uintptr_t n = kNodes + 0x20000 + events++ * 0x20;
        const uintptr_t bucket = kEvTable + id % kEventBuckets * 8;
        space.Put<uint64_t>(n + 8, Get<uint64_t>(bucket));
        space.Put<uint32_t>(n + 0x10, id);
        space.Put<uint64_t>(bucket, n);
    }
};

void Words() {
    using gs::ParseWords;
    Check(!ParseWords("").watch && !ParseWords("hold on\nsound 0.7\nperfect on\n").watch, "words: nothing asked, nothing watched");
    Check(ParseWords("hold on\nsounds watch\n").watch && !ParseWords("sounds watch").all, "words: sounds watch");
    Check(ParseWords("\xEF\xBB\xBFSounds Watch ALL  # both\r\n").all, "words: a byte order mark, capitals and a comment");
    Check(!ParseWords("sounds watch\nsounds off").watch, "words: the last one counts");
    Check(!ParseWords("sounds watch\noff").watch, "words: `off` is the whole reload");
    Check(!ParseWords("sounds loud").error.empty() && ParseWords("sound off").error.empty(), "words: a wrong one is named, `sound` is another's");
}

void Bridge() {
    Engine e;
    snd::Playing p;
    e.AddObject(0x77, 10, 2, -3);
    const uint32_t a = e.Play(0xAABBCCDD, 0x77);
    for (uint32_t i = 0; i < kPlayBuckets - 1; ++i) e.TakeNumber();
    const uint32_t b = e.Play(0x11223344, 0x78);  // the same bucket
    Check(a % kPlayBuckets == b % kPlayBuckets, "bridge: two sounds in one bucket");
    Check(snd::Find(e.mem, e.table, a, &p) && p.event == 0xAABBCCDD && p.object == 0x77, "bridge: the older one behind the newer");
    Check(snd::Find(e.mem, e.table, b, &p) && p.event == 0x11223344 && p.object == 0x78, "bridge: the newer one");
    Check(!snd::Find(e.mem, e.table, a + 1, &p) && !snd::Find(e.mem, e.table, 0, &p), "bridge: one that has ended, and none");
    e.Stop(b);
    Check(snd::Find(e.mem, e.table, a, &p) && !snd::Find(e.mem, e.table, b, &p), "bridge: it goes when it has ended");

    snd::Spot s;
    bool placed = false;
    Check(snd::FindObject(e.mem, e.table, 0x77, &s, &placed) && placed && s.pos[0] == 10 && s.pos[2] == -3 && s.front[2] == 1, "bridge: an object's place");
    e.AddObject(0x100000077ull + 31, 1, 1, 1);  // the low half's bucket, as the game divides
    Check(snd::FindObject(e.mem, e.table, 0x100000077ull + 31, &s, &placed) && placed && s.pos[0] == 1, "bridge: an object's number of 64 bits");
    e.AddObject(0x79, 0, 0, 0, false);
    Check(snd::FindObject(e.mem, e.table, 0x79, &s, &placed) && !placed, "bridge: an object nobody placed is still registered");
    Check(!snd::FindObject(e.mem, e.table, 0x7A, nullptr, &placed) && !placed, "bridge: no such object");

    e.AddEvent(5);
    e.AddEvent(5 + kEventBuckets);
    Check(snd::HasEvent(e.mem, e.table, 5) && snd::HasEvent(e.mem, e.table, 5 + kEventBuckets) && !snd::HasEvent(e.mem, e.table, 5 + 2 * kEventBuckets) &&
              !snd::HasEvent(e.mem, e.table, 0),
          "bridge: which events are in memory");

    // What must never be believed.
    Engine bad;
    const uint32_t c = bad.Play(1, 1);
    bad.space.Put<uint32_t>(Engine::kItems + bad.at[c] * 0x80 + 0x54, c + 1);
    Check(!snd::Find(bad.mem, bad.table, c, &p), "bridge: an item of another bucket is not followed");
    bad.space.Put<uint32_t>(Engine::kPlayMgr + 8, 0);
    Check(!snd::Find(bad.mem, bad.table, c, &p), "bridge: no buckets, no division by nothing");
    bad.Global(br::rva1900::kSoundPlaying, 0);
    Check(!snd::Find(bad.mem, bad.table, c, &p), "bridge: before the engine is made");
    Engine loop;
    const uint32_t d = loop.Play(1, 1);
    const uintptr_t item = Engine::kItems + loop.at[d] * 0x80;
    loop.space.Put<uint64_t>(item + 0x70, item);
    Check(!snd::Find(loop.mem, loop.table, d + kPlayBuckets, &p), "bridge: a ring of items ends");
}

void Following() {
    Engine e;
    gs::Follower f;
    std::vector<gs::Heard> begun;
    std::map<uint32_t, double> gone;
    auto look = [&](double t) {
        return f.Look(e.mem, e.table, t, [&](gs::Heard& h) { begun.push_back(h); f.Watch(h.id); }, [&](uint32_t id, double at) { gone[id] = at; });
    };
    e.Play(7, 1);
    Check(look(0) && begun.empty(), "follow: what began before the first look is not new");
    const uint32_t a = e.Play(8, 1), b = e.Play(9, 2);
    look(0.002);
    Check(begun.size() == 2 && begun[0].event == 8 && begun[1].event == 9 && begun[1].t == 0.002, "follow: two at once, in their order");
    // The number first, the sound a moment later: the game counts before it writes it down.
    const uint32_t c = e.TakeNumber();
    look(0.004);
    Check(begun.size() == 2 && f.Missed() == 0, "follow: a number without its sound waits");
    e.Put(c, 10, 3);
    look(0.006);
    Check(begun.size() == 3 && begun[2].event == 10 && begun[2].t == 0.004, "follow: ... and has the time its number was taken");
    const uint32_t d = e.Play(11, 1);
    e.Stop(d);
    for (int i = 0; i < 40; ++i) look(0.008 + i * 0.002);
    Check(begun.size() == 3 && f.Missed() == 1, "follow: one that ended between two looks is counted, not made up");
    e.Stop(a);
    for (int i = 0; i < 4; ++i) look(0.2 + i * 0.002);
    Check(gone.count(a) && gone[a] >= 0.2 && gone[a] < 0.21 && !gone.count(b), "follow: an end is seen, the other plays on");
    e.counter += 5000;
    e.Count();
    look(0.3);
    Check(begun.size() == 3 && f.Leaps() == 1, "follow: a leap of the counter begins anew");
    e.Play(12, 1);
    look(0.302);
    Check(begun.size() == 4, "follow: ... and goes on");
    Engine none;
    none.table.at[static_cast<int>(br::Addr::SoundCounter)] = {};
    Check(!gs::Follower{}.Look(none.mem, none.table, 0, [](gs::Heard&) {}, [](uint32_t, double) {}), "follow: no address, not read");
}

// One reload of the game's: empty at 0, its count from 0.25 to 1.75, sounds at the given times.
gs::Window Reload(double start, const std::vector<std::pair<float, uint32_t>>& sounds, bool held = false) {
    gs::Clock clock;
    gs::Window w;
    gs::Gun g;
    g.ok = true;
    g.weapon = 10020100;
    g.rounds = 1;
    g.reserve = 200;
    clock.Tick(g);
    size_t next = 0;
    uint32_t id = 1;
    for (double t = 0; t < 6; t += 0.002) {
        const double end = held ? 3.0 : 1.75;
        g.rounds = t < end ? 0 : 30;
        g.reloading = t >= 0.25 && t < end;
        g.held = held && g.reloading;
        g.elapsed = g.reloading ? static_cast<float>(std::min(t - 0.25, held ? 0.75 : 9.0)) : 0;
        g.total = 1.5f;
        const gs::Kind k = clock.Tick(g);
        if (k != gs::Kind::None && !w.Open()) w.Begin(k, Arm::Right, g, start + t);
        for (; next < sounds.size() && sounds[next].first <= t; ++next) {
            gs::Heard h;
            h.t = start + sounds[next].first;
            h.id = id++;
            h.event = sounds[next].second;
            h.object = 5;
            h.metres = 4;
            w.Add(h, g);
            w.End(h.id, h.t + 0.4);
        }
        if (w.Open() && w.Tick(g, start + t)) break;
    }
    return w;
}

void Windows() {
    const gs::Window w = Reload(100, {{0.30f, 0xA1}, {1.10f, 0xB2}, {1.40f, 0xC3}, {2.0f, 0xD4}, {4.0f, 0xE5}});
    Check(w.kind == gs::Kind::Reload && w.weapon == 10020100 && !w.held, "window: a reload's begins with the last round");
    Check(w.sounds.size() == 4 && std::fabs(w.sounds[1].at - 1.10f) < 0.001f, "window: until a second after its end, with their times");
    Check(w.beganAt > 100.24 && w.beganAt < 100.26 && w.endedAt > 101.74 && w.endedAt < 101.76, "window: when its count began, when the rounds were back");
    Check(w.sounds[1].reloading && std::fabs(w.sounds[1].count - 0.85f) < 0.01f && !w.sounds[3].reloading, "window: the reload's own count at each sound");
    Check(Reload(0, {}, true).held, "window: a reload our hold had a part in is known for one");
    const std::string line = gs::LineOf(w, w.sounds[0]);
    Check(line.find("000000A1") != std::string::npos && line.find("lasted 0.40 s") != std::string::npos && line.find("4.0 m") != std::string::npos,
          "window: a line says all of it");
    std::printf("      %s\n", line.c_str());

    // The trigger on nothing: once a pull.
    gs::Clock clock;
    gs::Gun g;
    g.ok = true;
    g.weapon = 1;
    g.rounds = 0;
    clock.Tick(g);
    g.trigger = true;
    Check(clock.Tick(g) == gs::Kind::Dry && clock.Tick(g) == gs::Kind::None, "clock: a pull on an empty weapon, once");
    g.trigger = false;
    clock.Tick(g);
    g.reloading = true;
    Check(clock.Tick(g) == gs::Kind::Reload, "clock: a reload whose last round was not seen");
    gs::Clock other;
    g = {};
    g.ok = true;
    g.weapon = 1;
    g.rounds = 1;
    other.Tick(g);
    g.rounds = 0;
    Check(other.Tick(g) == gs::Kind::Reload, "clock: the last round");
    g.reloading = true;
    Check(other.Tick(g) == gs::Kind::None, "clock: ... and its count beginning later is the same reload");
    g.weapon = 2;
    g.rounds = 9;
    Check(other.Tick(g) == gs::Kind::None, "clock: another weapon in the hand is no reload");
    gs::Window dry;
    dry.Begin(gs::Kind::Dry, Arm::Left, g, 5);
    Check(!dry.Tick(g, 5.2) && dry.Tick(g, 5.5), "window: a pull's is short");
    gs::Window stuck;
    g.rounds = 0;
    stuck.Begin(gs::Kind::Reload, Arm::Left, g, 0);
    Check(!stuck.Tick(g, 5) && stuck.Tick(g, 13), "window: a gun nobody loads does not keep it open");
}

void Tallies() {
    gs::Tally t;
    t.Add(Reload(10, {{0.30f, 0xA1}, {0.55f, 0x99}, {1.10f, 0xB2}, {1.40f, 0xC3}}));
    t.Add(Reload(20, {{0.31f, 0xA1}, {1.12f, 0xB2}, {1.39f, 0xC3}, {1.9f, 0x98}}));
    t.Add(Reload(30, {{0.05f, 0x99}, {0.29f, 0xA1}, {1.41f, 0xC3}, {1.6f, 0xC3}}));
    for (int i = 0; i < 12; ++i) t.Outside(0x99);
    const auto a = t.Always();
    Check(t.Windows() == 3 && a.size() == 4, "tally: what is in all of three, or all but one");
    Check(a[0].event == 0x99 || a[0].event == 0xA1, "tally: by their times");
    int steady = 0;
    for (const auto& r : a) {
        std::printf("      %s\n", gs::LineOf(r, t.Windows(), true, r.event != 0x99).c_str());
        if (r.event == 0x99) Check(!r.Steady() && r.elsewhere == 12, "tally: one that comes at any time, and elsewhere as well, shows it");
        else steady += r.Steady();
        if (r.event == 0xC3) Check(r.times == 4 && r.in == 3 && std::fabs(r.middle - 1.40f) < 0.01f, "tally: twice in one reload, its first counts");
        if (r.event == 0xB2) Check(r.in == 2, "tally: one was missed once");
    }
    Check(steady == 3, "tally: the reload's own come at the same moment each time");
    Check(a[0].sameObject && a[0].object == 5, "tally: on the same object each time");
    gs::Window moved = Reload(40, {{0.30f, 0xA1}});
    moved.sounds[0].heard.object = 6;
    t.Add(moved);
    for (const auto& r : t.Always())
        if (r.event == 0xA1) Check(!r.sameObject && r.object == 6, "tally: an object of its own each time is told");
}

}  // namespace

int main() {
    Words();
    Bridge();
    Following();
    Windows();
    Tallies();
    std::printf(bridgetest::g_failures ? "%d FAILED\n" : "all passed\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
