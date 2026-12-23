// Slow motion at the sword's kills (src/blade/KillSlow.h, src/bridge/ClockObjects.h, docs/KILL-SLOWMO.md). Run:
//   build\bin\kill_slowmo_selftest.exe
// A made-up game with the clock as the exe has it: the frame's seconds, the world's speed, the countdown that puts it back to 1.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "blade/KillSlow.h"
#include "bridge_fake.h"

using namespace rv::blade::slow;
namespace br = rv::bridge;
using br::ClockState;
using br::GameClock;
using br::SpeedNo;
namespace at = br::layout;

namespace {
void Check(bool ok, const std::string& what) { bridgetest::Check(ok, what.c_str()); }

constexpr uint64_t kClock = 0x7FF400001000ull;
constexpr uintptr_t kBase = 0x140000000ull;

struct Game {
    bridgetest::FakeSpace space;
    br::Memory m;
    br::AddressTable t;
    double real = 1000, world = 0;
    int frames = 0;
    float headset = 72;

    Game() {
        m.Reset(&space, bridgetest::Ac6Layout());
        t.knownBuild = true;
        t.base = kBase;
        for (auto [a, rva] : {std::pair{br::Addr::CSFlipper, br::rva1900::kCSFlipper}, std::pair{br::Addr::CSFlipperVtable, br::rva1900::kCSFlipperVtable}})
            t.at[static_cast<int>(a)] = {br::AddrState::Ok, rva, ""};
        space.Add(kBase + 0x4F30000, 0x1000, true, true, false);
        space.Add(kClock & ~uint64_t{0xFFF}, 0x2000, true, true, false);
        space.Put<uint64_t>(kBase + br::rva1900::kCSFlipper, kClock);
        space.Put<uint64_t>(kClock, kBase + br::rva1900::kCSFlipperVtable);
        Put(at::kClockSpeed, 1);
        Put(at::kClockFrameSpeed, 1);
        Put(at::kClockSpeedLeft, 0);
        Put(at::kClockStep, 1 / headset);
    }
    void Put(uint32_t off, float v) { space.Put<float>(kClock + off, v); }
    float Get(uint32_t off) {
        float v = 0;
        m.Read(static_cast<uintptr_t>(kClock + off), &v);
        return v;
    }
    float Speed() { return Get(at::kClockSpeed); }
    float Left() { return Get(at::kClockSpeedLeft); }
    // +0x175F2D0's end, then the main step's +0x167DD25.
    void Frame() {
        const float step = 1 / headset, left = Left();
        Put(at::kClockStep, step);
        if (left > 0) Put(at::kClockSpeedLeft, left - step);
        else Put(at::kClockSpeed, 1);
        uint32_t n = 0;
        m.Read(static_cast<uintptr_t>(kClock + at::kClockFrame), &n);
        space.Put<uint32_t>(kClock + at::kClockFrame, (n + 1) & 31);
        world += Speed() * step * Get(at::kClockFrameSpeed);
        ++frames;
    }
    // The missions' own (+0x175FDF0).
    void Script(float speed, float seconds) { Put(at::kClockSpeedLeft, seconds), Put(at::kClockSpeed, speed); }
};

// Our thread beside it: a step every 4 ms, a frame of the game's every 72nd of a second.
struct Run {
    Game g;
    Flow flow;
    Config c = ParseWords("slowmo on").config;
    std::string stop;
    std::vector<std::string> said;
    double next = 0;
    double start = g.real;
    bool kill = false, alive = true;    // alive: our thread runs
    std::function<void()> between;      // the game's, between our look and our write
    float slowest = 1;
    double slowFrom = -1, slowTo = -1;

    void Step() {
        In in;
        in.now = g.real;
        in.kill = kill;
        kill = false;
        in.stop = stop.c_str();
        const GameClock k = GameClock::Find(g.m, g.t);
        in.read = k.Read(&in.clock);
        const Out o = flow.Step(in, c);
        if (between) between(), between = nullptr;
        SpeedNo no = SpeedNo::None;
        if (o.act == Out::Do::Slow) no = k.Slow(o.was, o.speed, kAhead);
        else if (o.act == Out::Do::Restore) no = k.Restore(o.was);
        flow.Done(o, no);
        if (*o.news) said.push_back(std::string(o.news) + ": " + o.why);
    }
    void For(double s) {
        const double end = g.real + s;
        while (g.real < end - 1e-9) {
            if (alive) Step();
            g.real += 0.004;
            if (g.real >= next) {
                next = std::max(next, g.real - 0.02) + 1.0 / g.headset;
                g.Frame();
                const float v = g.Speed();
                slowest = std::min(slowest, v);
                if (v < 0.999f && slowFrom < 0) slowFrom = g.real;
                if (v < 0.999f) slowTo = g.real;
            }
        }
    }
    bool Exact() { return g.Speed() == 1.0f; }
    bool Said(const char* what) const {
        for (const std::string& s : said)
            if (s.find(what) != std::string::npos) return true;
        return false;
    }
};

void Words() {
    const Config d = ParseWords("").config;
    Check(!d.Any() && d.seconds == 1.5f && d.speed == 0.3f && Notes(d) == "off", "words: nothing without a word; 1.5 s and 0.3 are the rest");
    const Parse p = ParseWords("slowmo on\nslowmo_time 1\nslowmo_speed = 0.5 # half\nhits kill\nswing_from 55\n");
    Check(p.errors.empty() && p.config.on && p.config.seconds == 1 && p.config.speed == 0.5f, "words: on, time, speed; the blade's own are left alone");
    Check(!ParseWords("slowmo on\nslowmo off").config.on && ParseWords("slowmo probe").config.probe && !ParseWords("slowmo probe").config.on && ParseWords("slowmo test 8").config.test == 8,
          "words: off, probe, test 8");
    Check(!ParseWords("slowmo on\nslowmo test 8\noff").config.Any() && !ParseWords("sim\nslowmo on\nslowmo test 8").config.Any(), "words: `off` and `sim` stop it");
    for (const char* bad : {"slowmo", "slowmo maybe", "slowmo test", "slowmo test 1", "slowmo test nan", "slowmo_time 5", "slowmo_time", "slowmo_time 0", "slowmo_speed 0", "slowmo_speed 1", "slowmo_speed 0.3 1", "slowmo_speed x"}) {
        const Parse b = ParseWords(bad);
        Check(b.errors.find("line 1") == 0 && b.config.seconds == 1.5f && b.config.speed == 0.3f && !b.config.on, std::string("words: refused: ") + bad);
    }
    const Parse s = ParseWords(std::string(rv::blade::sword::kPreset) + "slowmo_time 9\n");
    Check(s.errors.find("line 1") == 0, "words: an error names the line of the sword's own file");
}

void OneKill() {
    Run r;
    r.For(1);
    Check(r.Exact() && r.g.Left() == 0 && std::fabs(r.g.world - 1) < 0.03 && r.said.empty(), "nobody is killed: the clock is never touched");
    const int frames = r.g.frames;
    const double world = r.g.world, t0 = r.g.real;
    r.kill = true;
    r.For(0.12);
    Check(std::fabs(r.g.Speed() - 0.3f) < 1e-4f, "a kill: at 0.3 a tenth of a second later");
    r.For(1.37);
    Check(std::fabs(r.g.Speed() - 0.3f) < 1e-4f, "... still so after 1.49 s");
    r.For(0.16);
    Check(r.g.Speed() > 0.4f && r.g.Speed() < 0.95f, "... on its way back at 1.65 s");
    r.For(0.2);
    Check(r.Exact() && !r.flow.Runs() && r.g.Left() <= 0 && r.Said("the time is up"), "... at 1.85 s 1.0 exactly, no countdown left");
    std::printf("      slow from %.3f to %.3f s; the world went on %.3f s in %.3f s\n", r.slowFrom - t0, r.slowTo - t0, r.g.world - world, r.g.real - t0);
    Check(std::abs((r.g.frames - frames) - static_cast<int>(1.85 * 72)) <= 2, "... and as many frames as ever");
    Check(r.g.world - world > 0.6 && r.g.world - world < 0.8 && r.slowest >= 0.3f, "... in which the world went on 0.7 s; never under 0.3");
    r.For(5);
    Check(r.Exact() && r.said.size() == 2 && r.g.Left() == 0, "... and nothing after it");
    r.kill = true;
    r.For(0.5);
    Check(r.g.Speed() < 0.31f, "the next kill: again");

    Run fast;
    fast.g.headset = 120;
    fast.kill = true;
    fast.For(1.9);
    Check(fast.Exact() && std::abs(fast.g.frames - 228) <= 2, "at 120 frames a second the same, with 120");
}

void SecondKill() {
    Run r;
    r.kill = true;
    r.For(1);
    r.kill = true;
    r.For(0.01);
    Check(std::fabs(r.g.Speed() - 0.3f) < 1e-4f && r.Said("again"), "a second kill after 1 s: no jump, still 0.3");
    r.For(1.45);
    Check(std::fabs(r.g.Speed() - 0.3f) < 1e-4f, "... the 1.5 s from then on");
    r.For(0.4);
    Check(r.Exact() && r.slowest >= 0.3f, "... then 1 exactly; it was never slower than 0.3");
    Run back;
    back.kill = true;
    back.For(1.65);
    const float on = back.g.Speed();
    back.kill = true;
    float most = 0;
    for (int i = 0; i < 40; ++i) back.For(0.004), most = std::max(most, back.g.Speed());
    Check(on > 0.4f && most <= on + 0.01f && std::fabs(back.g.Speed() - 0.3f) < 1e-3f, "a kill on the way back: down again from where it was");
    Run many;
    for (int i = 0; i < 20; ++i) many.kill = true, many.For(0.05);
    many.For(1.9);
    Check(many.Exact() && many.slowest >= 0.3f && !many.flow.Runs(), "twenty kills in a second: one stretch, never slower, and it ends");
}

void Endings() {
    for (const char* why : {"the game is closing", "not in play (a menu, a scene, the garage or a loading screen)", "a scene or a movie", "the game is paused", "the AC is gone", "another AC", "the AC is down"})
        for (double when : {0.004, 0.05, 0.8, 1.6}) {
            Run r;
            r.kill = true;
            r.For(when);
            const bool on = r.flow.Runs();
            r.stop = why;
            r.Step();
            const bool ok = on && r.Exact() && r.g.Left() <= 0 && !r.flow.Runs() && r.Said(why);
            r.kill = true;
            r.For(1);
            const bool still = r.Exact() && !r.flow.Runs();
            if (!(ok && still) || when == 0.8) Check(ok && still, std::string("ends at once, 1 exactly, and a kill then starts nothing: ") + why);
        }
    Run off;
    off.stop = "the game is paused";
    off.kill = true;
    off.For(0.2);
    off.stop = "";
    off.For(1);
    Check(off.slowest == 1, "a kill told while it is paused is not made up for later");
}

void Watchdogs() {
    for (double when : {0.05, 0.5, 1.4, 1.7}) {
        Run r;
        r.kill = true;
        r.For(when);
        const double t0 = r.g.real;
        r.alive = false;  // our thread is gone for good
        double until = 0;
        for (int i = 0; i < 200; ++i) {
            r.For(0.01);
            if (!r.Exact()) until = r.g.real - t0;
        }
        std::printf("      dead %.2f s after the kill: slow for %.3f s more\n", when, until);
        Check(r.Exact() && until < 0.3, "our thread dies: the game's own countdown puts it back to 1 within 0.3 s");
        r.alive = true;
        r.For(0.1);
        Check(r.Exact() && !r.flow.Runs(), "... and when it wakes, it does not go on");
    }
    Run late;
    late.kill = true;
    late.For(0.5);
    late.alive = false;
    late.For(0.22);  // late, but the countdown is not over yet
    late.alive = true;
    late.Step();
    Check(late.Exact() && !late.flow.Runs() && late.Said("late"), "a step of ours that comes late ends it");
    // Whatever the words: never longer than 2.5 s after the newest kill.
    Run longest;
    longest.c.seconds = 100;
    longest.kill = true;
    longest.For(2.52);
    Check(longest.Exact() && !longest.flow.Runs(), "2.5 s after the newest kill it is over, whatever the words say");
    // A fault in the reckoning cannot leave a long countdown or a still world behind.
    Game g;
    const GameClock k = GameClock::Find(g.m, g.t);
    Check(k.Slow(1, 0, 0.25f) == SpeedNo::Value && k.Slow(1, 0.05f, 0.25f) == SpeedNo::Value && k.Slow(1, 1.5f, 0.25f) == SpeedNo::Value && k.Slow(1, NAN, 0.25f) == SpeedNo::Value &&
              k.Slow(1, 0.3f, 0) == SpeedNo::Value && k.Slow(1, 0.3f, 2) == SpeedNo::Value && k.Slow(1, 0.3f, NAN) == SpeedNo::Value && g.Speed() == 1 && g.Left() == 0,
          "refused, nothing written: no speed, under 0.1, over 1, a countdown over a second");
}

void TheGamesOwn() {
    {
        Run r;
        r.g.Script(0.5f, 3);
        r.kill = true;
        r.For(1);
        Check(r.g.Speed() == 0.5f && r.g.Left() > 1.9f && !r.flow.Runs() && r.Said("a speed of its own"), "the mission slows the world itself: a kill changes nothing about it");
        r.For(3);
        Check(r.Exact(), "... and it ends as the mission meant it");
    }
    {
        Run r;
        r.kill = true;
        r.For(0.6);
        r.g.Script(0.2f, 2);
        r.For(1);
        Check(r.g.Speed() == 0.2f && r.g.Left() > 0.9f && !r.flow.Runs(), "the mission slows it during ours: from then on it is the mission's, countdown and all");
        r.For(1.5);
        Check(r.Exact(), "... to its end");
    }
    {
        Run r;
        r.kill = true;
        r.For(0.6);
        r.g.Script(1, 0);  // a mission begins or ends (+0x126C579, +0x126D903)
        r.For(0.5);
        Check(r.Exact() && !r.flow.Runs() && r.g.Left() == 0 && r.Said("put its speed back"), "the mission is over: 1, and we do not begin again");
    }
    {
        Run r;
        r.kill = true;
        r.For(0.6);
        r.between = [&] { r.g.Script(0.7f, 5); };  // between our look and our write
        r.Step();
        const float left = r.g.Left();
        r.For(0.1);
        Check(r.g.Speed() == 0.7f && !r.flow.Runs() && left <= 5, "... also in the very moment we write: its speed stays");
    }
    {
        // The game read a countdown that was over, and puts 1 there just after our first write.
        Run r;
        r.For(0.1);
        r.kill = true;
        r.For(0.02);
        r.g.Put(at::kClockSpeed, 1);
        r.For(0.2);
        Check(std::fabs(r.g.Speed() - 0.3f) < 1e-4f && r.flow.Lost() == 1, "a write lost to the game's own is made again");
        for (int i = 0; i < 20; ++i) r.g.Put(at::kClockSpeed, 1), r.For(0.01);
        Check(!r.flow.Runs() && r.flow.Lost() <= kAgain, "... but not for ever");
        r.For(0.5);
        Check(r.Exact(), "... and it is 1 after that");
    }
}

void TheBridge() {
    Game g;
    ClockState s;
    Check(GameClock::Find(g.m, g.t).Read(&s) && s.speed == 1 && s.left == 0 && s.frameSpeed == 1 && std::fabs(s.step - 1 / 72.0f) < 1e-6f, "the clock is read");
    const GameClock k = GameClock::Find(g.m, g.t);
    Check(k.Slow(1, 0.3f, 0.25f) == SpeedNo::None && g.Speed() == 0.3f && g.Left() == 0.25f, "slow: the speed and its countdown");
    Check(k.Slow(1, 0.2f, 0.1f) == SpeedNo::Others && g.Speed() == 0.3f && g.Left() == 0.25f, "over another speed than the one expected: neither is written");
    Check(k.Restore(0.5f) == SpeedNo::Others && g.Speed() == 0.3f && g.Left() == 0.25f, "... nor put back");
    Check(k.Restore(0.3f) == SpeedNo::None && g.Speed() == 1.0f && g.Left() == 0.0f, "put back: 1 and 0, to the bit");
    for (auto [off, v] : {std::pair{at::kClockStep, 0.0f}, std::pair{at::kClockStep, 1.0f}, std::pair{at::kClockStep, NAN}, std::pair{at::kClockSpeed, -1.0f}, std::pair{at::kClockSpeed, NAN},
                          std::pair{at::kClockSpeed, 100.0f}, std::pair{at::kClockSpeedLeft, NAN}, std::pair{at::kClockFrameSpeed, INFINITY}}) {
        Game b;
        b.Put(off, v);
        if (GameClock::Find(b.m, b.t).Read(&s)) Check(false, "a number that makes no sense was believed");
    }
    Check(true, "numbers that make no sense: not read, so nothing starts");
    g.space.Put<uint64_t>(kClock, kBase + 0x3B77000);
    Check(!GameClock::Find(g.m, g.t).Valid() && k.Slow(1, 0.3f, 0.25f) == SpeedNo::Gone && k.Restore(1) == SpeedNo::Gone && g.Speed() == 1, "another class there: nothing read, nothing written");
    Game none;
    none.space.Put<uint64_t>(kBase + br::rva1900::kCSFlipper, 0);
    Check(!GameClock::Find(none.m, none.t).Valid(), "no clock yet: none");
    Game old;
    old.t.at[static_cast<int>(br::Addr::CSFlipperVtable)].state = br::AddrState::Missing;
    Check(!GameClock::Find(old.m, old.t).Valid(), "an address not found: none");
    {
        Run r;
        r.kill = true;
        r.For(0.5);
        r.g.space.Put<uint64_t>(kClock, 0);
        r.For(0.1);
        Check(!r.flow.Runs() && r.Said("not read any more"), "the clock gone in the middle: over");
    }
    {
        Run r;
        r.kill = true;
        r.For(0.5);
        r.g.space.regions[1].writable = false;
        r.g.space.now += 1000;
        r.For(0.1);
        Check(!r.flow.Runs(), "a write refused: over, the countdown does the rest");
    }
}
}  // namespace

int main() {
    Words();
    OneKill();
    SecondKill();
    Endings();
    Watchdogs();
    TheGamesOwn();
    TheBridge();
    std::printf(bridgetest::g_failures ? "\n%d FAILED\n" : "\nall ok\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
