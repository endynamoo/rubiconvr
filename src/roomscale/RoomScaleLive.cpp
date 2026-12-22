// Room scale's runtime (roomscale/RoomScaleLive.h): the switch file, the camera's call, the follow handed
// to the input side, and the log once a second while it is on. The logic is RoomScale.h's.
#include "roomscale/RoomScaleLive.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "common/Log.h"
#include "roomscale/RoomScale.h"
#include "xr/StereoPose.h"

namespace rv::roomscale {
namespace {

constexpr wchar_t kFile[] = L"rubiconvr_roomscale.txt";
constexpr uint64_t kFollowMaxAgeMs = 150;  // an older push is dropped (the camera stopped calling)
constexpr double kLeastStepS = 0.002;      // calls closer than this reuse the last step

struct FollowMsg {
    float x = 0, y = 0;
    uint64_t tickMs = 0;
    uint32_t active = 0;
};

// The camera side's last second, for the log.
struct Second {
    uint32_t steps = 0, valid = 0, following = 0;
    float view[3] = {0, 0, 0};
    float viewMost = 0;
    float stickMost = 0;
    float slid = 0, dropped = 0, drift = 0;
    int starts = 0, blocks = 0, recentres = 0;
    uint32_t followingNow = 0, blockedNow = 0;
};

stereo::SeqBox<Settings> g_settings;
stereo::SeqBox<FollowMsg> g_follow;
stereo::SeqBox<Second> g_second;
std::atomic<bool> g_on{false};
std::atomic<bool> g_recentre{false};
std::atomic<bool> g_started{false};

// The input side's newest merge.
std::atomic<float> g_share{1.0f};
std::atomic<float> g_addedX{0.0f}, g_addedY{0.0f};
std::atomic<float> g_addedMost{0.0f};

// The camera side (OnCamera's callers, one at a time).
std::mutex g_mutex;
RoomScale g_room;
int64_t g_freq = 0;
int64_t g_lastQpc = 0;
Output g_last;
Second g_acc;
int64_t g_secondQpc = 0;
float g_slidAt = 0, g_droppedAt = 0;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buffer[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buffer, sizeof(buffer), &got, nullptr);
    CloseHandle(f);
    out->assign(buffer, ok ? got : 0);
    return true;
}

void LogSettings(const ParseResult& p) {
    const Settings& s = p.settings;
    Log("room: %ls there: room scale ON (%s): scale %.2f, bubble %.2f m (%.2f in effect), hold %.2f s, stop %.2f m, "
        "follow %s, stick %.2f, brake %.2f s, reach %.2f %.2f %.2f %.2f %.2f m (forward back side up down), "
        "height %.2f m; recentred",
        kFile, s.seated ? "seated" : "standing", s.scale, s.bubble, EffectiveBubble(s), s.hold, s.stop,
        s.follow ? "on" : "off", s.stick, s.brake, s.reach[kForward], s.reach[kBack], s.reach[kSide],
        s.reach[kUp], s.reach[kDown], s.height);
    for (const std::string& e : p.errors) Log("room: %ls %s (ignored)", kFile, e.c_str());
}

void CheckFile(const std::wstring& path, bool first) {
    static bool had = false;
    static std::string last;
    std::string text;
    const bool has = ReadText(path, &text);
    if (!first && has == had && text == last) return;
    had = has;
    last = text;
    if (!has) {
        g_on.store(false, std::memory_order_release);
        g_settings.Write(Settings{});
        if (!first) Log("room: %ls gone: room scale OFF (the camera as before, no follow)", kFile);
        return;
    }
    const ParseResult p = Parse(text);
    g_settings.Write(p.settings);
    g_recentre.store(true, std::memory_order_release);
    g_on.store(true, std::memory_order_release);
    LogSettings(p);
}

void LogSecond(const Second& s) {
    Log("room: head offset (%.3f, %.3f, %.3f) m in the AC's frame (%.3f at most; %u of %u steps placed); "
        "follow %s (%u of %u steps; %d started, %d walls%s); stick added (%.2f, %.2f), %.2f at most, the follow's "
        "share %.2f; origin drift %.3f m from the recentre (slid %.3f, dropped %.3f this second); %d recentres",
        s.view[0], s.view[1], s.view[2], s.viewMost, s.valid, s.steps, s.followingNow ? "ON" : "off", s.following,
        s.steps, s.starts, s.blocks, s.blockedNow ? ", held at a wall" : "", g_addedX.load(std::memory_order_relaxed),
        g_addedY.load(std::memory_order_relaxed), g_addedMost.exchange(0.0f, std::memory_order_relaxed),
        g_share.load(std::memory_order_relaxed), s.drift, s.slid, s.dropped, s.recentres);
}

void Thread() {
    const std::wstring path = ExeDir() + kFile;
    CheckFile(path, true);
    Log("room: room scale is %s (%ls %s)", g_on.load() ? "ON" : "off", kFile, g_on.load() ? "there" : "absent");
    uint32_t lastSeconds = 0;
    int quiet = 0;  // quarter seconds on without a camera call
    for (uint64_t n = 0;; ++n) {
        Sleep(250);
        if (n % 2 == 1) CheckFile(path, false);
        const bool on = g_on.load(std::memory_order_acquire);
        const uint32_t seconds = g_second.Writes();
        if (seconds != lastSeconds) {
            lastSeconds = seconds;
            quiet = 0;
            Second s;
            if (on && g_second.Read(&s)) LogSecond(s);
        } else if (on && ++quiet == 20) {
            Log("room: on, but the camera has not asked for 5 s (the head camera off, rubiconvr_cam_head.txt "
                "absent, or no head pose)");
        } else if (!on) {
            quiet = 0;
        }
    }
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_freq = f.QuadPart;
    std::thread(Thread).detach();
}

void Recentre() { g_recentre.store(true, std::memory_order_release); }

bool On() { return g_on.load(std::memory_order_acquire); }

bool OnCamera(const CameraIn& in, float view[3]) {
    if (!g_on.load(std::memory_order_acquire) || !g_freq) return false;
    Settings s;
    if (!g_settings.Read(&s) || !s.on) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const double since = g_lastQpc ? static_cast<double>(now.QuadPart - g_lastQpc) / static_cast<double>(g_freq) : 0.0;
    if (g_lastQpc && since < kLeastStepS) {
        if (!g_last.valid) return false;
        view[0] = g_last.view.x;
        view[1] = g_last.view.y;
        view[2] = g_last.view.z;
        return true;
    }
    Input i;
    i.headValid = true;
    i.headPos = {in.head[0], in.head[1], in.head[2]};
    i.headQ = in.q;
    i.acValid = in.acValid;
    i.acPos = {in.ac[0], in.ac[1], in.ac[2]};
    i.frameYaw = in.frameYaw;
    i.stickYaw = in.stickYaw;
    i.followShare = g_share.load(std::memory_order_relaxed);
    i.dt = static_cast<float>(since);
    i.recentre = g_recentre.exchange(false, std::memory_order_acq_rel);
    const Output o = g_room.Step(i, s);
    g_last = o;
    g_lastQpc = now.QuadPart;

    FollowMsg m;
    m.x = o.stick[0];
    m.y = o.stick[1];
    m.tickMs = GetTickCount64();
    m.active = o.valid && (o.stick[0] != 0.0f || o.stick[1] != 0.0f) ? 1u : 0u;
    g_follow.Write(m);

    // The second, for the log.
    if (!g_secondQpc) g_secondQpc = now.QuadPart;
    ++g_acc.steps;
    if (o.valid) {
        ++g_acc.valid;
        g_acc.view[0] = o.view.x;
        g_acc.view[1] = o.view.y;
        g_acc.view[2] = o.view.z;
        const float v = Len(o.view);
        if (v > g_acc.viewMost) g_acc.viewMost = v;
    }
    if (o.following) ++g_acc.following;
    const float st = std::sqrt(o.stick[0] * o.stick[0] + o.stick[1] * o.stick[1]);
    if (st > g_acc.stickMost) g_acc.stickMost = st;
    if (now.QuadPart - g_secondQpc >= g_freq) {
        g_acc.slid = g_room.slidTotal() - g_slidAt;
        g_acc.dropped = g_room.droppedTotal() - g_droppedAt;
        g_slidAt = g_room.slidTotal();
        g_droppedAt = g_room.droppedTotal();
        g_acc.drift = g_room.OriginDrift();
        g_acc.starts = g_room.starts();
        g_acc.blocks = g_room.blocks();
        g_acc.recentres = g_room.recentres();
        g_acc.followingNow = o.following ? 1u : 0u;
        g_acc.blockedNow = o.blocked ? 1u : 0u;
        g_second.Write(g_acc);
        g_acc = Second{};
        g_secondQpc = now.QuadPart;
    }

    if (!o.valid) return false;
    view[0] = o.view.x;
    view[1] = o.view.y;
    view[2] = o.view.z;
    return true;
}

bool LatestFollow(float* x, float* y) {
    *x = *y = 0.0f;
    if (!g_on.load(std::memory_order_acquire)) return false;
    FollowMsg m;
    if (!g_follow.Read(&m) || !m.active) return false;
    const uint64_t now = GetTickCount64();
    if (now < m.tickMs || now - m.tickMs > kFollowMaxAgeMs) return false;
    if (!std::isfinite(m.x) || !std::isfinite(m.y)) return false;
    *x = m.x;
    *y = m.y;
    return true;
}

void NoteInput(float share, float addedX, float addedY) {
    g_share.store(share, std::memory_order_relaxed);
    g_addedX.store(addedX, std::memory_order_relaxed);
    g_addedY.store(addedY, std::memory_order_relaxed);
    const float m = std::sqrt(addedX * addedX + addedY * addedY);
    float most = g_addedMost.load(std::memory_order_relaxed);
    while (m > most && !g_addedMost.compare_exchange_weak(most, m, std::memory_order_relaxed)) {
    }
}

}  // namespace rv::roomscale
