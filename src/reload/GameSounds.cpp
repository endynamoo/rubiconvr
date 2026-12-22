// The game's own sounds, the live part (reload/GameSounds.h, docs/GAME-SOUNDS.md): the thread, the file's words, the lines.
// What is read is bridge/SoundObjects.h's, what it means is SoundWatch.h's.
#include "reload/GameSounds.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "bridge/AmmoObjects.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "bridge/SoundObjects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "input/PadMap.h"
#include "reload/Reload.h"
#include "reload/SoundWatch.h"
#include "reload/WeaponAmmo.h"
#include "render/CamWrite.h"
#include "xr/XrInput.h"

namespace rv::reload::gamesound {
namespace {

constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";
constexpr const wchar_t* kCsv = L"rubiconvr_sounds.csv";
constexpr const wchar_t* kCsvBefore = L"rubiconvr_sounds_before.csv";
constexpr long long kMostCsv = 48ll * 1024 * 1024;
constexpr int kLinesAWindow = 60;

std::atomic<bool> g_started{false};

// ---- The thread's own ----------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
Words g_words;
bridge::Memory g_mem;  // this thread's own cache of regions

Follower g_follow;
Clock g_clock[kArms];
Gun g_gun[kArms];
Window g_window[kArms];
struct Weapon {
    uint32_t id = 0;
    Tally reloads, dry, held;  // the game's own reloads; the trigger on nothing; reloads our hold had a part in
};
std::vector<Weapon> g_weapons[kArms];
std::vector<Heard> g_recent;  // the last half second's
bool g_trigger[kArms] = {};
bool g_readBefore = false;
uint32_t g_saidMissed = 0;

HANDLE g_csv = INVALID_HANDLE_VALUE;
long long g_csvBytes = 0;
std::string g_csvText;
bool g_csvFull = false;

double Seconds() {
    static const double rate = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / rate;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    const bool ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0;
    CloseHandle(f);
    if (ok) out->assign(buf, got);
    return ok;
}

void CloseCsv() {
    if (g_csv != INVALID_HANDLE_VALUE) CloseHandle(g_csv);
    g_csv = INVALID_HANDLE_VALUE;
}

void OpenCsv() {
    if (g_csv != INVALID_HANDLE_VALUE || g_csvFull) return;
    MoveFileExW((g_dir + kCsv).c_str(), (g_dir + kCsvBefore).c_str(), MOVEFILE_REPLACE_EXISTING);
    g_csv = CreateFileW((g_dir + kCsv).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_csv == INVALID_HANDLE_VALUE) {
        Log("sounds: %ls cannot be written (error %lu)", kCsv, GetLastError());
        g_csvFull = true;
        return;
    }
    g_csvBytes = 0;
    g_csvText = "clock,playing,event,object,x,y,z,metres,L_weapon,L_rounds,L_reload,R_weapon,R_rounds,R_reload\n";
}

void FlushCsv() {
    if (g_csv == INVALID_HANDLE_VALUE || g_csvText.empty()) return;
    DWORD wrote = 0;
    WriteFile(g_csv, g_csvText.data(), static_cast<DWORD>(g_csvText.size()), &wrote, nullptr);
    g_csvBytes += wrote;
    g_csvText.clear();
    if (g_csvBytes > kMostCsv) {
        Log("sounds: %ls is full: no more of it this run", kCsv);
        g_csvFull = true;
        CloseCsv();
    }
}

void PollFile() {
    std::string text;
    const bool has = ReadText(g_dir + kFile, &text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const Words was = g_words;
    g_words = has ? ParseWords(text) : Words{};
    if (!g_words.error.empty()) Log("sounds: %ls: %s", kFile, g_words.error.c_str());
    if (g_words.watch == was.watch && g_words.all == was.all) return;
    if (!g_words.watch) {
        Log("sounds: the watch is off");
        FlushCsv();
        CloseCsv();
        return;
    }
    Log("sounds: WATCH on, read only%s: empty a weapon and let the GAME reload it (without `hold on`), three times; then pull its trigger while it is empty",
        g_words.all ? ", every sound into rubiconvr_sounds.csv" : "");
    if (g_words.all) OpenCsv();
}

Weapon& Of(Arm arm, uint32_t id) {
    std::vector<Weapon>& all = g_weapons[static_cast<int>(arm)];
    for (Weapon& w : all)
        if (w.id == id) return w;
    if (all.size() >= 16) all.erase(all.begin());
    all.push_back({});
    all.back().id = id;
    return all.back();
}

void ReadGuns(const bridge::AddressTable& t, const bridge::Player& player) {
    const auto module = player.Valid() ? bridge::ammo::WeaponModule::Find(g_mem, t, player.Address()) : bridge::ammo::WeaponModule{};
    xrinput::HandTouch touch;
    const bool controls = xrinput::NewestTouch(&touch) && touch.focused && GetTickCount64() - touch.tickMs < 250;
    for (int i = 0; i < kArms; ++i) {
        Gun g;
        if (module.Address()) {
            const bridge::ammo::Slot s = module.Read(i);
            if (s.ok && !s.empty) {
                g.ok = true;
                g.weapon = static_cast<uint32_t>(s.unit.weapon);
                g.rounds = s.unit.rounds;
                g.reserve = s.unit.reserve;
                g.reloading = s.unit.active && std::isfinite(s.unit.elapsed) && std::isfinite(s.unit.total);
                g.elapsed = g.reloading ? s.unit.elapsed : 0;
                g.total = g.reloading ? s.unit.total : 0;
                g.held = weaponammo::Waits(static_cast<Arm>(i));
            }
        }
        g_trigger[i] = controls && touch.trigger[i] > (g_trigger[i] ? padmap::kReleaseAt : padmap::kPressAt);
        g.trigger = g_trigger[i];
        g_gun[i] = g;
    }
}

const char* KindText(const Window& w) { return w.kind == Kind::Dry ? "the trigger on nothing" : w.held ? "a reload held by hand" : "the game's reload"; }

void Close(Window& w, double now) {
    Weapon& weapon = Of(w.arm, w.weapon);
    Tally& tally = w.kind == Kind::Dry ? weapon.dry : w.held ? weapon.held : weapon.reloads;
    tally.Add(w);
    Log("sounds: %s %u: %s: %zu sound(s) in %.2f s; its count began %+.2f s, the rounds were back %+.2f s", ArmText(w.arm), w.weapon, KindText(w),
        w.sounds.size(), now - w.t0, w.beganAt >= 0 ? w.beganAt - w.t0 : -1.0, w.endedAt >= 0 ? w.endedAt - w.t0 : -1.0);
    int lines = 0;
    for (const InWindow& s : w.sounds) {
        if (++lines > kLinesAWindow) {
            Log("sounds:   ... and %zu more", w.sounds.size() - kLinesAWindow);
            break;
        }
        Log("sounds:   %s", LineOf(w, s).c_str());
    }
    const std::vector<Regular> always = tally.Always();
    if (tally.Windows() >= 2) {
        Log("sounds: %s %u: ALWAYS in %s, %d so far: %zu", ArmText(w.arm), w.weapon, KindText(w), tally.Windows(), always.size());
        const bridge::AddressTable& t = bridge::Table();
        for (const Regular& r : always)
            Log("sounds:   = %s", LineOf(r, tally.Windows(), bridge::snd::FindObject(g_mem, t, r.object, nullptr, nullptr),
                                         bridge::snd::HasEvent(g_mem, t, r.event)).c_str());
    }
    w = Window{};
}

void Hear(Heard& h, const bridge::Player& player) {
    float ac[3];
    if (h.placed && player.Valid() && player.Position(ac)) {
        const float d[3] = {h.spot.pos[0] - ac[0], h.spot.pos[1] - ac[1], h.spot.pos[2] - ac[2]};
        h.metres = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    }
    bool inside = false;
    for (int i = 0; i < kArms; ++i) {
        if (!g_window[i].Open()) continue;
        g_window[i].Add(h, g_gun[i]);
        inside = true;
    }
    if (inside) g_follow.Watch(h.id);
    else
        for (auto& arm : g_weapons)
            for (Weapon& w : arm) w.reloads.Outside(h.event), w.dry.Outside(h.event), w.held.Outside(h.event);
    g_recent.push_back(h);
    if (g_words.all && g_csv != INVALID_HANDLE_VALUE && g_csvText.size() < 1024 * 1024) {
        SYSTEMTIME c;
        GetLocalTime(&c);
        char line[320];
        std::snprintf(line, sizeof(line), "%02u:%02u:%02u.%03u,%u,%08X,%llX,%.2f,%.2f,%.2f,%.2f,%u,%d,%.3f,%u,%d,%.3f\n", c.wHour, c.wMinute, c.wSecond,
                      c.wMilliseconds, h.id, h.event, static_cast<unsigned long long>(h.object), h.spot.pos[0], h.spot.pos[1], h.spot.pos[2], h.metres,
                      g_gun[0].weapon, g_gun[0].rounds, g_gun[0].reloading ? g_gun[0].elapsed : -1.0f, g_gun[1].weapon, g_gun[1].rounds,
                      g_gun[1].reloading ? g_gun[1].elapsed : -1.0f);
        g_csvText += line;
    }
}

void Look(double now) {
    const bridge::AddressTable& t = bridge::Table();
    const bridge::Player player = bridge::Player::Find(g_mem, t);
    ReadGuns(t, player);
    const bool read = g_follow.Look(
        g_mem, t, now, [&](Heard& h) { Hear(h, player); },
        [&](uint32_t id, double at) {
            for (Window& w : g_window) w.End(id, at);
        });
    if (read != g_readBefore) {
        g_readBefore = read;
        uint32_t count = 0;
        if (read && bridge::snd::Started(g_mem, t, &count)) Log("sounds: the game's sound engine is read: %u sounds started so far", count);
        else if (!read) Log("sounds: the game's sound engine is NOT read");
    }
    while (!g_recent.empty() && now - g_recent.front().t > 0.5) g_recent.erase(g_recent.begin());
    for (int i = 0; i < kArms; ++i) {
        const Arm arm = static_cast<Arm>(i);
        Window& w = g_window[i];
        const Kind k = g_clock[i].Tick(g_gun[i]);
        // A reload takes the place of a trigger's window; nothing takes a reload's.
        if (k != Kind::None && (!w.Open() || (k == Kind::Reload && w.kind == Kind::Dry))) {
            if (w.Open()) Close(w, now);
            w.Begin(k, arm, g_gun[i], now);
            for (const Heard& h : g_recent) {
                if (now - h.t > Window::kBefore) continue;
                w.Add(h, g_gun[i]);
                g_follow.Watch(h.id);
            }
            Flow flow;
            if (k == Kind::Dry && LatestFlow(&flow) && flow.withhold[i])
                Log("sounds: %s: this pull is WITHHELD from the game, so nothing is to be heard of it: `withhold off` lets the game have it", ArmText(arm));
        } else if (k == Kind::Dry && w.kind == Kind::Reload) {
            Log("sounds: %s %u: the trigger pulled on nothing at %+.3f s", ArmText(arm), w.weapon, now - w.t0);
        }
        if (w.Open() && w.Tick(g_gun[i], now)) Close(w, now);
    }
}

void OnceASecond() {
    if (!g_words.watch) return;
    if (g_follow.Missed() != g_saidMissed) {
        Log("sounds: %u seen so far, %u gone before they were seen, %u leap(s) of the counter", g_follow.Seen(), g_follow.Missed(), g_follow.Leaps());
        g_saidMissed = g_follow.Missed();
    }
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("game sounds");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    // Windows 10 1803 and later; without it, Sleep at whatever the process' timer runs at.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0, lastSecond = 0;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFile();
            FlushCsv();
        }
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            OnceASecond();
        }
        if (!g_words.watch || !camwrite::AcEyesOn()) {
            // Not in play: what was half heard is nothing, and the counter is taken up anew.
            for (Window& w : g_window) w = Window{};
            for (Clock& c : g_clock) c = Clock{};
            g_follow.Reset();
            g_recent.clear();
            Sleep(g_words.watch ? 100 : 250);
            continue;
        }
        Look(Seconds());
        LARGE_INTEGER due;
        due.QuadPart = -20000;  // 2 ms: a click may be over in 30
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(2);
    }
    FlushCsv();
    CloseCsv();
    if (timer) CloseHandle(timer);
    return 0;
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::SoundRead) || !bridge::Has(bridge::Feature::AmmoRead)) {
        Log("sounds: the bridge cannot read the game's sound engine (rubiconvr_bridge_status.txt says why): no watch");
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_mem.Reset(&bridge::ProcessSpace(), bridge::Mem().Image());
    if (HANDLE h = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(h);
    Log("sounds: `sounds watch` in %ls writes down which sounds the game starts in a reload (read only)", kFile);
}

}  // namespace rv::reload::gamesound
