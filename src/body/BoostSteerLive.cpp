// The assault boost steered with the head, live (body/BoostSteerLive.h, docs/BOOST-STEER.md). On the AC eyes' anchor thread, so
// everything here is one thread's; the only thing handed on is the stick's Y (input/PitchInject.h), which expires by itself.
#include "body/BoostSteerLive.h"

#include <windows.h>

#include <share.h>

#include <cmath>
#include <cstdio>
#include <string>

#include "blade/BladeRide.h"
#include "body/BoostSteer.h"
#include "body/Legs.h"
#include "bridge/Bridge.h"
#include "bridge/MoveObjects.h"
#include "bridge/Objects.h"
#include "bridge/TargetObjects.h"
#include "camwrite/FaceLook.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/PadMap.h"
#include "input/PadSnapshot.h"
#include "input/PitchInject.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

namespace rv::booststeer {
namespace {

constexpr float kDeg = 57.29578f;

Config g_cfg;
std::string g_text;
bool g_hadFile = false, g_said = false;

Controller g_ctl;
BoostWatch g_watch;
Climb g_climb;
bridge::Mover g_mover;
bridge::MoveFrame g_frame;
bool g_haveFrame = false;
uint32_t g_step = 0;
double g_stepAt = 0;
State g_was = State::Off;
bool g_boostWas = false, g_steered = false;
int g_limitWas = 0;
const char* g_why = "";

std::wstring Dir() {
    static const std::wstring dir = [] {
        wchar_t p[MAX_PATH]{};
        GetModuleFileNameW(nullptr, p, MAX_PATH);
        std::wstring s = p;
        const size_t cut = s.find_last_of(L"\\/");
        return cut == std::wstring::npos ? std::wstring() : s.substr(0, cut + 1);
    }();
    return dir;
}

void PollFile(uint64_t now) {
    static uint64_t last = 0;
    if (now - last < 250) return;
    last = now;
    std::string text;
    const bool has = switches::Read(Dir() + kFile, &text);
    if (!g_said) {
        g_said = true;
        Log("boost: watching for %ls (look up and down to steer the assault boost; off without it)", kFile);
    }
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    if (!has) {
        g_cfg = Config{};
        Log("boost: %ls is gone: off", kFile);
        return;
    }
    const ConfigParse p = ParseConfig(text);
    g_cfg = p.config;
    Log("boost: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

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

// The AC's movement, looked up again when the AC is another one. False when it is not read or is old.
bool ReadMove(bridge::Memory& m, const bridge::AddressTable& t, uint64_t player, uint64_t now, double sec) {
    static uint64_t lastFind = 0;
    if (!g_mover.Owned() || g_mover.player() != player) {
        g_haveFrame = false;
        if (now - lastFind < 250) return false;
        lastFind = now;
        const char* why = "";
        g_mover = bridge::Mover::Find(m, t, player, &why);
        static std::string said;
        if (said != why) {
            said = why;
            if (*why) Log("boost: %s: an assault boost is not seen", why);
        }
        if (!g_mover.Owned()) return false;
    }
    bridge::MoveFrame f;
    if (g_mover.Read(&f)) {
        if (!g_haveFrame || f.step != g_step) g_stepAt = sec;
        g_step = f.step;
        g_frame = f;
        g_haveFrame = true;
    }
    return g_haveFrame && sec - g_stepAt < 0.25;
}

float FwdYawDeg(camwrite::V3 v) { return std::atan2(v.x, v.z) * kDeg; }
float ClimbDeg(camwrite::V3 v) { return std::atan2(v.y, std::sqrt(v.x * v.x + v.z * v.z)) * kDeg; }

}  // namespace

void Poll(uint64_t now) { PollFile(now); }

void Tick(const Reads& r) {
    static double last = 0;
    const double sec = Seconds();
    const float dt = last > 0 ? static_cast<float>(sec - last) : 0.0f;
    last = sec;
    if (!g_cfg.on && !g_cfg.probe) {
        if (g_ctl.state() != State::Off || g_boostWas) {
            g_ctl.Tick(Config{}, Inputs{});
            g_watch.Reset();
            g_boostWas = false;
            g_was = State::Off;
            pitchinject::Publish(0, static_cast<uint32_t>(r.now));
        }
        return;
    }
    bridge::Memory& m = bridge::Mem();
    const bridge::AddressTable& t = bridge::Table();

    // The gate: in play, as the body lock's.
    const char* why = "";
    int32_t mode = -1;
    static uint64_t lastLife = 0;
    static bool alive = false;
    if (!camwrite::AcEyesOn()) why = "the head camera is not at the AC's eyes (garage, menu, scene, loading)";
    else if (!r.player) why = "no player";
    else if (!r.chrCam || !m.Read(static_cast<uintptr_t>(r.chrCam + bridge::layout::kChrCamMode), &mode) || mode != bridge::layout::kChrCamModeFollow)
        why = "the camera rig is not in Follow (mode 0)";
    else {
        if (r.now - lastLife >= 100) {
            lastLife = r.now;
            bridge::Target me;
            alive = bridge::ReadTarget(m, t, r.player, &me) == bridge::TargetNo::None && !me.dead && me.loaded;
        }
        if (!alive) why = "the AC is not there, or down";
    }

    Inputs in;
    in.active = !*why;
    in.dt = dt;
    padsnapshot::Published pad;
    const bool padOk = xrinput::NewestPad(pad) && padsnapshot::Live(pad, r.now, 250);
    if (padOk) {
        in.stickX = pad.pad.rx / 32767.0f;
        in.stickY = pad.pad.ry / 32767.0f;
    }
    stereo::Pose ref;
    uint32_t gen = 0;
    float refYaw = 0;
    stereo::HeadSnapshot head;
    const bool headOk = camwrite::HeadReference(&ref, &gen, &refYaw) && xrstereo::ReadPose(&head) && head.valid;
    if (headOk) in.head = facelook::HeadLook(ref, head.head).pitch * kDeg;
    in.haveCam = r.camOk;
    if (r.camOk) in.cam = facelook::PitchOf(r.camFwd) * kDeg;
    in.locked = r.locked || (g_cfg.lockAny && r.target);
    in.pause = r.still || !padOk || !headOk;

    const bool moveOk = r.player && ReadMove(m, t, r.player, r.now, sec);
    static uint64_t ac = 0;
    if (r.player && r.player != ac) {
        ac = r.player;
        g_watch.Reset();  // another AC may boost at another speed
    }
    BoostIn b;
    b.ok = moveOk && in.active;
    b.button = padOk && (pad.pad.buttons & padmap::kLeftThumb) != 0;
    b.noFall = g_frame.noFall;
    b.speed = camwrite::Len(g_frame.real);
    b.side = r.camOk ? bodylock::Wrap(FwdYawDeg(g_frame.real) - FwdYawDeg(r.camFwd)) : 180.0f;
    const legs::Kind on = legs::Now();
    b.hovers = on == legs::Kind::Four || on == legs::Kind::Unknown;
    b.dt = r.still ? 0 : dt;
    const bool boost = g_watch.Tick(b);
    in.boost = boost;
    blade::ride::Boost(boost && !r.still, static_cast<uint32_t>(r.now));  // both hands feel it
    const float stick = g_ctl.Tick(g_cfg, in);
    pitchinject::Publish(stick, static_cast<uint32_t>(r.now));

    // ---- The log --------------------------------------------------------------------------------------------------------
    const float climb = ClimbDeg(g_frame.real);
    if (boost && !g_boostWas) {
        g_climb.Reset();
        g_steered = false;
        if (g_cfg.log)
            Log("boost: an assault boost (%s): the head %+.1f deg, the game's camera %+.1f%s", g_watch.byButton() ? "the button" : "by its flight", in.head, in.cam,
                !g_cfg.on ? "; only looking" : in.locked ? "; locked: the game's" : "");
    }
    if (boost && moveOk && g_watch.reached() && !r.still) g_climb.Step(in.cam, climb, g_frame.real.y, dt);
    if (stick != 0) g_steered = true;
    if (!boost && g_boostWas && g_cfg.log)
        Log("boost: over after %.1f s, %s (%s; its boosts hold %.0f m/s): it rose %+.0f m; the game's camera between %+.0f and %+.0f deg, the AC's way between %+.0f and %+.0f; it climbed %.2f deg for "
            "each degree of the camera (%.1f s of it tilted)%s; a full stick tilts %+.0f deg/s, %s",
            g_climb.seconds(), BoostWatch::EndText(g_watch.end()), legs::KindText(on), g_watch.own(), g_climb.rose(), g_climb.camLeast(), g_climb.camMost(), g_climb.least(), g_climb.most(), g_climb.share(), g_climb.tilted(),
            g_steered ? "" : "; not steered", g_ctl.measured() ? g_ctl.slope() : g_ctl.FullRate(), g_ctl.measured() ? "measured" : "assumed");
    g_boostWas = boost;
    if (g_ctl.limit() != g_limitWas) {
        g_limitWas = g_ctl.limit();
        static uint64_t lastLimit = 0;
        if (g_limitWas && g_cfg.log && r.now - lastLimit >= 1000) {
            lastLimit = r.now;
            Log("boost: the game's camera goes no further %s than %+.1f deg (asked: %+.1f)", g_limitWas > 0 ? "up" : "down", g_ctl.limitAt(), g_ctl.target());
        }
    }
    const State st = g_ctl.state();
    if (g_cfg.log && st == State::Off && g_cfg.on && g_why != why) Log("boost: waiting: %s", why);
    g_why = why;
    if (g_cfg.log && st != g_was && (st == State::Locked || st == State::Player) && boost) Log("boost: let go: %s", StateText(st));
    if (g_cfg.log && g_was == State::Back && st == State::Ready) Log("boost: the game's camera is back at %+.1f deg", in.cam);
    g_was = st;
    if (g_cfg.probe) {
        static uint64_t lastLine = 0;
        static uint32_t served = 0;
        if (r.now - lastLine >= (boost ? 250u : 1000u)) {
            lastLine = r.now;
            const uint32_t s = pitchinject::Served();
            Log("boost: probe: %s%s; head %+.1f, wanted %+.1f, the game's camera %+.1f deg (%+.0f deg/s); stick %+.2f, the player's (%+.2f, %+.2f); state %s; a full "
                "stick tilts %+.0f deg/s, %s; the AC %.0f m/s, up %+.1f m/s, climb %+.1f deg, %.0f deg beside the camera, no fall %d, movement %u%s; "
                "button %d; target %s; the game read it %u times",
                boost ? "BOOST" : "no boost", *why ? " (not in play)" : "", in.head, Wanted(g_cfg, in.head), in.cam, g_ctl.camRate(), stick, in.stickX, in.stickY,
                StateText(st), g_ctl.measured() ? g_ctl.slope() : g_ctl.FullRate(), g_ctl.measured() ? "measured" : "assumed", b.speed, g_frame.real.y,
                climb, b.side, g_frame.noFall ? 1 : 0, g_frame.state, moveOk ? "" : " (NOT read)", b.button ? 1 : 0,
                r.locked ? "held by the camera" : r.target ? "yes" : "no", s - served);
            served = s;
        }
    }
}

}  // namespace rv::booststeer
