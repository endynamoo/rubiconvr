// A weapon's own parts, held where the player has them: the live part (reload/PartHold.h has the why and the maths,
// part_hold_selftest the proof). This file has the words' file, the thread, the trial and the log.
#include "reload/PartHold.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "reload/WeaponAmmo.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"

namespace rv::reload::parthold {
namespace {

constexpr wchar_t kFile[] = L"rubiconvr_reload.txt";
constexpr uint64_t kSettledMs = 2000;  // after a reload the gun may go on moving by a clock of its own: no rest before this
constexpr uint64_t kSayWhyMs = 5000;

std::atomic<bool> g_started{false};
Sources g_sources;  // set before the thread runs
std::wstring g_dir;
bridge::Memory g_mem;  // our thread's own: its loop would stand in the arms' way at the shared one's lock

stereo::SeqBox<HeldPose> g_held[kArms];     // one writer: our thread
std::atomic<uint64_t> g_liveAt[kArms]{};    // the last time something of ours was in

// ---- Our thread's ---------------------------------------------------------------------------------------------------------

Config g_cfg;
std::string g_text;
bool g_hadFile = false;

struct ArmState {
    ArmParts parts;
    WeaponPlan plan;                // of the weapon `planFor`; kept while its parts go home
    uint32_t planFor = 0;
    uint32_t published = 0;         // parts.answers as last published
    bool told = false;              // LatestHeld says something
    Ammo ammo;
    uint64_t reloadAt = 0;          // the last time a reload ran or the magazine was empty
    watch::Watched gun;
    // This second's.
    double gapFrom = 0, gap = 0;    // the longest between two looks while ours was in
    uint32_t holds = 0;
    bool wasHeld = false;
    const char* why = "";
};
ArmState g_arm[kArms];

struct TrialState {
    Trial trial;
    Lifted watching;                // the reload that runs
    int bone = -1, fell = -1;       // learned from a whole one: what went up, what fell out, and
    Qs open;                        // ... where the first stood at its highest
    float metres = 0;
    uint32_t weapon = 0;
    bool wasEmpty = false, reloads = false, due = false;
    uint64_t saidAt = 0;
} g_trial;

double Seconds() {
    static const double perTick = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * perTick;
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
    if (ok) out->assign(buf, got);
    return ok != 0;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    const Config was = g_cfg;
    g_hadFile = has;
    g_text = text;
    ConfigParse p;
    if (has) p = ParseConfig(text);
    g_cfg = p.config;
    if (was.test != g_cfg.test || was.testNow != g_cfg.testNow || was.testBone != g_cfg.testBone ||
        was.testHide != g_cfg.testHide || was.testUp != g_cfg.testUp)
        g_trial = TrialState{};
    if (!has) {
        Log("parts: hold: %ls is gone: every part of the guns is the game's", kFile);
        return;
    }
    Log("parts: hold: %ls: %s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    if (g_cfg.on && g_cfg.write && !bridge::Has(bridge::Feature::BodyWrite))
        Log("parts: hold: the bridge's body write is OFF (rubiconvr_bridge_status.txt says why): nothing is written");
}

const char* Side(int arm) { return arm ? "R" : "L"; }
const char* BoneName(const watch::Watched& w, int i) {
    return w.rig && i >= 0 && static_cast<size_t>(i) < w.rig->names.size() ? w.rig->names[static_cast<size_t>(i)].c_str() : "?";
}
const char* ModelName(const watch::Watched& w) { return w.rig ? w.rig->model.c_str() : "?"; }

// ---- The trial (right arm) -----------------------------------------------------------------------------------------------

// A direction of the weapon bone's frame in the weapon model's own space (the right gun's upper side is that frame's +y, its
// barrel +x: docs/HAND-RAY.md).
V3 InModel(const Gun& g, V3 v) { return vrik::UnitOr(body::ApplyDir(body::InvRigid(g.toWeapon), v), v); }

void WatchReload(ArmState& s, bool empty) {
    TrialState& t = g_trial;
    const bool runs = empty || (s.ammo.ok && s.ammo.reloading);
    // To the end of the gun's own movement, and never while the parts are ours.
    const bool moves = runs || (t.reloads && GetTickCount64() < s.reloadAt + 500);
    if (moves && !t.reloads) t.watching.Reset();
    // Which way is up is known once the gun's place in the hand is measured.
    if (moves && s.gun.rig->measured && s.parts.Knows(s.gun.rig) && s.parts.RestSeen() && !s.parts.Live() && !s.parts.Holds())
        t.watching.See(s.parts.TheGun(), s.parts.Now().model, InModel(s.parts.TheGun(), {0, 1, 0}), InModel(s.parts.TheGun(), {1, 0, 0}));
    if (t.reloads && !moves && t.bone < 0) {
        if (t.watching.bone >= 0) {
            t.bone = t.watching.bone;
            t.open = t.watching.open;
            t.metres = t.watching.metres;
            t.fell = t.watching.fell;
            t.due = true;  // shown at once, not only at the next empty magazine
            Log("parts: test: the game's reload lifts bone %d '%s' (on '%s') most, %.2f m, and bone %d '%s' falls out: tried now, and at every "
                "empty magazine",
                t.bone, BoneName(s.gun, t.bone), BoneName(s.gun, s.parts.TheGun().parents[static_cast<size_t>(t.bone)]), t.metres, t.fell,
                t.fell < 0 ? "none" : BoneName(s.gun, t.fell));
        } else {
            Log("parts: test: no bone of this gun was seen to go up in that reload%s: write `parts test bone N UP`",
                !s.gun.rig->measured ? " (its place in the hand is not measured yet: once more in a few seconds)"
                : s.parts.RestSeen() ? ""
                                     : " (how it stands at rest was not seen: leave it loaded and still for three seconds first)");
        }
    }
    t.reloads = moves;
}

// What the trial holds now; false: nothing.
bool TrialWant(ArmState& s, double now, bool play, Want* want) {
    TrialState& t = g_trial;
    if (!g_cfg.test || !play || !s.gun.ok || !s.gun.rig) {
        t.trial.Reset();
        return false;
    }
    if (t.weapon != s.gun.weapon) {
        t = TrialState{};
        t.weapon = s.gun.weapon;
    }
    const bool empty = s.ammo.ok && s.ammo.weapon == s.gun.weapon && ByHand(s.ammo.feed) && s.ammo.inMagazine == 0;
    const bool told = g_cfg.testBone >= 0 || g_cfg.testHide >= 0;
    if (!told) WatchReload(s, empty);
    const Gun& gun = s.parts.TheGun();
    const int bones = static_cast<int>(gun.home.size()), bone = told ? g_cfg.testBone : t.bone;
    int hide = told ? g_cfg.testHide : t.fell;
    const bool can = bone < bones && hide < bones && (bone >= 0 || hide >= 0);
    const bool start = can && s.parts.Knows(s.gun.rig) && (g_cfg.testNow || t.due || (empty && !t.wasEmpty));
    t.wasEmpty = empty;
    const bool ran = t.trial.Runs();
    const float share = t.trial.Step(now, start);
    if (t.trial.Runs() && !ran) {
        t.due = false;
        Qs open = t.open;
        if (g_cfg.testBone >= 0) {
            open = gun.home[static_cast<size_t>(bone)];
            open.t = open.t + InModel(gun, {0, 1, 0}) * g_cfg.testUp;
        }
        WeaponPlan plan = TrialPlan(gun, s.gun.weapon, bone, open, hide);
        // The weapon's own plan knows its magazine better than one reload seen in passing.
        WeaponPlan real;
        if (!told && g_sources.plan && g_sources.plan(Arm::Right, s.gun.weapon, &real) && real.ok && real.magazineBone >= 0 &&
            real.magazineBone != bone) {
            plan.magazineBone = hide = real.magazineBone;
            plan.magazineIn = real.magazineIn;
            plan.magazineWith = real.magazineWith;
            plan.into = real.into;
        }
        s.plan = plan;
        s.planFor = s.gun.weapon;
        char up[160] = "", away[160] = "";
        if (bone >= 0)
            std::snprintf(up, sizeof(up), "bone %d '%s' is HELD UP for %.0f s and let down in %.1f s", bone, BoneName(s.gun, bone), Trial::kUp,
                          Trial::kDown);
        if (plan.magazineBone >= 0)
            std::snprintf(away, sizeof(away), "bone %d '%s' is OUT OF SIGHT for %.0f s", hide, BoneName(s.gun, hide), Trial::kUp);
        Log("parts: test: LOOK AT THE RIGHT GUN (%s): %s%s%s%s", ModelName(s.gun), up, *up && *away ? "; " : "", away,
            s.gun.rig->measured ? "" : " (how it stands in the hand is not measured yet: 'up' may be another way)");
    } else if (ran && !t.trial.Runs()) {
        Log("parts: test: over; the gun is the game's again");
    }
    if (share < 0) {
        const uint64_t ms = GetTickCount64();
        if (!can && ms >= t.saidAt + kSayWhyMs) {
            t.saidAt = ms;
            if (told) Log("parts: test: the right gun has %d bones: no bone %d", bones, std::max(bone, hide));
            else Log("parts: test: waits for one whole reload of the game's own (empty the right magazine)%s",
                     s.parts.RestSeen() ? "" : "; the gun was not seen at rest yet");
        }
        return false;
    }
    want->hold = true;
    want->open[0] = share;
    want->magazineOut = share >= 1;
    return true;
}

// ---- One look at one arm ---------------------------------------------------------------------------------------------------

void Publish(int arm, ArmState& s, uint64_t ms) {
    if (!s.parts.Holds()) {
        if (s.told) g_held[arm].Write(HeldPose{});
        s.told = false;
        return;
    }
    if (s.told && s.published == s.parts.answers) return;
    const Answer& a = s.parts.Held();
    const Pose& game = s.parts.Game();
    HeldPose h;
    h.tickMs = ms;
    h.weapon = s.gun.weapon;
    h.generation = s.gun.generation;
    h.bones = static_cast<int32_t>(std::min(a.moved.size(), static_cast<size_t>(kMostBones)));
    for (int i = 0; i < h.bones; ++i) {
        const size_t k = static_cast<size_t>(i);
        h.moved[i] = a.moved[k];
        h.game[i] = game.model[k];
        h.posed[i] = a.pose.model[k];
    }
    g_held[arm].Write(h);
    s.published = s.parts.answers;
    s.told = true;
}

// True: something is held, look again at once.
bool LookAt(int arm, bool play, uint64_t player, uint64_t skeletonVt, const PartsWanted* wanted) {
    ArmState& s = g_arm[arm];
    const double now = Seconds();
    const uint64_t ms = GetTickCount64();
    if (!watch::Latest(static_cast<Arm>(arm), &s.gun)) s.gun = watch::Watched{};
    if (!weaponammo::Latest(static_cast<Arm>(arm), &s.ammo)) s.ammo.ok = false;
    if (!s.ammo.ok || s.ammo.reloading || s.ammo.inMagazine <= 0) s.reloadAt = ms;

    ArmParts::In in;
    in.now = now;
    in.target = TargetOf(s.gun, skeletonVt, &watch::StillThere);
    in.rig = s.gun.rig;
    in.player = player;
    in.may = play && s.gun.ok;
    in.write = g_cfg.write && bridge::Has(bridge::Feature::BodyWrite);
    in.inside = g_cfg.inside;
    in.atRest = s.ammo.ok && s.ammo.weapon == s.gun.weapon && ms >= s.reloadAt + kSettledMs;
    const bool trial = arm == static_cast<int>(Arm::Right) && TrialWant(s, now, play, &in.want);
    if (!trial && wanted) {
        in.want = WantOf(*wanted, arm, s.gun.weapon, ms);
        WeaponPlan plan;
        const bool has = in.want.hold && g_sources.plan && g_sources.plan(static_cast<Arm>(arm), s.gun.weapon, &plan) && plan.ok;
        if (has && plan.plain) {  // a rack without a bone (PartPlain.h): its bones stay the game's, and the watch may learn from them
            in.want = {};
        } else if (has) {
            s.plan = plan;
            s.planFor = s.gun.weapon;
        } else if (in.want.hold && s.planFor != s.gun.weapon) {
            in.want = {};
        }
    }
    if (s.planFor == s.gun.weapon && s.gun.weapon) in.plan = &s.plan;

    const bool was = s.parts.Live();
    const bool busy = s.parts.Step(g_mem, in);
    if (s.parts.Live() || was) g_liveAt[arm].store(ms, std::memory_order_release);
    if (was && s.gapFrom > 0) s.gap = std::max(s.gap, now - s.gapFrom);
    s.gapFrom = s.parts.Live() ? now : 0;
    if (busy) ++s.holds;
    if (*s.parts.why) s.why = s.parts.why;
    if (busy != s.wasHeld) {
        s.wasHeld = busy;
        if (busy)
            Log("parts: %s: the player has the parts of weapon %u (%s) now%s", Side(arm), s.gun.weapon, ModelName(s.gun),
                s.parts.RestSeen() ? "" : "; the gun was not seen at rest yet: its skeleton's rest pose serves");
        else
            Log("parts: %s: the parts are the game's again%s%s", Side(arm), *s.parts.why ? ": " : "", s.parts.why);
    }
    Publish(arm, s, ms);
    return busy;
}

void LogSecond() {
    for (int arm = 0; arm < kArms; ++arm) {
        ArmState& s = g_arm[arm];
        const Keeper::Counts c = s.parts.TakeCounts();
        if (s.holds) {
            std::string what;
            char b[200];
            for (int i = 0; i < std::min(s.plan.parts, kMostParts); ++i) {
                const int bone = s.plan.part[i].bone;
                const std::vector<Qs>& posed = s.parts.Held().pose.model;
                const std::vector<Qs>& home = s.parts.TheGun().home;
                if (bone < 0 || static_cast<size_t>(bone) >= std::min(posed.size(), home.size())) continue;
                const V3 d = posed[static_cast<size_t>(bone)].t - home[static_cast<size_t>(bone)].t;
                std::snprintf(b, sizeof(b), "%sbone %d '%s' (%+.2f, %+.2f, %+.2f) m from its rest", what.empty() ? "" : ", ", bone,
                              BoneName(s.gun, bone), d.x, d.y, d.z);
                what += b;
            }
            Log("parts: %s: HELD, %.2f the player's: %s | the game wrote over it %u time(s) this second (its local array %u, its model array "
                "%u), put in again at the same look; ours stood at %u of %u looks, the longest between two looks %.0f us; %u write(s), %u "
                "refused, %u looks into the middle of the game's own%s%s%s",
                Side(arm), s.parts.share, what.empty() ? "the magazine only" : what.c_str(), c.takes, c.of[kLocalArray], c.of[kModelArray],
                c.stood, c.looks, s.gap * 1e6, c.writes, c.refused, c.torn,
                s.parts.Both() ? "" : " | ONLY the model array: the local one is not this pose's", *s.why ? " | " : "", s.why);
        }
        s.holds = 0;
        s.gap = 0;
        s.why = "";
    }
}

// ---- The thread --------------------------------------------------------------------------------------------------------------

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("parts hold");
    // Windows 10 1803 and later; without it, Sleep(4) at whatever the process' timer runs at.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0, lastSecond = 0;
    while (!exiting::Leaving()) {
        const uint64_t ms = GetTickCount64();
        if (ms - lastPoll >= 250) {
            lastPoll = ms;
            PollFile();
        }
        bool live = false;
        for (const ArmState& s : g_arm) live |= s.parts.Live() || s.wasHeld;
        const bool on = g_hadFile && g_cfg.on && (g_cfg.test || g_sources.wanted);
        if (!on && !live) {  // one more round after the last word: what was held is let go
            Sleep(250);
            continue;
        }
        const bridge::AddressTable& t = bridge::Table();
        const bridge::Player player = bridge::Player::Find(g_mem, t);
        const bool play = on && player.Valid() && camwrite::AcEyesOn() && !exiting::Quiet();
        PartsWanted wanted;
        const bool said = play && g_sources.wanted && g_sources.wanted(&wanted);
        bool busy = false;
        for (int arm = 0; arm < kArms; ++arm)
            busy |= LookAt(arm, play, player.Valid() ? player.Address() : 0, t.Get(bridge::Addr::HkaSkeletonVtable), said ? &wanted : nullptr);
        if (ms - lastSecond >= 1000) {
            lastSecond = ms;
            LogSecond();
        }
        LARGE_INTEGER due;
        due.QuadPart = -40000;  // 4 ms
        if (busy) SwitchToThread();
        else if (!play) Sleep(50);
        else if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(4);
    }
    if (timer) CloseHandle(timer);
    return 0;
}

}  // namespace

void Start(const Sources& sources) {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::BodyRead)) {
        Log("parts: hold: the bridge's body read is OFF (rubiconvr_bridge_status.txt says why): the guns' parts are the game's this run");
        return;
    }
    g_sources = sources;
    g_dir = ExeDir();
    g_mem.Reset(&bridge::ProcessSpace(), bridge::Mem().Image());
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("parts: hold: watching for %ls (parts test: a trial without hands; parts off)", kFile);
}

bool Writing(Arm arm) {
    const uint64_t at = g_liveAt[static_cast<int>(arm)].load(std::memory_order_acquire);
    return at && GetTickCount64() < at + kFreshMs;
}

bool LatestHeld(Arm arm, HeldPose* out) {
    return g_held[static_cast<int>(arm)].Read(out) && out->bones > 0 && GetTickCount64() <= out->tickMs + kFreshMs;
}

}  // namespace rv::reload::parthold
