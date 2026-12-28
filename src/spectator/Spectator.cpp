// The spectator view's live part (spectator/Spectator.h). What is where is SpectatorMath.h's, the drawing SpectatorPass.h's; both have a self-test.
// This file carries values between the three threads.
//
// The window is one Present behind: a picture is taken at one Present and drawn at the next. By then the camera guard has judged it (one drawn from
// the game's own camera never reaches the headset, and would flash in a recording), and for whoever watches 14 ms are nothing.
//
// Locks: g_passLock is held by our slow thread while it makes or frees Direct3D objects; the Present thread only tries it, and leaves the window
// as it is when it is taken.
#include "spectator/Spectator.h"

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <string>
#include <cmath>
#include <cstdio>
#include <utility>

#include "aim/HandRayStore.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "common/Switches.h"
#include "platform/RealDevice.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "spectator/SpectatorConfig.h"
#include "spectator/SpectatorPass.h"
#include "ui/UiSplit.h"
#include "xr/GameEyeSource.h"

namespace rv::spectator {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kQuietMs = 500;  // no headset frame this long: the window is the game's again
// In Presents, not in time: a load has frames of half a second.
constexpr uint64_t kStands = 8;     // no new picture of the eye for so many: it stands (the pause menu), and the head looks round
constexpr uint64_t kMenuGood = 3;   // a menu's picture is of now that long

std::atomic<bool> g_on{false};
NewestBox<Config> g_config;  // our slow thread writes
History& TheHistory() {
    static History& h = *new History;  // never freed: threads of the mod may still run while the process ends
    return h;
}

SRWLOCK g_passLock = SRWLOCK_INIT;
Pass& ThePass() {  // under g_passLock
    static Pass& p = *new Pass;
    return p;
}

// What Present asks our thread to make; ours again once g_asked is taken back.
struct Ask {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN, hudFormat = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0, hudW = 0, hudH = 0, colour[2] = {};
};
Ask& TheAsk() {
    static Ask& a = *new Ask;
    return a;
}
std::atomic<bool> g_asked{false}, g_gaveUp{false};

// ---- For the log, five seconds at a time ----------------------------------------------------------------------------

std::atomic<uint32_t> g_presents{0}, g_drawnEyes{0}, g_drawnMenus{0}, g_keptBack{0}, g_left{0};
std::atomic<uint64_t> g_us{0};
std::atomic<const char*> g_leftWhy{""};
std::atomic<double> g_msPicture{0}, g_msHud{0}, g_msDraw{0};
void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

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

struct Clock {  // of the Present thread
    double from = Now();
    ~Clock() { g_us.fetch_add(static_cast<uint64_t>((Now() - from) * 1e6), std::memory_order_relaxed); }
};

// ---- The Present thread's own ------------------------------------------------------------------------------------------

struct Meta {  // of the picture in a place
    stereo::aer::Tag tag;  // a menu's: only the game frame
    uint64_t present = 0;  // g_present when it was taken
};
// The eye's pictures and the menus' are apart: a pause menu may come up on the screen for a moment and then stand before the eye's last picture.
constexpr int kEye = 0, kMenu = 1;
TwoPlaces g_picture[2], g_hud;
Meta g_meta[2][2];
uisplit::Image g_hudFacts[2];  // their textures are not looked at
Kept g_kept;
uint64_t g_present = 0;      // this Present's number
bool g_begun = false;        // ... and whether it has begun for us
bool g_showing = false;      // the window is ours
uint32_t g_saidWhat = 0;     // ... and what it showed since then: each kind is said once
uint64_t g_toldMs = 0;
const char* g_toldWhy = "";

// The window goes back to the game's own picture: said once for each reason.
void Leave(const char* why) {
    const uint64_t now = GetTickCount64();
    if ((g_showing || why != g_toldWhy) && now - g_toldMs > 1000) {
        Log("spectator: the window shows the game's own picture: %s", why);
        g_toldMs = now;
        g_toldWhy = why;
    }
    g_showing = false;
    g_saidWhat = 0;
}
void Skip(const char* why) {  // for one Present
    g_leftWhy.store(why, std::memory_order_relaxed);
    Count(g_left);
}

struct TryPass {
    bool held = TryAcquireSRWLockExclusive(&g_passLock) != 0;
    ~TryPass() {
        if (held) ReleaseSRWLockExclusive(&g_passLock);
    }
};

// Pictures from before (other textures, or none): forgotten.
void Forget() {
    for (TwoPlaces& p : g_picture) p.Clear();
    g_hud.Clear();
}

// The pictures taken at the Present before this one: from here on they are the ones shown, if the headset may show them.
void Turn() {
    if (g_begun) return;
    g_begun = true;
    ++g_present;
    bool all = true;
    for (int kind = 0; kind < 2; ++kind) {
        const int at = g_picture[kind].Taken();
        const bool good = at < 0 || stereo::gameeyes::MayShow(&g_meta[kind][at].tag);
        if (!good) Count(g_keptBack);
        g_picture[kind].Next(good);
        all = all && good;
    }
    g_hud.Next(all);  // the display's image goes with its picture
}

void AskFor(ID3D12Resource* window, ID3D12CommandQueue* queue, const D3D12_RESOURCE_DESC& d, const uint32_t colour[2]) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Ask& a = TheAsk();
    a.queue = queue;
    a.format = d.Format;
    a.w = static_cast<uint32_t>(d.Width);
    a.h = d.Height;
    a.hudFormat = DXGI_FORMAT_UNKNOWN;
    a.colour[0] = colour[0], a.colour[1] = colour[1];
    if (SUCCEEDED(realdevice::Of(window, a.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}
void AskForHud(DXGI_FORMAT format, uint32_t w, uint32_t h) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Ask& a = TheAsk();
    a.device.Reset();
    a.hudFormat = format;
    a.hudW = w;
    a.hudH = h;
    g_asked.store(true, std::memory_order_release);
}

// The lines and marks at the guns, as the headset has them on this very picture (xr/XrAimDots.cpp Frame).
int MarksFor(const Layers& l, const stereo::aer::Tag& tag, MarkQuad out[kMostMarks]) {
    int n = 0;
    for (int hand = 0; hand < 2 && l.marks; ++hand) {
        aim::ViewRay ray;
        if (!aim::ViewRayFor(hand, tag.headFrame, tag.frame, &ray, l.dots.late) || (ray.blade && !l.dots.blades)) continue;
        float metres = l.dots.distanceM;
        aim::HitDistance(hand, &metres);
        n += aim::PlaceMarks(hand, ray, l.head.head, l.dots, metres, camwrite::EyeScale(), out + n);
    }
    return n;
}

// ---- Our thread ------------------------------------------------------------------------------------------------------------

std::wstring g_path;
bool g_hadFile = false;
std::string g_text;

void PollFile() {
    std::string text;
    const bool has = switches::Read(g_path, &text);
    if (!has && switches::There(g_path)) return;  // being saved: again at the next look
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const Parse p = ParseConfig(text);
    const Config& c = p.config;
    g_config.Write(c);
    const bool was = g_on.exchange(c.on, std::memory_order_acq_rel);
    if (c.on) {
        g_gaveUp.store(false, std::memory_order_relaxed);
        char fov[32] = "";
        if (c.wide && c.fovDeg > 0) std::snprintf(fov, sizeof(fov), " (fov %.0f)", static_cast<double>(c.fovDeg));
        Log("spectator: %ls: on: the window shows what the %s eye sees, %s%s; the display %s, menus %s, calm %s, edges %s%s%s%s", kFile, c.eye ? "right" : "left",
            c.wide ? "wide" : "all of it", fov, c.hud ? "on" : "off", c.menus ? "on their screen" : "straight in the window", c.calm ? "on" : "off", c.edges ? "smoothed" : "as they are",
            c.Hides() ? ", a part of the menus left out" : "", p.errors.empty() ? "" : "; NOT UNDERSTOOD: ", p.errors.c_str());
    } else if (was) {
        Log("spectator: off: the window shows the game's own picture");
    } else if (!p.errors.empty()) {
        Log("spectator: %ls: off; NOT UNDERSTOOD: %s", kFile, p.errors.c_str());
    }
}

double g_offAt = 0;
void Keep() {
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    if (on) g_offAt = 0;
    else if (g_offAt == 0) g_offAt = Now();
    // Only this thread makes and frees, so it may look without the lock.
    Pass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > 2;
    if (!lost && !unused && !asked) return;
    if (asked && on) {  // the slow part first, without the lock
        Pass::Compile();
        upscale::EdgesPass::Compile();
    }
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        g_gaveUp.store(true, std::memory_order_relaxed);
        Log("spectator: the graphics device is gone: what was made on it is freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("spectator: its textures are freed");
    }
    if (asked) {
        Ask a;
        std::swap(a, TheAsk());
        if (on && !lost && pass.WaitIdle(2000)) {
            const double t0 = Now();
            if (a.hudFormat != DXGI_FORMAT_UNKNOWN) {
                if (pass.Made() && !pass.MakeHud(a.hudFormat, a.hudW, a.hudH)) g_gaveUp.store(true, std::memory_order_relaxed);
            } else if (pass.Make(a.device.Get(), a.queue.Get(), a.format, a.w, a.h, a.colour)) {
                Log("spectator: ready for a window's picture of %ux%u, format %d, in %.0f ms on our own thread%s", a.w, a.h, static_cast<int>(a.format), (Now() - t0) * 1000,
                    pass.SmoothsEdges() ? "" : "; its edges stay as they are");
            } else {
                g_gaveUp.store(true, std::memory_order_relaxed);  // said why; nobody asks again until the file changes
            }
        }
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Report(double seconds) {
    const auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t presents = take(g_presents), eyes = take(g_drawnEyes), menus = take(g_drawnMenus), back = take(g_keptBack), left = take(g_left);
    const uint64_t us = g_us.exchange(0, std::memory_order_relaxed);
    if (!g_on.load(std::memory_order_acquire) || !(eyes + menus + left)) return;
    const double a = g_msPicture.load(std::memory_order_relaxed), b = g_msHud.load(std::memory_order_relaxed), d = g_msDraw.load(std::memory_order_relaxed);
    Log("spectator: %.0f s: %u of %u Presents drawn: %u of the eye, %u of a menu or a scene; %u pictures kept back as from the headset; %u left as the game's%s%s; GPU %.3f ms a frame (taken %.3f "
        "+ %.3f, drawn %.3f), %.0f us of the Present thread",
        seconds, eyes + menus, presents, eyes, menus, back, left, left ? ", last: " : "", left ? g_leftWhy.load(std::memory_order_relaxed) : "", a + b + d, a, b, d, (eyes + menus) ? static_cast<double>(us) / (eyes + menus) : 0.0);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("spectator");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double last = Now();
    while (!exiting::Leaving()) {
        PollFile();
        if (!exiting::Quiet()) Keep();
        const double now = Now();
        if (now - last >= 5) {
            Report(now - last);
            last = now;
        }
        Sleep(250);
    }
    return 0;
}

}  // namespace

void Start() {
    static std::atomic<bool> once{false};
    if (once.exchange(true)) return;
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_path = exe;
    const size_t slash = g_path.find_last_of(L"\\/");
    g_path.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_path += kFile;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

bool Wanted() { return g_on.load(std::memory_order_acquire); }

void NoteHeadsetFrame(const Layers& layers) { TheHistory().Write(layers); }

void FrameBegins(ID3D12CommandQueue* queue) {
    if (!Wanted() || !queue || exiting::Quiet()) return;
    const Clock clock;
    Turn();
    Config c;
    uisplit::Image ui;
    if (!g_config.Read(&c) || !c.hud || !uisplit::FrameImage(&ui)) return;
    const TryPass lock;
    if (!lock.held) return;
    Pass& pass = ThePass();
    if (!pass.Made() || g_gaveUp.load(std::memory_order_relaxed)) return;
    const DXGI_FORMAT format = ui.texture->GetDesc().Format;
    if (!pass.FitsHud(format, ui.width, ui.height)) {
        g_hud.Clear();
        AskForHud(format, ui.width, ui.height);
        return;
    }
    const listmirror::OwnLists own;  // our lists are neither mirrored nor taken for the game's
    const int place = g_hud.Free();
    if (!pass.Take(In::Hud, place, ui.texture, D3D12_RESOURCE_STATE_RENDER_TARGET)) return;
    g_hudFacts[place] = ui;
    g_hud.Took(place);
}

void TakeEye(ID3D12Resource* window, ID3D12CommandQueue* queue, const stereo::aer::Tag& tag) {
    if (!Wanted() || !window || !queue || !tag.Usable() || exiting::Quiet()) return;
    Config c;
    if (!g_config.Read(&c) || tag.eye != c.eye) return;
    const Clock clock;
    Turn();
    const TryPass lock;
    if (!lock.held) return;
    Pass& pass = ThePass();
    const D3D12_RESOURCE_DESC d = window->GetDesc();
    if (!pass.Fits(queue, d.Format, static_cast<uint32_t>(d.Width), d.Height, nullptr)) return;  // OnPresent asks for it
    const listmirror::OwnLists own;
    const int place = g_picture[kEye].Free();
    if (!pass.Take(In::Picture, 2 * kEye + place, window, D3D12_RESOURCE_STATE_PRESENT)) return;
    g_meta[kEye][place] = {tag, g_present};
    g_picture[kEye].Took(place);
}

void OnPresent(ID3D12Resource* window, ID3D12CommandQueue* queue, uint64_t guardFrame) {
    if (!Wanted()) {
        if (g_showing) g_showing = false, g_saidWhat = 0, Forget();
        return;
    }
    const Clock clock;
    Turn();
    g_begun = false;  // the next Present begins anew
    if (!window || !queue || exiting::Quiet()) return;
    Count(g_presents);
    if (g_gaveUp.load(std::memory_order_relaxed)) return Leave("it could not be set up (above)");
    Config c;
    Layers newest;
    if (!g_config.Read(&c)) return;
    if (!TheHistory().Newest(&newest) || GetTickCount64() - newest.tickMs > kQuietMs) {  // the clock last: it must not be older than the frame's
        Forget();
        return Leave("the headset shows nothing");
    }
    if (!newest.eyes && !c.menus) {
        Forget();
        return Leave("a menu or a scene (`menus window`)");
    }
    const TryPass lock;
    if (!lock.held) return Skip("it is being set up");
    Pass& pass = ThePass();
    const D3D12_RESOURCE_DESC d = window->GetDesc();
    const uint32_t w = static_cast<uint32_t>(d.Width), h = d.Height;
    if (!pass.Fits(queue, d.Format, w, h, newest.dots.colour)) {
        Forget();
        AskFor(window, queue, d, newest.dots.colour);
        return Skip("it is being set up");
    }

    const listmirror::OwnLists own;
    // The picture to show: one taken at an earlier Present. A menu's is only good while it is new.
    int kind = newest.eyes ? kEye : kMenu;
    const auto there = [&](int k) { return g_picture[k].Shown() >= 0 && (k == kEye || g_present - g_meta[k][g_picture[k].Shown()].present <= kMenuGood); };
    if (!there(kind)) kind = 1 - kind;
    // A menu or a scene: the whole of the window's picture is taken, as xr/XrScreen.cpp shows it. (An eye's was taken when it was drawn.)
    const int into = newest.eyes ? -1 : g_picture[kMenu].Free();
    if (into >= 0) {
        g_meta[kMenu][into] = {{}, g_present};
        g_meta[kMenu][into].tag.frame = guardFrame;
    }
    if (!there(kind)) {
        if (into >= 0 && pass.Take(In::Picture, 2 * kMenu + into, window, D3D12_RESOURCE_STATE_PRESENT)) g_picture[kMenu].Took(into);
        return Skip("no picture yet");
    }

    const Meta& m = g_meta[kind][g_picture[kind].Shown()];
    Shot shot;
    shot.window = window;
    shot.edges = c.edges;
    shot.picture = 2 * kind + g_picture[kind].Shown();
    shot.takeInto = into >= 0 ? 2 * kMenu + into : -1;
    Taken t;
    t.eye = kind == kEye;
    t.now = g_present - m.present <= kStands;
    t.layers = newest;
    t.w = w, t.h = h;
    t.linear = pass.Linear();
    if (t.eye) {
        t.drawn = m.tag.view;
        if (t.now) TheHistory().Of(m.tag.headFrame, &t.layers);
        if (const int hud = g_hud.Shown(); hud >= 0) {
            const uisplit::Image& f = g_hudFacts[hud];
            t.hud = true;
            t.hudW = f.width, t.hudH = f.height;
            t.hudView = f.view;
            t.lock = f.lock;
            t.coverage = uisplit::Settings().alpha == ui::AlphaMode::Coverage;
            shot.hud = hud;
        }
        if (t.now && newest.marks) t.marks = MarksFor(t.layers, m.tag, t.mark);
    }
    const Scene scene = SceneFor(c, t, w, h, &g_kept);
    shot.scene = &scene;
    if (!pass.Draw(shot)) return Skip(pass.Why());
    if (into >= 0) g_picture[kMenu].Took(into);
    const Pass::Times ms = pass.GpuMs();
    g_msPicture.store(ms.picture, std::memory_order_relaxed);
    g_msHud.store(ms.hud, std::memory_order_relaxed);
    g_msDraw.store(ms.draw, std::memory_order_relaxed);
    g_showing = true;
    const uint32_t what = 1u << (!t.eye ? 0 : !scene.panel ? 1 : scene.cut ? 2 : 3);
    if (!(g_saidWhat & what)) {
        g_saidWhat |= what;
        g_toldWhy = "";
        const float deg = 1 / kRad;
        Log("spectator: the window shows what the %s eye sees: %.1f x %.1f degrees on %ux%u; %s", c.eye ? "right" : "left",
            static_cast<double>((std::atan(scene.view.r) - std::atan(scene.view.l)) * deg), static_cast<double>((std::atan(scene.view.t) - std::atan(scene.view.b)) * deg), w, h,
            !t.eye          ? "a menu or a scene on its screen"
            : !scene.panel  ? "the picture, no display on a layer of its own now"
            : scene.cut     ? "the picture, the display on its curve, the reticle locked to the head"
                            : "the picture, all of the display on its curve");
    }
    Count(t.eye ? g_drawnEyes : g_drawnMenus);
}

bool Drain(unsigned ms) {
    const uint64_t from = GetTickCount64();
    while (!TryAcquireSRWLockExclusive(&g_passLock)) {  // our thread makes something: no longer than asked for
        if (GetTickCount64() - from >= ms) return false;
        Sleep(1);
    }
    const bool done = ThePass().WaitIdle(ms);
    ReleaseSRWLockExclusive(&g_passLock);
    return done;
}

}  // namespace rv::spectator
