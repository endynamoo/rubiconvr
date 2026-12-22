// The energy blade in the hand, the live part (blade/Blade.h). What is decided is BladeFlow.h's; this file only reads the
// weapon, the trigger and the arm, and hands the answer on.
//
// Threads: the arms' thread (body/Vrik.cpp) calls AfterArms; a thread of ours reads the settings file every 250 ms,
// writes the line a second, and steps the flow only when the arms have stopped (a menu, the garage), so that the blade
// goes out and the sound hears of it. g_stepLock lets one of them step at a time; ours only tries it. Neither is the
// game's or OpenXR's thread.
#include "blade/Blade.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "aim/BarrelAim.h"
#include "blade/BladeConfig.h"
#include "blade/BladeFlow.h"
#include "blade/BladeInput.h"
#include "blade/BladeWeapon.h"
#include "body/VrikFrame.h"
#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "input/PadSnapshot.h"
#include "platform/CleanExit.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"
#include "xr/XrInput.h"

namespace rv::blade {
namespace {

constexpr uint64_t kFreshMs = 250;     // a Blade, a pad: older is none
constexpr uint64_t kStoppedMs = 1000;  // no step for this long in a scene that draws: the arms are off

const char* Side(int arm) { return arm == 0 ? "left" : "right"; }

struct TuningNow {
    Tuning tuning;
    uint32_t on = 0;
};
NewestBox<Blade> g_blade;       // written under g_stepLock only
NewestBox<TuningNow> g_tuning;  // our thread only

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};
std::atomic<uint64_t> g_stepAt{0};  // the newest step in play, GetTickCount64
std::atomic<bool> g_live{false};    // since then nobody has told the flow that it is over

std::atomic<decltype(Parts::energy)> g_energy{nullptr};
std::atomic<decltype(Parts::cost)> g_cost{nullptr};
std::atomic<decltype(Parts::hits)> g_hits{nullptr};
std::atomic<decltype(Parts::draw)> g_draw{nullptr};
std::atomic<decltype(Parts::event)> g_event{nullptr};
std::atomic<decltype(Parts::inHand)> g_inHand{nullptr};

// The settings, and what the line a second says: held for a copy only.
SRWLOCK g_lock = SRWLOCK_INIT;
Config g_cfg;

struct Second {
    uint32_t steps = 0, paused = 0, unplaced = 0, untracked = 0;
    float peak = 0, level = 0, trigger = 0;
    bool withhold = false;
    Blade blade;
};
Second g_second;

// ---- Under g_stepLock ---------------------------------------------------------------------------------------------

SRWLOCK g_stepLock = SRWLOCK_INIT;
BladeFlow g_flow;
WeaponReader g_reader;
ArmWeapon g_weapon[kArms];   // as last read
bool g_saidWeapon[kArms] = {};
const char* g_saidWhy[kArms] = {"", ""};
int g_arm = 0;
uint32_t g_refGen = 0, g_hitsSeen = 0, g_hitsAll = 0, g_jumpsSaid = 0;
bool g_haveHits = false;
double g_litAt = 0;

// A weapon that changed, once.
void TellWeapon(int arm, const ArmWeapon& w, const Config& c) {
    if (!w.read) {
        if (g_saidWhy[arm] == w.why) return;
        g_saidWhy[arm] = w.why;
        Log("blade: the %s arm's weapon is not read: %s", Side(arm), w.why);
        return;
    }
    g_saidWhy[arm] = "";
    if (g_saidWeapon[arm] && g_weapon[arm].Same(w)) return;
    g_saidWeapon[arm] = true;
    if (w.empty) {
        Log("blade: the %s arm holds no weapon", Side(arm));
        return;
    }
    Log("blade: the %s arm's weapon is %d (type %d, magazine %d, rounds %d, cooling %.2f): %s; %s", Side(arm), w.id, w.type, w.size,
        w.rounds, w.cooling, w.melee ? "a MELEE weapon" : "not a melee weapon",
        IsBlade(w, arm, c) ? "its trigger switches the blade" : "its trigger is the game's");
}

void Tell(Event e, const Blade& b, double now, const Config& c) {
    switch (e) {
        case Event::Lit:
            g_litAt = now;
            if (b.energyShare < 0) Log("blade: LIT in the %s hand (energy not read%s)", Side(b.arm), c.sim ? ", sim" : "");
            else Log("blade: LIT in the %s hand, %.0f %% of the energy left", Side(b.arm), b.energyShare * 100);
            break;
        case Event::WentOut:
            Log("blade: OUT after %.1f s: %s (%u swings, %u hits so far)", now - g_litAt, OffText(b.why), b.swings, b.hits);
            break;
        case Event::NoPower: Log("blade: a pull of the %s trigger, but no energy to light it", Side(b.arm)); break;
        default: break;  // swings and hits: in the line a second
    }
}

void Hand(const Output& out, double now, const Config& c) {
    Blade b = out.blade;
    b.tickMs = GetTickCount64();
    b.hits = g_hitsAll;
    bool hit = false;
    const auto hits = g_hits.load(std::memory_order_acquire);
    if (hits && !c.sim) {
        const uint32_t all = hits(b);
        if (g_haveHits && all != g_hitsSeen) {
            g_hitsAll += all - g_hitsSeen;
            hit = true;
        }
        g_hitsSeen = all;
        g_haveHits = true;
        b.hits = g_hitsAll;
    }
    // Out first: whoever hears of an event reads the Blade it belongs to.
    g_blade.Write(b);
    if (const auto draw = g_draw.load(std::memory_order_acquire)) draw(b);
    const auto event = g_event.load(std::memory_order_acquire);
    for (int i = 0; i < out.events; ++i) {
        Tell(out.event[i], b, now, c);
        if (event) event(out.event[i], b);
    }
    if (hit && event) event(Event::Hit, b);
}

bool Energy(float dt, bool on, float* share, const Config& c) {
    const auto part = g_energy.load(std::memory_order_acquire);
    *share = -1;
    if (!part) return true;
    if (!c.sim && !c.always) return part(dt, on, share);
    part(dt, false, share);  // only what is left
    return true;
}

// Which arm's weapon is the blade: the one it is in, while it is one; else the first that is.
int PickArm(const Config& c) {
    if (IsBlade(g_weapon[g_arm], g_arm, c)) return g_arm;
    for (int arm = 0; arm < kArms; ++arm)
        if (IsBlade(g_weapon[arm], arm, c)) return arm;
    return g_arm;
}

void Count(const Input& in, const Output& out) {
    AcquireSRWLockExclusive(&g_lock);
    Second& s = g_second;
    ++s.steps;
    if (in.mode == Mode::Paused) ++s.paused;
    if (!in.placed) ++s.unplaced;
    if (!in.tracked) ++s.untracked;
    s.peak = std::max(s.peak, out.blade.tipSpeed);
    s.level = std::max(s.level, out.blade.swing);
    s.trigger = in.trigger;
    s.withhold = out.withhold;
    s.blade = out.blade;
    s.blade.hits = g_hitsAll;
    ReleaseSRWLockExclusive(&g_lock);
}

Config CfgNow() {
    AcquireSRWLockShared(&g_lock);
    const Config c = g_cfg;
    ReleaseSRWLockShared(&g_lock);
    return c;
}

void Step(const ArmsNow& a) {
    const Config c = CfgNow();
    const uint64_t ms = GetTickCount64();
    const uint32_t tick = static_cast<uint32_t>(ms);

    Input in;
    in.now = a.now;
    in.frame = a.frame;
    padsnapshot::Published pad;
    in.controls = xrinput::NewestPad(pad) && padsnapshot::Live(pad, ms, kFreshMs);
    // Another program has the controls, or the game stands still: the trigger is a menu's. No pad for a moment while the
    // game plays: BladeFlow has the time for that.
    const bool unfocused = xrinput::NewestPad(pad) && !(pad.flags & padsnapshot::kFocused);
    in.mode = !camwrite::AcEyesOn() ? Mode::Away : unfocused || stereo::gameeyes::SceneStill() ? Mode::Paused : Mode::Play;

    // The weapons.
    if (a.player) {
        ArmWeapon now[kArms];
        g_reader.Read(bridge::Mem(), bridge::Table(), a.player, now);
        for (int arm = 0; arm < kArms; ++arm) {
            TellWeapon(arm, now[arm], c);
            if (now[arm].read) g_weapon[arm] = now[arm];
        }
        g_arm = PickArm(c);
        in.weaponRead = now[g_arm].read;
        in.blade = IsBlade(now[g_arm], g_arm, c);
    }
    in.arm = g_arm;
    const auto inHand = g_inHand.load(std::memory_order_acquire);
    in.inHand = !inHand || inHand(g_arm);

    // The controller.
    if (in.controls) in.trigger = (g_arm == 0 ? pad.pad.leftTrigger : pad.pad.rightTrigger) / 255.0f;
    if (a.hands && a.hands->valid[g_arm]) {
        const stereo::Pose& p = a.hands->grip[g_arm];
        in.tracked = true;
        in.poseNs = a.hands->displayTime;
        in.hand = {p.p.x, p.p.y, p.p.z};
        in.handTurn = p.q;
    }
    in.recentred = a.refGen != g_refGen;
    g_refGen = a.refGen;

    // The arm as posed: what the picture shows.
    const int bone = a.weaponBone[g_arm], hand = a.handBone[g_arm];
    if (a.placed && a.report && a.pose && bone >= 0 && bone < a.pose->bones && hand >= 0 && hand < a.pose->bones &&
        Len(a.pose->solved[bone].t - a.pose->solved[hand].t) <= aim::kWeaponNear) {
        const vrik::ArmReport& arm = a.report->arm[g_arm];
        Posed p;
        p.weapon = a.pose->solved[bone];
        p.barrel = a.barrel[g_arm];
        p.up = a.up[g_arm];
        p.pos = a.pos;
        p.turn = a.turn;
        p.lean = a.lean;
        p.yawRad = a.yawRad;
        p.flipX = a.flipX;
        p.muzzle = arm.muzzle;
        p.viewMuzzle = arm.viewMuzzle;
        in.line = LineOf(p, c);
        in.placed = true;
        in.own = arm.posed && arm.fade >= 0.99f;
    }

    const Output out = g_flow.Step(in, c, [&](float dt, bool on, float* share) { return Energy(dt, on, share, c); });
    for (int arm = 0; arm < kArms; ++arm) input::Publish(arm, arm == g_arm && out.withhold, tick);
    Hand(out, in.now, c);
    Count(in, out);
    g_stepAt.store(ms, std::memory_order_release);
    g_live.store(in.mode != Mode::Away, std::memory_order_release);
}

// ---- Our thread --------------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
bool g_waitingLogged = false;
uint32_t g_saidWithheld = 0, g_saidAsked = 0;
double g_qpcPerSec = 1;

double Seconds() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return static_cast<double>(q.QuadPart) / g_qpcPerSec;
}

// The arms have stopped (or the file is gone): the blade is out, and whoever listens hears it. False: the arms' thread
// is in a step, so they have not.
bool StepAway() {
    if (!TryAcquireSRWLockExclusive(&g_stepLock)) return false;
    if (g_live.exchange(false, std::memory_order_acq_rel)) {
        const Config c = CfgNow();
        Input in;
        in.now = Seconds();
        in.arm = g_arm;
        const Output out = g_flow.Step(in, c, [](float, bool, float*) { return false; });
        const uint32_t tick = static_cast<uint32_t>(GetTickCount64());
        for (int arm = 0; arm < kArms; ++arm) input::Publish(arm, false, tick);
        Hand(out, in.now, c);
        g_reader.Reset();
    }
    ReleaseSRWLockExclusive(&g_stepLock);
    return true;
}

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
    char buf[4096];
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
    g_hadFile = has;
    g_text = text;
    ConfigParse p;
    if (has) p = ParseConfig(text);
    AcquireSRWLockExclusive(&g_lock);
    g_cfg = p.config;
    ReleaseSRWLockExclusive(&g_lock);
    g_tuning.Write({p.config.tuning, p.config.on ? 1u : 0u});
    if (const auto cost = g_cost.load(std::memory_order_acquire)) cost(p.config.tuning.drainShare, p.config.tuning.igniteShare);
    g_on.store(p.config.on, std::memory_order_release);
    g_waitingLogged = false;
    if (!has) {
        Log("blade: %ls is gone: off, the trigger does the game's own slash", kFile);
        return;
    }
    Log("blade: %ls: %s%s%s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(),
        p.others.empty() ? "" : "; not the hand's words: ", p.others.c_str());
    if (!p.config.on) return;
    std::string none;
    auto missing = [&](bool there, const char* what) {
        if (!there) none += std::string(none.empty() ? "" : ", ") + what;
    };
    missing(g_energy.load(std::memory_order_acquire), "energy (it costs nothing)");
    missing(g_hits.load(std::memory_order_acquire), "hits (it cuts nothing)");
    missing(g_inHand.load(std::memory_order_acquire), "holsters (its weapon counts as in the hand)");
    if (!none.empty()) Log("blade: this build has no %s", none.c_str());
}

void OnceASecond() {
    AcquireSRWLockExclusive(&g_lock);
    const Second s = g_second;
    g_second = Second{};
    const bool log = g_cfg.log;
    ReleaseSRWLockExclusive(&g_lock);
    if (!s.steps) {
        if (!g_waitingLogged && camwrite::AcEyesOn()) {
            g_waitingLogged = true;
            Log("blade: waiting for the arms: rubiconvr_vrik.txt needs `arms on` (the blade is in the AC's hand)");
        }
        return;
    }
    g_waitingLogged = false;
    if (!log || !s.blade.there) return;
    const Blade& b = s.blade;
    const uint32_t withheld = input::g_withheld.load(std::memory_order_relaxed), asked = input::g_asked.load(std::memory_order_relaxed);
    char energy[32] = "not read";
    if (b.energyShare >= 0) std::snprintf(energy, sizeof(energy), "%.0f %%", b.energyShare * 100);
    Log("blade: %s hand, %s (out %.2f), energy %s; tip up to %.0f m/s against the AC, swing up to %.2f, %u swings, %u hits; trigger %.2f %s "
        "(%u pulled reads withheld, %u slashes asked); root (%.1f,%.1f,%.1f) tip (%.1f,%.1f,%.1f); %u steps, %u paused, %u without a line, "
        "%u without the controller",
        Side(b.arm), b.on ? "ON" : "off", b.lit, energy, s.peak, s.level, b.swings, b.hits, s.trigger,
        s.withhold ? "is the blade's" : "goes to the game", withheld - g_saidWithheld, asked - g_saidAsked, b.root.x, b.root.y, b.root.z,
        b.tip.x, b.tip.y, b.tip.z, s.steps, s.paused, s.unplaced, s.untracked);
    g_saidWithheld = withheld;
    g_saidAsked = asked;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("blade");
    uint64_t lastSecond = 0;
    while (!exiting::Leaving()) {
        PollFile();
        const uint64_t now = GetTickCount64();
        const bool on = g_on.load(std::memory_order_acquire);
        if (g_live.load(std::memory_order_acquire)) {
            const uint64_t at = g_stepAt.load(std::memory_order_acquire), age = now > at ? now - at : 0;
            // A pause draws no scene, so no camera is written and nobody steps: the blade waits for it.
            const bool stopped = age > kFreshMs && (!camwrite::AcEyesOn() || (age > kStoppedMs && !stereo::gameeyes::SceneStill()));
            if (!on || stopped) StepAway();
        }
        if (on && now - lastSecond >= 1000) {
            lastSecond = now;
            OnceASecond();
        }
        cleanexit::Pause(250);
    }
    return 0;
}

}  // namespace

void Use(const Parts& parts) {
    g_energy.store(parts.energy, std::memory_order_release);
    g_cost.store(parts.cost, std::memory_order_release);
    g_hits.store(parts.hits, std::memory_order_release);
    g_draw.store(parts.draw, std::memory_order_release);
    g_event.store(parts.event, std::memory_order_release);
    g_inHand.store(parts.inHand, std::memory_order_release);
}

bool Latest(Blade* out) {
    Blade b;
    if (!g_on.load(std::memory_order_acquire) || !g_blade.Read(&b)) return false;
    const uint64_t now = GetTickCount64();
    if (now > b.tickMs && now - b.tickMs > kFreshMs) return false;
    *out = b;
    return true;
}

bool LatestTuning(Tuning* out) {
    TuningNow t;
    if (!g_tuning.Read(&t) || !t.on) return false;
    *out = t.tuning;
    return true;
}

bool AskSlash(int arm) { return input::AskSlash(arm, static_cast<uint32_t>(GetTickCount64())); }

bool Wanted() { return g_on.load(std::memory_order_acquire); }

void AfterArms(const ArmsNow& a) {
    if (!Wanted()) return;
    AcquireSRWLockExclusive(&g_stepLock);  // ours holds it only for a step of its own, when these have stopped
    if (Wanted()) Step(a);
    ReleaseSRWLockExclusive(&g_stepLock);
}

void Start() {
    if (g_started.exchange(true)) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerSec = static_cast<double>(f.QuadPart);
    g_dir = ExeDir();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("blade: watching for %ls (the melee weapon's trigger switches an energy blade; off without it)", kFile);
}

}  // namespace rv::blade
