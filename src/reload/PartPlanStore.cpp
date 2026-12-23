// The plans learned on this PC, the live part (reload/PartPlanStore.h, docs/RELOAD-PARTS.md): the thread, the two files, and
// the newest plan of each arm for whoever asks. What is done with the book is pure and tested (part_plan_selftest).
#include "reload/PartPlanStore.h"
#include "common/Switches.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <mutex>

#include "common/Exiting.h"
#include "common/Log.h"
#include "input/PadSnapshot.h"
#include "reload/PartSlide.h"
#include "reload/ReloadConfig.h"

namespace rv::reload::plans {
namespace {

constexpr const wchar_t* kWords = L"rubiconvr_reload.txt";
constexpr const wchar_t* kKept = L"rubiconvr_reload_plans.old.txt";
constexpr DWORD kMostBytes = 1 << 20;

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};  // the reload's file is there
std::wstring g_dir;
Others g_others;
std::mutex g_mx;                // the shelf: our thread and the watch's, both slow ones
bool g_slide = true;            // under it: a cover to press is handed out as a slide to pull (PartSlide.h)
padsnapshot::SeqSnapshot<WeaponPlan> g_shown[kArms];
std::atomic<uint32_t> g_free[kArms]{}, g_learns[kArms]{};
uint32_t g_saidPlain[kArms] = {};  // under g_mx: the plain reload was told for this weapon

bool ReadText(const std::wstring& path, std::string* out) {
    out->clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(f, nullptr);
    DWORD got = 0;
    bool ok = size <= kMostBytes;
    if (ok) {
        out->resize(size);
        ok = ReadFile(f, out->data(), size, &got, nullptr) != 0;
        out->resize(ok ? got : 0);
    }
    CloseHandle(f);
    return ok;
}

// A file that an editor has open just now is not a file that is gone: it is taken as it was.
bool ReadPlans(std::string* out) {
    static std::string was;
    static bool had = false;
    SetLastError(ERROR_SUCCESS);
    const bool has = ReadText(g_dir + kFile, out);
    const DWORD error = GetLastError();
    if (has || error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        was = *out;
        had = has;
    }
    *out = was;
    return had;
}

// path.new first, then over `path`: never half a file.
bool WriteText(const std::wstring& path, const std::string& text) {
    const std::wstring temp = path + L".new";
    HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
    CloseHandle(f);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

Shelf& TheShelf() {
    static Shelf shelf({
        &ReadPlans,
        [](const std::string& text) { return WriteText(g_dir + kFile, text); },
        [](const std::string& text) { return WriteText(g_dir + kKept, text); },
        [](Arm arm, Ammo* out) { return g_others.ammo && g_others.ammo(arm, out); },
        [](Arm arm, Rigged* out) { return g_others.rig && g_others.rig(arm, out); },
        [](const std::string& line) { Log("parts: plan: %s", line.c_str()); },
    }, kKnown);
    return shelf;
}

// Once for each weapon that gets it: which guns these are is the list docs/RELOAD-PARTS.md "Every gun" waits for.
void SayPlain(int arm, const WeaponPlan& p, uint32_t learns) {
    if (!p.ok || !p.plain) {
        if (p.ok) g_saidPlain[arm] = 0;
        return;
    }
    if (g_saidPlain[arm] == p.weapon) return;
    g_saidPlain[arm] = p.weapon;
    const V3 at = p.part[0].shut.t;
    Log("parts: plan: %s arm %u: the PLAIN reload: its magazine, then a rack %.2f m ahead of and %.2f m over the weapon bone, pulled %.2f m%s", arm ? "R" : "L",
        p.weapon, at.x, std::fabs(at.y), p.part[0].travel, learns == p.weapon ? "; its own parts are learned from the next reload by hand" : "");
}

// Under the lock. An arm without a plan is written too: the old one must not stay.
void Publish() {
    for (int i = 0; i < kArms; ++i) {
        const Arm arm = static_cast<Arm>(i);
        const WeaponPlan p = TheShelf().Handed(arm, g_slide);
        const uint32_t learns = TheShelf().Learning(arm);
        SayPlain(i, p, learns);
        g_shown[i].Write(p);
        g_free[i].store(TheShelf().Free(arm), std::memory_order_release);
        g_learns[i].store(learns, std::memory_order_release);
    }
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("reload plans");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::string words;
    while (!exiting::Leaving()) {
        const bool on = switches::Read(g_dir + kWords, &words);
        g_on.store(on, std::memory_order_release);
        if (on) {
            std::lock_guard<std::mutex> lock(g_mx);
            g_slide = hands::ParseConfig(words).config.slide;
            TheShelf().Look(words);
            Publish();
        }
        for (int i = 0; i < 5 && !exiting::Leaving(); ++i) Sleep(100);
    }
    return 0;
}

}  // namespace

void Start(const Others& others) {
    if (g_started.exchange(true)) return;
    g_others = others;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    if (HANDLE th = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(th);
}

bool Plan(Arm arm, uint32_t weapon, WeaponPlan* out) {
    WeaponPlan p;
    if (!weapon || !g_on.load(std::memory_order_acquire) || !g_shown[static_cast<int>(arm)].Read(p) || !p.ok || p.weapon != weapon) return false;
    *out = p;
    return true;
}

void Learn(const PartTrack& track) {
    if (!g_on.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_mx);
    TheShelf().Learn(track);
    Publish();
}

bool Learns(Arm arm, uint32_t weapon) {
    return weapon && g_on.load(std::memory_order_acquire) && g_learns[static_cast<int>(arm)].load(std::memory_order_acquire) == weapon;
}

bool WantsFree(Arm arm, uint32_t weapon) {
    return weapon && g_on.load(std::memory_order_acquire) && g_free[static_cast<int>(arm)].load(std::memory_order_acquire) == weapon;
}

}  // namespace rv::reload::plans
