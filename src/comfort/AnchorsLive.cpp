// The anchors' live part (comfort/AnchorsLive.h). When and where they are is decided in comfort/AnchorsFlow.h, how they look in AnchorsShape.h and
// AnchorsShaders.h; all have a self-test. This file only carries values between the threads, like slash/SwordSlash.cpp.
//
// Lock: g_passLock is held by our slow thread while it makes or frees the Direct3D objects; the Present thread only TRIES it, and draws nothing when it is
// taken. Both eyes get them or neither.
#include "comfort/AnchorsLive.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <utility>

#include "body/AcEyes.h"
#include "comfort/AnchorsPass.h"
#include "comfort/MotionLive.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"

namespace rv::comfort::anchors {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 1.0;  // seconds the objects outlive the words
constexpr int kLightEvery = 6;  // frames between two looks at the light

std::atomic<bool> g_started{false}, g_on{false};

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
AnchorsPass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static AnchorsPass& p = *new AnchorsPass;
    return p;
}

struct Wanted_ {
    ComPtr<ID3D12Device> device;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0;
};
Wanted_& TheWanted() {
    static Wanted_& w = *new Wanted_;
    return w;
}
std::atomic<bool> g_asked{false};

// ---- For the log ------------------------------------------------------------------------------------------------------

std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_withDepth{0}, g_seats{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0};
std::atomic<uint32_t> g_seen{0};  // bit 0 cockpit, 1 crosses, 2 horizon, 3 visor
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

// ---- The Present thread's own --------------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    Levels levels;
    stereo::Pose seat, reference;
    float turned = 0;
};
Picture g_picture;
Flow g_flow;
Daylight g_light, g_lightTo;
bool g_haveLight = false;
int g_sinceLight = kLightEvery;
double g_lastAt = 0;

void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Wanted_& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(realdevice::Of(image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}

// What both of this frame's eyes get. False: nothing.
bool Prepare(const reload::view::EyeShot& e, AnchorsPass& pass) {
    Picture& p = g_picture;
    // Made as soon as there is a picture, not when the first of them is seen: compiling takes some tenths of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready) Ask(e.image, d);

    FrameIn in;
    in.at = Now();
    in.nowMs = GetTickCount64();
    uint32_t generation = 0;
    float yaw = 0;
    in.play = camwrite::AcEyesOn() && e.tag->native && camwrite::HeadReference(&in.reference, &generation, &yaw);
    in.still = camwrite::GameCameraQuiet();
    in.haveMotion = LatestMotion(&in.motion);
    LatestConfig(&in.config);
    in.generation = generation;
    const acEyes::HeadTurn turn = acEyes::TurnsAfterHead();
    in.follow = {turn.on, turn.start, turn.done};
    const float scale = camwrite::EyeScale();
    // The head this picture was drawn for: between its eyes, back from the scale into the pilot's own metres.
    const stereo::Pose& left = e.tag->view.pose;
    const stereo::Vec3 middle = stereo::Add(left.p, stereo::Rotate(left.q, {0.5f * e.tag->shift, 0, 0}));
    in.head = {left.q, scale > 0.01f ? stereo::Add(in.reference.p, stereo::Scale(stereo::Sub(middle, in.reference.p), 1 / scale)) : middle};
    const stereo::Vec3 was = g_flow.Where().At().p;
    p.levels = g_flow.Step(in);
    p.seat = g_flow.Where().At();
    p.turned = g_flow.Where().Turned();
    p.reference = in.reference;
    if (stereo::Length(stereo::Sub(was, p.seat.p)) > 0.01f) Count(g_seats);
    if (!p.levels.Any()) return false;
    if (!ready) {
        Count(g_notReady);
        return false;
    }
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return false;
    }
    g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
    if (pass.TakeLight(&g_lightTo)) {
        if (!g_haveLight) g_light = g_lightTo;
        g_haveLight = true;
    }
    const float dt = static_cast<float>(in.at - g_lastAt);
    g_lastAt = in.at;
    if (g_haveLight) Ease(&g_light, g_lightTo, dt > 0 && dt < 0.5f ? 1 - std::exp(-dt / 0.35f) : 1.0f);  // a flash outside does not flash in here
    return true;
}

bool DrawOne(const reload::view::EyeShot& e, AnchorsPass& pass) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    EyePicture to;
    to.image = e.image;
    to.eye.left = e.tag->view.pose;
    to.eye.shift = e.right ? e.shift : 0.0f;
    to.eye.apart = e.tag->shift;
    to.eye.p00 = 1 / h;
    to.eye.p11 = 1 / v;
    to.eye.scale = camwrite::EyeScale();
    to.seat = g_picture.seat;
    to.turned = g_picture.turned;
    to.reference = g_picture.reference;
    to.levels = g_picture.levels;
    to.light = g_light;
    const reload::DepthLens lens = reload::LensFrom(e.depthA, e.depthB);
    to.depthA = lens.a;
    to.depthB = lens.b;
    to.timed = true;
    to.readLight = !e.right && (to.levels.cockpit > 0 || to.levels.visor > 0) && ++g_sinceLight >= kLightEvery;
    if (to.readLight) g_sinceLight = 0;
    const char* why = "";
    if (e.depth && reload::Painter::DepthUsable(e.depth->GetDesc(), &why)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        Count(g_withDepth);
    }
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to);
}

// ---- Our thread -----------------------------------------------------------------------------------------------------------

double g_offAt = 0;

void Look() {
    Config c;
    LatestConfig(&c);
    const bool asked = c.on && (c.around != Around::None || c.crosses || c.horizon), was = g_on.load(std::memory_order_relaxed);
    if (asked) g_offAt = Now();
    const bool on = asked || (was && Now() - g_offAt < 2 * kFade);  // they go out softly
    g_on.store(on, std::memory_order_release);
    if (was && !on) {
        Log("comfort: anchors: off");
    } else if (on && !was) {
        Log("comfort: anchors: on (what stands still with the pilot; the words are above)");
    }
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    AnchorsPass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    // Compiled before the lock is taken: the Present thread must not find it held for that long.
    if (asked && on && !gaveUp) AnchorsPass::Compile();
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("comfort: anchors: the graphics device is gone: their objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("comfort: anchors: their objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted_ w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("comfort: anchors: they can be drawn: %ux%u, format %d, the cockpit's %d faces, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), pass.Faces(),
                (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // AnchorsPass said why; g_asked stays set: nobody asks again
            Log("comfort: anchors: none will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted_{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half), depth = take(g_withDepth), seats = take(g_seats),
                   seen = take(g_seen);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    if (!eyes && !notReady && !behind && !failed) return;
    Log("comfort: anchors: %.0f s: %u eyes drawn (%s%s%s%s), %u against the scene's depth; the seat taken anew %u; not ready %u, GPU behind %u, failed %u, ONE EYE ONLY %u; GPU %.3f ms for both "
        "eyes, %.0f us of Present's thread an eye",
        seconds, eyes, seen & 1 ? " cockpit" : "", seen & 2 ? " crosses" : "", seen & 4 ? " horizon" : "", seen & 8 ? " visor" : "", depth, seats, notReady, behind, failed, half,
        2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("comfort anchors");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        Look();
        if (!exiting::Quiet()) Keep();
        const double now = Now();
        if (now - lastReport >= 10.0) {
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
    const bool pair = e.right && g_picture.ok;  // the left eye has it
    if (!e.right) g_picture.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : exiting::Quiet() || !g_on.load(std::memory_order_acquire))) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        return;
    }
    const double t0 = Now();
    AnchorsPass& pass = ThePass();
    if (e.right || Prepare(e, pass)) {
        const bool drawn = DrawOne(e, pass);
        g_picture.ok = drawn && !e.right;
        Count(drawn ? g_eyes : e.right ? g_half : g_failed);
        const Levels& l = g_picture.levels;
        if (drawn) g_seen.fetch_or((l.cockpit > 0 ? 1u : 0u) | (l.crosses > 0 ? 2u : 0u) | (l.horizon > 0 ? 4u : 0u) | (l.visor > 0 ? 8u : 0u), std::memory_order_relaxed);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace rv::comfort::anchors
