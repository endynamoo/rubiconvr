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
#include "blade/BladeFile.h"
#include "blade/BladeFlow.h"
#include "blade/BladeInput.h"
#include "blade/BladeWeapon.h"
#include "blade/KillSlowLive.h"
#include "blade/Sword.h"
#include "blade/Upkeep.h"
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
std::atomic<decltype(Parts::charge)> g_charge{nullptr};
std::atomic<decltype(Parts::burning)> g_burning{nullptr};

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

// The game's sword (blade/Sword.h, docs/GAME-SWORD.md).
constexpr double kAttackMost = 2.5;     // s: the game's own attack has overheated the weapon by then, or never started
sword::Rule g_sword;
bool g_swordEnd = false;                // used up: the flow puts it away in the next step
bool g_swordOut = false;                // as the last step left it
bool g_litNow = false;                  // a blade is out, or on its way in
sword::Cooler g_cool;                   // the overheating at the end
bool g_coolSaid = false, g_hot = false;
double g_hotAt = 0, g_askedAt = -1;
double g_swordAt = 0;                   // the last step in play
bool g_swordInPlay = false;
char g_noLight[96] = "";                // why a pull did not bring it out
uint32_t g_swungSaid = 0;               // `rules contact`: the last swing in the log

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
    char kind[48] = "not a melee weapon";
    if (w.melee) std::snprintf(kind, sizeof(kind), "a MELEE weapon of kind %d", KindOf(w.id));
    const bool blade = IsBlade(w, arm, c);
    char more[96] = "";
    if (w.melee && !blade && c.sword.on) std::snprintf(more, sizeof(more), " (`kind %d swing` in rubiconvr_sword.txt makes it a sword)", KindOf(w.id));
    Log("blade: the %s arm's weapon is %d (type %d, magazine %d, rounds %d, cooling %.2f): %s; %s%s", Side(arm), w.id, w.type, w.size,
        w.rounds, w.cooling, kind, blade ? "its trigger switches the blade" : "its trigger and its attack are the game's", more);
}

void Tell(Event e, const Blade& b, double now, const Config& c) {
    switch (e) {
        case Event::Lit:
            g_litAt = now;
            if (c.sword.on && c.sword.contact)
                Log("blade: the sword is OUT along the %s %s, %.0f %% of the energy left: it costs %.0f %% a second, %.0f while it burns in an enemy", Side(b.arm),
                    c.sword.forearm ? "forearm" : "barrel", b.energyShare < 0 ? -1.0f : b.energyShare * 100, c.tuning.drainShare * 100,
                    (c.tuning.drainShare + c.tuning.burnDrain) * 100);
            else if (c.sword.on) Log("blade: the sword is OUT along the %s %s: nothing is paid before the first %s", Side(b.arm), c.sword.forearm ? "forearm" : "barrel",
                                c.sword.payAtHit ? "hit" : "swing");
            else if (b.energyShare < 0) Log("blade: LIT in the %s hand (energy not read%s)", Side(b.arm), c.sim ? ", sim" : "");
            else Log("blade: LIT in the %s hand, %.0f %% of the energy left", Side(b.arm), b.energyShare * 100);
            break;
        case Event::WentOut:
            Log("blade: OUT after %.1f s: %s (%u swings, %u hits so far)", now - g_litAt, OffText(b.why), b.swings, b.hits);
            break;
        case Event::NoPower:
            if (c.sword.on) Log("blade: a pull of the %s trigger, but the sword stays in: %s", Side(b.arm), g_noLight);
            else Log("blade: a pull of the %s trigger, but no energy to light it", Side(b.arm));
            break;
        default: break;  // swings and hits: in the line a second
    }
}

void Hand(const Output& out, double now, const Config& c) {
    Blade b = out.blade;
    b.tickMs = GetTickCount64();
    b.hits = g_hitsAll;
    const auto burning = g_burning.load(std::memory_order_acquire);
    b.burns = b.on && burning && burning(b.arm);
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

// The sword's by `rules contact`: being out costs energy (Upkeep.h).
bool ContactEnergy(float dt, bool on, float* share, const Config& c) {
    const auto part = g_energy.load(std::memory_order_acquire);
    const auto burning = g_burning.load(std::memory_order_acquire);
    *share = -1;
    if (!part) return true;
    if (c.sim || c.always) {
        part(dt, false, share);  // only what is left
        return true;
    }
    sword::UpkeepIn in;
    in.dt = dt;
    in.world = slow::WorldSpeed();
    in.on = on;
    in.out = g_swordOut;
    in.burns = burning && burning(g_arm);
    return sword::Upkeep(
        in, c.tuning, c.enough, part,
        [](float drain, float once) {
            if (const auto cost = g_cost.load(std::memory_order_acquire)) cost(drain, once);
        },
        share, g_noLight, sizeof(g_noLight));
}

// The sword's by `rules swing`: being out costs nothing, so energy is only asked for when it is to come out.
bool SwordEnergy(float dt, bool on, float* share, const Config& c) {
    const auto part = g_energy.load(std::memory_order_acquire);
    *share = -1;
    if (part) part(dt, false, share);  // only what is left
    if (!on || (g_swordOut && !g_swordEnd)) return true;
    const ArmWeapon& w = g_weapon[g_arm];
    if (!c.sim && (g_swordEnd || g_cool.Pending() || w.overheated)) {
        std::snprintf(g_noLight, sizeof(g_noLight), "its weapon cools for another %.1f s", w.CoolIn());
        return false;
    }
    if (!c.sim && *share == 0) {
        std::snprintf(g_noLight, sizeof(g_noLight), "no energy is left");
        return false;
    }
    return true;
}

// After the step and its hits: what the sword's rule makes of them.
void SwordRule(const Input& in, const Output& out, const ArmsNow& a, const Config& c) {
    const bool play = in.mode == Mode::Play;
    const float dt = play && g_swordInPlay ? static_cast<float>(in.now - g_swordAt) : 0.0f;
    g_swordAt = in.now;
    g_swordInPlay = play;
    g_swordOut = out.blade.on;
    if (!c.sword.on) {
        g_sword.Forget();
        g_swordEnd = false;
        g_cool.Drop();
        return;
    }
    if (c.sword.contact) {  // nothing is counted, paid at a swing or heated
        g_sword.Forget();
        g_swordEnd = false;
        g_cool.Drop();
        if (out.blade.on && out.blade.swings != g_swungSaid)
            Log("blade: the sword: %s %u at %.0f m/s", out.blade.stab ? "STAB" : "swing", out.blade.swings, out.blade.tipSpeed);
        g_swungSaid = out.blade.swings;
        return;
    }
    sword::RuleIn r;
    r.dt = dt;
    r.on = out.blade.on;
    r.stroke = out.blade.swing > 0 || out.swinging;
    r.swings = out.blade.swings;
    r.hits = g_hitsAll;
    const int before = g_sword.Used();
    const sword::RuleOut o = g_sword.Step(r, c.sword);
    g_swordEnd = o.end;
    if (g_sword.Used() > before) {
        if (g_sword.Used() == 1) g_cool.Of(g_arm, g_weapon[g_arm].id);
        char paid[160] = "already paid for";
        if (o.pay) {
            const auto charge = g_charge.load(std::memory_order_acquire);
            const char* why = "this build has no such part";
            const float took = c.sim ? 0.0f : charge ? charge(c.sword.price, &why) : 0.0f;
            if (c.sim) std::snprintf(paid, sizeof(paid), "sim: nothing is taken");
            else if (took > 0) std::snprintf(paid, sizeof(paid), "took %.1f energy", took);
            else std::snprintf(paid, sizeof(paid), "NO energy taken: %s", why);
        } else if (o.attack) {
            const bool asked = input::AskSlash(in.arm, static_cast<uint32_t>(GetTickCount64()));
            std::snprintf(paid, sizeof(paid), "the game's own attack is %s", asked ? "asked for" : "NOT asked for: the last one is not over");
            if (asked && g_askedAt < 0) g_askedAt = in.now;
        } else if (c.sword.price <= 0) {
            std::snprintf(paid, sizeof(paid), "free");
        }
        Log("blade: the sword: %s %d of %d at %.0f m/s: %s", out.blade.stab ? "STAB" : "swing", g_sword.Used(), c.sword.swings, out.blade.tipSpeed, paid);
    }
    if (o.cool && !c.sim) {
        g_cool.Ask();
        g_coolSaid = false;
    }

    // The heat, as the game's own attack leaves it. The weapons were read in this step: an overheated one is done.
    const ArmWeapon& hot = g_weapon[g_cool.Arm()];
    if (g_cool.Step(in.mode == Mode::Away, play && a.player, hot.id, hot.overheated)) {
        const char* why = "the bridge's ammo write is off";
        bool ok = false;
        if (!(hot.cooling > 0)) {
            why = "this weapon does not heat";
        } else if (bridge::Has(bridge::Feature::AmmoWrite)) {
            const auto module = bridge::ammo::WeaponModule::Find(bridge::Mem(), bridge::Table(), a.player);
            ok = module.Overheat(g_cool.Arm(), hot.unit, c.sword.heatWait);
            why = "the bridge refused the write";
        }
        if (!g_coolSaid) {
            if (ok) Log("blade: the sword is used up: its weapon is overheated, %.1f s to cool", c.sword.heatWait + bridge::ammo::kFullHeat / hot.cooling);
            else Log("blade: the sword is used up, but its weapon is NOT overheated: %s", why);
            g_coolSaid = true;
        }
        if (!ok) g_cool.Drop();
    }
    // When it was hot, for whoever measures.
    const ArmWeapon& w = g_weapon[g_arm];
    if (in.weaponRead && w.overheated != g_hot) {
        g_hot = w.overheated;
        if (g_hot) {
            g_hotAt = in.now;
            if (g_askedAt >= 0) Log("blade: the sword: the game's own cut came %.2f s after the swing", in.now - g_askedAt);
            g_askedAt = -1;
        } else {
            Log("blade: the sword's weapon is cool again after %.1f s", in.now - g_hotAt);
        }
    }
    if (g_askedAt >= 0 && in.now - g_askedAt > kAttackMost) {
        g_askedAt = -1;
        Log("blade: the sword: the game's own attack was asked for, but nothing overheated in %.1f s: it did not start", kAttackMost);
    }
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
    const auto inHand = g_inHand.load(std::memory_order_acquire);
    bool held[kArms];
    float trigger[kArms] = {};
    for (int arm = 0; arm < kArms; ++arm) {
        held[arm] = !inHand || inHand(arm);
        if (in.controls) trigger[arm] = (arm == 0 ? pad.pad.leftTrigger : pad.pad.rightTrigger) / 255.0f;
    }
    if (a.player) {
        ArmWeapon now[kArms];
        g_reader.Read(bridge::Mem(), bridge::Table(), a.player, now);
        for (int arm = 0; arm < kArms; ++arm) {
            TellWeapon(arm, now[arm], c);
            if (now[arm].read) g_weapon[arm] = now[arm];
        }
        const Pick pick = PickArm(g_weapon, held, trigger, g_arm, g_swordOut || g_litNow, c);
        g_arm = pick.arm;
        in.pulled = pick.pulled;
        in.weaponRead = now[g_arm].read;
        in.blade = IsBlade(now[g_arm], g_arm, c);
    }
    in.arm = g_arm;
    in.inHand = held[g_arm];

    // The controller.
    in.trigger = trigger[g_arm];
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
        if (c.sword.on && c.sword.forearm) {
            const int fore = a.foreBone[g_arm];
            if (fore >= 0 && fore < a.pose->bones) ForearmMount(a.pose->solved[fore], a.pose->solved[hand], &p);
        }
        in.line = LineOf(p, c);
        in.placed = true;
        in.fresh = a.pose->frame == a.frame;
        in.own = arm.posed && arm.fade >= 0.99f;
        // The swing is the hand's: from this frame's solve, also when the arm kept its last answer.
        const Solved s{arm.solved.elbow, arm.solved.grip, arm.barrel, arm.muzzle, arm.viewMuzzle};
        in.tip = arm.posed && arm.solved.ok && HandTip(s, c.sword.on && c.sword.forearm, a.lean, a.yawRad, a.flipX, c, &in.line.viewTip,
                                                                         &in.line.viewHand);
    }

    in.end = g_swordEnd && c.sword.on;
    in.last = c.sword.on && !c.sword.contact && g_sword.Used() >= c.sword.swings;
    const Output out = g_flow.Step(in, c, [&](float dt, bool on, float* share) {
        return !c.sword.on ? Energy(dt, on, share, c) : c.sword.contact ? ContactEnergy(dt, on, share, c) : SwordEnergy(dt, on, share, c);
    });
    // With a sword in each hand the other one's pull is a switch too, not the game's attack.
    for (int arm = 0; arm < kArms; ++arm)
        input::Publish(arm, out.withhold && (arm == g_arm || (held[arm] && IsBlade(g_weapon[arm], arm, c))), tick);
    g_litNow = out.blade.on || out.blade.lit > 0;
    Hand(out, in.now, c);
    SwordRule(in, out, a, c);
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
        SwordRule(in, out, ArmsNow{}, c);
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

void PollFile() {
    std::string text;
    const bool has = ReadBladeText(g_dir, &text);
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
        Log("blade: neither %ls nor %ls: off, the trigger does the game's own slash", sword::kFile, kBladeFile);
        return;
    }
    Log("blade: %ls: %s%s%s%s%s", BladeFileName(text), p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(),
        p.others.empty() ? "" : "; not the hand's words: ", p.others.c_str());
    if (!p.config.on) return;
    std::string none;
    auto missing = [&](bool there, const char* what) {
        if (!there) none += std::string(none.empty() ? "" : ", ") + what;
    };
    missing(g_energy.load(std::memory_order_acquire), "energy (it costs nothing)");
    missing(g_hits.load(std::memory_order_acquire), "hits (it cuts nothing)");
    missing(g_inHand.load(std::memory_order_acquire), "holsters (its weapon counts as in the hand)");
    if (p.config.sword.on && p.config.sword.contact) missing(g_burning.load(std::memory_order_acquire), "word whether it burns (that costs nothing more)");
    if (p.config.sword.on) missing(g_charge.load(std::memory_order_acquire), "payment for the sword (its attack costs nothing)");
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
    g_charge.store(parts.charge, std::memory_order_release);
    g_burning.store(parts.burning, std::memory_order_release);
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
    Log("blade: watching for %ls (the game's sword in the hand), else %ls (an energy blade of ours); off without them", sword::kFile, kBladeFile);
}

}  // namespace rv::blade
