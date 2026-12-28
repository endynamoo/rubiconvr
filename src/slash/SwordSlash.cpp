// The slash's live part (slash/SwordSlash.h). Where a slash is, is decided in slash/SlashStory.h, how it looks in
// slash/SlashShaders.h; both have a self-test. This file only carries values between the threads, like blade/BladeDraw.cpp.
//
// Locks: g_storyLock is held for a few microseconds of arithmetic. g_passLock is held by our slow thread while it makes or
// frees the Direct3D objects; the Present thread only TRIES it, and draws nothing when it is taken. Both eyes get the slash or
// neither.
#include "slash/SwordSlash.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

#include "blade/Blade.h"
#include "blade/BladeFile.h"
#include "blade/BladeHits.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "slash/SlashPass.h"

namespace rv::slash {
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
Slashes& TheStory() {  // under g_storyLock
    static Slashes& s = *new Slashes;
    return s;
}
SRWLOCK g_passLock = SRWLOCK_INIT;
SlashPass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static SlashPass& p = *new SlashPass;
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
std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_withDepth{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

// ---- The Present thread's own --------------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    Config config;
    Place place[kMostSlashes];
    int count = 0;
};
Picture g_picture;

void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Wanted& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(realdevice::Of(image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}

int PlacesOf(uint64_t frame, const Config& c, Place out[kMostSlashes]) {
    if (!camwrite::AcEyesOn()) return 0;  // a menu, the garage, a scene, the end of a sortie: at once
    const double now = Now();
    AcquireSRWLockExclusive(&g_storyLock);
    const int n = TheStory().Places(frame, now, c, out);
    ReleaseSRWLockExclusive(&g_storyLock);
    return n;
}

// What both of this frame's eyes get. False: nothing.
bool Prepare(const reload::view::EyeShot& e, SlashPass& pass) {
    Picture& p = g_picture;
    if (!g_config.Read(&p.config) || !p.config.picture) return false;
    // Made before the first slash, not at it: compiling takes a tenth of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready) Ask(e.image, d);
    p.count = PlacesOf(e.tag->recordOf, p.config, p.place);
    if (!p.count) return false;
    if (!ready) {
        Count(g_notReady);
        return false;
    }
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return false;
    }
    g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
    return true;
}

bool DrawOne(const reload::view::EyeShot& e, SlashPass& pass) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    blade::EyePicture to;
    to.image = e.image;
    to.eye = reload::MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = reload::LensFrom(e.depthA, e.depthB);
    to.timed = true;
    const char* why = "";
    if (e.depth && reload::Painter::DepthUsable(e.depth->GetDesc(), &why)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        Count(g_withDepth);
    }
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, g_picture.place, g_picture.count, g_picture.config);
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
            Log("sword slash: %s: nothing is drawn", has ? "off" : "rubiconvr_sword_slash.txt is gone");
        }
        return;
    }
    Log("sword slash: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; NOT UNDERSTOOD: ", p.errors.c_str());
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    SlashPass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("sword slash: the graphics device is gone: its picture's objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("sword slash: its picture's objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("sword slash: it can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // SlashPass said why; g_asked stays set: nobody asks again
            Log("sword slash: none will be drawn in this run");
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
        if (t.nothing) {
            Log("sword slash: a swing of %.0f m/s cut no plane: no slash", t.peak);
            continue;
        }
        if (!t.born) continue;
        Log("sword slash %u: %s %s, %.1f %.1f %.1f m right, up, ahead of the AC's place; its line falls %.0f degrees to the right%s; the tip went "
            "%.1f m at up to %.0f m/s, %.0f %% of it in one plane, %d frames",
            t.number, KindText(t.cut.kind), t.touched ? t.again ? "that has now touched something" : "that touched something" : "through the air",
            t.cut.centre.x, t.cut.centre.y, t.cut.centre.z, Falls(t.seen), t.seen.line.x < 0 ? " (cut from the right)" : "", t.cut.way, t.peak,
            t.cut.whole * 100, t.cut.samples);
    }
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half),
                   depth = take(g_withDepth);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    if (!eyes && !notReady && !behind && !failed) return;
    Log("sword slash: %.0f s: %u eyes drawn, %u hidden by the scene's depth; not ready %u, GPU behind %u, failed %u, ONE EYE ONLY %u; GPU %.3f ms for "
        "both eyes, %.0f us of Present's thread an eye",
        seconds, eyes, depth, notReady, behind, failed, half, 2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("sword slash");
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

void AfterSolve(const vrik::Solution& s) {
    if (!g_on.load(std::memory_order_acquire)) return;
    static Config c;  // this thread's own, and so are the next two
    static uint32_t seen = 0;
    static int seenArm = -1;
    if (!g_config.Read(&c)) return;
    FrameIn in;
    in.frame = s.frame;
    in.at = Now();
    in.swing.seat.at = s.acPos;
    in.placed = s.placed && camwrite::AcEyesOn() && camwrite::LastFacingYaw(&in.swing.seat.yaw) && std::isfinite(in.swing.seat.yaw);
    blade::Blade b;
    if (blade::Latest(&b) && b.arm < blade::kArms && GetTickCount64() - b.tickMs < 250) {
        in.swing.b = b;
        blade::hits::Seen hit;
        if (blade::hits::Latest(b.arm, &hit)) {
            in.swing.contact = seenArm == b.arm && hit.count != seen && GetTickCount64() - hit.tickMs < 250;
            in.swing.at = Of(hit.at);
            seen = hit.count;
            seenArm = b.arm;
        } else {
            seen = 0;
            seenArm = b.arm;
        }
    }
    AcquireSRWLockExclusive(&g_storyLock);
    const Told t = TheStory().Step(in, c);
    ReleaseSRWLockExclusive(&g_storyLock);
    if (t.born || t.nothing) Say(t);
}

bool Wants() { return g_on.load(std::memory_order_relaxed); }

void DrawEye(const reload::view::EyeShot& e) {
    const bool pair = e.right && g_picture.ok;  // the left eye has it
    if (!e.right) g_picture.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : !g_on.load(std::memory_order_acquire) || exiting::Quiet())) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        return;
    }
    const double t0 = Now();
    SlashPass& pass = ThePass();
    if (e.right || Prepare(e, pass)) {
        const bool drawn = DrawOne(e, pass);
        g_picture.ok = drawn && !e.right;
        Count(drawn ? g_eyes : e.right ? g_half : g_failed);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

int PlacesNow(uint64_t frame, Place out[kMostSlashes]) {
    Config c;
    if (!g_on.load(std::memory_order_acquire) || !g_config.Read(&c)) return 0;
    return PlacesOf(frame, c, out);
}

}  // namespace rv::slash
