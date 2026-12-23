// Face-look (render/FaceLook.h, docs/FACE-LOOK.md): the thread, its reads and writes through the game bridge,
// the probe's sampling and the log. The decisions are camwrite/FaceLook.h's (pure, face_look_selftest); the
// probe's scoring is probe/FieldScan.h's (field_scan_selftest).
//
// Threads: one of ours. It wakes when the camera write's watcher sees the game write its camera (Kick: the
// rig's update for that frame has run, so a write now is read by the next one) or every 33 ms, re-reads the
// switch file every 250 ms, and logs once a second. The watcher reads only the published view base
// (ViewYaw: a sequence lock, no game memory, no waiting).
#include "render/FaceLook.h"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "camwrite/CamMath.h"
#include "camwrite/FaceLook.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "probe/FieldScan.h"
#include "render/CamWrite.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"

namespace rv::facelook {
namespace {

namespace layout = bridge::layout;

std::atomic<bool> g_running{false};
HANDLE g_kick = nullptr;
std::atomic<uint64_t> g_kickFrame{0};
stereo::SeqBox<ViewBase> g_view;  // one writer: the thread
std::wstring g_dir;

// ---- The thread's own state ---------------------------------------------------------------------------------

Config g_cfg;
std::string g_lastText;
bool g_hadFile = false;
Controller g_ctrl;
State g_lastState = State::Off;
bool g_viewOn = false;
uint64_t g_lastFrame = 0;
int64_t g_lastTickQpc = 0;
double g_qpcPerSec = 1.0;
uint64_t g_modeSince = 0;  // GetTickCount64 since ChrCam has been in mode 0 with a ChrFollowCam2 (0: not)
float g_lastHeadYaw = 0;

// What the rig looked like at the last tick, for the log.
struct Rig {
    bool found = false;
    uint64_t chrCam = 0, follow = 0, followVt = 0;
    int32_t mode = -1;
    float blendLeft = 0, blendTime = 0;
    bool haveCam = false;
    float camYaw = 0, camPitch = 0;
    bool haveRot = false;
    float rotPitch = 0, rotYaw = 0;
    bool haveHead = false;
    Look head;
};
Rig g_rig;
uint64_t g_loggedChrCam = ~0ull, g_loggedFollow = ~0ull, g_loggedFollowVt = ~0ull;

// The second's numbers (the thread only).
struct Counts {
    uint64_t ticks = 0, kicks = 0, writes = 0, refused = 0, pitchWrites = 0;
    bool haveRot0 = false;
    float rot0[2] = {};
    bool haveHead0 = false;
    float headTurn = 0;  // the head's yaw change over the second (radians), summed per tick
};
Counts g_counts;

// ---- The probe's blocks -------------------------------------------------------------------------------------

struct Block {
    std::string name;  // "chrcam", "follow", "kid(follow+0x138)"
    uint64_t address = 0;
    size_t bytes = 0;
    uint32_t vtRva = 0;
};
std::vector<Block> g_blocks;
std::vector<float> g_floats;
std::vector<uint8_t> g_bytes;
probe::FieldScan g_scan;
int g_probeSeconds = 0;

constexpr size_t kKidBytes = 0x400;
constexpr size_t kMostKids = 24;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf) - 1, &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

std::string Joined(const std::vector<std::string>& v, const char* none) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
    return s.empty() ? none : s;
}

uint32_t Rva(uint64_t a) {
    const auto& img = bridge::Mem().Image();
    return img.Inside(static_cast<uintptr_t>(a)) ? static_cast<uint32_t>(a - img.base) : 0;
}

float Deg(float radians) { return radians * kToDeg; }

void PublishView(bool on, float yaw, uint32_t refGen, float refYaw) {
    if (!on && !g_viewOn) return;
    g_view.Write({on ? 1u : 0u, yaw, refGen, refYaw});
    g_viewOn = on;
}

// ---- The switch file ----------------------------------------------------------------------------------------

void CheckFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_lastText) return;
    g_hadFile = has;
    g_lastText = text;
    const ConfigParse p = has ? ParseConfig(text, static_cast<uint32_t>(layout::kFollowCamSize)) : ConfigParse{};
    const bool wasOn = g_cfg.on, wasProbe = g_cfg.probe;
    g_cfg = p.config;
    if (!has) {
        Log("face: %ls is gone: face-look OFF (the head camera turns from its own facing again)", kFile);
    } else {
        Log("face: %ls: %s%s%s", kFile, Joined(p.notes, "nothing (off)").c_str(), p.errors.empty() ? "" : "; IGNORED: ",
            p.errors.empty() ? "" : Joined(p.errors, "").c_str());
    }
    if (!g_cfg.on) {
        if (wasOn) Log("face: the write is OFF: the rig keeps the stick's orientation from here");
        g_ctrl.Reset();
        PublishView(false, 0, 0, 0);
    } else {
        g_ctrl.Rearm();
        if (!wasOn)
            Log("face: the write is ARMED: it engages once the head camera sits at the AC's eyes in a sortie and the rig "
                "is in Follow (mode 0); never in the garage");
    }
    if (g_cfg.probe && !wasProbe) {
        g_blocks.clear();  // rediscovered at the next tick
        g_scan.Resize(0);
        g_probeSeconds = 0;
        Log("face: PROBE on (read-only): turn the right stick left and right, tilt it up and down, then look around "
            "in the headset; each second a 'face: probe' line, every 5 s the candidates");
    }
    if (g_cfg.recenter) {
        camwrite::RequestRecenter();
        Log("face: recenter: the head's next pose becomes the reference (the view's position back at the AC's eyes; "
            "its yaw kept)");
    }
}

// ---- The probe ----------------------------------------------------------------------------------------------

// A heap object one pointer down from a block: its first qword names a vtable in the exe's read-only data.
bool GameObject(uint64_t p, uint32_t* vtRva) {
    const auto& img = bridge::Mem().Image();
    if (!bridge::PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p))) return false;
    uint64_t vt = 0;
    if (!bridge::Mem().Read(static_cast<uintptr_t>(p), &vt)) return false;
    const bridge::Section* s = img.At(static_cast<uintptr_t>(vt));
    if (!s || (s->flags & (bridge::kSecCode | bridge::kSecWrite))) return false;
    *vtRva = Rva(vt);
    return true;
}

// The blocks: ChrCam, its follow camera, and the objects either points at (once per new rig or follow camera).
void Discover(uint64_t chrCam, uint64_t follow) {
    std::vector<Block> blocks;
    blocks.push_back({"chrcam", chrCam, layout::kChrCamSize, Rva(bridge::Address(bridge::Addr::ChrCamVtable))});
    uint64_t fvt = 0;
    if (follow && bridge::Mem().Read(static_cast<uintptr_t>(follow), &fvt))
        blocks.push_back({"follow", follow, layout::kFollowCamSize, Rva(fvt)});
    const size_t parents = blocks.size();
    for (size_t b = 0; b < parents && blocks.size() < parents + kMostKids; ++b) {
        std::vector<uint8_t> bytes(blocks[b].bytes);
        if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(blocks[b].address), bytes.data(), bytes.size())) continue;
        for (size_t off = 8; off + 8 <= bytes.size() && blocks.size() < parents + kMostKids; off += 8) {
            uint64_t p = 0;
            std::memcpy(&p, bytes.data() + off, 8);
            uint32_t vt = 0;
            bool seen = false;
            for (const Block& k : blocks) seen = seen || k.address == p;
            if (seen || !GameObject(p, &vt)) continue;
            char name[48];
            std::snprintf(name, sizeof(name), "kid(%s+0x%zX)", blocks[b].name.c_str(), off);
            blocks.push_back({name, p, kKidBytes, vt});
        }
    }
    bool same = blocks.size() == g_blocks.size();
    for (size_t i = 0; same && i < blocks.size(); ++i) same = blocks[i].address == g_blocks[i].address && blocks[i].bytes == g_blocks[i].bytes;
    if (same) return;
    g_blocks = blocks;
    size_t floats = 0;
    for (const Block& b : g_blocks) floats += b.bytes / 4;
    g_scan.Resize(floats);
    std::string list;
    for (size_t i = 0; i < g_blocks.size(); ++i) {
        char item[96];
        std::snprintf(item, sizeof(item), "%s%s 0x%llX vt +0x%X", i ? ", " : "", g_blocks[i].name.c_str(),
                      static_cast<unsigned long long>(g_blocks[i].address), g_blocks[i].vtRva);
        list += item;
    }
    Log("face: probe blocks (%llu floats watched): %s", static_cast<unsigned long long>(floats), list.c_str());
}

// "follow+0x1E4" for a float's index.
std::string FieldName(size_t index) {
    size_t at = 0;
    for (const Block& b : g_blocks) {
        const size_t n = b.bytes / 4;
        if (index < at + n) {
            char s[64];
            std::snprintf(s, sizeof(s), "%s+0x%zX", b.name.c_str(), (index - at) * 4);
            return s;
        }
        at += n;
    }
    return "?";
}

std::string CandidateList(bool pitch, size_t max, bool values) {
    const auto best = g_scan.Best(pitch, max);
    if (best.empty()) return "none yet";
    std::string s;
    for (const auto& c : best) {
        char item[128];
        if (values)
            std::snprintf(item, sizeof(item), "%s%s %s %d/%d (now %.4g)", s.empty() ? "" : ", ", FieldName(c.index).c_str(),
                          probe::FieldUnitText(c.unit), c.hits, c.turns, c.value);
        else
            std::snprintf(item, sizeof(item), "%s%s %s %d/%d", s.empty() ? "" : ", ", FieldName(c.index).c_str(),
                          probe::FieldUnitText(c.unit), c.hits, c.turns);
        s += item;
    }
    return s;
}

void ProbeSample(uint64_t chrCam, uint64_t follow) {
    if (g_blocks.empty() || g_blocks[0].address != chrCam || (g_blocks.size() > 1) != (follow != 0) ||
        (g_blocks.size() > 1 && g_blocks[1].address != follow))
        Discover(chrCam, follow);
    size_t at = 0;
    g_floats.resize(g_scan.Size());
    for (const Block& b : g_blocks) {
        const size_t n = b.bytes / 4;
        g_bytes.resize(b.bytes);
        if (at + n <= g_floats.size()) {
            if (bridge::Mem().ReadBytes(static_cast<uintptr_t>(b.address), g_bytes.data(), b.bytes))
                std::memcpy(g_floats.data() + at, g_bytes.data(), n * 4);
            else
                for (size_t i = 0; i < n; ++i) g_floats[at + i] = NAN;
        }
        at += n;
    }
    g_scan.Sample(g_floats.data(), g_floats.size(), g_rig.haveCam ? g_rig.camYaw : NAN, g_rig.haveCam ? g_rig.camPitch : NAN);
}

// ---- One tick -------------------------------------------------------------------------------------------------

void ReadRig(const bridge::ChrCam& rig) {
    Rig r;
    r.found = rig.Valid();
    r.chrCam = rig.Address();
    if (r.found) {
        float w[16];
        camwrite::CamMatrix m;
        if (rig.World(w)) {
            std::memcpy(m.f, w, sizeof(w));
            if (camwrite::IsRigid(m)) {
                const camwrite::CamPose p = camwrite::FromMatrix(m);
                r.haveCam = true;
                r.camYaw = YawOf(p.fwd, YawOf(p.up));
                r.camPitch = PitchOf(p.fwd);
            }
        }
        rig.Mode(&r.mode);
        rig.Blend(&r.blendLeft, &r.blendTime);
        r.follow = rig.FollowPointer();
        if (r.follow) bridge::Mem().Read(static_cast<uintptr_t>(r.follow), &r.followVt);
        const bridge::FollowCam fc = rig.Follow();
        float yaw = 0, pitch = 0;
        if (fc.Valid() && fc.Float(g_cfg.yawField, &yaw) && fc.Float(g_cfg.pitchField, &pitch) && bridge::PlausibleAngle(yaw) &&
            bridge::PlausibleAngle(pitch)) {
            r.haveRot = true;
            r.rotYaw = yaw;
            r.rotPitch = pitch;
        }
    }
    g_rig = r;
}

void LogRigChanges() {
    if (g_rig.chrCam == g_loggedChrCam && g_rig.follow == g_loggedFollow && g_rig.followVt == g_loggedFollowVt) return;
    g_loggedChrCam = g_rig.chrCam;
    g_loggedFollow = g_rig.follow;
    g_loggedFollowVt = g_rig.followVt;
    if (!g_rig.found) {
        Log("face: no ChrCam at WorldChrMan +0x%X (loading, a menu, or not a sortie): waiting", layout::kWorldChrManChrCam);
        return;
    }
    const uint32_t vt = Rva(g_rig.followVt);
    const uint32_t want = bridge::rva1900::kFollowCam2Vtable;
    Log("face: ChrCam 0x%llX, its follow camera (+0x%X) 0x%llX vtable +0x%X: %s", static_cast<unsigned long long>(g_rig.chrCam),
        layout::kChrCamFollow, static_cast<unsigned long long>(g_rig.follow), vt,
        vt == want ? "ChrFollowCam2, m_camRot at +0x1E0 (FACE-LOOK.md 2)" : "NOT ChrFollowCam2: nothing is written to it");
}

void Tick(bool kicked) {
    const int64_t q = [] {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        return t.QuadPart;
    }();
    ++g_counts.ticks;
    if (!bridge::Has(bridge::Feature::LookRead)) return;
    const bridge::ChrCam rig = bridge::ChrCam::Find(bridge::Mem(), bridge::Table());
    ReadRig(rig);
    LogRigChanges();
    const uint64_t now = GetTickCount64();
    const bool followMode = g_rig.found && g_rig.mode == layout::kChrCamModeFollow &&
                            Rva(g_rig.followVt) == bridge::rva1900::kFollowCam2Vtable;
    if (!followMode) g_modeSince = 0;
    else if (!g_modeSince) g_modeSince = now;

    // The head, relative to the head camera's reference.
    stereo::Pose ref;
    uint32_t refGen = 0;
    float refYaw = 0;
    stereo::HeadSnapshot snap;
    const bool haveHead = camwrite::HeadReference(&ref, &refGen, &refYaw) && xrstereo::ReadPose(&snap) && snap.valid;
    if (haveHead) {
        const Look look = HeadLook(ref, snap.head, g_lastHeadYaw);
        if (g_counts.haveHead0) g_counts.headTurn += Wrap(look.yaw - g_lastHeadYaw);
        g_counts.haveHead0 = true;
        g_lastHeadYaw = look.yaw;
        g_rig.haveHead = true;
        g_rig.head = look;
    }
    if (g_rig.haveRot && !g_counts.haveRot0) {
        g_counts.haveRot0 = true;
        g_counts.rot0[0] = g_rig.rotPitch;
        g_counts.rot0[1] = g_rig.rotYaw;
    }

    if (g_cfg.probe && g_rig.found) ProbeSample(g_rig.chrCam, g_rig.follow);

    if (!g_cfg.on) return;
    const bool want = bridge::Has(bridge::Feature::LookWrite);
    const bool acEyes = camwrite::AcEyesOn();
    // The rig's update runs once a frame: the controller ticks once per frame (the hold check counts on it),
    // and at once whenever the gate drops (so the view base is let go without waiting for a frame).
    if (!(kicked || !acEyes || !want)) return;
    Inputs in;
    in.want = want;
    in.acEyes = acEyes;
    in.follow = g_modeSince && now - g_modeSince >= 300;
    in.haveRot = g_rig.haveRot;
    in.rotYaw = g_rig.rotYaw;
    in.rotPitch = g_rig.rotPitch;
    in.haveCam = g_rig.haveCam;
    in.camYaw = g_rig.camYaw;
    in.camPitch = g_rig.camPitch;
    in.haveHead = haveHead;
    in.head = g_rig.head;
    in.refGen = refGen;
    in.refYaw = refYaw;
    in.haveFacing = camwrite::LastFacingYaw(&in.facingYaw);
    in.dt = g_lastTickQpc ? static_cast<float>(static_cast<double>(q - g_lastTickQpc) / g_qpcPerSec) : 0.0f;
    if (in.dt > 0.1f) in.dt = 0.1f;
    g_lastTickQpc = q;
    const Outputs o = g_ctrl.Tick(g_cfg, in);
    if (o.writeYaw) {
        const bridge::FollowCam fc = rig.Follow();
        if (fc.SetAngle(g_cfg.yawField, o.yaw)) {
            ++g_counts.writes;
        } else {
            g_ctrl.WriteFailed(in.rotYaw);
            ++g_counts.refused;
        }
        if (o.writePitch) {
            bool ok = fc.SetAngle(g_cfg.pitchField, o.pitch);
            // The pitch's smoothing starts from +0x210 (FACE-LOOK.md 2.2): the same value, or it pulls back.
            if (ok && g_cfg.pitchField == layout::kFollowCamRot) ok = fc.SetAngle(layout::kFollowCamPitchPrev, o.pitch);
            if (ok) ++g_counts.pitchWrites;
            else ++g_counts.refused;
        }
    }
    PublishView(o.view, o.viewYaw, in.refGen, in.refYaw);

    // One line at each change of state.
    if (g_ctrl.TakeEngaged())
        Log("face: ON: engaged; m_camRot.y = the camera's %s yaw (offset %.0f deg); the view's base %.1f deg (from %s), the "
            "head %.1f deg, the AC turns from %.1f deg; pitch %s",
            g_ctrl.offset() == 0 ? "forward" : "BACKWARD", Deg(g_ctrl.offset()), Deg(g_ctrl.base()),
            in.haveFacing ? "the head camera's last facing" : "the rig's yaw", Deg(in.head.yaw), Deg(g_ctrl.smoothed()),
            g_cfg.pitch ? (g_ctrl.pitchSign() ? (g_ctrl.pitchSign() > 0 ? "on, sign +1" : "on, sign -1") : "on, sign not known yet")
                        : "off");
    const State st = g_ctrl.state();
    if (st != g_lastState) {
        switch (st) {
            case State::Off:
                Log("face: off: %s", !want ? "the bridge does not allow the write (player camera write OFF)"
                                           : "the head camera is not at the AC's eyes (garage, menu, scene, loading)");
                break;
            case State::Waiting:
                Log("face: waiting: rig %s, mode %d, follow camera %s, m_camRot %s, head %s", g_rig.found ? "found" : "NOT found",
                    g_rig.mode, Rva(g_rig.followVt) == bridge::rva1900::kFollowCam2Vtable ? "ChrFollowCam2" : "NOT ChrFollowCam2",
                    g_rig.haveRot ? "read" : "NOT read", haveHead ? "tracked" : "NOT tracked");
                break;
            case State::Refused:
                Log("face: REFUSED: m_camRot.y (%.1f deg) is %.1f deg from the camera's yaw (%.1f): neither the same nor "
                    "opposite, so it is not the camera's yaw here: NOTHING written (run the probe)",
                    Deg(g_rig.rotYaw), Deg(g_ctrl.refusedDiff()), Deg(g_rig.camYaw));
                break;
            case State::Engaged:
                if (g_lastState == State::Suspended) Log("face: back in Follow: writing again");
                break;
            case State::Suspended:
                Log("face: suspended: the rig is in mode %d (not Follow): no writes; the view's base follows the game's turns",
                    g_rig.mode);
                break;
            case State::NotHolding:
                Log("face: NOT HOLDING: the game put its own yaw back after our writes, again and again: writes STOPPED "
                    "until %ls changes (m_camRot is rebuilt from something else: run the probe)",
                    kFile);
                break;
        }
        g_lastState = st;
    }
}

// ---- Once a second ----------------------------------------------------------------------------------------------

void LogSecond() {
    const Counts c = g_counts;
    g_counts = Counts{};
    if (g_cfg.probe && g_scan.Size()) {
        const probe::FieldScan::SecondSummary s = g_scan.EndSecond();
        float dRot[2] = {0, 0};
        if (c.haveRot0 && g_rig.haveRot) {
            dRot[0] = Wrap(g_rig.rotPitch - c.rot0[0]);
            dRot[1] = Wrap(g_rig.rotYaw - c.rot0[1]);
        }
        Log("face: probe: cam yaw %.1f (d %+.1f) pitch %.1f (d %+.1f) deg; mode %d blend %.2f/%.2f; m_camRot (%.3f, %.3f) rad "
            "d(%+.3f, %+.3f); head d %+.1f deg%s; fields changed %llu/%llu; yaw-like: %s; pitch-like: %s",
            Deg(g_rig.camYaw), Deg(s.dYaw), Deg(g_rig.camPitch), Deg(s.dPitch), g_rig.mode, g_rig.blendLeft, g_rig.blendTime,
            g_rig.rotPitch, g_rig.rotYaw, dRot[0], dRot[1], Deg(c.headTurn), g_rig.haveHead ? "" : " (no head)",
            static_cast<unsigned long long>(s.changed), static_cast<unsigned long long>(g_scan.Size()),
            CandidateList(false, 4, false).c_str(), CandidateList(true, 4, false).c_str());
        if (++g_probeSeconds % 5 == 0) {
            Log("face: candidates (yaw): %s", CandidateList(false, 10, true).c_str());
            Log("face: candidates (pitch): %s", CandidateList(true, 10, true).c_str());
        }
    }
    if (g_cfg.on) {
        const Second s = g_ctrl.EndSecond();
        if (g_ctrl.state() == State::Engaged || g_ctrl.state() == State::Suspended || s.writes) {
            Log("face: %s: head yaw %.1f pitch %.1f; view base %.1f, target %.1f, AC %.1f deg; wrote %llu (refused %llu, pitch "
                "%llu) in %d ticks; game turned %+.1f deg (%s), jumps %d; held %d/%d, reverted %d, undo %.2f",
                StateText(g_ctrl.state()), Deg(g_rig.head.yaw), Deg(g_rig.head.pitch), Deg(g_ctrl.base()), Deg(g_ctrl.target()),
                Deg(g_ctrl.smoothed()), static_cast<unsigned long long>(c.writes), static_cast<unsigned long long>(c.refused),
                static_cast<unsigned long long>(c.pitchWrites), s.ticks, Deg(s.gameTurn), g_cfg.absorb ? "absorbed" : "overridden",
                s.jumps, s.held, s.checked, s.reverted, s.Undo());
        }
        if (g_ctrl.state() == State::NotHolding && g_lastState != State::NotHolding) {
            Log("face: NOT HOLDING: %d of %d checked ticks reverted to the game's own yaw, %d held: writes STOPPED until %ls "
                "changes",
                s.reverted, s.checked, s.held, kFile);
            g_lastState = State::NotHolding;
            PublishView(false, 0, 0, 0);
        }
    }
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("face look");
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerSec = static_cast<double>(f.QuadPart);
    Log("face: the face-look thread runs (%ls re-read every 250 ms)", kFile);
    uint64_t lastFile = 0, lastSecond = GetTickCount64();
    CheckFile();
    while (!exiting::Leaving()) {
        const bool woken = WaitForSingleObject(g_kick, 33) == WAIT_OBJECT_0;
        const uint64_t now = GetTickCount64();
        if (now - lastFile >= 250) {
            lastFile = now;
            CheckFile();
        }
        // One tick per game frame: a kick for a frame already handled (another camera of the same frame) is not new.
        bool kicked = false;
        if (woken) {
            ++g_counts.kicks;
            const uint64_t frame = g_kickFrame.load(std::memory_order_acquire);
            kicked = frame != g_lastFrame || frame == 0;
            g_lastFrame = frame;
        }
        if (g_cfg.Any() && (kicked || !woken)) Tick(kicked);
        if (now - lastSecond >= 1000) {
            lastSecond = now;
            if (g_cfg.Any()) LogSecond();
        }
    }
    return 0;
}

}  // namespace

void Start() {
    g_dir = ExeDir();
    if (GetFileAttributesW((g_dir + kFile).c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (g_running.exchange(true)) return;
    if (!bridge::Has(bridge::Feature::LookRead))
        Log("face: %ls is there, but the bridge's player camera read is OFF (see the bridge lines): face-look stays off",
            kFile);
    else if (!bridge::Has(bridge::Feature::LookWrite))
        Log("face: the bridge's player camera write is OFF: the probe can run, `on` writes nothing");
    g_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_kick) {
        g_running.store(false);
        return;
    }
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) {
        CloseHandle(t);
    } else {
        g_running.store(false);
    }
}

void Kick(uint64_t frame) {
    if (!g_running.load(std::memory_order_relaxed) || !g_kick) return;
    g_kickFrame.store(frame, std::memory_order_release);
    SetEvent(g_kick);
}

bool ViewYaw(uint32_t refGeneration, float refYaw, float* yaw) {
    ViewBase v;
    if (!g_view.Read(&v) || !v.on) return false;
    *yaw = ViewYawFor(v, refGeneration, refYaw);
    return true;
}

}  // namespace rv::facelook
