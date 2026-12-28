// The explosion's live part (boom/Boom.h). What happens when is decided in boom/BoomStory.h, how it looks in boom/BoomShaders.h; both have a
// self-test. This file only carries values between the threads, like sparks/Sparks.cpp.
//
// Locks: g_passLock is held by our slow thread while it makes or frees the Direct3D objects; the Present thread only TRIES it, and draws
// nothing when it is taken. The story belongs to the Present thread alone. Both eyes get the explosion or neither.
#include "boom/Boom.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#include "blade/KillSlowLive.h"
#include "boom/BoomDeath.h"
#include "boom/BoomPass.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "common/Switches.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "wreck/DeathWatchLive.h"
#include "wreck/GroundTrail.h"

namespace rv::boom {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 0.5;   // seconds the objects outlive the file
constexpr double kStale = 0.5;  // a blast that waited so long for a picture (a loading screen lay between) is not shown any more

std::atomic<bool> g_started{false}, g_on{false};
std::atomic<float> g_after{1.1f};
NewestBox<Config> g_config;  // our slow thread writes
struct Posted {
    Blast b;
    double at = 0;
};
DropBox<Posted, 32> g_blasts;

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
BoomPass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static BoomPass& p = *new BoomPass;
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

// What the Present thread has to say: our slow thread writes it.
constexpr uint32_t kTold = 16;
Told g_told[kTold];
std::atomic<uint32_t> g_toldPut{0}, g_toldGot{0};
void Say(const Told& t) {
    const uint32_t put = g_toldPut.load(std::memory_order_relaxed);
    if (put - g_toldGot.load(std::memory_order_acquire) >= kTold) return;
    g_told[put % kTold] = t;
    g_toldPut.store(put + 1, std::memory_order_release);
}
std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_withDepth{0}, g_coarse{0}, g_most{0}, g_splinters{0}, g_full{0}, g_lost{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0}, g_gpuWorst{0};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }
void Most(std::atomic<uint32_t>& a, uint32_t v) {
    if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed);
}

// ---- The Present thread's own --------------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    Story story;
    Config config;
    Shown shown;      // 100 KB: not on a stack of the game's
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
bool Prepare(const reload::view::EyeShot& e, BoomPass& pass) {
    Picture& p = ThePicture();
    if (!g_config.Read(&p.config)) return false;
    // Made before the first explosion, not at it: compiling takes some tenths of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready) Ask4(e.image, d);
    Posted got;
    if (!p.config.on || !camwrite::AcEyesOn()) {  // a menu, the garage, a scene, the end of a sortie: gone at once
        while (g_blasts.Take(&got)) {}
        p.story.Reset();
        return false;
    }
    const V3 right{e.tag->world[0], e.tag->world[1], e.tag->world[2]};
    StepIn in;
    in.now = Now();
    in.eye = V3{e.tag->world[12], e.tag->world[13], e.tag->world[14]} + right * (0.5f * e.tag->shift);
    if (!Finite(in.eye)) return false;
    in.ahead = {e.tag->world[8], e.tag->world[9], e.tag->world[10]};
    in.speed = camwrite::GameCameraQuiet() ? 0.0f : blade::slow::WorldSpeed();  // in the pause menu the world stands still, and so does this
    if (camwrite::DrawnEye eye; p.config.test != Test::No && camwrite::LastDrawnEye(&eye) && Finite(eye.at.t)) in.floor = eye.at.t.y;  // under the AC's own feet
    p.story.Step(in, p.config);
    while (g_blasts.Take(&got)) {
        if (in.now - got.at > kStale) continue;
        p.story.Go(got.b, p.config);
    }
    for (int i = 0; i < p.story.News(); ++i) Say(p.story.New(i));
    g_full.store(p.story.Full(), std::memory_order_relaxed);
    if (!p.story.Show(in.eye, p.config, &p.shown)) return false;
    if (!ready) {
        Count(g_notReady);
        return false;
    }
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return false;
    }
    Most(g_most, static_cast<uint32_t>(p.shown.balls));
    Most(g_splinters, static_cast<uint32_t>(p.shown.splinters));
    const double ms = pass.GpuMs();
    g_gpuMs.store(ms, std::memory_order_relaxed);
    if (ms > g_gpuWorst.load(std::memory_order_relaxed)) g_gpuWorst.store(ms, std::memory_order_relaxed);
    return true;
}

bool DrawOne(const reload::view::EyeShot& e, BoomPass& pass) {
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
        Count(g_withDepth);
    }
    if (p.shown.halved) Count(g_coarse);
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, p.shown);
}

// ---- Who died (the word `deaths`) ------------------------------------------------------------------------------------------

float FloorOf(const wreck::Death& d) {
    if (!d.flying) return d.place.y;
    wreck::GroundPatch patch;  // its feet say nothing: where anybody stood near
    wreck::deaths::GroundNear(d.place, 60, &patch.at);
    float height = 0;
    wreck::V3 normal;
    return patch.Under({0, 0, 0}, &height, &normal) ? d.place.y + height : kNoFloor;
}
// On the watch's own thread.
void Died(const wreck::Death& d) {
    Blast b[2];
    for (int i = 0, n = OfDeath(d, g_after.load(std::memory_order_relaxed), FloorOf(d), b); i < n; ++i) Burst(b[i]);
}

// ---- Our thread -----------------------------------------------------------------------------------------------------------

std::wstring g_path;
std::string g_text;
bool g_hadFile = false, g_listens = false;
double g_offAt = 0;
Config g_mine;

void PollFile() {
    std::string text;
    const bool has = switches::Read(g_path, &text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = ParseConfig(text);
    g_mine = p.config;
    g_mine.on = has && p.config.on;
    g_config.Write(g_mine);
    g_after.store(g_mine.after, std::memory_order_relaxed);
    const bool was = g_on.exchange(g_mine.on, std::memory_order_acq_rel), listen = g_mine.on && g_mine.deaths;
    if (listen != g_listens) {  // only what this word has set is taken back
        g_listens = listen;
        wreck::deaths::Listen(listen ? wreck::deaths::Listener{&Died, nullptr} : wreck::deaths::Listener{});
        wreck::deaths::Want(listen);
    }
    if (!g_mine.on) {
        if (was) {
            g_offAt = Now();
            Log("boom: %s: nothing is drawn", has ? "off" : "rubiconvr_boom.txt is gone");
        }
        return;
    }
    Log("boom: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    BoomPass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    if (asked && on && !gaveUp) BoomPass::Compile();  // without the lock: it takes the longest
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("boom: the graphics device is gone: its objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("boom: its objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("boom: it can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // BoomPass said why; g_asked stays set: nobody asks again
            Log("boom: none will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Tell() {
    static constexpr const char* kWhat[] = {"SHOT DEAD", "CUT", "STABBED", "GIVES WAY"};
    for (uint32_t got = g_toldGot.load(std::memory_order_relaxed); got != g_toldPut.load(std::memory_order_acquire); ++got) {
        const Told t = g_told[got % kTold];
        g_toldGot.store(got + 1, std::memory_order_release);
        if (!g_mine.log) continue;
        Log("boom: %s, %.0f m away: %.1f m large, %d splinters, %s, %s; %d burn or wait now", kWhat[static_cast<int>(t.kind) & 3], t.away, t.size, t.splinters,
            t.flash ? "with a flash" : "without a flash", t.ring ? "dust along the ground" : "no dust", t.alive);
    }
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half), depth = take(g_withDepth), coarse = take(g_coarse),
                   most = take(g_most), splinters = take(g_splinters), lost = take(g_lost);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    const double worst = g_gpuWorst.exchange(0, std::memory_order_relaxed);
    static uint32_t fullBefore = 0;
    const uint32_t full = g_full.load(std::memory_order_relaxed);
    if (eyes || notReady || behind || failed || lost)
        Log("boom: %.0f s: %u eyes drawn, %u with the scene's depth, %u of them coarse; up to %u fires and %u splinters at once, no room %u times, %u blasts lost; not ready %u, GPU behind %u, "
            "failed %u, ONE EYE ONLY %u; GPU %.3f ms for both eyes, %.3f at the most, %.0f us of Present's thread an eye",
            seconds, eyes, depth, coarse, most, splinters, full - fullBefore, lost, notReady, behind, failed, half, 2 * g_gpuMs.load(std::memory_order_relaxed), 2 * worst,
            eyes ? static_cast<double>(us) / eyes : 0.0);
    fullBefore = full;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("boom");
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

bool Burst(const Blast& b) {
    if (!g_on.load(std::memory_order_acquire)) return false;
    if (g_blasts.Put({b, Now()})) return true;
    Count(g_lost);
    return false;
}

void ShotDown(const wreck::Death& d) {
    if (d.by != wreck::By::Gun || !g_on.load(std::memory_order_acquire)) return;
    Blast b[2];
    if (OfDeath(d, -1, FloorOf(d), b) > 0) Burst(b[0]);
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
    BoomPass& pass = ThePass();
    if (e.right || Prepare(e, pass)) {
        const bool drawn = DrawOne(e, pass);
        p.ok = drawn && !e.right;
        Count(drawn ? g_eyes : e.right ? g_half : g_failed);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace rv::boom
