// The measure and the words, live (comfort/MotionLive.h).
#include "comfort/MotionLive.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "comfort/ComfortConfig.h"
#include "comfort/MotionLevel.h"
#include "comfort/SteadyExpect.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "common/Switches.h"
#include "render/CamWrite.h"
#include "roomscale/RoomScaleLive.h"

namespace rv::comfort {
namespace {

constexpr uint64_t kPollMs = 250, kLogMs = 10000;

NewestBox<Config> g_config;     // one writer: our thread
NewestBox<Motion> g_motion;     // one writer: the camera write (under its lock)
std::atomic<bool> g_on{false};
std::atomic<bool> g_started{false};

// What the ten seconds' line is made of: summed at the camera write, begun anew when our thread has asked for the next one.
struct Sums {
    uint32_t window = 0;  // which ten seconds
    uint32_t looks = 0;
    double seconds = 0;   // in play
    double amount = 0, moving = 0, pushing = 0, turning = 0, speed = 0;  // times the seconds
    float amountMost = 0, movingMost = 0, pushingMost = 0, turningMost = 0, speedMost = 0, pushMost = 0, turnMost = 0, shakeMost = 0;
};
NewestBox<Sums> g_sums;         // one writer: the camera write
std::atomic<uint32_t> g_window{1};

// The camera write's only.
MotionLevel g_level;
Sums g_acc;
int64_t g_lastQpc = 0;

double PerSecond() {
    static const double f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return static_cast<double>(q.QuadPart);
    }();
    return f;
}

V3 Of(const camwrite::V3& v) { return {v.x, v.y, v.z}; }

void Add(const Motion& m, double seconds) {
    const uint32_t window = g_window.load(std::memory_order_relaxed);
    if (g_acc.window != window) {
        g_acc = Sums{};
        g_acc.window = window;
    }
    const float speed = level::Len(m.velocity);
    ++g_acc.looks;
    g_acc.seconds += seconds;
    g_acc.amount += m.amount * seconds;
    g_acc.moving += m.moving * seconds;
    g_acc.pushing += m.pushing * seconds;
    g_acc.turning += m.turning * seconds;
    g_acc.speed += speed * seconds;
    g_acc.amountMost = std::max(g_acc.amountMost, m.amount);
    g_acc.movingMost = std::max(g_acc.movingMost, m.moving);
    g_acc.pushingMost = std::max(g_acc.pushingMost, m.pushing);
    g_acc.turningMost = std::max(g_acc.turningMost, m.turning);
    g_acc.speedMost = std::max(g_acc.speedMost, speed);
    g_acc.pushMost = std::max(g_acc.pushMost, level::Len(m.push));
    g_acc.turnMost = std::max(g_acc.turnMost, std::fabs(m.turn) * 57.29578f);
    g_acc.shakeMost = std::max(g_acc.shakeMost, m.shake);
    g_sums.Write(g_acc);
}

std::wstring Path() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    const size_t cut = s.find_last_of(L"\\/");
    return (cut == std::wstring::npos ? std::wstring() : s.substr(0, cut + 1)) + kFile;
}

void LogTen() {
    Sums s;
    const uint32_t window = g_window.fetch_add(1, std::memory_order_relaxed);
    if (!g_sums.Read(&s) || s.window != window || s.seconds < 1) return;
    const double k = 1 / s.seconds;
    Log("comfort: %.1f s in play (%u frames): amount %.2f mean, %.2f most; moving %.2f, %.2f; pushing %.2f, %.2f; turning %.2f, %.2f | the AC %.0f m/s mean, "
        "%.0f most, pushed %.0f m/s2 at most, the view turned %.0f deg/s at most, shake %.2f at most",
        s.seconds, s.looks, s.amount * k, s.amountMost, s.moving * k, s.movingMost, s.pushing * k, s.pushingMost, s.turning * k, s.turningMost, s.speed * k, s.speedMost,
        s.pushMost, s.turnMost, s.shakeMost);
}

void Thread() {
    const exiting::ThreadScope scope("comfort");
    const std::wstring path = Path();
    std::string text;
    bool there = false;
    uint64_t ten = 0;
    while (!exiting::Leaving()) {
        std::string now;
        const bool has = switches::Read(path, &now);
        if (has != there || now != text) {
            there = has;
            text = now;
            ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
            p.config.on = p.config.on && Asks(p.config);
            g_config.Write(p.config);
            const bool was = g_on.exchange(p.config.on, std::memory_order_acq_rel);
            if (p.config.on || was || !p.errors.empty())
                Log("comfort: %s%s%s", p.config.on ? ConfigText(p.config).c_str() : "off", p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
            if (p.config.on && !was) {
                ten = GetTickCount64();
                g_window.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (g_on.load(std::memory_order_relaxed) && GetTickCount64() - ten >= kLogMs) {
            ten = GetTickCount64();
            LogTen();
        }
        Sleep(static_cast<DWORD>(kPollMs));
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    PerSecond();
    std::thread(Thread).detach();
}

bool LatestConfig(Config* out) {
    if (g_on.load(std::memory_order_acquire) && g_config.Read(out) && out->on) return true;
    *out = Config{};
    return false;
}

bool LatestMotion(Motion* out) {
    Config c;
    if (!LatestConfig(&c) || !g_motion.Read(out)) {
        *out = Motion{};
        return false;
    }
    const uint64_t now = GetTickCount64();
    *out = Held(WithExpected(Aged(*out, now), LatestExpected(), static_cast<uint32_t>(now)), c.test);  // with the pilot's own button (SteadyExpect.h)
    return true;
}

void OnEye(const camwrite::DrawnEye& eye, bool play) {
    if (!g_on.load(std::memory_order_acquire)) {
        g_lastQpc = 0;
        return;
    }
    Look l;
    l.frame = eye.frame;
    l.at = static_cast<double>(eye.qpc) / PerSecond();
    l.ac = Of(eye.at.t);
    l.eyes = Of(eye.base);
    l.yaw = eye.yaw;
    l.play = play;
    float x = 0, y = 0;
    l.ownStep = roomscale::LatestFollow(&x, &y) && (x != 0 || y != 0);
    const Motion& m = g_level.Tick(l, GetTickCount64());
    g_motion.Write(m);
    const double seconds = g_lastQpc ? static_cast<double>(eye.qpc - g_lastQpc) / PerSecond() : 0;
    g_lastQpc = eye.qpc;
    if (play && seconds > 0 && seconds < level::kGap) Add(m, seconds);
}

}  // namespace rv::comfort
