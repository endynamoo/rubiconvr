// The sparks' live part (sparks/Sparks.h). What flies when is decided in sparks/SparkStory.h, how it looks in sparks/SparkShaders.h;
// both have a self-test. This file only carries values between the threads, like slash/SwordSlash.cpp.
//
// Locks: g_storyLock is held for some microseconds of arithmetic. g_passLock is held by our slow thread while it makes or frees the
// Direct3D objects; the Present thread only TRIES it, and draws nothing when it is taken. Both eyes get the sparks or neither.
#include "sparks/Sparks.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

#include "blade/Blade.h"
#include "blade/BladeFile.h"
#include "blade/BladeHits.h"
#include "blade/BladeRide.h"
#include "blade/KillSlowLive.h"
#include "body/BodyPose.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "sparks/SparkPass.h"

namespace rv::sparks {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 0.5;  // seconds the objects outlive the file

std::atomic<bool> g_started{false}, g_on{false};
NewestBox<Config> g_config;  // our slow thread writes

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
SRWLOCK g_storyLock = SRWLOCK_INIT;
Story& TheStory() {  // under g_storyLock
    static Story& s = *new Story;
    return s;
}
SRWLOCK g_passLock = SRWLOCK_INIT;
SparkPass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static SparkPass& p = *new SparkPass;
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
std::atomic<bool> g_asked{false};

// ---- For the log ------------------------------------------------------------------------------------------------------

// What the arms' thread has to say: our slow thread writes it.
constexpr uint32_t kTold = 16;
Told g_told[kTold];
std::atomic<uint32_t> g_toldPut{0}, g_toldGot{0};
void Say(const Told& t) {
    const uint32_t put = g_toldPut.load(std::memory_order_relaxed);
    if (put - g_toldGot.load(std::memory_order_acquire) >= kTold) return;
    g_told[put % kTold] = t;
    g_toldPut.store(put + 1, std::memory_order_release);
}
std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_withDepth{0}, g_answers{0}, g_most{0};
std::atomic<uint32_t> g_inEnemy{0}, g_inWorld{0};  // frames of the arms with the blade in something
std::atomic<uint32_t> g_thrown{0}, g_full{0}, g_touches{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

// ---- The Present thread's own --------------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    Config config;
    Shown shown;      // 130 KB: not on a stack of the game's
};
Picture& ThePicture() {
    static Picture& p = *new Picture;
    return p;
}

void Ask4(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Wanted& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(realdevice::Of(image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}

bool DepthOf(const reload::view::EyeShot& e) {
    const char* why = "";
    return e.depth && reload::Painter::DepthUsable(e.depth->GetDesc(), &why);
}

// What both of this frame's eyes get. False: nothing.
bool Prepare(const reload::view::EyeShot& e, SparkPass& pass) {
    Picture& p = ThePicture();
    if (!g_config.Read(&p.config)) return false;
    // Made before the first spark, not at it: compiling takes some tenths of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready) Ask4(e.image, d);
    if (!camwrite::AcEyesOn()) return false;  // a menu, the garage, a scene, the end of a sortie: at once
    static Answer answer;  // this thread's own
    const V3 right{e.tag->world[0], e.tag->world[1], e.tag->world[2]}, middle = V3{e.tag->world[12], e.tag->world[13], e.tag->world[14]} + right * (0.5f * e.tag->shift);
    const double now = Now();
    const bool depth = DepthOf(e);
    AcquireSRWLockExclusive(&g_storyLock);
    Story& story = TheStory();
    while (ready && pass.Take(&answer)) {
        story.Take(answer, p.config);
        Count(g_answers);
    }
    if (!depth) story.NoDepth(now);
    const bool any = story.Show(e.tag->recordOf, now, middle, p.config, &p.shown);
    ReleaseSRWLockExclusive(&g_storyLock);
    if (!any) return false;
    if (!ready) {
        Count(g_notReady);
        return false;
    }
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return false;
    }
    if (static_cast<uint32_t>(p.shown.count) > g_most.load(std::memory_order_relaxed)) g_most.store(static_cast<uint32_t>(p.shown.count), std::memory_order_relaxed);
    g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
    return true;
}

bool DrawOne(const reload::view::EyeShot& e, SparkPass& pass) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    const Picture& p = ThePicture();
    blade::EyePicture to;
    to.image = e.image;
    to.eye = reload::MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = reload::LensFrom(e.depthA, e.depthB);
    to.timed = true;
    if (DepthOf(e)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        if (p.shown.count || p.shown.lights) Count(g_withDepth);
    }
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, p.shown, p.config, !e.right);
}

// ---- Our thread -----------------------------------------------------------------------------------------------------------

std::wstring g_path;
std::string g_text;
bool g_hadFile = false;
double g_offAt = 0;
Config g_mine;

void PollFile() {
    std::string text;
    const bool has = blade::detail::ReadWhole(g_path, &text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = ParseConfig(text);
    g_mine = p.config;
    g_mine.on = has && p.config.on;
    g_config.Write(g_mine);
    const bool was = g_on.exchange(g_mine.on, std::memory_order_acq_rel);
    if (!g_mine.on) {
        if (was) {
            g_offAt = Now();
            AcquireSRWLockExclusive(&g_storyLock);
            TheStory().Reset();
            ReleaseSRWLockExclusive(&g_storyLock);
            Log("sparks: %s: nothing is drawn", has ? "off" : "rubiconvr_sparks.txt is gone");
        }
        return;
    }
    Log("sparks: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    SparkPass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    if (asked && on && !gaveUp) SparkPass::Compile();  // without the lock: it takes the longest
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("sparks: the graphics device is gone: their objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("sparks: their objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("sparks: they can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // SparkPass said why; g_asked stays set: nobody asks again
            Log("sparks: none will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Tell() {
    for (uint32_t got = g_toldGot.load(std::memory_order_relaxed); got != g_toldPut.load(std::memory_order_acquire); ++got) {
        const Told t = g_told[got % kTold];
        g_toldGot.store(got + 1, std::memory_order_release);
        if (!g_mine.log) continue;
        Log("sparks: %s%s, %.0f %% of a full hit, the blade at up to %.0f m/s: %d sparks from %.1f %.1f %.1f m right, up, ahead of the AC's place%s",
            t.killed ? "a KILL" : "a hit", t.stab ? " by a stab, out along the blade" : " by a cut", t.power * 100, t.speed, t.sparks, t.at.x, t.at.y, t.at.z,
            t.flash ? "" : ", without a flash (one was less than 0.4 s ago, or `flash off`)");
    }
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half), depth = take(g_withDepth),
                   answers = take(g_answers), most = take(g_most), inEnemy = take(g_inEnemy), inWorld = take(g_inWorld);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    static uint32_t thrownBefore = 0, fullBefore = 0, touchesBefore = 0;
    const uint32_t thrown = g_thrown.load(std::memory_order_relaxed), full = g_full.load(std::memory_order_relaxed), touches = g_touches.load(std::memory_order_relaxed);
    if (eyes || notReady || behind || failed)
        Log("sparks: %.0f s: %u eyes drawn, %u with the scene's depth, %u answers to where the blade is; %u new touches, in an enemy for %u frames, in the ground or a wall "
            "for %u; %u sparks thrown, up to %u at once, no room %u times; not ready %u, GPU behind %u, failed %u, ONE EYE ONLY %u; GPU %.3f ms for both eyes, %.0f us of "
            "Present's thread an eye",
            seconds, eyes, depth, answers, touches - touchesBefore, inEnemy, inWorld, thrown - thrownBefore, most, full - fullBefore, notReady, behind, failed, half,
            2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
    thrownBefore = thrown;
    fullBefore = full;
    touchesBefore = touches;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("sparks");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        PollFile();
        if (!exiting::Quiet()) Keep();
        Tell();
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
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_path = path;
    const size_t cut = g_path.find_last_of(L"\\/");
    g_path.resize(cut == std::wstring::npos ? 0 : cut + 1);
    g_path += kFile;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void AfterSolve(const vrik::Solution& s, const int bones[blade::kArms][3]) {
    if (!g_on.load(std::memory_order_acquire)) return;
    static Config c;  // this thread's own, and so are the next
    static uint32_t seen = 0;
    static bool killed = false;
    static int seenArm = -1;
    if (!g_config.Read(&c)) return;
    const uint64_t tick = GetTickCount64();
    FrameIn in;
    in.frame = s.frame;
    in.at = Now();
    in.speed = blade::slow::WorldSpeed();
    in.seat.at = s.acPos;
    in.placed = s.placed && camwrite::AcEyesOn() && camwrite::LastFacingYaw(&in.seat.yaw) && std::isfinite(in.seat.yaw);
    blade::Blade b;
    int arm = -1;
    if (blade::Latest(&b) && b.arm < blade::kArms && tick - b.tickMs < 250) {
        in.b = b;
        arm = b.arm;
        blade::hits::Seen hit;
        const bool has = blade::hits::Latest(arm, &hit);
        if (has && seenArm == arm && tick - hit.tickMs < 250) {
            in.killed = hit.killed && (hit.count != seen || !killed);
            in.hit = hit.count != seen;
            in.share = hit.share;
            in.hitAt = V3{hit.at.x, hit.at.y, hit.at.z};
            in.hitIn = V3{hit.in.x, hit.in.y, hit.in.z};
            in.contact = hit.contact;
            in.pierced = hit.stab;
            in.hitWay = V3{hit.way.x, hit.way.y, hit.way.z};
        }
        seen = has ? hit.count : 0;
        killed = has && hit.killed;
        seenArm = arm;
        blade::hits::Touch touch;
        if (blade::hits::Touching(arm, &touch) && tick - touch.tickMs < 60) {
            in.touching = true;
            in.touchIn = V3{touch.in.x, touch.in.y, touch.in.z};
        }
    }
    // The AC's own arms, and what the other one holds.
    const body::Xf ac = body::FromQs({s.acPos, s.acTurn, V3{1, 1, 1}});
    for (int i = 0; i < blade::kArms && in.placed; ++i) {
        const int *k = bones[i], n = std::min(s.bones, vrik::kMostBones);
        if (k[0] < 0 || k[1] < 0 || k[2] < 0 || k[0] >= n || k[1] >= n || k[2] >= n) continue;
        const V3 shoulder = body::Apply(ac, s.solved[k[0]].t), elbow = body::Apply(ac, s.solved[k[1]].t), wrist = body::Apply(ac, s.solved[k[2]].t);
        in.own[in.owns++] = {shoulder, elbow, 1.0f};
        // The sword lies along its own forearm: of that arm only what is behind the hand counts. The other holds a gun of some metres.
        if (i == arm) in.own[in.owns++] = {elbow, elbow + (wrist - elbow) * 0.8f, 0.8f};
        else in.own[in.owns++] = {elbow, wrist + UnitOr(wrist - elbow, {0, 0, 1}) * 4.0f, 1.1f};
    }
    AcquireSRWLockExclusive(&g_storyLock);
    Story& story = TheStory();
    const Told t = story.Step(in, c);
    bool enemy = false;
    const float grind = story.Grind(in.at, &enemy);
    g_thrown.store(story.Thrown(), std::memory_order_relaxed);
    g_full.store(story.Full(), std::memory_order_relaxed);
    g_touches.store(story.Touches(), std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_storyLock);
    if (grind > 0) {
        Count(enemy ? g_inEnemy : g_inWorld);
        if (c.grind > 0) blade::ride::Grind(std::min(grind * c.grind, 1.0f), static_cast<uint32_t>(tick));
    }
    if (t.burst) Say(t);
}

bool Wants() { return g_on.load(std::memory_order_relaxed); }

void DrawEye(const reload::view::EyeShot& e) {
    if (!g_on.load(std::memory_order_acquire) && !e.right) return;  // off: one look
    Picture& p = ThePicture();
    const bool pair = e.right && p.ok;  // the left eye has it
    if (!e.right) p.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : exiting::Quiet())) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        return;
    }
    const double t0 = Now();
    SparkPass& pass = ThePass();
    if (e.right || Prepare(e, pass)) {
        const bool drawn = DrawOne(e, pass);
        p.ok = drawn && !e.right;
        if (!drawn) Count(e.right ? g_half : g_failed);
        else if (p.shown.count || p.shown.lights) Count(g_eyes);  // not when it was only asked where the blade is
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace rv::sparks
