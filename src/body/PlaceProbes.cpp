// The AC-place probes' switches and the facing comparison (body/PlaceProbes.h). One thread of ours: the
// two switch files twice a second; while a probe is on, four looks a second at what the probes and the AC
// eyes published (copies: no game memory, no lock) and one `facing:` line a second in rubiconvr.log.
#include "body/PlaceProbes.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "body/AcEyes.h"
#include "body/CamRig.h"
#include "body/HavokPlace.h"
#include "body/PlaceMath.h"
#include "common/Exiting.h"
#include "common/Log.h"

namespace rv::acplace {
namespace {

constexpr DWORD kLookMs = 250;
constexpr uint64_t kSwitchMs = 500;
constexpr uint64_t kLineMs = 1000;
constexpr uint64_t kHeadingWindowMs = 1000;  // the heading over the last second of travel
constexpr float kMinSpeed = 5.0f;            // m/s on the floor: travelling, so the heading counts

// The yaw sources, scored against the heading (the drawn camera is shown, not scored: it is where the
// player looks).
enum Source { kRig, kHavok, kAcEyes, kStick, kSources };
const char* const kName[kSources] = {"camrig", "havok", "aceyes", "stick-cam"};

std::wstring g_dir;
std::atomic<bool> g_started{false};

bool FileThere(const wchar_t* name) { return GetFileAttributesW((g_dir + name).c_str()) != INVALID_FILE_ATTRIBUTES; }

// The AC's yaw from a direction (none when it points straight up or down).
bool FlatYaw(V3 d, float* deg) {
    if (std::fabs(d.x) + std::fabs(d.z) < 1e-3f) return false;
    *deg = YawOf(d);
    return true;
}

// One look at what was published.
struct Look {
    bool rigOn = false, havokOn = false;
    bool haveRig = false, haveHavok = false, haveAc = false;
    RigPlace rig;
    HavokPlace havok;
    acEyes::Anchor ac;
    const char* acWhy = "";
    bool has[kSources] = {};
    float yaw[kSources] = {};
};

Look TakeLook(bool rigOn, bool havokOn) {
    Look l;
    l.rigOn = rigOn;
    l.havokOn = havokOn;
    l.haveRig = rigOn && CamRig::Latest(&l.rig);
    l.haveHavok = havokOn && Havok::Latest(&l.havok);
    l.haveAc = acEyes::Peek(&l.ac, &l.acWhy);
    if (l.haveRig && l.rig.hasYaw) {
        l.has[kRig] = true;
        l.yaw[kRig] = l.rig.yawDeg;
    }
    if (l.haveHavok && l.havok.hasYaw) {
        l.has[kHavok] = true;
        l.yaw[kHavok] = l.havok.yawDeg;
    }
    if (l.haveAc && l.ac.hasBodyFwd) l.has[kAcEyes] = FlatYaw(l.ac.bodyFwd, &l.yaw[kAcEyes]);
    if (l.haveRig && l.rig.hasStick) {
        l.has[kStick] = true;
        l.yaw[kStick] = l.rig.stickYawDeg;
    }
    return l;
}

// Where the AC is, for the heading: the camera rig's, else Havok's body, else the AC eyes'. `src` says
// which (a change of source starts the heading again).
bool Position(const Look& l, V3* pos, int* src) {
    if (l.haveRig) {
        *pos = l.rig.pos;
        *src = kRig;
        return true;
    }
    if (l.haveHavok) {
        *pos = l.havok.pos;
        *src = kHavok;
        return true;
    }
    if (l.haveAc) {
        *pos = l.ac.acPos;
        *src = kAcEyes;
        return true;
    }
    return false;
}

std::string Num(float v) {
    char b[24];
    std::snprintf(b, sizeof(b), "%.1f", v);
    return b;
}

// "camrig yaw=12.3 havok yaw=11.9 aceyes=12.0 (a quaternion at +0x5A0) stick-cam yaw=10.2 view yaw=40.0"
std::string YawsText(const Look& l) {
    std::string s = "camrig yaw=";
    s += !l.rigOn ? "off" : !l.haveRig ? "no-read" : l.has[kRig] ? Num(l.yaw[kRig]) : "unknown";
    s += " havok yaw=";
    s += !l.havokOn ? "off" : !l.haveHavok ? "no-body" : l.has[kHavok] ? Num(l.yaw[kHavok]) : "none";
    s += " aceyes=";
    if (!l.haveAc) {
        s += "none (";
        s += l.acWhy && l.acWhy[0] ? l.acWhy : "?";
        s += ")";
    } else if (!l.has[kAcEyes]) {
        s += "camera (no body turn yet: the view takes the game camera's yaw)";
    } else {
        char b[96];
        std::snprintf(b, sizeof(b), "%.1f (%s at +0x%X)", l.yaw[kAcEyes], l.ac.facingFrom[0] ? l.ac.facingFrom : "?",
                      l.ac.facingOff);
        s += b;
    }
    s += " stick-cam yaw=";
    s += !l.rigOn ? "off" : l.has[kStick] ? Num(l.yaw[kStick]) : "-";
    s += " view yaw=";
    s += l.haveRig && l.rig.hasView ? Num(l.rig.viewYawDeg) : "-";
    return s;
}

// "vs heading: camrig 2.1 deg over 34 looks (offset +0.5, steady 0.99, 97% within 20) ...; best camrig"
std::string ScoresText(const FacingScore* scores) {
    std::string s;
    for (int i = 0; i < kSources; ++i) {
        const FacingScore& f = scores[i];
        if (!f.n) continue;
        char b[128];
        std::snprintf(b, sizeof(b), "%s%s %.1f deg over %d looks (offset %+.1f, steady %.2f, %.0f%% within 20)",
                      s.empty() ? "" : "; ", kName[i], f.MeanAbs(), f.n, f.Offset(), f.Consistency(), f.Within20() * 100.0f);
        s += b;
    }
    if (s.empty()) return "no travel yet (boost forward 5 m/s or faster)";
    const int best = BestFacing(scores, kSources);
    s += "; best ";
    s += best >= 0 ? kName[best] : "none yet (12 looks under 30 deg needed)";
    return s;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("place probes");
    bool rigOn = false, havokOn = false;
    uint64_t lastSwitch = 0, lastLine = 0;
    HeadingTrack track;
    int trackSrc = -1;
    FacingScore scores[kSources];
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - lastSwitch >= kSwitchMs) {
            lastSwitch = now;
            const bool rig = FileThere(kSwitchFile), havok = FileThere(kHavokProbeFile);
            if (rig != rigOn) CamRig::Switch(rig);
            if (havok != havokOn) Havok::Switch(havok);
            if ((rig || havok) && !(rigOn || havokOn)) {
                for (FacingScore& f : scores) f.Reset();
                track.Reset();
                trackSrc = -1;
                Log("facing: the place probes are on (camrig %s, havok %s): one `facing:` line a second; boost forward in a few "
                    "directions and the line says which yaw follows the heading",
                    rig ? "ON" : "off", havok ? "ON" : "off");
            }
            rigOn = rig;
            havokOn = havok;
        }
        if (!rigOn && !havokOn) {
            Sleep(kLookMs);
            continue;
        }
        const Look l = TakeLook(rigOn, havokOn);
        V3 pos;
        int src = -1;
        if (Position(l, &pos, &src)) {
            if (src != trackSrc) track.Reset();
            trackSrc = src;
            track.Add(now, pos);
        }
        float heading = 0, speed = 0;
        const bool travelling = track.Get(kHeadingWindowMs, kMinSpeed, &heading, &speed);
        if (travelling)
            for (int i = 0; i < kSources; ++i)
                if (l.has[i]) scores[i].Add(l.yaw[i], heading);
        if (now - lastLine >= kLineMs) {
            lastLine = now;
            char move[96];
            if (travelling) std::snprintf(move, sizeof(move), "heading %.1f at %.1f m/s", heading, speed);
            else std::snprintf(move, sizeof(move), "heading - (%.1f m/s on the floor)", speed);
            Log("facing: %s | %s | vs heading: %s", YawsText(l).c_str(), move, ScoresText(scores).c_str());
        }
        Sleep(kLookMs);
    }
    return 0;
}

}  // namespace

void StartProbes() {
    if (g_started.exchange(true)) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("place probes: %ls and %ls checked twice a second (each probe off until its file is there; read-only)", kSwitchFile,
        kHavokProbeFile);
}

}  // namespace rv::acplace
