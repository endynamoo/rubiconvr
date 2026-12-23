// The slow motion's thread (blade/KillSlowLive.h). It sleeps until the hits' thread tells it of a kill; while the world is slow it
// steps every 4 ms. What the game's frames and the world's time did meanwhile is counted and said in one line at the end: that
// line is the proof that no picture was lost, and that the world was slow.
#include "blade/KillSlowLive.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "blade/BladeFile.h"
#include "blade/KillSlow.h"
#include "bridge/Bridge.h"
#include "bridge/ClockObjects.h"
#include "bridge/LifeObjects.h"
#include "bridge/MoveObjects.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "director/DirectorLive.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"

namespace rv::blade::slow {
namespace {

constexpr DWORD kStepMs = 4;
constexpr uint64_t kLifeMs = 50;   // between two looks at the player's AC

HANDLE g_wake = nullptr;
std::atomic<uint32_t> g_kills{0};
std::atomic<bool> g_on{false};
std::atomic<float> g_speed{1.0f};
std::mutex g_wordsLock;            // the two threads of ours only
Config g_words;

double Now() {
    static const double tick = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * tick;
}

// The player's AC: there, and alive.
struct Pilot {
    uint64_t at = 0;
    uint64_t player = 0;
    bridge::LifeWatch watch;
    const char* why = "";
    const char* Look(uint64_t ms) {
        if (at && ms - at < kLifeMs) return why;
        at = ms;
        bridge::Memory& m = bridge::Mem();
        const bridge::Player p = bridge::Player::Find(m, bridge::Table());
        const uint64_t now = p.Valid() ? p.Address() : 0;
        const int down = watch.Look(now, now ? bridge::ReadLife(m, now) : bridge::Life{});
        why = !now ? "the AC is gone" : player && now != player ? "another AC" : down == 1 ? "the AC is down" : "";
        player = now;
        return why;
    }
};

const char* WhyNot(Pilot& pilot, uint64_t ms) {
    if (exiting::Quiet()) return "the game is closing";
    if (!camwrite::AcEyesOn()) return "not in play (a menu, a scene, the garage or a loading screen)";
    if (director::Theater()) return "a scene or a movie";
    if (stereo::gameeyes::SceneStill()) return "the game is paused";
    return pilot.Look(ms);
}

// What went on while the world was slow.
struct Count {
    double from = 0;
    uint32_t frame = 0, step = 0;
    int frames = 0, steps = 0;
    double world = 0;
    bool have = false, haveStep = false;
    bridge::Mover mover;
    void Begin(double now, uint64_t player) {
        *this = Count{};
        from = now;
        const char* why = "";
        mover = bridge::Mover::Find(bridge::Mem(), bridge::Table(), player, &why);
    }
    void Step(const In& in) {
        if (in.read) {
            if (have) frames += static_cast<int>((in.clock.frame - frame) & 31);
            frame = in.clock.frame;
            have = true;
        }
        uint32_t s = 0;
        bridge::MoveFrame f;
        if (mover.player() && mover.Step(&s) && (!haveStep || s != step) && mover.Read(&f)) {
            if (haveStep) world += f.dt, ++steps;
            step = f.step;
            haveStep = true;
        }
    }
};

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("the sword's slow motion");
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    Flow flow;
    Pilot pilot;
    Count count;
    Config cfg;
    uint32_t kills = 0, frames = 0, frameWas = 0;
    double probed = 0, tried = 0;
    while (!exiting::Leaving()) {
        if (!flow.Runs()) {
            {
                std::lock_guard lock(g_wordsLock);
                cfg = g_words;
            }
            pilot = Pilot{};
            // Asleep until a kill, or a new word; now and then a look whether the game is leaving.
            WaitForSingleObject(g_wake, cfg.probe || cfg.test > 0 ? 15 : 250);
        } else {
            LARGE_INTEGER due;
            due.QuadPart = -10000LL * kStepMs;
            if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) || WaitForSingleObject(timer, 20) != WAIT_OBJECT_0) Sleep(1);
        }
        const uint64_t ms = GetTickCount64();
        In in;
        in.now = Now();
        const uint32_t k = g_kills.load(std::memory_order_acquire);
        in.kill = k != kills && cfg.on;
        kills = k;
        if (!in.kill && !flow.Runs() && !cfg.probe && !(cfg.test > 0)) continue;
        const bridge::GameClock clock = bridge::GameClock::Find(bridge::Mem(), bridge::Table());
        in.read = clock.Read(&in.clock);
        in.stop = WhyNot(pilot, ms);
        if (cfg.test > 0 && !flow.Runs()) {
            if (*in.stop) tried = in.now;
            else if (in.now - tried >= cfg.test) in.kill = true;
            if (in.kill) tried = in.now;
        }
        if (cfg.probe) {
            if (in.read) frames += (in.clock.frame - frameWas) & 31, frameWas = in.clock.frame;
            if (in.now - probed >= 1) {
                Log("slowmo: clock: %s at +0x%llX: a frame %.5f s, the world's speed %.3f for %.2f s more, this frame's %.3f; %u frames in %.2f s%s%s", in.read ? "read" : "NOT READ",
                    static_cast<unsigned long long>(clock.Address()), in.clock.step, in.clock.speed, in.clock.left, in.clock.frameSpeed, frames, in.now - probed,
                    *in.stop ? "; no play: " : "", in.stop);
                probed = in.now;
                frames = 0;
            }
        }
        const bool ran = flow.Runs();
        const Out o = flow.Step(in, cfg);
        if (!ran && flow.Runs()) count.Begin(in.now, pilot.player);
        if (ran || flow.Runs()) count.Step(in);
        bridge::SpeedNo no = bridge::SpeedNo::None;
        if (o.act == Out::Do::Slow) no = clock.Slow(o.was, o.speed, kAhead);
        else if (o.act == Out::Do::Restore) no = clock.Restore(o.was);
        flow.Done(o, no);
        g_speed.store(flow.Speed(), std::memory_order_relaxed);
        if (no == bridge::SpeedNo::Gone || no == bridge::SpeedNo::Refused)
            Log("slowmo: %s: %s; the game puts its speed back by itself within %.2f s", o.act == Out::Do::Slow ? "slow" : "back", bridge::SpeedNoText(no), kAhead);
        if (!*o.news) continue;
        if (flow.Runs()) {
            Log("slowmo: %s: the world at %.2f for %.2f s; a frame takes %.2f ms", o.news, cfg.speed, cfg.seconds, in.clock.step * 1000);
        } else if (!ran) {
            Log("slowmo: %s: %s", o.news, o.why);
        } else {
            const double real = std::max(in.now - count.from, 0.001);
            Log("slowmo: %s: %s | %.2f s, the slowest %.2f; %d frames (%.1f a second); the world went on %.2f s in %d steps; lost writes %d; now %s", o.news, o.why, real, flow.Slowest(),
                count.frames, count.frames / real, count.world, count.steps, flow.Lost(),
                o.act != Out::Do::Restore ? "as the game has it" : no == bridge::SpeedNo::None ? "1, put back" : bridge::SpeedNoText(no));
        }
    }
    if (timer) CloseHandle(timer);
    return 0;
}

}  // namespace

void Start() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::ClockRead)) {
        Log("slowmo: the bridge's clock read is OFF (rubiconvr_bridge_status.txt says why): no slow motion this run");
        return;
    }
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_wake) return;
    HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr);
    if (!th) {
        CloseHandle(g_wake);
        g_wake = nullptr;
        return;
    }
    CloseHandle(th);
}

void Words(const std::string& text) {
    if (!g_wake) return;
    Parse p = ParseWords(text);
    if (!bridge::Has(bridge::Feature::ClockWrite) && (p.config.on || p.config.test > 0)) {
        Log("slowmo: the bridge's clock write is OFF (rubiconvr_bridge_status.txt says why): no slow motion this run");
        p.config.on = false;
        p.config.test = 0;
    }
    Config was;
    {
        std::lock_guard lock(g_wordsLock);
        was = g_words;
        g_words = p.config;
    }
    if (was.Any() || p.config.Any() || !p.errors.empty())
        Log("slowmo: %ls: %s%s%s", BladeFileName(text), Notes(p.config).c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    g_on.store(p.config.on, std::memory_order_release);
    SetEvent(g_wake);
}

void Kill() {
    if (!g_wake || !g_on.load(std::memory_order_acquire)) return;
    g_kills.fetch_add(1, std::memory_order_release);
    SetEvent(g_wake);
}

float WorldSpeed() { return g_speed.load(std::memory_order_relaxed); }

}  // namespace rv::blade::slow
