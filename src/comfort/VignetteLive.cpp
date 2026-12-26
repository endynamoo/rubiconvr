// The closing view's live part (comfort/VignetteLive.h). What is dark when is decided in comfort/VignetteStory.h and VignetteShape.h; both have a
// self-test. This file only carries values between the threads, like slash/SwordSlash.cpp.
//
// Locks: g_passLock is held by our slow thread while it makes or frees the Direct3D objects; the Present thread only TRIES it, and draws nothing
// when it is taken. Both eyes get the same or neither.
#include "comfort/VignetteLive.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

#include "comfort/VignettePass.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "upscale/StereoUpscale.h"
#include "xr/XrStereo.h"

namespace rv::comfort {

// comfort/MotionLive.cpp
bool LatestMotion(Motion* out);
bool LatestConfig(Config* out);

namespace view {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 0.5;        // seconds the objects outlive the words
constexpr double kLookEvery = 0.25;  // between two looks at the picture's colours

std::atomic<bool> g_started{false}, g_on{false}, g_busy{false};
std::atomic<uint64_t> g_asked{0};    // a blink: GetTickCount64 << 16 | its strength; the strongest since the last picture
constexpr uint64_t kAskFresh = 100;  // milliseconds: one asked for while no picture came is not made up for later
std::atomic<float> g_limit{0};       // degrees, for the log

// Past this many degrees to a side both eyes are black now, and stay so: not worth a pixel (0: there is no such place).
void GiveUp(float degrees) {
    g_limit.store(degrees, std::memory_order_relaxed);
    upscale::eyes::SetSideLimit(degrees * kDeg);
}

double Now() {
    static const double perTick = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * perTick;
}

// Never destroyed: the game's threads may outlive this DLL's end.
SRWLOCK g_passLock = SRWLOCK_INIT;
VignettePass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static VignettePass& p = *new VignettePass;
    return p;
}

struct Wanted {
    ComPtr<ID3D12Device> device;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0;
};
Wanted& TheWanted() {
    static Wanted& w = *new Wanted;
    return w;
}
std::atomic<bool> g_make{false};

bool Any(const Config& c) { return c.on && (c.vignette > 0 || c.narrow > 0 || c.blink); }

// ---- For the log ------------------------------------------------------------------------------------------------------------------------------

std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_blinks{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0};
std::atomic<float> g_most{0}, g_halfDeg{0};
std::atomic<uint32_t> g_tone{0};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

// ---- The Present thread's own --------------------------------------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    Look look;
    Story story;
    Rgb mean;
    bool haveMean = false;
    double looked = -1;
};
Picture& ThePicture() {
    static Picture& p = *new Picture;
    return p;
}

void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_make.load(std::memory_order_acquire)) return;
    Wanted& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(image->GetDevice(IID_PPV_ARGS(w.device.ReleaseAndGetAddressOf())))) g_make.store(true, std::memory_order_release);
}

// The headset's own edge to the outside, degrees: the wider of the two eyes'.
float HeadsetHalf() {
    static float half = 54;  // a Quest 3's, until the headset has said its own
    stereo::HeadSnapshot s;
    if (xrstereo::ReadPose(&s)) {
        const float a = std::max(-s.eye[0].fov.angleLeft, s.eye[1].fov.angleRight) / kDeg;
        if (a > 25 && a < 85) half = a;
    }
    return half;
}

// What both of this frame's eyes get. False: nothing is drawn.
bool Prepare(const reload::view::EyeShot& e, VignettePass& pass, bool* look) {
    Picture& p = ThePicture();
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    if (!pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height)) {
        GiveUp(0);
        Ask(e.image, d);
        Count(g_notReady);
        return false;
    }
    Config c;
    if (!LatestConfig(&c)) c = Config{};
    Motion m;
    const bool measured = LatestMotion(&m) && GetTickCount64() - m.tickMs < 250;
    In in;
    in.now = Now();
    in.play = camwrite::AcEyesOn();
    in.motion = measured ? &m : nullptr;
    in.half = HeadsetHalf();
    in.world = e.tag->world;
    const uint64_t asked = g_asked.exchange(0, std::memory_order_acq_rel);
    if (asked && GetTickCount64() - (asked >> 16) < kAskFresh) in.asked = static_cast<float>(asked & 0xFFFF) / 65535.0f * c.blinkDark;
    in.tint = static_cast<Tint>(std::min<uint8_t>(c.tint, 2));
    in.blink.hold = c.blinkHold * 0.001f;
    if (pass.Mean(&p.mean)) p.haveMean = true;
    in.mean = p.mean;
    in.haveMean = p.haveMean;
    p.look = p.story.Step(c, in);
    if (in.asked > 0 && p.look.blink > 0) Count(g_blinks);
    g_busy.store(p.story.Busy(), std::memory_order_relaxed);
    g_halfDeg.store(in.half, std::memory_order_relaxed);
    if (p.story.Amount() > g_most.load(std::memory_order_relaxed)) g_most.store(p.story.Amount(), std::memory_order_relaxed);
    auto byte = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f); };
    g_tone.store(byte(p.look.edge[0]) << 16 | byte(p.look.edge[1]) << 8 | byte(p.look.edge[2]), std::memory_order_relaxed);
    // The colours: also before the edges first close, so that they come in the right tone.
    *look = in.play && in.tint == Tint::Picture && in.now - p.looked >= kLookEvery;
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return false;
    }
    if (*look) p.looked = in.now;
    g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
    // Only now: a picture that shows the dark sides is on its way.
    GiveUp(p.story.Limit());
    return p.look.Any() || *look;
}

bool DrawOne(const reload::view::EyeShot& e, VignettePass& pass, bool look) {
    Eye to;
    to.image = e.image;
    to.tanH = std::tan(e.tag->view.fov.angleRight);
    to.tanV = std::tan(e.tag->view.fov.angleUp);
    to.look = look;
    if (!(to.tanH > 0.05f && to.tanH < 20.0f && to.tanV > 0.05f && to.tanV < 20.0f)) return false;
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, ThePicture().look);
}

// ---- Our thread ---------------------------------------------------------------------------------------------------------------------------------

Config g_mine;
bool g_had = false;
double g_offAt = 0;

void PollWords() {
    Config c;
    if (!LatestConfig(&c)) c = Config{};
    const bool want = Any(c);
    // What is on its way out goes first; while no picture comes it has all the time.
    const bool on = want || (g_on.load(std::memory_order_relaxed) && g_busy.load(std::memory_order_relaxed) && camwrite::AcEyesOn());
    if (!want) GiveUp(0);
    if (g_on.exchange(on, std::memory_order_acq_rel) && !on) {
        g_offAt = Now();
        g_busy.store(false, std::memory_order_relaxed);
    }
    if (want == g_had && (!want || (c.vignette == g_mine.vignette && c.shape == g_mine.shape && c.narrow == g_mine.narrow && c.blink == g_mine.blink &&
                                    c.tint == g_mine.tint && c.blinkHold == g_mine.blinkHold && c.blinkDark == g_mine.blinkDark)))
        return;
    g_had = want;
    g_mine = c;
    if (!want) {
        Log("comfort view: off: nothing is drawn");
        return;
    }
    static const char* const kStrengths[] = {"off", "light", "medium", "strong"};
    static const char* const kShapes[] = {"round", "sides", "floor"};
    static const char* const kTints[] = {"the picture's own, dim", "grey", "black"};
    const float half = g_halfDeg.load(std::memory_order_relaxed) > 0 ? g_halfDeg.load(std::memory_order_relaxed) : 54.0f;
    const Narrowed n = c.narrow > 0 ? NarrowAt(Narrower::Target(c.narrow, half)) : Narrowed{half, half, half};
    Log("comfort view: vignette %s, shape %s; narrow %.0f: always clear to %.0f degrees a side, closed at %.0f; blink %s (held %.0f ms, times %.2f as dark); "
        "its colour: %s",
        kStrengths[std::clamp(c.vignette, 0, 3)], kShapes[std::min<int>(static_cast<int>(c.shape), 2)], c.narrow, n.clear, n.closed, c.blink ? "on" : "off", c.blinkHold,
        c.blinkDark, kTints[std::min<int>(c.tint, 2)]);
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_make.load(std::memory_order_acquire);
    VignettePass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("comfort view: the graphics device is gone: its objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("comfort view: its objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("comfort view: it can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), (Now() - t0) * 1000);
            g_make.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // VignettePass said why; g_make stays set: nobody asks again
            Log("comfort view: none will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted{};
        g_make.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half), blinks = take(g_blinks);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    const float most = g_most.exchange(0, std::memory_order_relaxed);
    if (!eyes && !behind && !failed) return;
    Log("comfort view: %.0f s: %u eyes drawn, closed by up to %.0f %%, %u blinks, colour %06X, sides given up past %.0f degrees; not ready %u, GPU behind %u, failed "
        "%u, ONE EYE ONLY %u; GPU %.3f ms for both eyes, %.0f us of Present's thread an eye",
        seconds, eyes, most * 100, blinks, g_tone.load(std::memory_order_relaxed), g_limit.load(std::memory_order_relaxed), notReady, behind, failed, half,
        2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("comfort view");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        PollWords();
        if (!exiting::Quiet()) Keep();
        const double now = Now();
        if (now - lastReport >= 5.0) {
            Report(now - lastReport);
            lastReport = now;
        }
        Sleep(250);
    }
    return 0;
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

bool Wants() { return g_on.load(std::memory_order_relaxed); }

void DrawEye(const reload::view::EyeShot& e) {
    if (!g_on.load(std::memory_order_acquire)) return;
    Picture& p = ThePicture();
    const bool pair = e.right && p.ok;  // the left eye has it
    if (!e.right) p.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : exiting::Quiet())) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        return;
    }
    const double t0 = Now();
    VignettePass& pass = ThePass();
    bool look = false;
    if (e.right || Prepare(e, pass, &look)) {
        const bool drawn = DrawOne(e, pass, look);
        p.ok = drawn && !e.right && p.look.Any();
        if (!drawn) Count(e.right ? g_half : g_failed);
        else if (p.look.Any()) Count(g_eyes);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace view

void Blink(float strength) {
    if (!view::g_on.load(std::memory_order_relaxed) || !(strength > 0)) return;
    const uint64_t now = GetTickCount64(), much = static_cast<uint64_t>(std::min(strength, 1.0f) * 65535.0f);
    uint64_t was = view::g_asked.load(std::memory_order_relaxed);
    for (;;) {
        const uint64_t had = now - (was >> 16) < view::kAskFresh ? was & 0xFFFF : 0;
        if (view::g_asked.compare_exchange_weak(was, now << 16 | std::max(had, much), std::memory_order_acq_rel)) return;
    }
}

}  // namespace rv::comfort
