// The steady camera, live (comfort/SteadyLive.h).
//
// Threads: EyeUp is the camera write's (under its lock), OnPad the headset's, the source the sounds' player's. Between them only atomic words.
#include "comfort/SteadyLive.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>

#include "camwrite/FaceLook.h"
#include "comfort/MotionLive.h"
#include "comfort/SteadyExpect.h"
#include "comfort/SteadyEye.h"
#include "comfort/SteadyRumble.h"
#include "common/Log.h"
#include "render/CamWrite.h"
#include "sound/Player.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"

namespace rv::comfort::steady {
namespace {

constexpr float kBlinkBoost = 0.85f;        // comfort/VignetteStory.h kAtBoost: it never takes the whole view
constexpr uint32_t kBlinkAssaultIn = 360;   // ms from the click: just before the kick

std::atomic<BlinkFn> g_blink{nullptr};
std::atomic<bool> g_started{false};

double Seconds() {
    static const double tick = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * tick;
}

// For the log, from the camera write to the player's thread. Of two events in one second the later one's numbers stay; the counts have both.
std::atomic<uint32_t> g_landings{0}, g_pushes{0};
std::atomic<float> g_hardest{0}, g_lowest{0}, g_pushAfterMs{0};
std::atomic<uint8_t> g_asked{0};  // BoostButtons::Asks of the newest button
constexpr uint8_t kLunge = 100;   // ... or this: a lunge of ours

// The camera write's only.
SteadyEye g_eye;
LandWatch g_land;
PushClock g_clock;
double g_landAt = 0;

// The headset's thread's only.
BoostButtons g_buttons;
uint32_t g_blinkAt = 0;
bool g_blinkWaits = false;

float HeadDeg() {
    stereo::Pose ref;
    uint32_t generation = 0;
    float refYaw = 0;
    stereo::HeadSnapshot head;
    if (!camwrite::HeadReference(&ref, &generation, &refYaw) || !xrstereo::ReadPose(&head) || !head.valid) return 0;
    return facelook::HeadLook(ref, head.head).yaw * 57.29578f;
}

// The player's thread only: no sound, only a hum in the hands; and the log, once a second.
class HumSource final : public sound::Source {
public:
    void Settings() override {
        Config c;
        LatestConfig(&c);
        rumble_ = c.rumble;
        if (const uint32_t n = g_landings.exchange(0, std::memory_order_acq_rel)) {
            const double low = -static_cast<double>(g_lowest.exchange(0, std::memory_order_relaxed));
            Log("comfort: steady: %u landing(s), the hardest from %.0f m/s down: the eye went on to %.2f m under its place (%.1f cm of yours)", n,
                static_cast<double>(g_hardest.exchange(0, std::memory_order_relaxed)), low, low * 100.0 / 8.19);
        }
        if (const uint32_t n = g_pushes.exchange(0, std::memory_order_acq_rel))
            Log("comfort: %s: the push came %.0f ms after the button (%u in this second)",
                g_asked.load(std::memory_order_relaxed) == static_cast<uint8_t>(BoostButtons::Asks::Assault) ? "an assault boost" : "a quick boost",
                static_cast<double>(g_pushAfterMs.load(std::memory_order_relaxed)), n);
    }
    bool On() const override { return rumble_ > 0; }
    bool Audible() const override { return false; }
    bool MakeOne() override { return false; }
    bool Step(const sound::Turn& t) override {
        Motion m;
        if (t.playing) LatestMotion(&m);
        const HandsHum h = feel_.Step(m, rumble_, t.dt);
        for (int hand = 0; hand < 2; ++hand) t.hands->Hum(hand, h.hand[hand]);
        return false;
    }
    void Render(float*, int) override {}
    void Silence() override { feel_.Reset(); }
    uint32_t RestMs() const override { return 10; }

private:
    RumbleFeel feel_;
    float rumble_ = 0;
};
HumSource g_source;

}  // namespace

void SetBlink(BlinkFn blink) { g_blink.store(blink, std::memory_order_release); }

void Start() {
    if (g_started.exchange(true)) return;
    sound::Add(&g_source);
    sound::Start();
}

float EyeUp(V3 ac, bool play) {
    Config c;
    if (!LatestConfig(&c) || !play) {
        g_eye.Reset();
        g_land.Reset();
        return 0;
    }
    const double now = Seconds();
    if (const float ms = g_clock.Step(now, GetTickCount(), ac, LatestExpected()); ms >= 0 && g_asked.load(std::memory_order_relaxed) != kLunge) {
        g_pushAfterMs.store(ms, std::memory_order_relaxed);
        g_pushes.fetch_add(1, std::memory_order_acq_rel);
    }
    if (!c.steady) {
        g_eye.Reset();
        g_land.Reset();
        return 0;
    }
    const float up = g_eye.Step(now, ac);
    if (now - g_landAt >= SteadyEye::kSameFrame) {
        g_landAt = now;
        if (const float fall = g_land.Step(g_eye.Climb(), g_eye.Beat()); fall > 0) {
            g_hardest.store(std::max(g_hardest.load(std::memory_order_relaxed), fall), std::memory_order_relaxed);
            g_landings.fetch_add(1, std::memory_order_acq_rel);
        }
    }
    if (up < g_lowest.load(std::memory_order_relaxed)) g_lowest.store(up, std::memory_order_relaxed);
    return up;
}

void OnLunge() {
    g_asked.store(kLunge, std::memory_order_relaxed);
    Expect({}, GetTickCount(), 0);
}

void OnPad(const padmap::XPad& pad, bool play) {
    Config c;
    const bool on = LatestConfig(&c) && play;
    const uint32_t now = GetTickCount();
    V3 way;
    const BoostButtons::Asks asks = g_buttons.Step(pad, on, on ? HeadDeg() : 0.0f, &way);
    if (!on) {
        g_blinkWaits = false;
        return;
    }
    if (asks != BoostButtons::Asks::Nothing) {
        const bool quick = asks == BoostButtons::Asks::Quick;
        g_asked.store(static_cast<uint8_t>(asks), std::memory_order_relaxed);
        Expect(way, now, quick ? kQuickIn : kAssaultIn);
        g_blinkWaits = c.blink;
        g_blinkAt = now + (quick ? 0 : kBlinkAssaultIn);
    }
    if (g_blinkWaits && static_cast<int32_t>(now - g_blinkAt) >= 0) {
        g_blinkWaits = false;
        if (const BlinkFn blink = g_blink.load(std::memory_order_acquire)) blink(kBlinkBoost);
    }
}

}  // namespace rv::comfort::steady
