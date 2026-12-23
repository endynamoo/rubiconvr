// Where the AC is, read the way the chase camera reads it (body/CamRig.h, docs/AC-PLACE-CAMRIG.md): the
// probe's thread, behind rubiconvr_place_camrig.txt next to the game's exe. Read-only: every access
// through the bridge's guarded memory (bridge/Memory.h); nothing is written, nothing in the exe touched.
//
// One thread: the rig's chain every 8 ms, published through a sequence lock (CamRig::Latest: a copy, no
// game memory, no lock); four times a second the game camera, the chase check, whether the drawn camera
// is ChrCam's, and the rig's own copies; each second a few lines in rubiconvr_place_camrig.log (this
// thread only) and one compact `rig: 1s:` line in rubiconvr.log. Switched live (CamRig::Switch, from
// body/PlaceProbes.cpp's thread): while its file is away the thread reads nothing and publishes nothing.
#include "body/CamRig.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/CleanExit.h"
#include "xr/StereoPose.h"

namespace rv::acplace {
namespace {

FILE* g_log = nullptr;
stereo::SeqBox<RigPlace> g_place;
std::atomic<bool> g_on{false};  // the switch file is there (CamRig::Switch)

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

// The probe's log: this thread only. The format is checked like Log's (tools/check_formats.ps1).
void PLog(_Printf_format_string_ const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    std::vfprintf(g_log, fmt, a);
    va_end(a);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

uint32_t Rva(uint64_t a) {
    const auto& img = bridge::Mem().Image();
    return img.Inside(static_cast<uintptr_t>(a)) ? static_cast<uint32_t>(a - img.base) : 0;
}

unsigned long long U(uint64_t v) { return static_cast<unsigned long long>(v); }

// The game cameras 0, 1, 3 (`live[i]` false when not a live one); `fovY` cam 1's (else 0's) vertical FOV.
struct GameCams {
    CamPose pose[4];
    bool live[4] = {};
    float fovY = 0;
    int first = -1;  // 1, else 0, else 3
};
GameCams ReadGameCams() {
    GameCams g;
    if (!bridge::Has(bridge::Feature::CameraRead)) return g;
    const bridge::CameraManager mgr = bridge::CameraManager::Find(bridge::Mem(), bridge::Table());
    for (size_t i : {size_t{1}, size_t{0}, size_t{3}}) {
        camwrite::CamMatrix m;
        const bridge::Camera cam = mgr.At(i);
        if (!cam.World(m.f) || !camwrite::IsLiveCamera(m)) continue;
        g.pose[i] = camwrite::FromMatrix(m);
        g.live[i] = true;
        if (g.first < 0) {
            g.first = static_cast<int>(i);
            if (!cam.FovY(&g.fovY)) g.fovY = 0;
        }
    }
    return g;
}

V3 ReadV3(uint64_t a) {
    float f[3] = {};
    if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(a), f, sizeof(f))) return {NAN, NAN, NAN};
    return {f[0], f[1], f[2]};
}

struct State {
    RigFail lastFail = RigFail::None;
    bool saidFail = false;
    uint64_t player = 0, chrCam = 0, follow = 0;  // the objects the once-per-object lines were for
    ChaseCheck chase;
    FollowScan scanCam, scanFollow;
    bool chase10s = false;
    GameCams cams;
    bool haveCam = false;
    CamPose cam;
    bool chrCamOk = false;
    CamPose chrCamPose;
    int mode = -1;
    bool drawn = false, saidDrawn = false, lastDrawn = false;
};

std::string Offsets(const std::vector<uint32_t>& at) {
    std::string s;
    for (uint32_t off : at) {
        char part[16];
        std::snprintf(part, sizeof(part), " +0x%X", off);
        s += part;
    }
    return s;
}

// Once per new ChrCam or follow camera: its sub-cameras and where it holds the player's pointer.
void LogObjects(State& s, const RigRead& r) {
    bridge::Memory& m = bridge::Mem();
    if (r.chrCam && r.chrCam != s.chrCam) {
        s.chrCam = r.chrCam;
        s.scanCam.Reset();
        std::string subs;
        for (uint32_t off : rig::kChrCamSub) {
            uint64_t p = 0, vt = 0;
            char part[96];
            if (m.Read(static_cast<uintptr_t>(r.chrCam + off), &p) && bridge::PlausiblePointer(p) && m.Read(static_cast<uintptr_t>(p), &vt))
                std::snprintf(part, sizeof(part), " +0x%X=0x%llX(vt +0x%X)", off, U(p), Rva(vt));
            else
                std::snprintf(part, sizeof(part), " +0x%X=none", off);
            subs += part;
        }
        PLog("rig: ChrCam 0x%llX (WorldChrMan 0x%llX +0x%X): sub-cameras%s", U(r.chrCam), U(r.wcm), rig::kWcmChrCam, subs.c_str());
        std::vector<uint8_t> b(rig::kChrCamSize);
        if (m.ReadBytes(static_cast<uintptr_t>(r.chrCam), b.data(), b.size())) {
            const std::string at = Offsets(FindQword(b.data(), b.size(), r.player));
            PLog("rig: ChrCam holds the player's pointer at:%s", at.empty() ? " nowhere (it is passed in each frame)" : at.c_str());
        }
    } else if (!r.chrCam && r.chrCamRaw != s.chrCam) {
        s.chrCam = r.chrCamRaw;
        PLog("rig: WorldChrMan +0x%X = 0x%llX, not a ChrCam (its vtable is not ChrCam's)", rig::kWcmChrCam, U(r.chrCamRaw));
    }
    if (!r.chrCam) return;
    uint64_t follow = 0, vt = 0;
    if (!m.Read(static_cast<uintptr_t>(r.chrCam + rig::kChrCamFollow), &follow) || !bridge::PlausiblePointer(follow) ||
        !m.Read(static_cast<uintptr_t>(follow), &vt) || follow == s.follow)
        return;
    s.follow = follow;
    s.scanFollow.Reset();
    PLog("rig: follow camera (ChrCam +0x%X) 0x%llX, vtable +0x%X: %s", rig::kChrCamFollow, U(follow), Rva(vt),
         rig::FollowClass(Rva(vt)));
    std::vector<uint8_t> b(rig::kFollowSize);
    if (m.ReadBytes(static_cast<uintptr_t>(follow), b.data(), b.size())) {
        const std::string at = Offsets(FindQword(b.data(), b.size(), r.player));
        PLog("rig: the follow camera holds the player's pointer at:%s", at.empty() ? " nowhere" : at.c_str());
    }
}

// Four times a second: the game camera, ChrCam's own camera and mode, the chase check, the rig's copies.
void Look(State& s, const RigRead& r) {
    bridge::Memory& m = bridge::Mem();
    s.cams = ReadGameCams();
    s.haveCam = s.cams.first >= 0;
    if (s.haveCam) s.cam = s.cams.pose[s.cams.first];
    s.chrCamOk = false;
    s.mode = -1;
    if (r.chrCam) {
        camwrite::CamMatrix cm;
        if (m.ReadBytes(static_cast<uintptr_t>(r.chrCam + rig::kChrCamMatrix), cm.f, sizeof(cm.f)) && camwrite::IsLiveCamera(cm)) {
            s.chrCamOk = true;
            s.chrCamPose = camwrite::FromMatrix(cm);
        }
        m.Read(static_cast<uintptr_t>(r.chrCam + rig::kChrCamMode), &s.mode);
    }
    // Drawn: any of the game's cameras is ChrCam's result (our camera write may own cam 1; cams 0 and 3
    // are copies of the game's value [live, NS-RESEARCH 6]).
    s.drawn = false;
    if (s.chrCamOk)
        for (int i : {0, 1, 3})
            if (s.cams.live[i] && SameCamera(s.cams.pose[i], s.chrCamPose)) s.drawn = true;
    if (!s.haveCam) return;
    s.chase.Add(s.cam, r.place.pos);
    s.chase10s = s.chase.Get().consistent;
    std::vector<uint8_t> b;
    if (r.chrCam) {
        b.resize(rig::kChrCamSize);
        if (m.ReadBytes(static_cast<uintptr_t>(r.chrCam), b.data(), b.size())) s.scanCam.Add(b.data(), b.size(), r.place.pos);
    }
    if (s.follow) {
        b.resize(rig::kFollowSize);
        if (m.ReadBytes(static_cast<uintptr_t>(s.follow), b.data(), b.size())) s.scanFollow.Add(b.data(), b.size(), r.place.pos);
    }
}

void LogFollowers(const char* what, const FollowScan& f) {
    const auto top = f.Top(8);
    std::string line;
    for (const auto& h : top) {
        char part[96];
        std::snprintf(part, sizeof(part), " +0x%X(%.2f,%.2f,%.2f ~%.2f)", h.off, h.meanRel.x, h.meanRel.y, h.meanRel.z, h.spread);
        line += part;
    }
    PLog("rig: followers in %s over %d looks, the AC moved %.1f m:%s", what, f.Looks(), f.Travelled(),
         line.empty() ? " none" : line.c_str());
}

// PlayerIns' unit quaternions near +0x5F0 (its position, run27): candidates for the AC's facing.
std::string PlayerQuats(uint64_t player) {
    std::string out;
    uint8_t b[0x80];
    if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(player + 0x5A0), b, sizeof(b))) return " unreadable";
    for (uint32_t o = 0; o < sizeof(b); o += 16) {
        float q[4];
        std::memcpy(q, b + o, 16);
        const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        if (!std::isfinite(n) || std::fabs(n - 1) > 0.02f) continue;
        char part[64];
        std::snprintf(part, sizeof(part), " +0x%X yaw %.1f", 0x5A0 + o, YawOf(QuatForward(q)));
        out += part;
    }
    return out.empty() ? " none" : out;
}

// Each second, the compact line in rubiconvr.log (the details are in the probe's own log).
void LogCompact(const State& s, const RigRead& r, V3 ins) {
    const PhysPlace& p = r.place;
    char yaw[16];
    if (p.hasRot) std::snprintf(yaw, sizeof(yaw), "%.1f", p.yawDeg);
    else std::snprintf(yaw, sizeof(yaw), "UNKNOWN");
    const ChaseCheck::Stats c = s.chase.Get();
    Log("rig: 1s: AC (%.1f, %.1f, %.1f) yaw %s, %.2f m from PlayerIns +0x5F0, %.1f m/s; the camera reads %s; ChrCam mode %d %s; "
        "chase %s",
        p.pos.x, p.pos.y, p.pos.z, yaw, camwrite::Len(ins - p.pos), camwrite::Len(p.vel), r.chrIsPlayer ? "the player" : "ANOTHER object",
        s.mode, s.drawn ? "DRAWN" : "not drawn", c.consistent ? "CONSISTENT" : !c.moved ? "(not moved 15 m)" : "NOT consistent");
}

// Each second.
void LogSecond(State& s, const RigRead& r) {
    const PhysPlace& p = r.place;
    const V3 ins = ReadV3(r.player + kPlayerPos);
    LogCompact(s, r, ins);
    PLog("rig: player 0x%llX, the camera reads 0x%llX (%s%s), physics 0x%llX vt +0x%X: AC at (%.2f, %.2f, %.2f)%s, raw y %.2f; "
         "PlayerIns +0x5F0 (%.2f, %.2f, %.2f), %.3f m apart",
         U(r.player), U(r.chr), r.chrIsPlayer ? "SAME" : "DIFFERENT", r.chrIsPlayerClass ? ", a PlayerIns" : ", not a PlayerIns",
         U(r.physics), Rva(r.physicsVt), p.pos.x, p.pos.y, p.pos.z, p.offsetOn ? " (height offset on)" : "", p.raw.y, ins.x,
         ins.y, ins.z, camwrite::Len(ins - p.pos));
    PLog("rig: facing: physics +0x50 yaw %s%.1f deg (quat %.3f %.3f %.3f %.3f); velocity (%.2f, %.2f, %.2f) %.1f m/s, heading "
         "%.1f; PlayerIns quaternions:%s",
         p.hasRot ? "" : "UNKNOWN ", p.yawDeg, p.rot[0], p.rot[1], p.rot[2], p.rot[3], p.vel.x, p.vel.y, p.vel.z,
         camwrite::Len(p.vel), YawOf(p.vel), PlayerQuats(r.player).c_str());
    if (!s.haveCam) {
        PLog("rig: camera: no live game camera");
    } else {
        const V3 l = CamLocal(s.cam, p.pos);
        const float camYaw = YawOf(s.cam.fwd);
        PLog("rig: camera %d at (%.2f, %.2f, %.2f) yaw %.1f fov %.4f%s: the AC at (%.2f, %.2f, %.2f) (right, up, forward), %.2f m%s; "
             "the AC's yaw - the camera's %.1f deg",
             s.cams.first, s.cam.pos.x, s.cam.pos.y, s.cam.pos.z, camYaw, s.cams.fovY,
             std::fabs(s.cams.fovY - 0.48869f) < 0.002f ? " (the garage's)" : "", l.x, l.y, l.z, camwrite::Len(p.pos - s.cam.pos),
             ChaseSpot(l) ? ", where a chase camera has it" : "", p.hasRot ? YawDiff(p.yawDeg, camYaw) : 0.0f);
    }
    if (r.chrCam) {
        bridge::Memory& m = bridge::Mem();
        float left = 0, len = 0;
        m.Read(static_cast<uintptr_t>(r.chrCam + rig::kChrCamBlendLeft), &left);
        m.Read(static_cast<uintptr_t>(r.chrCam + rig::kChrCamBlendTime), &len);
        const CamPose& cp = s.chrCamPose;
        char per[3][48];
        int k = 0;
        for (int i : {0, 1, 3}) {
            if (s.cams.live[i] && s.chrCamOk)
                std::snprintf(per[k], sizeof(per[k]), "cam%d %.2f m", i, camwrite::Len(s.cams.pose[i].pos - cp.pos));
            else
                std::snprintf(per[k], sizeof(per[k]), "cam%d -", i);
            ++k;
        }
        const float pitch = std::asin(cp.fwd.y < -1 ? -1 : cp.fwd.y > 1 ? 1 : cp.fwd.y) * 57.29578f;
        PLog("rig: ChrCam mode %d, blend %.2f/%.2f s; its camera %s at (%.2f, %.2f, %.2f) yaw %.1f pitch %.1f; from it: %s, %s, %s: "
             "%s",
             s.mode, left, len, s.chrCamOk ? "live" : "NOT LIVE", cp.pos.x, cp.pos.y, cp.pos.z, YawOf(cp.fwd), pitch, per[0], per[1],
             per[2], s.drawn ? "DRAWN (the chase camera is the game's camera)" : "NOT DRAWN (another camera: garage, menu, cutscene)");
    }
    if (s.follow) {
        const V3 org = ReadV3(s.follow + rig::kFollowChrOrg), ful = ReadV3(s.follow + rig::kFollowFulcrum),
                 tgt = ReadV3(s.follow + rig::kFollowTarget);
        const V3 dOrg = org - p.pos, dFul = ful - p.pos, dTgt = tgt - p.pos;
        PLog("rig: follow +0x170 chrOrg = AC + (%.2f, %.2f, %.2f); +0x180 fulcrum = AC + (%.2f, %.2f, %.2f); +0x190 target = AC + "
             "(%.2f, %.2f, %.2f); camera-fulcrum %.2f m",
             dOrg.x, dOrg.y, dOrg.z, dFul.x, dFul.y, dFul.z, dTgt.x, dTgt.y, dTgt.z,
             s.chrCamOk ? camwrite::Len(s.chrCamPose.pos - ful) : -1.0f);
    }
    const ChaseCheck::Stats c = s.chase.Get();
    PLog("rig: chase over %d looks: the AC went %.1f m, in the camera's frame at (%.2f, %.2f, %.2f) wandering %.2f m, ahead "
         "in %.0f %% of the looks; the camera turned up to %.0f deg: %s",
         c.looks, c.travelled, c.meanLocal.x, c.meanLocal.y, c.meanLocal.z, c.spread, c.aheadFrac * 100.0f, c.camTurn,
         c.consistent ? "CONSISTENT with a chase camera"
         : !c.moved   ? "not moved 15 m yet"
         : !c.steady  ? "NOT steady in the camera's frame"
                      : "NOT ahead of the camera");
}

DWORD WINAPI RigThread(void*) {
    const exiting::ThreadScope scope("camera rig probe");
    State s;
    uint64_t lastLook = 0, lastSecond = 0, lastFollowers = 0, lastFailSecond = 0;
    bool saidOff = false, wasOn = false;
    while (!exiting::Leaving()) {
        // The switch: off, nothing of the game's is read and nothing published; on again, a fresh start.
        if (!g_on.load(std::memory_order_acquire)) {
            if (wasOn) {
                g_place.Write(RigPlace{});  // tick 0: not fresh
                PLog("rig: ---- switched OFF (%ls removed): nothing read ----", kSwitchFile);
                Log("rig: switched OFF (%ls removed): the camera-rig probe reads nothing", kSwitchFile);
                wasOn = false;
            }
            Sleep(250);
            continue;
        }
        if (!wasOn) {
            s = State{};
            lastLook = lastSecond = lastFollowers = lastFailSecond = 0;
            wasOn = true;
            PLog("rig: ---- switched ON (%ls there) ----", kSwitchFile);
        }
        if (!bridge::Started()) {
            Sleep(250);
            continue;
        }
        const auto& t = bridge::Table();
        if (!bridge::Has(bridge::Feature::PlayerRead)) {
            if (!saidOff) {
                PLog("rig: the bridge's player read is OFF (rubiconvr_bridge_status.txt says why): nothing to do");
                saidOff = true;
            }
            cleanexit::Pause(5000);
            continue;
        }
        RigRead r;
        const RigFail f = ReadRig(bridge::Mem(), t.Get(bridge::Addr::WorldChrMan), t.Get(bridge::Addr::WorldChrManVtable),
                                  t.Get(bridge::Addr::PlayerInsVtable), t.Get(bridge::Addr::ChrCamVtable), &r);
        const uint64_t now = GetTickCount64();
        RigPlace pl;
        if (f != RigFail::None) {
            g_place.Write(pl);  // tick 0: not fresh
            if (f != s.lastFail || !s.saidFail) {
                PLog("rig: %s", RigFailText(f));
                Log("rig: %s", RigFailText(f));
                s.saidFail = true;
                lastFailSecond = now;
            } else if (now - lastFailSecond >= 1000) {
                lastFailSecond = now;
                Log("rig: 1s: %s", RigFailText(f));
            }
            s.lastFail = f;
            if (s.player) {
                s.player = 0;
                s.chase.Reset();
            }
            Sleep(f == RigFail::NoWorldChrMan || f == RigFail::NoPlayer ? 250 : 50);
            continue;
        }
        if (s.lastFail != RigFail::None || r.player != s.player) {
            PLog("rig: ---- the AC's place read: player 0x%llX, physics module 0x%llX at (%.2f, %.2f, %.2f) ----", U(r.player),
                 U(r.physics), r.place.pos.x, r.place.pos.y, r.place.pos.z);
            Log("rig: the AC's place read through the camera's chain (player 0x%llX, physics 0x%llX)", U(r.player), U(r.physics));
            s.lastFail = RigFail::None;
            s.player = r.player;
            s.chase.Reset();
            s.scanCam.Reset();
            s.scanFollow.Reset();
        }
        if (now - lastLook >= 250) {
            lastLook = now;
            LogObjects(s, r);
            Look(s, r);
            if (!s.saidDrawn || s.drawn != s.lastDrawn) {
                PLog("rig: the chase camera is %s (ChrCam mode %d)", s.drawn ? "DRAWN" : "NOT DRAWN", s.mode);
                s.saidDrawn = true;
                s.lastDrawn = s.drawn;
            }
        }
        pl.tick = now;
        pl.pos = r.place.pos;
        pl.hasYaw = r.place.hasRot;
        pl.yawDeg = r.place.yawDeg;
        pl.fwd = r.place.fwd;
        pl.chase = s.chase10s;
        pl.chaseCamDrawn = s.drawn;
        pl.chrCamMode = s.mode;
        pl.hasStick = s.chrCamOk && (std::fabs(s.chrCamPose.fwd.x) + std::fabs(s.chrCamPose.fwd.z) > 1e-3f);
        pl.stickYawDeg = pl.hasStick ? YawOf(s.chrCamPose.fwd) : 0.0f;
        pl.hasView = s.haveCam && (std::fabs(s.cam.fwd.x) + std::fabs(s.cam.fwd.z) > 1e-3f);
        pl.viewYawDeg = pl.hasView ? YawOf(s.cam.fwd) : 0.0f;
        g_place.Write(pl);
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond(s, r);
        }
        if (now - lastFollowers >= 5000) {
            lastFollowers = now;
            LogFollowers("ChrCam", s.scanCam);
            LogFollowers("the follow camera", s.scanFollow);
        }
        Sleep(8);
    }
    return 0;
}

}  // namespace

// The switch thread only (one caller): the first `on` opens the log and starts our thread.
void CamRig::Switch(bool on) {
    static bool started = false;
    if (on && !started) {
        started = true;
        g_log = _wfopen((ExeDir() + kLogFile).c_str(), L"w");
        Log("rig: %ls is there: the camera-rig probe runs (read-only, %ls %s)", kSwitchFile, kLogFile, g_log ? "open" : "NOT OPEN");
        PLog("Rubicon Eyes camera-rig probe (docs/AC-PLACE-CAMRIG.md): the AC's place as the chase camera reads it. Read-only.");
        g_on.store(true, std::memory_order_release);
        if (HANDLE th = CreateThread(nullptr, 0, RigThread, nullptr, 0, nullptr)) CloseHandle(th);
        return;
    }
    if (on && !g_on.load(std::memory_order_relaxed)) Log("rig: %ls is back: the camera-rig probe runs again", kSwitchFile);
    g_on.store(on, std::memory_order_release);
}

bool CamRig::Latest(RigPlace* out) {
    RigPlace p;
    if (!g_on.load(std::memory_order_acquire) || !g_place.Read(&p) || !Fresh(p, GetTickCount64())) return false;
    *out = p;
    return true;
}

bool CamRig::Latest(V3* pos, float* yawDeg) {
    RigPlace p;
    if (!Latest(&p)) return false;
    *pos = p.pos;
    if (yawDeg && p.hasYaw) *yawDeg = p.yawDeg;
    return true;
}

}  // namespace rv::acplace
