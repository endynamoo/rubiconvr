// The signs' live part (reload/SignLive.h). What they say and when is decided in reload/SignFlow.h, where they stand in reload/SignPlace.h, how
// they look in reload/SignShaders.h; all have a self-test. This file only carries values between the threads, like sparks/Sparks.cpp.
//
// No lock on the arms' thread: what it says goes through boxes with one writer. g_passLock is held by our slow thread while it makes or frees the
// Direct3D objects; the Present thread only TRIES it, and draws nothing when it is taken. Both eyes get the signs or neither.
#include "reload/SignLive.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <string>
#include <utility>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "common/Switches.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "reload/SignFlow.h"
#include "reload/SignPass.h"
#include "reload/SignPlace.h"
#include "reload/WellMath.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "xr/StereoPose.h"

namespace rv::reload::sign {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 1.0;       // seconds the objects outlive the file
constexpr uint64_t kRunsMs = 1000;  // the hands spoke this long ago: a sign may come any moment

std::atomic<bool> g_started{false}, g_on{false};
std::atomic<bool> g_wants{false};  // ... and the hands speak, or `test`
NewestBox<Config> g_config;        // our slow thread writes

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

// ---- From the arms' thread ------------------------------------------------------------------------------------------------

NewestBox<Says> g_says;
std::atomic<uint64_t> g_saidAt{0};

// Both guns of one frame, on the AC of that frame: at boost speed it moves 0.7 m a frame.
struct Guns {
    uint64_t frame = 0;
    bool placed = false;
    V3 pos;
    stereo::Quat turn;
    GunAt gun[kArms];  // in the AC's own space
};
constexpr int kFrames = 16, kFramesBack = 4;  // as reload/MagScene.h's
stereo::SeqBox<Guns> g_guns[kFrames];

bool GunsOf(uint64_t frame, Guns* out) {
    for (int back = 0; back <= kFramesBack && frame > static_cast<uint64_t>(back); ++back) {
        const uint64_t f = frame - static_cast<uint64_t>(back);
        if (g_guns[f % kFrames].Read(out, 4) && out->frame == f) return out->placed;
    }
    return false;
}

// ---- The Present thread's own ------------------------------------------------------------------------------------------------

// Never destroyed: the game's threads may outlive this DLL's end.
SRWLOCK g_passLock = SRWLOCK_INIT;
SignPass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static SignPass& p = *new SignPass;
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

struct Picture_ {
    bool ok = false;  // the left eye has it: the right one gets the same
    Sign sign[kArms];
    float bright = 1;
};
Picture_ g_picture;
GunSign g_sign[kArms];
double g_lastAt = 0;

// ---- For the log ------------------------------------------------------------------------------------------------------------

std::atomic<uint32_t> g_eyes{0}, g_notReady{0}, g_behind{0}, g_failed{0}, g_half{0}, g_withDepth{0}, g_noBody{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<double> g_gpuMs{0};
// What each sign says; and how it is seen: how much of it may be, percent, and whether it waits at the picture's edge.
std::atomic<int> g_sayNow[kArms]{}, g_keepNow[kArms]{}, g_leftNow[kArms]{};
std::atomic<bool> g_edgeNow[kArms]{};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Wanted_& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(realdevice::Of(image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}

// What both of this frame's eyes get. False: nothing.
bool Prepare(const view::EyeShot& e, SignPass& pass) {
    Config c;
    if (!g_config.Read(&c)) return false;
    // Made before the first sign, not at it: compiling takes some tenths of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready && g_wants.load(std::memory_order_relaxed)) Ask(e.image, d);

    const double now = Now();
    const float dt = static_cast<float>(now - g_lastAt);
    g_lastAt = now;
    Says says;
    const bool play = camwrite::AcEyesOn();
    const bool spoken = play && g_says.Read(&says) && Holds(says, GetTickCount64());
    Guns guns;
    const bool body = play && GunsOf(e.tag->recordOf, &guns);

    Sight sight;
    const float* m = e.tag->world;
    sight.right = {m[0], m[1], m[2]};
    sight.up = {m[4], m[5], m[6]};
    sight.forward = {m[8], m[9], m[10]};
    sight.eye = V3{m[12], m[13], m[14]} + sight.right * (0.5f * e.tag->shift);
    sight.tanH = std::tan(e.tag->view.fov.angleRight);
    sight.tanV = std::tan(e.tag->view.fov.angleUp);
    GunAt gun[kArms];
    for (int i = 0; i < kArms && body; ++i) {
        const GunAt& g = guns.gun[i];
        gun[i].ok = g.ok;
        gun[i].grip = guns.pos + vrik::Rot(guns.turn, g.grip);
        gun[i].up = vrik::Rot(guns.turn, g.up);
        gun[i].forward = vrik::Rot(guns.turn, g.forward);
    }

    bool any = false;
    for (int i = 0; i < kArms; ++i) {
        GunSays test;
        test.known = true;
        test.weapon = 1;
        test.left = c.test == Picture::Low ? i ? 5 : 12 : 0;
        test.size = 60;
        test.needs = c.test;
        const bool tests = play && c.test != Picture::None;
        Sign& s = g_picture.sign[i];
        // As large as it was a moment ago: the size only eases.
        s.where = PlaceOf(gun, i, sight, g_sign[i].Now().size, c.size, c.edge);
        g_sign[i].Step(tests ? &test : spoken ? &says.gun[i] : nullptr, c, s.where.ok ? s.where.keep : 0.0f, dt);
        s.shown = g_sign[i].Now();
        s.wave = tests && !spoken ? 0.5f - 0.5f * std::cos(static_cast<float>(std::fmod(now, 1.7) / 1.7) * 6.2831853f) : says.wave;
        s.left = i == static_cast<int>(Arm::Left);
        s.number = c.count;
        const Picture p = g_sign[i].Says();
        g_sayNow[i].store(static_cast<int>(p), std::memory_order_relaxed);
        g_leftNow[i].store(s.shown.left, std::memory_order_relaxed);
        g_keepNow[i].store(s.where.ok ? static_cast<int>(s.where.keep * 100 + 0.5f) : 0, std::memory_order_relaxed);
        g_edgeNow[i].store(s.where.edge, std::memory_order_relaxed);
        if (p != Picture::None && !s.where.ok) Count(g_noBody);
        any = any || Visible(s);
    }
    g_picture.bright = c.bright;
    if (!any) return false;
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

bool DrawOne(const view::EyeShot& e, SignPass& pass) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    EyePicture to;
    to.image = e.image;
    to.eye = MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = LensFrom(e.depthA, e.depthB);
    to.bright = g_picture.bright;
    to.timed = true;
    const char* why = "";
    if (e.depth && Painter::DepthUsable(e.depth->GetDesc(), &why)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        Count(g_withDepth);
    }
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, g_picture.sign, kArms);
}

// ---- Our thread ----------------------------------------------------------------------------------------------------------------

std::wstring g_path;
std::string g_text;
bool g_hadFile = false;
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
    const bool was = g_on.exchange(g_mine.on, std::memory_order_acq_rel);
    if (!g_mine.on) {
        if (was) {
            g_offAt = Now();
            Log("reload sign: %s: nothing is drawn", has ? "off" : "rubiconvr_reload_sign.txt is gone");
        }
        return;
    }
    Log("reload sign: %s%s%s", p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    SignPass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    if (asked && on && !gaveUp) SignPass::Compile();  // without the lock: it takes the longest
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("reload sign: the graphics device is gone: its objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("reload sign: its objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted_ w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("reload sign: it can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format), (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // SignPass said why; g_asked stays set: nobody asks again
            Log("reload sign: none will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted_{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

// Each change of what a sign says, as this thread sees it, four times a second.
void Tell() {
    static Picture said[kArms] = {};
    for (int i = 0; i < kArms; ++i) {
        const Picture p = static_cast<Picture>(g_sayNow[i].load(std::memory_order_relaxed));
        if (p == said[i]) continue;
        said[i] = p;
        if (!g_mine.log) continue;
        const char* side = i ? "right" : "left";
        char left[32] = "";
        if (p == Picture::Low) std::snprintf(left, sizeof(left), ", %d left", g_leftNow[i].load(std::memory_order_relaxed));
        if (p == Picture::None) Log("reload sign: the %s gun: nothing", side);
        else
            Log("reload sign: the %s gun: %s%s; %d %% of it seen%s", side, NameOf(p), left, g_keepNow[i].load(std::memory_order_relaxed),
                g_edgeNow[i].load(std::memory_order_relaxed) ? ", at the picture's edge" : "");
    }
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t eyes = take(g_eyes), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed), half = take(g_half), depth = take(g_withDepth), noBody = take(g_noBody);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    if (!g_mine.log || (!eyes && !notReady && !behind && !failed && !noBody)) return;
    Log("reload sign: %.0f s: %u eyes drawn, %u with the scene's depth; without the gun's place %u, not ready %u, GPU behind %u, failed %u, ONE EYE ONLY %u; GPU %.3f ms for both "
        "eyes, %.0f us of Present's thread an eye",
        seconds, eyes, depth, noBody, notReady, behind, failed, half, 2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("reload sign");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        PollFile();
        g_wants.store(g_mine.on && (g_mine.test != Picture::None || GetTickCount64() - g_saidAt.load(std::memory_order_relaxed) < kRunsMs), std::memory_order_relaxed);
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

unsigned AfterStep(const hands::Input& in, const hands::Output& out, float wave) {
    if (!g_on.load(std::memory_order_acquire)) return 0;
    static LowTick low[kArms];  // this thread's own
    const uint64_t tick = GetTickCount64();
    const Says s = SaysOf(in, out, wave, tick);
    g_says.Write(s);
    g_saidAt.store(tick, std::memory_order_relaxed);
    Config c;
    if (!g_config.Read(&c)) return 0;
    unsigned ticks = 0;
    for (int i = 0; i < kArms; ++i)
        if (low[i].Step(s.gun[i], s.play, c.low) && c.tick) ticks |= 1u << i;
    return ticks;
}

void AfterSolve(const vrik::Solution& s, int leftWeapon, int rightWeapon) {
    if (!g_on.load(std::memory_order_acquire) || !s.frame) return;
    Guns g;
    g.frame = s.frame;
    g.placed = s.placed;
    g.pos = s.acPos;
    g.turn = s.acTurn;
    const int bones[kArms] = {leftWeapon, rightWeapon};
    for (int i = 0; i < kArms; ++i) {
        if (bones[i] < 0 || bones[i] >= s.bones) continue;
        const Gun gun = GunOf(body::FromQs(s.solved[bones[i]]), static_cast<Arm>(i));
        g.gun[i].ok = gun.ok;
        g.gun[i].grip = gun.grip;
        g.gun[i].up = gun.up;
        g.gun[i].forward = gun.forward;
    }
    g_guns[s.frame % kFrames].Write(g);
}

bool Wants() { return g_wants.load(std::memory_order_relaxed); }

void DrawEye(const view::EyeShot& e) {
    const bool pair = e.right && g_picture.ok;  // the left eye has it
    if (!e.right) g_picture.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : exiting::Quiet() || !g_on.load(std::memory_order_acquire))) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        return;
    }
    const double t0 = Now();
    SignPass& pass = ThePass();
    if (e.right || Prepare(e, pass)) {
        const bool drawn = DrawOne(e, pass);
        g_picture.ok = drawn && !e.right;
        Count(drawn ? g_eyes : e.right ? g_half : g_failed);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace rv::reload::sign
