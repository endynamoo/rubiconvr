#include "comfort/TurningLive.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <string>

#include "bridge/LifeObjects.h"
#include "comfort/ComfortConfig.h"
#include "comfort/Turning.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/RealPad.h"
#include "input/StickFrame.h"
#include "xr/XrInput.h"

namespace rv::comfort::turning {
namespace {

std::atomic<ConfigFn> g_config{nullptr};
std::atomic<BlinkFn> g_blink{nullptr};

// The anchor thread's own from here on.
Turner g_turner;
ComesAfter g_after;
JumpWatch g_jump;
Config g_words;      // this tick's
Config g_file;       // Poll's
std::string g_text;  // the file as last read
bool g_had = false;
int g_said = 0;      // what the log last said is on: the snap's degrees, or -turnspeed in hundredths; 0: as always

void Blink() {
    if (const BlinkFn blink = g_words.blink ? g_blink.load(std::memory_order_acquire) : nullptr) blink(1.0f);
}

std::wstring File() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p = path;
    return p.substr(0, p.find_last_of(L"\\/") + 1) + kFile;
}

void SayWhatIsOn() {
    const int snap = g_words.on ? g_words.snap * 2 + (g_words.repeat ? 1 : 0) : 0;
    const int what = snap ? snap : g_words.on && g_words.turnSpeed != 1.0f ? -static_cast<int>(std::lround(g_words.turnSpeed * 100)) : 0;
    if (what == g_said) return;
    g_said = what;
    if (what > 0) {
        Log("turn: comfort: snap %d deg a flick of the right stick%s%s; the game does not get that stick (while the body lock is on)", g_words.snap,
            g_words.repeat ? ", again every 0.35 s while it is held" : "", g_words.blink ? ", with a blink" : "");
    } else if (what < 0) {
        Log("turn: comfort: the right stick turns %.2f times as fast (while the body lock is on)", g_words.turnSpeed);
    } else {
        Log("turn: comfort: the right stick turns as always");
    }
}

}  // namespace

void Join(ConfigFn config, BlinkFn blink) {
    g_config.store(config, std::memory_order_release);
    g_blink.store(blink, std::memory_order_release);
}

int Stepped() { return g_turner.stepped(); }

void Before(uint64_t now, bool locked, bodylock::Inputs* in) {
    const ConfigFn from = g_config.load(std::memory_order_acquire);
    if (!from) g_words = g_file;
    else if (!from(&g_words)) g_words = Config{};
    SayWhatIsOn();
    const bool play = !in->still && !bridge::g_playerDown.load(std::memory_order_relaxed);
    g_turner.Look(g_words, turnstick::Now(static_cast<uint32_t>(now)), play, locked, now, in);
}

void After(uint64_t now, float mech, const bodylock::Inputs& in, const bodylock::Outputs& o, const bodylock::Controller& lock) {
    // Without motion controls the gamepad may reach the game by itself as well (Steam's own handles, XInput): it gets the same.
    stickframe::PublishReal(o.hold && in.mine && realpad::Off(), o.pass, static_cast<uint32_t>(now));
    if (!in.active) g_turner.Forget();

    const bool stepped = o.view && in.snap != 0;
    if (g_jump.Look(o.view, o.viewYaw, in.snap, in.dt)) Blink();
    if (stepped) {
        Blink();
        xrinput::Vibrate(1, 0.35f, 18.0f);
    }
    static uint64_t lastStep = 0, lastThere = 0;
    static int unsaid = 0;
    if (stepped) {
        ++unsaid;
        if (now - lastStep >= 1000) {
            lastStep = now;
            Log("turn: snap %+.0f deg: the view's base is %.1f now, the head %+.1f deg off the mech's front%s%s", in.snap, o.viewYaw, lock.off(),
                in.locked ? ", which Target Assist holds" : "", unsaid > 1 ? " (others in this second)" : "");
            unsaid = 0;
        }
    }
    const bool may = o.view && !in.locked && !in.still && in.haveHead;
    switch (g_after.Look(stepped, may, lock.off(), mech, in.dt)) {
        case ComesAfter::Say::There:
            if (now - lastThere >= 1000) {
                lastThere = now;
                Log("turn: snap: the AC came round in %.2f s", g_after.seconds());
            }
            break;
        case ComesAfter::Say::Stuck:
            Log("turn: snap: THE AC DOES NOT COME AFTER THE VIEW: %+.1f deg off for %.0f s, state %s%s, injecting %+.2f; the view stays, walking goes along it", lock.off(),
                ComesAfter::kWait, bodylock::StateText(lock.state()), in.turning ? " (it turns by itself)" : lock.stalled() ? " (the stick turned nothing)" : "", lock.inject());
            break;
        default: break;
    }
}

void Poll(uint64_t now) {
    if (g_config.load(std::memory_order_acquire)) return;
    static uint64_t last = 0;
    if (last && now - last < 250) return;
    last = now;
    static const std::wstring file = File();
    std::string text;
    const bool has = switches::Read(file, &text);
    if (has == g_had && text == g_text) return;
    g_had = has;
    g_text = text;
    const ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
    g_file = p.config;
    if (!p.errors.empty()) Log("turn: %ls: IGNORED: %s", kFile, p.errors.c_str());
}

}  // namespace rv::comfort::turning
