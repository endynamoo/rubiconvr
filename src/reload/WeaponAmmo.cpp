// Manual reloads, the game's side (reload/WeaponAmmo.h, docs/RELOAD.md): the two files, the thread, the newest value
// for the other parts, the holds and the log. The decisions are pure and tested (weapon_ammo_selftest): the words
// (AmmoConfig.h), the hold (AmmoHold.h), the probe's lines (AmmoProbe.h) and the game's objects (bridge/AmmoObjects.h).
#include "reload/WeaponAmmo.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "bridge/AmmoObjects.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "input/PadSnapshot.h"
#include "reload/AmmoConfig.h"
#include "reload/AmmoHold.h"
#include "reload/AmmoProbe.h"
#include "reload/PartPlanStore.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"
#include "xr/XrInput.h"

namespace rv::weaponammo {
namespace {

using bridge::Memory;

constexpr float kTestBonus = 0.15f;  // `hold test N perfect`: ReloadConfig.h's `bonus`

std::atomic<bool> g_started{false};
std::wstring g_dir;

// ---- Between the threads ---------------------------------------------------------------------------------------

struct Published {
    reload::Ammo ammo;
    uint64_t tickMs = 0;
};
padsnapshot::SeqSnapshot<Published> g_ammo[reload::kArms];
std::atomic<uint64_t> g_askedAt{0};              // the last Latest()
std::atomic<Well> g_well{nullptr};
std::atomic<Listener> g_also{nullptr};
std::atomic<uint64_t> g_wellAt[reload::kArms]{};  // the last time each arm's well was found
std::atomic<uint32_t> g_seated[reload::kArms]{};  // asks so far, by weapon
std::atomic<uint32_t> g_start[reload::kArms]{};
std::atomic<int> g_bonus[reload::kArms]{};        // the newest seated magazine's rounds over its size
std::atomic<bool> g_mayThrow[reload::kArms]{};    // this arm may be held: a thrown magazine would be taken out
std::atomic<bool> g_waits[reload::kArms]{};
std::atomic<bool> g_cfgHolds{false};              // `hold` is on

// ---- The thread's own state -------------------------------------------------------------------------------------

Config g_cfg;
std::string g_text;
bool g_hadFile = false, g_probe = false;

ArmHold g_hold[reload::kArms];
HoldTest g_test[reload::kArms];
uint32_t g_seatedDone[reload::kArms] = {}, g_startDone[reload::kArms] = {};
uint32_t g_wrote = 0, g_refused = 0;  // since the last hold line
uint64_t g_handAt[reload::kArms] = {};  // the last time each hand was tracked

struct Look {
    ammo::Slot slot;
    ammo::Row row;
    uint64_t rowAt = 0;  // the row `row` was read from
    int rowWeapon = 0;
};
Look g_look[ammo::kSlots];
ammo::Slot g_last[ammo::kSlots];  // as the probe last logged it
ReloadClock g_clock[ammo::kSlots];
bool g_seenSlot[ammo::kSlots] = {};
int g_lines = 0, g_linesCut = 0;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const bool ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0;
    CloseHandle(f);
    if (ok) out->assign(buf, got);
    return ok;
}

void PollFiles() {
    const bool probe = GetFileAttributesW((g_dir + kProbeFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (probe != g_probe) {
        g_probe = probe;
        for (int s = 0; s < ammo::kSlots; ++s) {
            g_seenSlot[s] = false;
            g_clock[s] = ReloadClock{};
        }
        if (probe) Log("reload: PROBE on (%ls, read-only): fire a few single shots, empty a magazine, let it reload, then reload a part-used one with "
                       "the game's own button; one line a second for each slot, one at every change", kProbeFile);
        else Log("reload: probe off");
    }
    std::string text;
    const bool has = ReadText(g_dir + kFile, &text);
    if (has == g_hadFile && text == g_text) return;
    const Config was = g_cfg;
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
    g_cfg = p.config;
    g_cfgHolds.store(g_cfg.Holds(), std::memory_order_release);
    if (has) Log("reload: %ls, the game's side: %s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    else if (was.Holds()) Log("reload: %ls is gone: the game reloads by itself again", kFile);
    if (g_cfg.Holds() && !was.Holds()) {
        g_wrote = g_refused = 0;
        if (!bridge::Has(bridge::Feature::AmmoWrite))
            Log("reload: the bridge's ammo write is OFF (rubiconvr_bridge_status.txt says why): nothing is held");
    }
    SetThreadPriority(GetCurrentThread(), g_cfg.Holds() ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
}

// ---- One look ---------------------------------------------------------------------------------------------------

void ReadSlot(const ammo::WeaponModule& w, int s) {
    Look& l = g_look[s];
    l.slot = w.Read(s);
    if (!l.slot.ok || l.slot.empty) return;
    // The row does not change while the weapon is in the slot: read once.
    if (l.rowAt != l.slot.unit.row || l.rowWeapon != l.slot.unit.weapon || !l.row.ok) {
        l.row = w.ReadRow(l.slot.unit.row);
        l.rowAt = l.slot.unit.row;
        l.rowWeapon = l.slot.unit.weapon;
    }
}

void Publish(int arm, const reload::Ammo& a, uint64_t now) {
    Published p;
    p.ammo = a;
    p.tickMs = now;
    g_ammo[arm].Write(p);
}

const char* WhyLetGo(int arm, uint64_t now, const ammo::Slot& slot) {
    if (!g_cfg.hold[arm]) return "hold is off for this arm";
    if (!bridge::Has(bridge::Feature::AmmoWrite)) return "the bridge's ammo write is off";
    if (exiting::Quiet()) return "the game is closing";
    if (!camwrite::AcEyesOn()) return "not in play (menu, scene, garage or loading)";
    if (stereo::gameeyes::SceneStill()) return "the game is paused";
    if (slot.ok && !slot.empty && reload::RunsFree(static_cast<reload::Arm>(arm), static_cast<uint32_t>(slot.unit.weapon)))
        return "its parts are learned from this reload, which must run by itself";
    if (g_cfg.testSec > 0) return "";
    reload::Flow flow;
    if (!reload::LatestFlow(&flow)) return "no word from the hands (no arms, or they stopped)";
    if (now > std::max(g_handAt[0], g_handAt[1]) + kGoneMs) return "no hand is tracked";
    if (!g_well.load(std::memory_order_acquire)) return "this build knows no magazine wells";
    if (now > g_wellAt[arm].load(std::memory_order_acquire) + kGoneMs) return "its magazine well is not found";
    return "";
}

void HoldArm(const ammo::WeaponModule& w, int arm, uint64_t now) {
    const Look& l = g_look[arm];
    HoldIn in;
    in.now = now;
    in.letGo = WhyLetGo(arm, now, l.slot);
    in.read = w.Address() && l.slot.ok && !l.slot.empty;
    in.module = w.Address();

    const uint32_t seated = g_seated[arm].load(std::memory_order_acquire), start = g_start[arm].load(std::memory_order_acquire);
    in.seated = seated != g_seatedDone[arm];
    in.start = start != g_startDone[arm];
    in.bonus = in.seated ? g_bonus[arm].load(std::memory_order_acquire) : 0;
    g_seatedDone[arm] = seated;
    g_startDone[arm] = start;
    if (in.read) {
        in.unitIndex = l.slot.current;
        in.unit = l.slot.unit;
        in.feed = FeedOf(l.slot, l.row);
        in.size = l.row.magazine;
        const reload::Arm which = static_cast<reload::Arm>(arm);
        const uint32_t weapon = static_cast<uint32_t>(in.unit.weapon);
        reload::WeaponPlan plan;
        const bool planned = reload::plans::Plan(which, weapon, &plan);
        Times(planned ? &plan : nullptr, reload::plans::Learns(which, weapon), g_cfg, &in);
        reload::Flow flow;
        in.busy = reload::LatestFlow(&flow) && Busy(flow, which);
        if (g_cfg.testSec > 0)
            g_test[arm].Tick(now, g_cfg.testSec, g_cfg.testEarly, g_hold[arm].Held(), g_hold[arm].HeldMs(now), in.unit, in.size, &in.seated, &in.start);
        if (g_cfg.testSec > 0 && g_cfg.testPerfect && in.seated) in.bonus = reload::BonusRounds(ToAmmo(l.slot, l.row), kTestBonus);
    }
    if (in.bonus > 0 && !g_cfg.perfect) {
        Log("reload: %s: a perfect reload would bring %d rounds more, but the file says `perfect off`", ammo::SlotName(arm), in.bonus);
        in.bonus = 0;
    }
    g_mayThrow[arm].store(!*in.letGo && in.read, std::memory_order_release);
    const uint64_t held = g_hold[arm].HeldMs(now);
    const HoldOut out = g_hold[arm].Tick(in);
    if (out.act != HoldOut::Do::Nothing) {
        const bool ok = Apply(w, arm, in.unitIndex, out), race = out.act == HoldOut::Do::Move;
        g_hold[arm].Applied(out, ok);
        ++(ok ? g_wrote : g_refused);
        if (!ok && !race && g_refused == 1) Log("reload: %s: a write was REFUSED by the bridge", ammo::SlotName(arm));
    }
    g_waits[arm].store(g_hold[arm].Held(), std::memory_order_release);
    if (*out.news) {
        Log("reload: %s: %s%s%s | waited %.2f s | rounds %d of %d, reserve %d, aside %d, reload %s %.2f of %.2f s", ammo::SlotName(arm), out.news,
            *out.why ? ": " : "", out.why, held / 1000.0, in.unit.rounds, in.size, in.unit.reserve, in.unit.aside,
            in.unit.active ? "runs" : "over", in.unit.elapsed, in.unit.total);
        if (!std::strcmp(out.news, "seated") && in.gameTime)
            Log("reload: %s: all that is left of the game's reload runs now%s", ammo::SlotName(arm), g_cfg.gameTime ? " (`time game`)" : ": its parts are learned from it");
        else if (!std::strcmp(out.news, "seated") && in.lastSec > 0)
            Log("reload: %s: its last %.2f s run now, with the game's own sounds (%s)", ammo::SlotName(arm), in.lastSec,
                g_cfg.byPlan ? "from its plan" : "the file's `time`");
    }
}

void ProbeSlot(int s, uint64_t now) {
    const Look& l = g_look[s];
    const std::string ran = g_clock[s].Tick(now, l.slot);
    if (!ran.empty()) Log("reload: probe: %s: %s", ammo::SlotName(s), ran.c_str());
    if (!g_seenSlot[s]) {
        g_seenSlot[s] = true;
        g_last[s] = l.slot;
        Log("reload: probe: %s: %s", ammo::SlotName(s), SlotLine(l.slot, l.row).c_str());
        if (l.slot.ok && !l.slot.empty) Log("reload: probe: %s raw %s", ammo::SlotName(s), RawLine(l.slot).c_str());
        return;
    }
    const Change c = Compare(g_last[s], l.slot);
    if (!c.any) return;
    g_last[s] = l.slot;
    if (!c.raw && g_lines >= kLinesASecond) {
        ++g_linesCut;
        return;
    }
    ++g_lines;
    Log("reload: probe: %s: %s", ammo::SlotName(s), c.what.c_str());
    if (c.raw) {
        Log("reload: probe: %s: %s", ammo::SlotName(s), SlotLine(l.slot, l.row).c_str());
        Log("reload: probe: %s raw %s", ammo::SlotName(s), RawLine(l.slot).c_str());
    }
}

void LogSecond(bool module, uint64_t now) {
    if (g_probe) {
        if (!module) Log("reload: probe: the player's weapon module is NOT found (no AC yet, or the route is wrong)");
        else
            for (int s = 0; s < ammo::kSlots; ++s) Log("reload: probe: 1s: %s: %s", ammo::SlotName(s), SlotLine(g_look[s].slot, g_look[s].row).c_str());
        if (g_linesCut) Log("reload: probe: %d change line(s) left out this second", g_linesCut);
    }
    g_lines = g_linesCut = 0;
    if (!g_cfg.Holds() || (!g_hold[0].Held() && !g_hold[1].Held() && !g_refused)) return;
    char who[reload::kArms][48];
    for (int a = 0; a < reload::kArms; ++a) {
        if (g_hold[a].Held()) std::snprintf(who[a], sizeof(who[a]), "WAITS for a magazine, %.1f s", g_hold[a].HeldMs(now) / 1000.0);
        else std::snprintf(who[a], sizeof(who[a]), "free");
    }
    Log("reload: hold: L arm %s, R arm %s | wrote %u, refused %u", who[0], who[1], g_wrote, g_refused);
    g_wrote = g_refused = 0;
}

// ---- The thread --------------------------------------------------------------------------------------------------

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("weapon ammo");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    // Windows 10 1803 and later; without it, Sleep(4) at whatever the process' timer runs at.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0, lastSecond = 0;
    bool wasOn = false;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFiles();
        }
        const uint64_t asked = g_askedAt.load(std::memory_order_relaxed);
        const bool on = g_probe || g_cfg.Holds() || (asked && now < asked + 1000);
        if (!on && !wasOn) {  // one more round after the last word: what was held is let go, and said
            Sleep(250);
            continue;
        }
        if (!wasOn) {  // what was asked while nothing listened is old
            for (int a = 0; a < reload::kArms; ++a) {
                g_seatedDone[a] = g_seated[a].load(std::memory_order_acquire);
                g_startDone[a] = g_start[a].load(std::memory_order_acquire);
            }
        }
        wasOn = on;
        stereo::HandsSnapshot hands;
        if (xrinput::NewestHands(&hands) && now < hands.tickMs + 250) {
            for (int h = 0; h < reload::kArms; ++h)
                if (hands.valid[h]) g_handAt[h] = now;
        }
        Memory& m = bridge::Mem();
        const bridge::AddressTable& t = bridge::Table();
        const bridge::Player player = bridge::Player::Find(m, t);
        const ammo::WeaponModule w = player.Valid() ? ammo::WeaponModule::Find(m, t, player.Address()) : ammo::WeaponModule{};
        const bool module = w.Address() != 0;
        for (int s = 0; s < (g_probe ? ammo::kSlots : ammo::kArmSlots); ++s) {
            if (module) ReadSlot(w, s);
            else g_look[s] = Look{};
            if (!module) g_look[s].slot.why = "no weapon module";
            if (s < reload::kArms) {
                Publish(s, ToAmmo(g_look[s].slot, g_look[s].row), now);
                HoldArm(w, s, now);
            }
            if (g_probe && module) ProbeSlot(s, now);
        }
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond(module, now);
        }
        LARGE_INTEGER due;
        due.QuadPart = -40000;  // 4 ms
        if (!module) Sleep(50);
        else if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(4);
    }
    if (timer) CloseHandle(timer);
    return 0;
}

// ---- What the hands call, on the arms' thread: no lock, no waiting ------------------------------------------------

void OnEvent(const reload::Flow& flow, const reload::Ammo* ammo) {
    if (const Listener also = g_also.load(std::memory_order_acquire)) also(flow, ammo);
    const Ask a = AskOf(flow);
    const int weapon = static_cast<int>(flow.eventWeapon);
    if (a.seated) g_bonus[weapon].store(a.bonus, std::memory_order_release);
    if (a.start) g_start[weapon].fetch_add(1, std::memory_order_acq_rel);
    if (a.seated) g_seated[weapon].fetch_add(1, std::memory_order_acq_rel);
}

// A magazine thrown out on purpose is only taken out while this side may hold the reload that follows.
bool MayThrow(reload::Arm arm) { return g_cfgHolds.load(std::memory_order_acquire) && g_mayThrow[static_cast<int>(arm)].load(std::memory_order_acquire); }

// The well as its own part gives it, watched: a weapon whose well is not found is never held.
bool FindWell(reload::Arm arm, const reload::Carrier& ac, reload::Place* out) {
    const Well well = g_well.load(std::memory_order_acquire);
    if (!well || !well(arm, ac, out)) return false;
    if (out->ok) g_wellAt[static_cast<int>(arm)].store(GetTickCount64(), std::memory_order_release);
    return true;
}

}  // namespace

void Start(Well well, Listener also) {
    if (g_started.exchange(true)) return;
    g_well.store(well, std::memory_order_release);
    g_also.store(also, std::memory_order_release);
    reload::Parts parts;
    parts.well = well ? &FindWell : nullptr;
    parts.event = &OnEvent;
    parts.ejects = &MayThrow;
    if (bridge::Has(bridge::Feature::AmmoRead)) parts.ammo = &Latest;
    reload::Use(parts);
    if (!parts.ammo) {
        Log("reload: the bridge's ammo read is OFF (rubiconvr_bridge_status.txt says why): the reloads are the game's this run");
        return;
    }
    g_dir = ExeDir();
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("reload: the game's side watches for %ls (it holds the arms' reloads unless that says hold off or sim) and %ls (read-only)", kFile, kProbeFile);
}

bool Latest(reload::Arm arm, reload::Ammo* out) {
    const uint64_t now = GetTickCount64();
    g_askedAt.store(now, std::memory_order_relaxed);
    Published p;
    if (!g_ammo[static_cast<int>(arm)].Read(p) || !p.ammo.ok || now > p.tickMs + 250) return false;
    *out = p.ammo;
    return true;
}

bool Waits(reload::Arm arm) { return g_waits[static_cast<int>(arm)].load(std::memory_order_acquire); }

}  // namespace rv::weaponammo
