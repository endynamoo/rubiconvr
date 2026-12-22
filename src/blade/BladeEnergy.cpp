// The blade's energy and its probe (blade/BladeEnergy.h). TakeEnergy runs where the blade is stepped (the camera write):
// some fifteen small guarded reads and one write, no lock, no log, no allocation. The thread logs what it did and runs the
// probe: a look every 4 ms with the probe's file there, every 250 ms otherwise.
#include "blade/BladeEnergy.h"

#include <windows.h>

#include <atomic>
#include <string>

#include "blade/EnergyDrain.h"
#include "blade/EnergyProbe.h"
#include "bridge/Bridge.h"
#include "bridge/EnergyObjects.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "render/CamWrite.h"

namespace rv::blade {
namespace {

constexpr const wchar_t* kProbeFile = L"rubiconvr_energy_probe.txt";

std::atomic<bool> g_started{false};

// ---- The blade's side ------------------------------------------------------------------------------------------

std::atomic<float> g_drainShare{Tuning{}.drainShare}, g_igniteShare{Tuning{}.igniteShare};
std::atomic_flag g_busy = ATOMIC_FLAG_INIT;
EnergyDrain g_drain;  // under g_busy

// What the last step did, for the thread's lines.
std::atomic<uint64_t> g_stepAt{0};
std::atomic<int> g_says{static_cast<int>(EnergySays::Off)};
std::atomic<const char*> g_why{""};
std::atomic<double> g_taken{0};
std::atomic<uint32_t> g_payments{0}, g_lights{0}, g_refused{0};
std::atomic<float> g_share{-1};

void Publish(float share) {
    g_says.store(static_cast<int>(g_drain.Says()), std::memory_order_relaxed);
    g_why.store(g_drain.Why(), std::memory_order_relaxed);
    g_taken.store(g_drain.taken, std::memory_order_relaxed);
    g_payments.store(g_drain.payments, std::memory_order_relaxed);
    g_lights.store(g_drain.lights, std::memory_order_relaxed);
    g_refused.store(g_drain.refused, std::memory_order_relaxed);
    g_share.store(share, std::memory_order_relaxed);
    g_stepAt.store(GetTickCount64(), std::memory_order_release);
}

bridge::EnergyModule FindModule(const char** why) {
    bridge::Memory& m = bridge::Mem();
    const bridge::AddressTable& t = bridge::Table();
    const bridge::Player player = bridge::Player::Find(m, t);
    return bridge::EnergyModule::Find(m, t, player.Valid() ? player.Address() : 0, why);
}

// ---- The thread's side ------------------------------------------------------------------------------------------

std::wstring ProbePath() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir + kProbeFile;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[1024];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

struct Probe {
    EnergyProbeConfig config;
    std::string text;
    bool had = false;
    EnergyWatch watch;
    uint64_t second = 0;
    uint64_t module = 0;     // the one last named in the log
    const char* lost = "";   // why the last look read nothing, as last told
    uint64_t lostAt = 0;
    int lines = 0, cut = 0;  // jump lines this second

    void Poll(const std::wstring& path) {
        std::string now;
        const bool has = ReadText(path, &now);
        if (has == had && now == text) return;
        const bool was = config.on;
        had = has;
        text = now;
        config = has ? ParseEnergyProbe(now) : EnergyProbeConfig{};
        if (!config.errors.empty()) Log("energy probe: IGNORED in %ls: %s", kProbeFile, config.errors.c_str());
        if (config.on)
            Log("energy probe: ON (read-only): a line a second, and one at every change of %.1f %% or more in a frame. Hold it against the "
                "EN gauge: stand still, boost, quick boost, run it empty, let it recharge",
                static_cast<double>(config.jump * 100));
        else if (was)
            Log("energy probe: off");
        if (config.on && !was) {
            watch.Reset();
            module = 0;
            lost = "";
            second = GetTickCount64();
        }
    }

    void Look(uint64_t now) {
        const char* why = "";
        bridge::EnergyState s;
        const bridge::EnergyModule e = FindModule(&why);
        const bool found = e.Address() != 0;
        const bool ok = found && e.Read(&s, &why);
        if (!ok) {
            if (lost != why && now - lostAt >= 1000) {
                lost = why;
                lostAt = now;
                Log("energy probe: NOT READ: %s", why);
                if (found) Log("energy probe: raw %s", RawText(s).c_str());
            }
            watch.Reset();
            second = now;
            return;
        }
        if (e.Address() != module) {
            module = e.Address();
            Log("energy probe: the player's energy module at 0x%llX: %s", static_cast<unsigned long long>(module), FieldsText(s).c_str());
        }
        lost = "";
        const EnergyEvent ev = watch.Look(e.Address(), s, config.jump);
        if (ev.any) {
            if (lines < 12) {
                ++lines;
                Log("energy probe: %s: %+.1f (%+.1f %%) | %s", EventText(ev).c_str(), static_cast<double>(ev.change),
                    static_cast<double>(100 * ev.change / s.Max()), FieldsText(s).c_str());
            } else {
                ++cut;
            }
        }
        if (now - second < 1000) return;
        const EnergyWatch::Second sum = watch.Take();
        const double took = static_cast<double>(now - second) / 1000, whole = static_cast<double>(s.Max());
        const double per = static_cast<double>(s.Now() - sum.from) / took;
        Log("energy probe: %s | a second: %+.1f (%+.1f %%), fell %.1f, rose %.1f, in %d frames of %d looks, largest cost waiting %.2f%s", FieldsText(s).c_str(),
            per, 100 * per / whole, static_cast<double>(sum.fell), static_cast<double>(sum.rose), sum.frames, sum.looks, static_cast<double>(sum.cost),
            cut ? " (more changes than lines)" : "");
        Log("energy probe: raw %s", RawText(s).c_str());
        second = now;
        lines = cut = 0;
    }
};

// The blade's own lines: at each change of what it says, and once a second while it burns.
struct BladeLines {
    int said = static_cast<int>(EnergySays::Off);
    const char* why = "";
    uint64_t second = 0;
    double from = 0;

    void Tell(uint64_t now) {
        const uint64_t at = g_stepAt.load(std::memory_order_acquire);
        if (!at) return;
        // No step for a while: the blade's part is off or not stepped, and nothing is taken.
        const int says = now > at && now - at > 1000 ? static_cast<int>(EnergySays::Off) : g_says.load(std::memory_order_relaxed);
        const char* reason = g_why.load(std::memory_order_relaxed);
        const double taken = g_taken.load(std::memory_order_relaxed);
        const bool burns = says == static_cast<int>(EnergySays::Drains);
        const bool changed = says != said || (says == static_cast<int>(EnergySays::NotRead) && reason != why);
        if (!changed && !(burns && now - second >= 1000)) return;
        const float share = g_share.load(std::memory_order_relaxed);
        Log("energy: %s%s%s; %.1f %% left; taken %.1f in all (%.1f since the last line), %u payments, lit %u times, %u refused",
            EnergyText(static_cast<EnergySays>(says)), *reason ? ": " : "", reason, static_cast<double>(share < 0 ? -1.0f : share * 100), taken, taken - from,
            g_payments.load(std::memory_order_relaxed), g_lights.load(std::memory_order_relaxed), g_refused.load(std::memory_order_relaxed));
        said = says;
        why = reason;
        from = taken;
        second = now;
    }
};

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("blade energy");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const std::wstring path = ProbePath();
    Probe probe;
    BladeLines lines;
    uint64_t lastPoll = 0;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (!lastPoll || now - lastPoll >= 250) {
            lastPoll = now;
            probe.Poll(path);
            lines.Tell(now);
        }
        if (probe.config.on) probe.Look(now);
        Sleep(probe.config.on ? 4 : 250);
    }
    return 0;
}

}  // namespace

void SetEnergyCost(float drainShare, float igniteShare) {
    g_drainShare.store(drainShare, std::memory_order_relaxed);
    g_igniteShare.store(igniteShare, std::memory_order_relaxed);
}

bool TakeEnergy(float dt, bool on, float* share) {
    float left = -1;
    bool carried = true;
    if (!g_busy.test_and_set(std::memory_order_acquire)) {
        if (!bridge::Has(bridge::Feature::EnergyRead) || !camwrite::AcEyesOn()) {
            g_drain.Leave(on, "not in play (garage, menu, scene, loading)");
        } else {
            const char* why = "";
            const bridge::EnergyModule e = FindModule(&why);
            const EnergyCost cost{g_drainShare.load(std::memory_order_relaxed), g_igniteShare.load(std::memory_order_relaxed)};
            if (e.Address()) carried = g_drain.Step(e, dt, on, bridge::Has(bridge::Feature::EnergyWrite), cost, &left);
            else g_drain.Leave(on, why);
        }
        Publish(left);
        g_busy.clear(std::memory_order_release);
    }
    if (share) *share = left;
    return carried;
}

float ChargeEnergy(float amount, const char** why) {
    *why = "the bridge's energy write is off";
    if (!bridge::Has(bridge::Feature::EnergyRead) || !bridge::Has(bridge::Feature::EnergyWrite)) return 0;
    *why = "not in play";
    if (!camwrite::AcEyesOn()) return 0;
    const bridge::EnergyModule e = FindModule(why);
    bridge::EnergyState after;
    return e.Address() ? e.Take(amount, &after, why) : 0.0f;
}

void StartEnergy() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::EnergyRead)) {
        Log("energy: the bridge's energy read is OFF (rubiconvr_bridge_status.txt says why): the blade costs nothing this run");
        return;
    }
    if (!bridge::Has(bridge::Feature::EnergyWrite))
        Log("energy: the bridge's energy write is OFF (rubiconvr_bridge_status.txt says why): the blade costs nothing this run");
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
    Log("energy: ready; watching for %ls (the probe, read-only)", kProbeFile);
}

}  // namespace rv::blade
