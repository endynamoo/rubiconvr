// The energy blade's live part (blade/BladeDraw.h). Which blade belongs into a picture is decided in blade/BladeStory.h, how
// it is drawn in blade/BladePass.h; both have a self-test. This file only carries values between the three threads.
//
// Locks: g_storyLock is held by the arms' and the Present thread for a few microseconds of arithmetic. g_passLock is held by
// our slow thread while it makes or frees the Direct3D objects; the Present thread only TRIES it, and draws nothing when it
// is taken. Both eyes get the blade or neither: the right eye is drawn exactly when the left one was, and after the file is
// gone the objects are kept for half a second more, so that no pair is cut in two.
#include "blade/BladeDraw.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "blade/BladeDrawConfig.h"
#include "blade/BladeFile.h"
#include "blade/BladePass.h"
#include "blade/BladeStory.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "effect/SwordEffect.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"

namespace rv::blade::draw {
namespace {

using Microsoft::WRL::ComPtr;

constexpr double kKeep = 0.5;       // seconds the objects outlive the file
constexpr float kUpperArm = 0.60f;  // the AC's arms as rounded sticks, metres [guess, from the pictures]
constexpr float kForeArm = 0.55f;

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};  // the file is there and does not say off
bool (*g_latest)(Blade*) = nullptr;
NewestBox<DrawConfig> g_config;  // our slow thread writes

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
Pass& ThePass() {  // under g_passLock (our own thread may look at what only it changes)
    static Pass& p = *new Pass;
    return p;
}

// What Present asks our thread to make the pass for; ours again once g_asked is taken back.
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

// ---- Counted for the log, five seconds at a time -------------------------------------------------------------------

std::atomic<uint32_t> g_solves{0}, g_lit{0}, g_frames{0}, g_eyes{0}, g_noAc{0}, g_late{0}, g_lateBlade{0}, g_notReady{0}, g_behind{0},
    g_failed{0}, g_withDepth{0}, g_half{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<const char*> g_depthWhy{""};
std::atomic<double> g_gpuMs{0};
std::atomic<int> g_trailMost{0};
std::atomic<uint32_t> g_gapTimes[static_cast<int>(Missing::kCount)];  // the light gone for a moment, by what was missing (BladeStory.h)
std::atomic<uint32_t> g_gapLongest{0};

void Count(std::atomic<uint32_t>& a) { a.fetch_add(1, std::memory_order_relaxed); }

// ---- The Present thread's own ------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    DrawConfig config;
    Look look;
    BeamShot shot[kArms];
    Block blocks[kMostBlocks];
    int blockCount = 0;
};
Picture g_picture;
Gaps g_gaps;

void Tell(uint64_t frame, Missing m) {
    g_gaps.Picture(frame, m);
    if (!g_gaps.All()) return;
    for (int i = 0; i < static_cast<int>(Missing::kCount); ++i) g_gapTimes[i].fetch_add(g_gaps.Times(static_cast<Missing>(i)), std::memory_order_relaxed);
    if (g_gaps.Longest() > g_gapLongest.load(std::memory_order_relaxed)) g_gapLongest.store(g_gaps.Longest(), std::memory_order_relaxed);
    g_gaps.Zero();
}

// The game's picture as it is now: what the pass is to be made for.
void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    Wanted& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    if (SUCCEEDED(realdevice::Of(image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
}

// What both of this frame's eyes get. Not `No`: nothing, and why.
Missing Prepare(const reload::view::EyeShot& e, Pass& pass) {
    Picture& p = g_picture;
    if (!g_config.Read(&p.config)) return Missing::NotReady;
    Missing none = Missing::Dark;
    // Made before the first lighting, not at it: compiling takes a tenth of a second.
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    const bool ready = pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height);
    if (!ready) Ask(e.image, d);
    const V3 camera{e.tag->world[12], e.tag->world[13], e.tag->world[14]};
    bool any = false;
    p.blockCount = 0;
    if (p.config.test != DrawConfig::Test::No) {
        stereo::Pose middle = e.tag->view.pose;
        uint32_t generation = 0;
        float yaw = 0;
        camwrite::HeadReference(&middle, &generation, &yaw);
        for (BeamShot& s : p.shot) s = BeamShot{};
        p.shot[0] = TestShot(Now(), p.config, SeatOf(*e.tag), middle);
        any = p.shot[0].on;
    } else {
        Story::Seen seen;
        AcquireSRWLockExclusive(&g_storyLock);
        TheStory().Camera(e.tag->recordOf, camera);
        any = TheStory().Shots(e.tag->recordOf, p.config, p.shot, p.blocks, &p.blockCount, &seen);
        ReleaseSRWLockExclusive(&g_storyLock);
        if (!seen.body) Count(g_noAc), none = Missing::NoAc;
        if (any && seen.late) Count(g_late);
        if (any && seen.lateBlade) Count(g_lateBlade);
    }
    Count(g_frames);
    if (!any) return none;
    if (effect::Shows()) return Missing::Others;  // the game's own is held out: never two swords
    if (!ready) {
        Count(g_notReady);
        return Missing::NotReady;
    }
    if (!pass.Room(2)) {  // both eyes or neither
        Count(g_behind);
        return Missing::Busy;
    }
    p.look = LookOf(p.config);
    const V3 right{e.tag->world[0], e.tag->world[1], e.tag->world[2]};
    for (BeamShot& s : p.shot)
        if (s.on) FromTheEyes(&s, camera, right, e.tag->shift);
    for (const BeamShot& s : p.shot)
        if (s.points > g_trailMost.load(std::memory_order_relaxed)) g_trailMost.store(s.points, std::memory_order_relaxed);
    g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
    return Missing::No;
}

bool DrawOne(const reload::view::EyeShot& e, Pass& pass) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    EyePicture to;
    to.image = e.image;
    to.eye = reload::MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = reload::LensFrom(e.depthA, e.depthB);
    to.timed = true;
    const char* why = "";
    if (g_picture.config.hide != DrawConfig::Hide::Depth) why = "the file's `behind`";
    else if (!e.depth) why = "the scene's depth was not found among the frame's targets";
    else if (reload::Painter::DepthUsable(e.depth->GetDesc(), &why)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        Count(g_withDepth);
    }
    g_depthWhy.store(why, std::memory_order_relaxed);
    const int blocks = g_picture.config.hide == DrawConfig::Hide::Nothing ? 0 : g_picture.blockCount;
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, g_picture.shot, g_picture.look, g_picture.blocks, blocks);
}

// ---- Our thread ---------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
double g_offAt = 0;  // when it was last switched off

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

void PollFile() {
    std::string text;
    const bool has = ReadBladeText(g_dir, &text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const DrawParse p = ParseDraw(text);
    const DrawConfig& c = p.config;
    g_config.Write(c);
    const bool on = has && !c.off, was = g_on.exchange(on, std::memory_order_acq_rel);
    if (!on) {
        if (was) {
            g_offAt = Now();
            Log("blade: the picture: %s: nothing is drawn", has ? "off" : "neither rubiconvr_sword.txt nor rubiconvr_blade.txt is there");
        }
        return;
    }
    std::string ignored;
    for (const std::string& e : p.errors) ignored += (ignored.empty() ? "" : " | ") + e;
    Log("blade: the picture: a %s, colour %06X, core %.2f, glow %.2f, %.2f m wide, the light wavers by %.0f %%, %s, hidden by %s%s%s%s", c.flame ? "flame" : "beam", c.rgb, c.core,
        c.glow, c.width, c.flicker * 100, c.trail ? "with its trail" : "no trail",
        c.hide == DrawConfig::Hide::Depth ? "the scene's depth" : c.hide == DrawConfig::Hide::Arms ? "the AC's own arms only" : "nothing",
        c.test == DrawConfig::Test::No      ? ""
        : c.test == DrawConfig::Test::Still ? "; TEST: one ahead of the seat, no weapon needed"
                                            : "; TEST: one swinging ahead of the seat, no weapon needed",
        ignored.empty() ? "" : "; NOT UNDERSTOOD: ", ignored.c_str());
    if (c.lag) Log("blade: the picture: the AC of %d game frames later than the image's own (lag)", c.lag);
}

// Makes what Present asked for; frees everything when the feature is off or the device is gone.
void Keep() {
    static bool gaveUp = false;
    const bool on = g_on.load(std::memory_order_acquire), asked = g_asked.load(std::memory_order_acquire);
    // Only this thread makes and frees, so it may look without the lock. It takes the lock only with something to do: a
    // Present that found it taken would leave the blade out of a frame.
    Pass& pass = ThePass();
    const bool lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && Now() - g_offAt > kKeep;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    AcquireSRWLockExclusive(&g_passLock);
    if (lost) {
        pass.Release();
        Log("blade: the graphics device is gone: its picture's objects are freed");
    } else if (unused && pass.WaitIdle(2000)) {
        pass.Release();
        Log("blade: its picture's objects are freed");
    }
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        const double t0 = Now();
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("blade: it can be drawn: %ux%u, format %d (%s), made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format),
                pass.Linear() ? "its light is added in linear light" : "its light is added to the display's values", (Now() - t0) * 1000);
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // BladePass said why; g_asked stays set: nobody asks again
            Log("blade: no blade will be drawn in this run");
        }
    } else if (asked && !on) {
        TheWanted() = Wanted{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t solves = take(g_solves), lit = take(g_lit), frames = take(g_frames), eyes = take(g_eyes), noAc = take(g_noAc), late = take(g_late),
                   lateBlade = take(g_lateBlade), notReady = take(g_notReady), behind = take(g_behind), failed = take(g_failed),
                   withDepth = take(g_withDepth), half = take(g_half);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    const int trail = g_trailMost.exchange(0, std::memory_order_relaxed);
    if (!eyes && !lit && !notReady && !behind && !failed) return;  // dark: no line
    Log("blade: the picture, %.0f s: %u eyes drawn of %u frames, %s; the blade was lit in %u of %u arm solves; the AC's place from an older "
        "frame %u, not known %u; the blade from an older frame %u; not ready %u, GPU behind %u, failed %u, ONE EYE ONLY %u; the trail up to %d "
        "frames; GPU %.3f ms for both eyes, %.0f us of Present's thread an eye",
        seconds, eyes, frames,
        !eyes ? "none" : withDepth ? "hidden by the scene's depth" : g_depthWhy.load(std::memory_order_relaxed), lit, solves, late, noAc, lateBlade,
        notReady, behind, failed, half, trail, 2 * g_gpuMs.load(std::memory_order_relaxed), eyes ? static_cast<double>(us) / eyes : 0.0);
    std::string why;
    uint32_t gaps = 0;
    for (int i = 0; i < static_cast<int>(Missing::kCount); ++i)
        if (const uint32_t n = take(g_gapTimes[i])) gaps += n, why += (why.empty() ? "" : "; ") + std::to_string(n) + " " + MissingText(static_cast<Missing>(i));
    const uint32_t longest = take(g_gapLongest);
    if (gaps) Log("blade: the picture: the light was gone for a moment %u time(s), %u picture(s) at the longest: %s", gaps, longest, why.c_str());
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("blade picture");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        PollFile();
        if (!exiting::Quiet()) Keep();
        const double now = Now();
        if (now - lastReport >= 5.0) {
            if (g_on.load(std::memory_order_acquire)) Report(now - lastReport);
            lastReport = now;
        }
        Sleep(250);
    }
    return 0;
}

}  // namespace

void Start(bool (*latest)(Blade* out)) {
    if (g_started.exchange(true)) return;
    g_latest = latest;
    g_dir = ExeDir();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void AfterSolve(const vrik::Solution& s, const int bones[kArms][3]) {
    if (!g_on.load(std::memory_order_acquire)) return;
    FrameIn in;
    in.frame = s.frame;
    in.at = Now();
    in.placed = s.placed;
    in.ac = body::FromQs({s.acPos, s.acTurn, V3{1, 1, 1}});
    Blade b;
    if (g_latest && g_latest(&b) && b.arm < kArms) {
        // One that does not say its frame was made just now, or is an older one.
        if (!b.frame && GetTickCount64() - b.tickMs > 40) b.frame = 1;
        in.blade[b.arm] = b;
        if (b.there && b.lit > 0) Count(g_lit);
    }
    for (int i = 0; i < kArms && s.placed; ++i) {
        const int *k = bones[i], n = std::min(s.bones, vrik::kMostBones);
        if (k[0] < 0 || k[1] < 0 || k[2] < 0 || k[0] >= n || k[1] >= n || k[2] >= n) continue;
        const V3 shoulder = s.solved[k[0]].t, elbow = s.solved[k[1]].t, wrist = s.solved[k[2]].t;
        in.block[in.blockCount++] = {shoulder, elbow, kUpperArm};
        // Not up to the hand: the blade's root is there.
        in.block[in.blockCount++] = {elbow, elbow + (wrist - elbow) * 0.85f, kForeArm};
    }
    Count(g_solves);
    AcquireSRWLockExclusive(&g_storyLock);
    TheStory().Step(in);
    ReleaseSRWLockExclusive(&g_storyLock);
}

bool Wants() { return g_on.load(std::memory_order_relaxed); }

void DrawEye(const reload::view::EyeShot& e) {
    const bool pair = e.right && g_picture.ok;  // the left eye has it
    if (!e.right) g_picture.ok = false;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : !g_on.load(std::memory_order_acquire) || exiting::Quiet())) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) {
        Count(pair ? g_half : g_notReady);
        if (!e.right) Tell(e.tag->recordOf, Missing::NotReady);
        return;
    }
    const double t0 = Now();
    Pass& pass = ThePass();
    Missing none = e.right ? Missing::No : Prepare(e, pass);
    if (none == Missing::No) {
        const bool drawn = DrawOne(e, pass);
        if (!drawn) none = Missing::Failed;
        g_picture.ok = drawn && !e.right;
        Count(drawn ? g_eyes : e.right ? g_half : g_failed);
        g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
    if (!e.right) Tell(e.tag->recordOf, none);
}

}  // namespace rv::blade::draw
