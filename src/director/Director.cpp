// The director's live part (DirectorLive.h, docs/DIRECTOR.md): reads the signs on a thread of ours, 200 times a second,
// asks the state machine (Director.h), and publishes its answer as three atomic words. It writes nothing of the game's.
#include "director/DirectorLive.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "body/AcEyes.h"
#include "bridge/Bridge.h"
#include "bridge/LifeObjects.h"
#include "bridge/Objects.h"
#include "bridge/SceneObjects.h"
#include "common/Crumb.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "director/DirectorConfig.h"
#include "input/PadMap.h"
#include "input/PadSnapshot.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"

namespace rv::director {
namespace {

using camwrite::V3;

constexpr uint64_t kLateMs = 1000;    // an answer older than this is none
constexpr uint64_t kAnchorMs = 300;   // the AC's place must be this new (the camera write holds a missed one for 250)
constexpr uint64_t kMenuMs = 1500;    // a press of Menu explains a stop for this long

// ---- The answer ----------------------------------------------------------------------------------------------------

std::atomic<bool> g_on{false}, g_listening{false};
std::atomic<uint32_t> g_uses{0};      // two bits for each part
std::atomic<int> g_state{0};
std::atomic<uint64_t> g_at{0};
std::atomic<uint32_t> g_theaters{0};

Use Now(Part p) {
    if (GetTickCount64() > g_at.load(std::memory_order_acquire) + kLateMs) return Use::Off;
    return static_cast<Use>((g_uses.load(std::memory_order_relaxed) >> (2 * static_cast<int>(p))) & 3u);
}

// ---- What the camera write saw ---------------------------------------------------------------------------------------

struct CamSeen {
    uint64_t tick = 0;
    V3 pos;              // the drawn camera's
    float fovY = 0;
    int32_t mode = -1;   // the chase camera's, -1: not read
    CameraWord word;     // which camera is drawn, and since when the game's world stands still
};
stereo::SeqBox<CamSeen> g_cam;         // one writer: the camera write's passes, under its lock
std::atomic<uint64_t> g_chrCam{0};     // the chase camera's address, checked by our thread a moment ago
CamSeen g_seen;                        // the camera write's
bool g_oursThen = false;
std::atomic<uint32_t> g_sameM{0}, g_sameDeg{0};  // floats: the words

float Bits(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}
uint32_t Bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

// ---- Our thread --------------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
Config g_cfg;

void PollFile(Director* d) {
    std::string text;
    bool has = false;
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        char buf[4096];
        DWORD got = 0;
        if (ReadFile(f, buf, sizeof(buf), &got, nullptr)) {
            has = true;
            text.assign(buf, got);
        }
        CloseHandle(f);
        if (!has) return;  // it is being written: the next look
    }
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    const ConfigParse p = has ? ParseConfig(text) : ConfigParse{};
    if (p.config.Runs() && !g_cfg.Runs()) *d = Director{};
    g_cfg = p.config;
    d->t = g_cfg.times;
    g_sameM.store(Bits(g_cfg.sameM), std::memory_order_relaxed);
    g_sameDeg.store(Bits(g_cfg.sameDeg), std::memory_order_relaxed);
    g_listening.store(g_cfg.Runs(), std::memory_order_release);
    if (has) Log("director: %ls: %s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
    else Log("director: %ls is gone: every part decides by itself again, as before", kFile);
}

struct Seen {  // for the log
    acEyes::Anchor anchor;
    bool haveAnchor = false;
    bridge::Life life;
    bridge::SceneWord word;
    CamSeen cam;
    bool haveCam = false;
};

Signs Read(uint64_t now, Seen* seen) {
    static acEyes::MoveArm arm;
    static bridge::LifeWatch lives;
    static bool menuDown = false;
    static uint64_t menuAt = 0;
    Signs s;
    s.nowMs = now;
    s.leaving = exiting::Quiet();
    bridge::Memory& m = bridge::Mem();
    const bridge::AddressTable& t = bridge::Table();
    const bridge::Player player = bridge::Player::Find(m, t);
    s.playerId = player.Address();
    const bridge::ChrCam rig = bridge::ChrCam::Find(m, t);
    g_chrCam.store(rig.Address(), std::memory_order_release);

    seen->haveAnchor = acEyes::Peek(&seen->anchor);
    if (seen->haveAnchor) {
        LARGE_INTEGER q, f;
        QueryPerformanceCounter(&q);
        QueryPerformanceFrequency(&f);
        seen->haveAnchor = (q.QuadPart - seen->anchor.qpc) * 1000 / f.QuadPart <= static_cast<int64_t>(kAnchorMs);
    }
    s.player = s.playerId != 0 && seen->haveAnchor;
    float at[3] = {};
    s.placed = player.Position(at) && (at[0] != 0 || at[1] != 0 || at[2] != 0);

    seen->haveCam = g_cam.Read(&seen->cam) && seen->cam.tick;
    const CamSeen& c = seen->cam;
    s.cameraMs = seen->haveCam ? c.word.SilentMs(now) : 0;
    s.drawnMs = !seen->haveCam ? 1u << 30 : now > c.tick ? static_cast<uint32_t>(std::min<uint64_t>(now - c.tick, 1u << 30)) : 0;
    const uint64_t frame = exiting::g_presentAt.load(std::memory_order_relaxed);
    s.frameMs = !frame ? 1u << 30 : now > frame ? static_cast<uint32_t>(std::min<uint64_t>(now - frame, 1u << 30)) : 0;
    s.still = stereo::gameeyes::SceneStillNoted();
    if (seen->haveCam) {
        s.garage = Of(acEyes::GarageFov(c.fovY) || c.mode == 7);
        s.chase = g_cfg.chase ? c.word.chase : Tri::Unknown;
        s.away = seen->haveAnchor && c.word.haveDrawn && camwrite::Len(seen->anchor.acPos - c.pos) >= acEyes::kInPlayRange;
    }
    if (!s.player || s.garage == Tri::Yes) arm.Reset();
    else s.moved = arm.Update(seen->anchor.acPos);

    seen->word = bridge::ReadScenes(m, t);
    s.scene = seen->word.scene < 0 ? Tri::Unknown : Of(seen->word.scene == 1);
    s.movie = seen->word.movie < 0 ? Tri::Unknown : Of(seen->word.movie == 1);

    seen->life = s.playerId ? bridge::ReadLife(m, s.playerId) : bridge::Life{};
    const int down = lives.Look(s.playerId, seen->life);
    s.dead = down < 0 ? Tri::Unknown : Of(down == 1);

    padsnapshot::Published pad;
    const bool menu = xrinput::NewestPad(pad) && padsnapshot::Live(pad, now, 250) && (pad.pad.buttons & padmap::kStart) != 0;
    if (menu && !menuDown) menuAt = now;
    menuDown = menu;
    s.menuPressed = menuAt && now - menuAt < kMenuMs;
    return s;
}

void Say(const Answer& a, const Signs& s, const Seen& seen) {
    std::string on, held;
    for (int i = 0; i < kParts; ++i) {
        std::string* to = a.use[i] == Use::On ? &on : a.use[i] == Use::Held ? &held : nullptr;
        if (to) *to += (to->empty() ? "" : ", ") + std::string(PartName(static_cast<Part>(i)));
    }
    const V3 ac = seen.haveAnchor ? seen.anchor.acPos : V3{};
    Log("director%s: %s -> %s after %.1f s (%s) | on: %s; held: %s | AC %s (%.0f, %.0f, %.0f)%s%s, AP %d of %d%s; chase camera %s (%s, %.2f m, %.1f deg "
        "off), mode %d, lens %.4f; scene %s (0x%X), movie %s; the chase camera not written for %u ms, a frame %u ms ago%s%s%s",
        g_cfg.watch ? " (watching)" : "", StateName(a.was), StateName(a.state), static_cast<double>(a.lastedMs) / 1000.0, a.why,
        on.empty() ? "nothing" : on.c_str(), held.empty() ? "nothing" : held.c_str(), s.player ? "at" : "NOT read, last at", static_cast<double>(ac.x),
        static_cast<double>(ac.y), static_cast<double>(ac.z), s.placed ? "" : " not in its place", seen.anchor.live.physics ? "" : " (no physics module)",
        seen.life.ap, seen.life.most, s.dead == Tri::Unknown ? " (not known)" : seen.life.dying ? ", DYING" : "", TriName(seen.cam.word.chase),
        seen.cam.word.from, static_cast<double>(seen.cam.word.offM), static_cast<double>(seen.cam.word.offDeg), seen.cam.mode, static_cast<double>(seen.cam.fovY), TriName(s.scene), seen.word.flags,
        TriName(s.movie), s.cameraMs, s.frameMs,
        s.still ? ", no scene drawn" : "", s.menuPressed ? ", Menu pressed" : "",
        g_cfg.watch ? (camwrite::HeadAtEyes() ? "; today's gate: ON" : "; today's gate: off") : "");
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("director");
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    Director d;
    uint64_t lastPoll = 0, lastPlay = 0;
    float mostM = 0, mostDeg = 0;
    Tri wordScene = Tri::Unknown, wordMovie = Tri::Unknown;
    uint64_t wordAt = 0;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (!lastPoll || now - lastPoll >= 250) {
            lastPoll = now;
            PollFile(&d);
        }
        if (!g_cfg.Runs()) {
            g_on.store(false, std::memory_order_release);
            Sleep(250);
            continue;
        }
        Seen seen;
        const Signs s = Read(now, &seen);
        const Answer a = d.Step(s);
        uint32_t uses = 0;
        for (int i = 0; i < kParts; ++i) uses |= static_cast<uint32_t>(a.use[i]) << (2 * i);
        g_uses.store(uses, std::memory_order_relaxed);
        g_state.store(static_cast<int>(a.state), std::memory_order_relaxed);
        if (a.state != State::Leaving) crumb::Scene(static_cast<uint32_t>(a.state));  // where it was before it left
        g_at.store(now, std::memory_order_release);
        if (a.letGo) g_theaters.fetch_add(1, std::memory_order_acq_rel);
        g_on.store(g_cfg.on, std::memory_order_release);
        if (a.changed) Say(a, s, seen);
        if (a.note) Log("director: %s", a.note);
        // The game's own word as it changes, also when nothing follows from it: how it lies against what is drawn.
        if ((s.scene != wordScene || s.movie != wordMovie) && (!wordAt || now - wordAt >= 200)) {
            wordScene = s.scene, wordMovie = s.movie, wordAt = now;
            Log("director: the game says: scene %s (0x%X), movie %s; %s, chase camera %s, a frame %u ms ago%s", TriName(s.scene), seen.word.flags,
                TriName(s.movie), StateName(a.state), TriName(seen.cam.word.chase), s.frameMs, s.still ? ", no scene drawn" : "");
        }
        if (a.state == State::Play && !a.changed) {
            if (seen.haveCam && s.cameraMs < 100) {
                mostM = std::max(mostM, seen.cam.word.offM);
                mostDeg = std::max(mostDeg, seen.cam.word.offDeg);
            }
            if (g_cfg.log && now - lastPlay >= 30000) {
                Log("director: in play: the camera the game drew was at most %.2f m and %.1f deg off its chase camera (%s; now: %s, %s); AP %d", static_cast<double>(mostM),
                    static_cast<double>(mostDeg), d.ChaseTrusted() ? "its word counts" : "its word does NOT count", TriName(seen.cam.word.chase), seen.cam.word.from, seen.life.ap);
                lastPlay = now;
                mostM = mostDeg = 0;
            }
        } else {
            lastPlay = now;
            mostM = mostDeg = 0;
        }
        LARGE_INTEGER due;
        due.QuadPart = -50000;  // 5 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(5);
    }
    // The game is going: whoever still asks is told to leave everything alone.
    g_uses.store(0, std::memory_order_relaxed);
    if (timer) CloseHandle(timer);
    return 0;
}

}  // namespace

void Start() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("director: watching for %ls (which situation the game is in, and the view handed over and back; off without it)", kFile);
}

bool On() { return g_on.load(std::memory_order_acquire); }
bool Listening() { return g_listening.load(std::memory_order_acquire); }
bool Allows(Part p) { return !On() || Now(p) != Use::Off; }
bool Keeps(Part p) { return On() && Now(p) != Use::Off; }
bool Theater() { return On() && Now(Part::Stereo) == Use::Off; }
uint32_t Theaters() { return g_theaters.load(std::memory_order_acquire); }
bool Paused() {
    return On() && g_state.load(std::memory_order_relaxed) == static_cast<int>(State::Menu) && Now(Part::Camera) != Use::Off;
}

void NoteCameras(Cameras c, float fovY) {
    const uint64_t now = GetTickCount64();
    bridge::Memory& m = bridge::Mem();
    const uint64_t rig = g_chrCam.load(std::memory_order_acquire);
    int32_t mode = -1;
    if (rig && m.HasVtable(rig, bridge::Address(bridge::Addr::ChrCamVtable))) {
        c.haveRig = m.ReadBytes(static_cast<uintptr_t>(rig + bridge::layout::kChrCamMatrix), c.rig.f, sizeof(c.rig.f));
        if (!m.Read(static_cast<uintptr_t>(rig + bridge::layout::kChrCamMode), &mode)) mode = -1;
    }
    Config words;
    words.sameM = Bits(g_sameM.load(std::memory_order_relaxed));
    words.sameDeg = Bits(g_sameDeg.load(std::memory_order_relaxed));
    g_oursThen = c.ours;
    if (g_seen.word.Note(c, now, words)) {
        g_seen.tick = now;
        g_seen.pos = g_seen.word.drawn.pos;
        g_seen.fovY = fovY;
        g_seen.mode = mode;
    }
    g_cam.Write(g_seen);
}

void NoteOurs(bool ours) {
    if (ours == g_oursThen) return;
    g_oursThen = ours;
    Cameras c;
    c.ours = ours;
    g_seen.word.Note(c, GetTickCount64(), Config{});  // nothing seen: only since when it is ours
    g_cam.Write(g_seen);
}

}  // namespace rv::director
