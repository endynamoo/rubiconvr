// The magazines' live part (reload/MagazineView.h). What is drawn is decided in reload/MagScene.h, how in
// reload/MagDraw.h; both have self-tests. This file only carries values between the three threads.
//
// Locks: g_lock guards the scene, for a few microseconds of arithmetic on either side; never held across a Direct3D
// call, a log line or a read of the game. Our own thread runs at the lowest priority, and Windows could take the processor
// from it while the Present thread waits for the lock: it holds a lock only through SlowLocked, which lifts it meanwhile.
// The painter has no lock: while g_ready is set it is the Present thread's, and
// only that thread clears it; while it is clear the painter is our thread's.
#include "reload/MagazineView.h"

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "body/BodyFind.h"
#include "body/HeadHide.h"
#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "reload/MagDraw.h"
#include "reload/MagScene.h"
#include "reload/PartPlan.h"
#include "reload/PartFind.h"
#include "reload/PartHold.h"
#include "reload/PartPlanStore.h"
#include "reload/PartWatch.h"
#include "reload/WeaponBones.h"
#include "reload/WellMath.h"
#include "render/ListMirror.h"

namespace rv::reload::view {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kFile[] = L"rubiconvr_reload.txt";

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};     // the file is there
std::atomic<bool> g_draws{false};  // ... and does not say `mesh off`
bool (*g_ammo)(Arm, Ammo*) = nullptr;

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

SRWLOCK g_lock = SRWLOCK_INIT;
Place g_gun[kArms];  // under g_lock: each arm's weapon bone in the AC's space, as last solved
struct Locked {
    Locked() { AcquireSRWLockExclusive(&g_lock); }
    ~Locked() { ReleaseSRWLockExclusive(&g_lock); }
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
};
// Our own slow thread's way to hold either lock.
class SlowLocked {
public:
    explicit SlowLocked(SRWLOCK* lock) : lock_(lock) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        AcquireSRWLockExclusive(lock_);
    }
    ~SlowLocked() {
        ReleaseSRWLockExclusive(lock_);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    }
    SlowLocked(const SlowLocked&) = delete;
    SlowLocked& operator=(const SlowLocked&) = delete;

private:
    SRWLOCK* lock_;
};
// Under g_lock. The scene and the painter are never destroyed: the game's threads may outlive this DLL's end.
Scene& TheScene() {
    static Scene& s = *new Scene;
    return s;
}
std::shared_ptr<const PictureConfig> g_config = std::make_shared<PictureConfig>();

// ---- The painter, and what it should be made for -----------------------------------------------------------------

Painter& ThePainter() {
    static Painter& p = *new Painter;
    return p;
}
std::atomic<bool> g_ready{false};
struct Wanted {
    ComPtr<ID3D12Device> device;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0;
};
SRWLOCK g_wantedLock = SRWLOCK_INIT;
Wanted& TheWanted() {  // under g_wantedLock
    static Wanted& w = *new Wanted;
    return w;
}
std::atomic<bool> g_asked{false};

// ---- Counted for the log, five seconds at a time -------------------------------------------------------------------

std::atomic<uint32_t> g_solves{0}, g_unplaced{0}, g_images{0}, g_eyes{0}, g_notReady{0}, g_noSlot{0}, g_noBody{0}, g_late{0},
    g_withDepth{0}, g_failed{0}, g_racked{0}, g_parted{0};
std::atomic<uint64_t> g_drawUs{0};
std::atomic<const char*> g_depthWhy{""};
std::atomic<uint32_t> g_depthSize{0};  // w << 16 | h
std::atomic<uint32_t> g_depthA{0}, g_depthB{0};
std::atomic<double> g_gpuMs{0};

uint32_t Bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
float FloatOf(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// ---- The Present thread's own ------------------------------------------------------------------------------------

struct Picture {
    bool ok = false;  // the left eye has it: the right one gets the same
    std::array<DrawItem, kMostItems> items;
    int count = 0;
    std::array<Light, kMostLights> lights;
    bool xray = false, noDepth = false, timed = false;
};
Picture g_picture;
std::array<Light, kMostLights> g_light, g_lightTo;
std::array<double, kMostLights> g_lightAt{};  // when each was last read
double g_lastPicture = 0;

void Ask(ID3D12Resource* image, const D3D12_RESOURCE_DESC& d) {
    if (g_asked.load(std::memory_order_acquire)) return;
    AcquireSRWLockExclusive(&g_wantedLock);
    Wanted& w = TheWanted();
    w.format = d.Format;
    w.w = static_cast<uint32_t>(d.Width);
    w.h = d.Height;
    const bool ok = SUCCEEDED(image->GetDevice(IID_PPV_ARGS(w.device.ReleaseAndGetAddressOf())));
    ReleaseSRWLockExclusive(&g_wantedLock);
    if (ok) g_asked.store(true, std::memory_order_release);
}

// The light in each place, from the patches the GPU copied a few frames ago.
void Lights(Painter& painter, double now, float times) {
    Patches p;
    if (painter.TakePatches(&p)) {
        for (int i = 0; i < p.lights; ++i) {
            const size_t k = static_cast<size_t>(i);
            if (std::count(p.have[k].begin(), p.have[k].end(), true) < 2) continue;
            g_lightTo[k] = LightOf(p.rgb[k], p.have[k]);
            if (now - g_lightAt[k] > 1.0) g_light[k] = g_lightTo[k];  // something new stands there: no slow change from the old
            g_lightAt[k] = now;
        }
    }
    const float dt = static_cast<float>(std::clamp(now - g_lastPicture, 0.0, 0.1));
    g_lastPicture = now;
    for (size_t k = 0; k < g_light.size(); ++k) {
        g_light[k] = Ease(g_light[k], g_lightTo[k], dt);
        g_picture.lights[k] = g_light[k];
        g_picture.lights[k].colour = g_light[k].colour * times;
    }
}

// What both of this frame's eyes get. False: nothing.
bool Prepare(const EyeShot& e, Painter& painter) {
    const double now = Now();
    const float* m = e.tag->world;
    Xf camera;
    camera.r0 = {m[0], m[1], m[2]};
    camera.r1 = {m[4], m[5], m[6]};
    camera.r2 = {m[8], m[9], m[10]};
    camera.t = {m[12], m[13], m[14]};
    // The tag's is the left eye's; the right one's is a little beside it.
    constexpr float kEyesApart = 0.7f;  // metres, at the most
    Sight sight;
    sight.camera = camera;
    sight.tanH = std::tan(e.tag->view.fov.angleRight);
    sight.tanV = std::tan(e.tag->view.fov.angleUp);
    sight.eyes = kEyesApart;
    Scene::Seen seen;
    float light = 1;
    bool fromBody = false;
    {
        const Locked lock;
        const PictureConfig& c = *g_config;
        g_picture.count = TheScene().Items(e.tag->recordOf, c, sight, now, g_picture.items.data(), kMostItems, &seen);
        g_picture.xray = c.xray;
        g_picture.noDepth = c.noDepth;
        g_picture.timed = c.cost;
        light = c.light;
        fromBody = c.test <= 0;
    }
    g_images.fetch_add(1, std::memory_order_relaxed);
    if (fromBody && !seen.body) g_noBody.fetch_add(1, std::memory_order_relaxed);
    if (seen.racks) g_racked.fetch_add(1, std::memory_order_relaxed);
    if (seen.parts) g_parted.fetch_add(1, std::memory_order_relaxed);
    if (seen.late) g_late.fetch_add(1, std::memory_order_relaxed);
    if (g_picture.count <= 0) return false;
    const D3D12_RESOURCE_DESC d = e.image->GetDesc();
    if (!g_ready.load(std::memory_order_acquire) || !painter.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height)) {
        g_ready.store(false, std::memory_order_release);
        Ask(e.image, d);
        g_notReady.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (!painter.Room(2)) {  // both eyes or neither
        g_noSlot.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    Lights(painter, now, light);
    g_gpuMs.store(painter.GpuMs(), std::memory_order_relaxed);
    return true;
}

// ---- Our thread ---------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
bool g_listBones = false, g_useBone = false;
uint64_t g_surveyed = 0;  // the player whose weapons were looked at

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    const bool had = g_hadFile;
    g_hadFile = has;
    g_text = text;
    const PictureParse p = ParsePicture(text);
    const PictureConfig& c = p.config;
    std::shared_ptr<const PictureConfig> next = std::make_shared<PictureConfig>(c);
    {
        const SlowLocked lock(&g_lock);
        g_config.swap(next);  // the old one is freed after the lock
    }
    if ((c.listBones && !g_listBones) || (c.useBone && !g_useBone)) g_surveyed = 0;
    g_listBones = has && c.listBones;
    g_useBone = has && c.useBone;
    g_draws.store(has && !c.off, std::memory_order_release);
    g_on.store(has, std::memory_order_release);
    if (!has) {
        if (had) Log("reload: %ls is gone: no magazines are drawn, and no wells", kFile);
        return;
    }
    std::string ignored;
    for (const std::string& e : p.errors) ignored += (ignored.empty() ? "" : " | ") + e;
    Log("reload: the picture: every well %.2f right, %.2f up, %.2f forward of the weapon bone, foot %.0f deg forward, rolled %.0f, "
        "size %.2f%s%s, %zu by weapon id; %s%s%s%s%s%s%s%s%s%s",
        c.all.right, c.all.up, c.all.forward, c.all.tilt, c.all.roll, c.all.size, c.haveArm[0] ? " (left: its own)" : "",
        c.haveArm[1] ? " (right: its own)" : "", c.byId.size(), c.off ? "NOTHING is drawn (mesh off)" : "the magazines are drawn",
        c.show ? ", ALL THE TIME (mesh show)" : "", c.test > 0 ? ", ONE AHEAD OF THE CAMERA (mesh test)" : "",
        c.noDepth ? ", over everything (mesh nodepth)" : "", c.xray ? ", faint where hidden" : "", c.old ? "" : ", no old magazine falls",
        c.drop ? ", falling every 2.5 s (mesh drop)" : "", c.useBone ? ", wells at the weapons' own magazine bones" : "",
        ignored.empty() ? "" : "; IGNORED: ", ignored.c_str());
    if (c.lag) Log("reload: the picture: the body of %d game frames later than the image's own (mesh lag)", c.lag);
}

// What Present asked for: the shaders, buffers and lists.
void Build() {
    Wanted w;
    {
        const SlowLocked lock(&g_wantedLock);
        std::swap(w, TheWanted());
    }
    Painter& painter = ThePainter();
    static bool gaveUp = false;
    if (!w.device || gaveUp) return;  // g_asked stays set: nobody asks again
    if (!painter.WaitIdle(2000)) {
        const SlowLocked lock(&g_wantedLock);
        if (!TheWanted().device) std::swap(w, TheWanted());
        return;  // tried again at the next turn
    }
    const double t0 = Now();
    if (!painter.Make(w.device.Get(), w.format, w.w, w.h)) {
        gaveUp = true;  // MagDraw said why
        Log("reload: no magazine will be drawn in this run");
        return;
    }
    Log("reload: the magazines can be drawn: %ux%u, format %d, made in %.0f ms on our own thread", w.w, w.h, static_cast<int>(w.format),
        (Now() - t0) * 1000);
    g_asked.store(false, std::memory_order_release);
    g_ready.store(true, std::memory_order_release);
}

// The weapons' own bones, once for each AC (`well bones`, `well bone`). Read only, on this slow thread.
void Survey() {
    if (!bridge::Has(bridge::Feature::BodyRead)) return;
    bridge::Memory& m = bridge::Mem();
    const body::PlayerFind player = body::FindPlayer(m, bridge::Table());
    if (!player.ok() || player.player == g_surveyed) return;
    {
        // The arms first: the AC stands in the world and its guns are there.
        const SlowLocked lock(&g_lock);
        if (!TheScene().GunNow(Arm::Left).ok && !TheScene().GunNow(Arm::Right).ok) return;
    }
    g_surveyed = player.player;
    headhide::WalkSkip skip;
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::WorldChrManVtable);
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::PlayerInsVtable);
    const double t0 = Now();
    const WeaponSurvey s = SurveyWeapons(m, player.player, bridge::Address(bridge::Addr::HkaSkeletonVtable), skip);
    Log("reload: bones: %zu weapon models with a skeleton of their own, looked for in %.0f ms (read only)", s.rigs.size(),
        (Now() - t0) * 1000);
    for (const std::string& n : s.names) Log("reload: bones: a name with a weapon and a magazine in it: %s", n.c_str());
    int with[kArms] = {};
    for (const WeaponRig& r : s.rigs) {
        Log("reload: bones: %s: %zu bones%s%s", r.model.c_str(), r.bones.bones.size(), r.now.empty() ? ", no moving pose found" : "",
            r.magazine >= 0 ? ", ONE SOUNDS LIKE A MAGAZINE" : ", none sounds like a magazine");
        for (size_t i = 0; i < r.bones.bones.size() && i < 64; ++i) Log("reload: bones: %s", BoneLine(r, static_cast<int>(i)).c_str());
        if (r.magazine < 0 || r.side < 0 || static_cast<size_t>(r.magazine) >= r.rest.size()) continue;
        if (with[r.side]++) {
            Log("reload: bones: a second %s weapon with a magazine bone (a shoulder's?): the first one is used", r.side ? "right" : "left");
            continue;
        }
        const Arm arm = r.side ? Arm::Right : Arm::Left;
        const SlowLocked lock(&g_lock);
        TheScene().SetBone(arm, true, r.rest[static_cast<size_t>(r.magazine)].t);
    }
    for (int i = 0; i < kArms; ++i) {
        if (with[i]) continue;
        const SlowLocked lock(&g_lock);
        TheScene().SetBone(static_cast<Arm>(i), false, {});
    }
}

// `well bone`: the learned plans' wells, for as long as the word is there.
void PlanWells() {
    static uint32_t given[kArms] = {};
    for (int i = 0; i < kArms; ++i) {
        const Arm a = static_cast<Arm>(i);
        uint32_t weapon = 0;
        if (g_useBone) {
            const SlowLocked lock(&g_lock);
            weapon = TheScene().WeaponNow(a);
        }
        WeaponPlan p;
        const bool known = weapon && plans::Plan(a, weapon, &p) && p.magazineBone >= 0;
        if (!known && !given[i]) continue;
        const Well w = known ? WellOfPlan(p, a) : Well{};
        if (known && given[i] != weapon)
            Log("reload: the %s weapon %u's magazine well by its plan: %.2f right, %.2f up, %.2f forward of its bone, foot %.0f deg forward, rolled %.0f "
                "(`well bone`)", i ? "right" : "left", weapon, w.right, w.up, w.forward, w.tilt, w.roll);
        given[i] = known ? weapon : 0;
        const SlowLocked lock(&g_lock);
        TheScene().SetPlan(a, given[i], w);
    }
}

// Once for each weapon and each change: where its well comes from. One without a well is never held open (the game's side,
// reload/WeaponAmmo.h): it reloads as in the game.
void TellWells() {
    struct Said {
        uint32_t weapon = 0;
        const char* why = nullptr;
        const char* source = nullptr;
    };
    static Said said[kArms];
    for (int i = 0; i < kArms; ++i) {
        const Arm a = static_cast<Arm>(i);
        Said s;
        Feed feed = Feed::Unknown;
        Well w;
        {
            const SlowLocked lock(&g_lock);
            const Scene& scene = TheScene();
            s.weapon = scene.WeaponNow(a);
            feed = scene.FeedNow(a);
            s.why = scene.NoWell(a);
            const char* bone = g_config->useBone ? scene.FromBone(a) : nullptr;
            s.source = bone ? bone : g_config->Source(a, s.weapon);
            w = g_config->Find(a, s.weapon);
        }
        if (!s.weapon || !ByHand(feed)) continue;
        if (s.weapon == said[i].weapon && s.why == said[i].why && s.source == said[i].source) continue;
        said[i] = s;
        const char* side = i ? "right" : "left";
        if (*s.why)
            Log("reload: the %s weapon %u has NO magazine well (%s): it reloads as in the game", side, s.weapon, s.why);
        else
            Log("reload: the %s weapon %u's magazine well: %.2f right, %.2f up, %.2f forward of its bone (%s)", side, s.weapon, w.right,
                w.up, w.forward, s.source);
    }
}

void Report(double seconds) {
    auto take = [](std::atomic<uint32_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
    const uint32_t solves = take(g_solves), unplaced = take(g_unplaced), images = take(g_images), eyes = take(g_eyes),
                   notReady = take(g_notReady), noSlot = take(g_noSlot), noBody = take(g_noBody), late = take(g_late),
                   withDepth = take(g_withDepth), failed = take(g_failed), racked = take(g_racked), parted = take(g_parted);
    const uint64_t us = g_drawUs.exchange(0, std::memory_order_relaxed);
    if (!solves && !images) return;
    char guns[2][160] = {};
    {
        const SlowLocked lock(&g_lock);
        const Scene& s = TheScene();
        for (int i = 0; i < kArms; ++i) {
            const Arm a = static_cast<Arm>(i);
            const Place& w = s.WellNow(a);
            if (!w.ok) {
                std::snprintf(guns[i], sizeof(guns[i]), "no gun");
                continue;
            }
            std::snprintf(guns[i], sizeof(guns[i]), "weapon %u, %s x%.2f, well (%.2f, %.2f, %.2f) in the AC", s.WeaponNow(a),
                          ShapeText(s.LookNow(a).shape), s.LookNow(a).size, w.pos.x, w.pos.y, w.pos.z);
        }
    }
    const uint32_t size = g_depthSize.load(std::memory_order_relaxed);
    char depth[200];
    if (withDepth)
        std::snprintf(depth, sizeof(depth), "hidden by the scene's depth %ux%u (near %.2f m)", size >> 16, size & 0xFFFF,
                      static_cast<double>(FloatOf(g_depthB.load()) / std::max(1.0f - FloatOf(g_depthA.load()), 0.1f)));
    else
        std::snprintf(depth, sizeof(depth), "NOT hidden by anything: %s", g_depthWhy.load(std::memory_order_relaxed));
    char gpu[64] = "";
    if (const double ms = g_gpuMs.load(std::memory_order_relaxed); ms > 0) std::snprintf(gpu, sizeof(gpu), ", GPU %.3f ms an eye", ms);
    char racks[96] = "";
    if (racked) std::snprintf(racks, sizeof(racks), " (%u with a magazine at a hip)", racked);
    if (parted) std::snprintf(racks + std::strlen(racks), 48, " (%u with a part to press)", parted);
    Log("reload: the picture, %.0f s: %u eyes drawn of %u frames%s%s%s; frames without a body %u, with one a frame or more old %u, not "
        "ready %u, GPU behind %u, failed %u; %.0f us of Present's thread an eye%s | %u bodies (%u without the AC's place); L: %s; R: %s",
        seconds, eyes, images, racks, eyes ? ", " : "", eyes ? depth : "", noBody, late, notReady, noSlot, failed,
        eyes ? static_cast<double>(us) / eyes : 0.0, gpu, solves, unplaced, guns[0], guns[1]);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("reload view");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double lastReport = Now();
    while (!exiting::Leaving()) {
        PollFile();
        if (g_on.load(std::memory_order_acquire) && !exiting::Quiet()) {
            if (g_asked.load(std::memory_order_acquire) && !g_ready.load(std::memory_order_acquire)) Build();
            if (g_listBones || g_useBone) Survey();
            PlanWells();
            TellWells();
            const double now = Now();
            if (now - lastReport >= 5.0) {
                Report(now - lastReport);
                lastReport = now;
            }
        }
        Sleep(250);
    }
    return 0;
}

// The parts that glow: where each one's bone is in the gun now. While our hold has it (PartHold.h), what the hold keeps in the
// game's pose: a read of that pose could fall between the game's write and ours, and show it shut for a frame. Else the
// game's own, read at the moment the arms are solved. Said once each time one begins to glow.
void FindParts(BodyIn* in) {
    static int said[kArms] = {-1, -1};
    static watch::RawPose raw;
    static parthold::HeldPose held;
    for (int i = 0; i < kArms; ++i) {
        const PartLight& l = in->racks.part[i];
        if (!in->haveRacks || l.at < 0) {
            said[i] = -1;
            continue;
        }
        const Arm arm = static_cast<Arm>(i);
        PartNow& now = in->part[i];
        WeaponPlan p;
        watch::Watched w;
        Xf bone;
        int composed = 0;
        const char* why = nullptr;
        PartsWanted wanted;
        if (!plans::Plan(arm, l.weapon, &p) || l.at >= p.parts) why = "its plan is not there any more";
        else if (p.plain) {  // no bone: the plate alone is the rack, and goes with the hand
            const PartStep& s = p.part[l.at];
            const bool mine = LatestParts(&wanted) && wanted.hold[i] && wanted.weapon[i] == l.weapon;
            now.step = s;
            now.bone = s.shut;
            now.bone.t = now.bone.t + (s.open.t - s.shut.t) * (mine ? wanted.open[i][l.at] : 0.0f);
            now.reach = 0;
            now.ok = true;
        } else if (!watch::Latest(arm, &w) || w.weapon != l.weapon || !w.rig || !w.rig->measured) why = "the weapon's bones are not read now";
        else if (const int k = p.part[l.at].bone; parthold::LatestHeld(arm, &held) && held.weapon == l.weapon && k >= 0 && k < held.bones && held.moved[k])
            bone = body::FromQs(held.posed[k]);
        else if (!watch::ReadRaw(bridge::Mem(), w, &raw) || !watch::DecodeOne(raw, w.rig->parents, p.part[l.at].bone, &bone, &composed))
            why = "its bone could not be read";
        if (!why && !p.plain) {
            now.step = p.part[l.at];
            now.bone = body::Compose(bone, w.rig->toWeapon);
            float low = 0, high = 0;
            for (const Xf& r : w.rig->rest) {
                const float x = body::Compose(r, w.rig->toWeapon).t.x;
                low = std::min(low, x);
                high = std::max(high, x);
            }
            now.reach = high - low;
            now.ok = true;
        }
        if (said[i] == l.at) continue;
        said[i] = l.at;
        if (why) {
            Log("reload: the %s weapon %u's part %d is to be pressed but does NOT glow: %s", i ? "right" : "left", l.weapon, l.at + 1, why);
            continue;
        }
        PartBox box;
        bool on;
        {
            const Locked lock;
            box = g_config->BoxOf(l.weapon, now.step, now.reach);
            on = g_config->partGlow;
        }
        Log("reload: the %s weapon %u's part %d is to be pressed and %s: a plate of %.2f x %.2f x %.2f m on bone %d, which is %.2f m from shut (`part_box`)",
            i ? "right" : "left", l.weapon, l.at + 1, on ? "GLOWS" : "does not glow (`part_glow off`)", box.length, box.wide, box.thick, now.step.bone,
            camwrite::Len(now.bone.t - now.step.shut.t));
    }
}

}  // namespace

void Start(bool (*ammo)(Arm arm, Ammo* out)) {
    if (g_started.exchange(true)) return;
    g_ammo = ammo;
    g_dir = ExeDir();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

bool WellOf(Arm arm, const Carrier& ac, Place* out) {
    if (!g_on.load(std::memory_order_acquire)) return false;
    const Xf at = body::FromQs({ac.pos, ac.turn, V3{1, 1, 1}});
    const Locked lock;
    return TheScene().WellOf(arm, at, out);
}

bool GunOf(Arm arm, const Carrier& ac, Place* out) {
    *out = Place{};
    if (!g_on.load(std::memory_order_acquire)) return false;
    const Xf at = body::FromQs({ac.pos, ac.turn, V3{1, 1, 1}});
    const Locked lock;
    const Place& p = g_gun[static_cast<int>(arm)];
    if (p.ok) *out = Through(p, at);
    return out->ok;
}

void OnEvent(const Flow& flow, const Ammo ammo[kArms]) {
    if (!g_on.load(std::memory_order_acquire)) return;
    const double now = Now();
    const Locked lock;
    TheScene().Happened(flow, ammo, now);
}

void AfterSolve(const vrik::Solution& s, int leftWeapon, int rightWeapon) {
    if (!g_on.load(std::memory_order_acquire)) return;
    BodyIn in;
    in.frame = s.frame;
    in.at = Now();
    in.placed = s.placed;
    in.pos = s.acPos;
    in.turn = s.acTurn;
    const int bones[kArms] = {leftWeapon, rightWeapon};
    Place gun[kArms];
    for (int i = 0; i < kArms; ++i) {
        if (bones[i] < 0 || bones[i] >= s.bones) continue;
        in.haveWeapon[i] = true;
        in.weapon[i] = body::FromQs(s.solved[bones[i]]);
        gun[i].ok = s.placed;
        gun[i].pos = in.weapon[i].t;
        gun[i].x = in.weapon[i].r0;
        gun[i].y = in.weapon[i].r1;
        gun[i].z = in.weapon[i].r2;
    }
    in.haveFlow = LatestFlow(&in.flow);
    in.haveRacks = LatestRacks(&in.racks);
    FindParts(&in);
    Ammo ammo[kArms];
    if (g_ammo)
        for (int i = 0; i < kArms; ++i)
            if (!g_ammo(static_cast<Arm>(i), &ammo[i])) ammo[i].ok = false;
    g_solves.fetch_add(1, std::memory_order_relaxed);
    if (!s.placed) g_unplaced.fetch_add(1, std::memory_order_relaxed);
    const Locked lock;
    for (int i = 0; i < kArms; ++i) g_gun[i] = gun[i];
    for (int i = 0; i < kArms; ++i) TheScene().SetAmmo(static_cast<Arm>(i), ammo[i]);
    TheScene().Step(in, *g_config);
}

bool Wants() { return g_draws.load(std::memory_order_relaxed); }

void DrawEye(const EyeShot& e) {
    if (!e.right) g_picture.ok = false;
    if (!g_draws.load(std::memory_order_acquire) || exiting::Quiet() || !e.image || !e.queue || !e.tag) return;
    Painter& painter = ThePainter();
    const double t0 = Now();
    if (!e.right) g_picture.ok = Prepare(e, painter);
    if (!g_picture.ok) return;

    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return;
    EyeImage to;
    to.image = e.image;
    to.eye = MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = LensFrom(e.depthA, e.depthB);
    to.hidden = g_picture.xray ? 0.25f : 0.0f;
    to.readLight = !e.right;
    to.timed = g_picture.timed;
    const char* why = "";
    if (g_picture.noDepth) why = "mesh nodepth";
    else if (!e.depth) why = "the scene's depth was not found among the frame's targets";
    else if (const D3D12_RESOURCE_DESC d = e.depth->GetDesc(); Painter::DepthUsable(d, &why)) {
        to.depth = e.depth;
        to.depthState = e.depthState;
        g_depthSize.store(static_cast<uint32_t>(d.Width) << 16 | (d.Height & 0xFFFF), std::memory_order_relaxed);
        g_depthA.store(Bits(to.lens.a), std::memory_order_relaxed);
        g_depthB.store(Bits(to.lens.b), std::memory_order_relaxed);
        g_withDepth.fetch_add(1, std::memory_order_relaxed);
    }
    g_depthWhy.store(why, std::memory_order_relaxed);
    bool drawn;
    {
        const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
        drawn = painter.Draw(e.queue, to, g_picture.items.data(), g_picture.count, g_picture.lights.data(), kMostLights);
    }
    (drawn ? g_eyes : g_failed).fetch_add(1, std::memory_order_relaxed);
    g_drawUs.fetch_add(static_cast<uint64_t>((Now() - t0) * 1e6), std::memory_order_relaxed);
}

}  // namespace rv::reload::view
