// Room scale's runtime (roomscale/RoomScaleLive.h): the settings from the head file, the camera's call, the
// follow handed to the input side, the AC's ground, and the log: once a second while it is on, and each walk's start and
// end. The logic is RoomScale.h's (and StepWatch.h's, WalkGate.h's).
#include "roomscale/RoomScaleLive.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

#include "bridge/Bridge.h"
#include "bridge/MoveObjects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "roomscale/RoomScale.h"
#include "roomscale/WalkGate.h"
#include "xr/GameEyeSource.h"
#include "xr/StereoPose.h"

namespace rv::roomscale {
namespace {

constexpr wchar_t kRetiredFile[] = L"rubiconvr_roomscale.txt";  // before the head file's words (feat/room-scale)
constexpr uint64_t kFollowMaxAgeMs = 150;  // an older push is dropped (the camera stopped calling)
constexpr double kLeastStepS = 0.002;      // calls closer than this reuse the last step

struct FollowMsg {
    float x = 0, y = 0;
    uint64_t tickMs = 0;
    uint32_t active = 0;
};

// The camera side's last second, for the log.
struct Second {
    uint32_t steps = 0, valid = 0, following = 0, may = 0;
    float view[3] = {0, 0, 0};
    float viewMost = 0;
    float dropped = 0;
    float scale = 1.0f;  // in use (scale auto: the eyes')
    uint32_t scaleAuto = 0;
    float most = 0, rose = 0;  // the longest movement that was no step
    StepNo no = StepNo::Short;
    WalkNo why = WalkNo::None;  // the last reason it may not walk
    int starts = 0, walls = 0, recentres = 0;
    uint32_t followingNow = 0;
};

// A walk's start or end, for the log.
struct WalkNote {
    Walk walk;
    uint64_t tickMs = 0;
    float share = 1;
    uint32_t ended = 0;
};
constexpr uint32_t kNotes = 16;  // the log thread looks every 250 ms

stereo::SeqBox<Settings> g_settings;  // one writer: CamWrite's watcher (Configure)
stereo::SeqBox<FollowMsg> g_follow;
stereo::SeqBox<Second> g_second;
stereo::SeqBox<Ground> g_ground;    // one writer: the AC eyes' anchor thread (GroundTick)
stereo::SeqBox<WalkNote> g_notes[kNotes];
std::atomic<uint32_t> g_noteCount{0};
std::atomic<const char*> g_groundWhy{""};  // why the movement is not read (string literals)
std::atomic<bool> g_on{false};
std::atomic<bool> g_recentre{false};
std::atomic<bool> g_started{false};

// The input side's newest merge.
std::atomic<float> g_share{1.0f};
std::atomic<float> g_addedX{0.0f}, g_addedY{0.0f};
std::atomic<float> g_addedMost{0.0f};

// The camera side (OnCamera's caller, under CamWrite's g_camLock).
RoomScale g_room;
int64_t g_freq = 0;
int64_t g_lastQpc = 0;
Output g_last;
float g_lastScale = 0;  // the scale in use at the last step (0: none yet)
Second g_acc;
int64_t g_secondQpc = 0;
float g_droppedAt = 0;

bridge::Mover g_mover;  // the anchor thread only

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

void LogSecond(const Second& s) {
    char walk[96];
    if (s.may == s.steps) snprintf(walk, sizeof(walk), "%s", s.followingNow ? "WALKING after you" : "ready for a step");
    else snprintf(walk, sizeof(walk), "no walk now: %s", WalkNoText(s.why));
    const char* why = g_groundWhy.load(std::memory_order_relaxed);
    Log("room: head offset (%.3f, %.3f, %.3f) m in the AC's frame (%.3f at most; %u of %u steps placed); scale %.2f%s; %s%s%s%s; "
        "longest movement %.2f m, %+.2f m up: %s; stick added (%.2f, %.2f), %.2f at most, its share %.2f; %d walks, %d walls, "
        "%.2f m dropped at the reach, %d recentres",
        s.view[0], s.view[1], s.view[2], s.viewMost, s.valid, s.steps, s.scale, s.scaleAuto ? " (auto: the eyes')" : "", walk,
        s.why == WalkNo::NotRead && *why ? " (" : "", s.why == WalkNo::NotRead ? why : "", s.why == WalkNo::NotRead && *why ? ")" : "", s.most, s.rose,
        StepNoText(s.no), g_addedX.load(std::memory_order_relaxed), g_addedY.load(std::memory_order_relaxed),
        g_addedMost.exchange(0.0f, std::memory_order_relaxed), g_share.load(std::memory_order_relaxed), s.starts, s.walls, s.dropped, s.recentres);
}

void LogWalk(const WalkNote& n, uint64_t now) {
    const Walk& w = n.walk;
    const double ago = now > n.tickMs ? static_cast<double>(now - n.tickMs) * 0.001 : 0.0;
    if (!n.ended) {
        Log("room: a STEP (%.2f s ago, tick %llu): %.2f m to %+.0f deg (0 ahead, + right), %+.2f m up, %.2f m/s; the view %.2f m off the AC's eyes: "
            "it walks after you",
            ago, static_cast<unsigned long long>(n.tickMs), w.level, w.wayDeg, w.rose, w.peak, w.viewOut);
        return;
    }
    Log("room: the walk is over (%.2f s ago, tick %llu): %s; you went %.2f m, the AC %.1f m your way (%.1f in all) in %.2f s, moving after %.2f s, "
        "%.0f m/s at most, stick %.2f at most (its share %.2f); %.2f m of yours left",
        ago, static_cast<unsigned long long>(n.tickMs), EndText(w.end), w.walked, w.ac, w.path, w.seconds, w.moveAfter, w.fastest, w.stick, n.share, w.left);
}

// The camera's thread: a store or two.
void NoteWalk(bool ended, float share) {
    WalkNote n;
    n.walk = g_room.walk();
    n.tickMs = GetTickCount64();
    n.share = share;
    n.ended = ended ? 1u : 0u;
    const uint32_t i = g_noteCount.load(std::memory_order_relaxed);
    g_notes[i % kNotes].Write(n);
    g_noteCount.store(i + 1, std::memory_order_release);
}

void Thread() {
    const exiting::ThreadScope scope("room scale");
    if (GetFileAttributesW((ExeDir() + kRetiredFile).c_str()) != INVALID_FILE_ATTRIBUTES) {
        Log("room: %ls is no longer read: room scale is `roomscale on` in rubiconvr_cam_head.txt, its words "
            "`roomscale_<word>` there (docs/ROOM-SCALE.md 5)",
            kRetiredFile);
    }
    uint32_t lastSeconds = 0, notes = 0;
    int quiet = 0;  // quarter seconds on without a camera call
    while (!exiting::Leaving()) {
        Sleep(250);
        const bool on = g_on.load(std::memory_order_acquire);
        const uint32_t count = g_noteCount.load(std::memory_order_acquire);
        if (count - notes > kNotes) notes = count - kNotes;
        for (; notes != count; ++notes) {
            WalkNote n;
            if (g_notes[notes % kNotes].Read(&n)) LogWalk(n, GetTickCount64());
        }
        const uint32_t seconds = g_second.Writes();
        if (seconds != lastSeconds) {
            lastSeconds = seconds;
            quiet = 0;
            Second s;
            if (on && g_second.Read(&s)) LogSecond(s);
        } else if (on && ++quiet == 20) {
            Log("room: on, but the camera has not asked for 5 s (no head pose, `position off`, or the game's camera "
                "left alone: the garage, a menu, the AC's eyes not found)");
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

void Configure(const Settings& s) {
    const bool was = g_on.load(std::memory_order_acquire);
    g_settings.Write(s);
    g_recentre.store(true, std::memory_order_release);
    g_on.store(s.on, std::memory_order_release);
    if (!s.on) {
        if (was) Log("room: room scale OFF (no `roomscale on` in rubiconvr_cam_head.txt): the camera as before, no follow");
        return;
    }
    char scale[48];
    if (s.scaleAuto) snprintf(scale, sizeof(scale), "auto (the eyes' scale)");
    else snprintf(scale, sizeof(scale), "%.2f (the lean only; the eyes keep theirs)", s.scale);
    Log("room: room scale ON (%s, rubiconvr_cam_head.txt): scale %s, reach %.2f %.2f %.2f %.2f %.2f m (forward back "
        "side up down; the last 15%% soft); a step is %.2f m in %.2f s or longer, the AC walks %.2f m for each of yours, follow %s%s, stop %.2f m, "
        "stick %.2f, brake %.2f s, height %.2f m; recentred",
        s.seated ? "seated" : "standing", scale, s.reach[kForward], s.reach[kBack], s.reach[kSide], s.reach[kUp],
        s.reach[kDown], s.bubble, s.hold, StepRatio(s), s.follow ? "on" : "off", s.ground ? "" : " (the ground NOT asked)", s.stop, s.stick, s.brake,
        s.height);
}

void Recentre() { g_recentre.store(true, std::memory_order_release); }

bool On() { return g_on.load(std::memory_order_acquire); }

bool OnCamera(const CameraIn& in, float view[3]) {
    if (!g_on.load(std::memory_order_acquire) || !g_freq) return false;
    Settings s;
    if (!g_settings.Read(&s) || !s.on) return false;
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
    Ground ground;
    const bool haveGround = g_ground.Read(&ground, 4);
    const WalkNo no = MayWalk(in.inPlay, stereo::gameeyes::SceneStill(), s.ground, haveGround, ground, GetTickCount64(), g_last.following);
    i.mayWalk = no == WalkNo::None;
    i.dt = static_cast<float>(since);
    i.recentre = g_recentre.exchange(false, std::memory_order_acq_rel);
    s.scale = ResolveScale(s, in.eyeScale);
    if (s.scale != g_lastScale) {
        i.recentre = true;  // a new scale starts again from the eyes (the room's metres would jump by the change)
        g_lastScale = s.scale;
    }
    const Output o = g_room.Step(i, s);
    g_last = o;
    g_lastQpc = now.QuadPart;

    FollowMsg m;
    m.x = o.stick[0];
    m.y = o.stick[1];
    m.tickMs = GetTickCount64();
    m.active = o.valid && (o.stick[0] != 0.0f || o.stick[1] != 0.0f) ? 1u : 0u;
    g_follow.Write(m);
    if (o.ended) NoteWalk(true, i.followShare);
    if (o.started) NoteWalk(false, i.followShare);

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
    if (i.mayWalk) ++g_acc.may;
    else g_acc.why = no;
    if (now.QuadPart - g_secondQpc >= g_freq) {
        g_acc.dropped = g_room.droppedTotal() - g_droppedAt;
        g_droppedAt = g_room.droppedTotal();
        g_acc.scale = s.scale;
        g_acc.scaleAuto = s.scaleAuto ? 1u : 0u;
        g_acc.most = g_room.watch().TakeMost(&g_acc.rose, &g_acc.no);
        g_acc.starts = g_room.starts();
        g_acc.walls = g_room.walls();
        g_acc.recentres = g_room.recentres();
        g_acc.followingNow = o.following ? 1u : 0u;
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

void GroundTick(uint64_t player, uint64_t nowMs) {
    static bool idle = true;
    Settings s;
    if (!g_on.load(std::memory_order_acquire) || !g_settings.Read(&s) || !s.follow || !s.ground) {
        if (!idle) g_mover = bridge::Mover{};
        idle = true;
        return;
    }
    idle = false;
    Ground g;
    g.tickMs = nowMs;
    if (!bridge::Has(bridge::Feature::MoveRead)) {
        g_groundWhy.store("the bridge has no movement read for this game version", std::memory_order_relaxed);
        g_ground.Write(g);
        return;
    }
    static uint64_t lastFind = 0;
    if (!g_mover.Owned() || g_mover.player() != player) {
        if (nowMs - lastFind >= 250) {
            lastFind = nowMs;
            const char* why = "";
            g_mover = bridge::Mover::Find(bridge::Mem(), bridge::Table(), player, &why);
            g_groundWhy.store(why, std::memory_order_relaxed);
        } else {
            g_mover = bridge::Mover{};
        }
    }
    // The same step read twice is fine (the game slower than this thread); a step read in its middle is left out: the last one
    // stays good for kGroundFresh.
    bridge::MoveFrame f;
    if (!g_mover.Owned()) {
        g_ground.Write(g);
    } else if (g_mover.Read(&f)) {
        g.read = 1;
        g.airTime = f.airTime;
        g.noFall = f.noFall ? 1u : 0u;
        g.set = f.set;
        g_ground.Write(g);
    }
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
