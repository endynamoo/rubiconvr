// M2 step P2: the first camera write (render/CamWrite.h; docs/NATIVE-STEREO-RESEARCH.md section 6).
// The hook pattern (inline in the system DLL, a published trampoline the detour waits for, the guard
// against the game's exe) is NsProbe.cpp's and PresentHook.cpp's. Written new for this step.
//
// Threads and locks:
// - g_camLock (SRW, exclusive) guards the cameras' state and the settings. Apply() takes it: from the
//   watcher (our thread), and from Present / ExecuteCommandLists when the timing asks for a write there.
// - g_frameLock guards the frame's timeline and the second's stats; held for a few stores.
// - The "is ours there?" checks at ExecuteCommandLists read a lock-free copy of what we wrote (SeqBox).
// - Everything is logged from the watcher thread; the game's threads never format or write the log.
#include "render/CamWrite.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include <safetyhook.hpp>

// --- AC eyes (M3, docs/AC-EYES.md) ---
#include "body/AcEyes.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
// --- end AC eyes ---
#include "camwrite/CamConfig.h"
#include "camwrite/CamMath.h"
#include "camwrite/CamTiming.h"
#include "common/Log.h"
#include "probe/CameraScan.h"
#include "probe/D3D12Slots.h"
#include "render/HookTarget.h"
#include "render/NsProbe.h"
#include "render/PresentHook.h"
#include "xr/StereoPose.h"
#include "xr/XrStereo.h"

namespace rv::camwrite {
namespace {

using nsprobe::kCameraMatrixOffset;
using nsprobe::kCameraPtrOffset;
using nsprobe::kCameraSlot;
using nsprobe::kCSCameraVtable;
using nsprobe::kPerspSize;
using nsprobe::kPerspVtable;

std::atomic<bool> g_enabled{false};
std::wstring g_dir;
double g_qpcPerMs = 1.0;

int64_t Qpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
double Ms(int64_t ticks) { return static_cast<double>(ticks) / g_qpcPerMs; }

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

// ---- Guarded memory (the game's objects may go during a load) ----------------------------------------

uintptr_t g_imageBase = 0;
size_t g_imageSize = 0;

bool InsideGameExe(uintptr_t a) { return hooktarget::InsideImage(a, g_imageBase, g_imageSize); }

// Committed and readable (and writable when `write`) over [p, p + n).
bool Accessible(uintptr_t a, size_t n, bool write) {
    const uintptr_t end = a + n;
    if (!a || end < a) return false;
    while (a < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(a), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const DWORD base = mbi.Protect & 0xFF;
        const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (!(base & (write ? (PAGE_READWRITE | PAGE_EXECUTE_READWRITE) : readable))) return false;
        a = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

// No C++ objects in these two: __try needs a frame without unwinding.
bool TryRead(void* dst, uintptr_t src, size_t n) {
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(src), n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool TryWrite(uintptr_t dst, const void* src, size_t n) {
    __try {
        std::memcpy(reinterpret_cast<void*>(dst), src, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// ---- Settings ------------------------------------------------------------------------------------------

struct Settings {
    bool test = false;  // rubiconvr_cam_test.txt is there and edits something
    bool head = false;  // rubiconvr_cam_head.txt is there
    CamConfig cfg;      // the test file's (timing/cams/window: the test file's if both are there)
    CamConfig headCfg;  // the head file's scale/position
};

SRWLOCK g_camLock = SRWLOCK_INIT;
Settings g_settings;                  // g_camLock
std::atomic<bool> g_active{false};    // test || head
std::atomic<uint32_t> g_timing{kTimingThread};

// ---- The cameras' state (g_camLock) ---------------------------------------------------------------------

struct FovGroup {
    float v[kFovFieldCount] = {};
};

bool SameFov(const FovGroup& a, const FovGroup& b) { return std::memcmp(a.v, b.v, sizeof(a.v)) == 0; }

// --- AC eyes: the near plane's five copies ---
struct NearGroup {
    float v[bridge::Camera::kNearCopies] = {};
};
bool SameNear(const NearGroup& a, const NearGroup& b) { return std::memcmp(a.v, b.v, sizeof(a.v)) == 0; }
// --- end AC eyes ---

struct CamState {
    uint64_t ptr = 0;
    bool haveSeen = false, haveBase = false, haveWritten = false;
    CamMatrix seen, base, written;
    bool fovSeenOk = false, fovBaseOk = false, fovWrittenOk = false;
    FovGroup fovSeen, fovBase, fovWritten;
    bool nearBaseOk = false, nearWrittenOk = false;  // AC eyes: `near N`
    NearGroup nearBase, nearWritten;
};

CamState g_cams[kCameraCount];
uint64_t g_lastCs = 0;
uint64_t g_validatedTick = 0;
bool g_validated = false;

// The head (g_camLock).
bool g_haveRef = false;
stereo::Pose g_ref;
HeadDelta g_head;
bool g_haveHead = false;
uint64_t g_headFrame = 0;

WritePacer g_pacer;  // g_camLock

// --- AC eyes (M3, docs/AC-EYES.md; g_camLock): the newest anchor the AC eyes' own thread published
// (acEyes::Kick at each game write asks it for the frame's; this thread never reads the game's memory
// for it: run12's flicker). The state for the log: 0 off, 1 at the AC's eyes, 2 no anchor, 3 the game
// camera away from the AC (garage, menus): in 2 and 3 the game's camera is left alone.
bool g_haveAc = false;
acEyes::Anchor g_ac;
bool g_acUsedBody = false;
std::atomic<int> g_acState{0};
std::atomic<const char*> g_acWhy{""};

void UpdateAcEyes(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc) {
        g_haveAc = false;
        g_acState.store(0, std::memory_order_relaxed);
        return;
    }
    const char* why = "";
    g_haveAc = acEyes::Latest(&g_ac, s.headCfg.bone.c_str(), &why);
    if (!g_haveAc) {
        g_acState.store(2, std::memory_order_relaxed);
        g_acWhy.store(why, std::memory_order_relaxed);
    }
}

// Whether the head camera may take this camera: always without `anchor ac`; with it, only with an
// anchor and the game camera following the AC (in play).
// The gate, decided once per game write from the GAME's camera (the value it wrote, before ours) and its
// FOV: an anchor (a sortie's player), not the garage's FOV, the camera within 100 m of the AC (no facing
// test: run27); with hysteresis (on after 1 s of passing, off after 0.5 s of failing).
acEyes::Hysteresis g_acGate;
bool g_acGateOn = false;
float g_acGameFov = 0;

void DecideAcGate(const Settings& s, const CamState& st) {
    if (!s.head || !s.headCfg.anchorAc) {
        g_acGate.Reset();
        g_acGateOn = false;
        return;
    }
    float fov = 0;
    TryRead(&fov, st.ptr + kFovFields[0], 4);
    if (!(st.fovWrittenOk && fov == st.fovWritten.v[0])) g_acGameFov = fov;  // ours never counts as the game's
    const bool garage = acEyes::GarageFov(g_acGameFov);
    const bool pass = g_haveAc && !garage && acEyes::InPlay(FromMatrix(st.base), g_ac);
    g_acGateOn = g_acGate.Update(pass, GetTickCount64());
    if (g_acGateOn) g_acState.store(1, std::memory_order_relaxed);
    else if (g_haveAc) g_acState.store(garage ? 4 : 3, std::memory_order_relaxed);
}

bool AcEyesAllow(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc) return true;
    return g_haveAc && g_acGateOn;
}
// --- end AC eyes ---

// What the watcher logs (set anywhere, logged by the watcher when it changes): the pointer chain's
// state, whether a head pose is there, and write faults.
enum Status : int {
    kStatusOk = 0,
    kStatusSlotUnreadable,
    kStatusCsNull,
    kStatusCsVtable,
    kStatusCamVtable,
    kStatusNotWritable,
};
std::atomic<int> g_status{kStatusOk};
std::atomic<uint64_t> g_statusDetail{0};
std::atomic<bool> g_noHead{false};
std::atomic<uint64_t> g_writeFaults{0};
std::atomic<uint64_t> g_lastFault{0};

// What we wrote, for the lock-free checks at ExecuteCommandLists.
struct Published {
    uint64_t ptr[kCameraCount] = {};
    CamMatrix written[kCameraCount];
    uint32_t mask = 0;  // cameras holding a write of ours
};
stereo::SeqBox<Published> g_published;  // one writer: under g_camLock

// ---- The frame's timeline (g_frameLock) ------------------------------------------------------------------

SRWLOCK g_frameLock = SRWLOCK_INIT;
int64_t g_frameStart = 0;
FrameTimes g_frame;
TimingStats g_stats;
constexpr int kDetailFrames = 8;
FrameTimes g_detail[kDetailFrames];
int g_detailCount = 0, g_detailWanted = 0;
uint64_t g_presents = 0;
uint64_t g_writesBySource[4] = {};
std::atomic<bool> g_gxSeen{false}, g_mainSeen{false};

enum Source : uint32_t { kFromThread = 0, kFromPresent = 1, kFromMain = 2, kFromGx = 3 };
constexpr uint32_t kSourceTiming[4] = {kTimingThread, kTimingPresent, kTimingMain, kTimingGx};

struct FrameLock {
    FrameLock() { AcquireSRWLockExclusive(&g_frameLock); }
    ~FrameLock() { ReleaseSRWLockExclusive(&g_frameLock); }
};

void NoteGameWrite(int64_t q) {
    FrameLock lock;
    if (!g_frameStart) return;
    const double ms = Ms(q - g_frameStart);
    if (!g_frame.gameWrites) g_frame.gameWriteFirst = ms;
    g_frame.gameWriteLast = ms;
    ++g_frame.gameWrites;
}

void NoteOurWrite(int64_t q, Source src, double delayUs) {
    FrameLock lock;
    ++g_writesBySource[src];
    if (delayUs >= 0) g_stats.ourDelayUs.Add(delayUs);
    if (!g_frameStart) return;
    const double ms = Ms(q - g_frameStart);
    if (!g_frame.ourWrites) g_frame.ourWriteFirst = ms;
    g_frame.ourWriteLast = ms;
    ++g_frame.ourWrites;
}

void NoteMarker(bool gx, int64_t q, int held) {
    FrameLock lock;
    if (!g_frameStart) return;
    const double ms = Ms(q - g_frameStart);
    if (gx) {
        g_frame.gx = ms;
        g_frame.heldAtGx = held;
    } else {
        g_frame.main = ms;
        g_frame.heldAtMain = held;
    }
}

void CloseFrame(int64_t q) {
    FrameLock lock;
    ++g_presents;
    if (g_frameStart) {
        g_stats.AddFrame(g_frame);
        if (g_detailCount < g_detailWanted && g_detailCount < kDetailFrames) g_detail[g_detailCount++] = g_frame;
    }
    g_frame = FrameTimes{};
    g_frameStart = q;
}

// ---- Reading and writing the cameras (g_camLock held) -----------------------------------------------------

struct Resolved {
    uint64_t cs = 0;
    uint64_t cam[kCameraCount] = {};
    bool ok[kCameraCount] = {};
};

void SetStatus(Status s, uint64_t detail = 0) {
    g_status.store(s, std::memory_order_relaxed);
    g_statusDetail.store(detail, std::memory_order_relaxed);
}

// The pointer chain, re-read every call; vtables checked every call; VirtualQuery when a pointer changes
// and every 500 ms.
bool Resolve(Resolved* r) {
    if (!TryRead(&r->cs, kCameraSlot, 8)) {
        SetStatus(kStatusSlotUnreadable);
        return false;
    }
    if (!r->cs) {
        SetStatus(kStatusCsNull);
        return false;
    }
    uint8_t cs[nsprobe::kCSCameraSize];
    uint64_t vt = 0;
    if (InsideGameExe(r->cs) || !TryRead(cs, r->cs, sizeof(cs))) {
        SetStatus(kStatusSlotUnreadable, r->cs);
        return false;
    }
    std::memcpy(&vt, cs, 8);
    if (vt != kCSCameraVtable) {
        SetStatus(kStatusCsVtable, vt);
        return false;
    }
    const uint64_t tick = GetTickCount64();
    bool changed = r->cs != g_lastCs;
    for (size_t c = 0; c < kCameraCount; ++c) {
        std::memcpy(&r->cam[c], cs + kCameraPtrOffset[c], 8);
        if (r->cam[c] != g_cams[c].ptr) changed = true;
    }
    if (changed || !g_validated || tick - g_validatedTick >= 500) {
        g_validated = true;
        g_validatedTick = tick;
        g_lastCs = r->cs;
        for (size_t c = 0; c < kCameraCount; ++c) {
            if (r->cam[c] && (InsideGameExe(r->cam[c]) || !Accessible(r->cam[c], kPerspSize, true))) {
                SetStatus(kStatusNotWritable, r->cam[c]);
                g_validated = false;
                return false;
            }
        }
    }
    bool any = false;
    for (size_t c = 0; c < kCameraCount; ++c) {
        uint64_t cvt = 0;
        if (!r->cam[c]) continue;
        if (!TryRead(&cvt, r->cam[c], 8)) continue;
        if (cvt != kPerspVtable) {
            SetStatus(kStatusCamVtable, cvt);
            return false;  // not what we know: write nothing at all
        }
        r->ok[c] = true;
        any = true;
    }
    if (any) SetStatus(kStatusOk);
    return any;
}

bool ReadMatrix(uint64_t cam, CamMatrix* out) { return TryRead(out->f, cam + kCameraMatrixOffset, sizeof(out->f)); }

// A changed value read again until two reads agree (the game may be mid-write).
bool ReadStable(uint64_t cam, CamMatrix* io) {
    for (int i = 0; i < 4; ++i) {
        CamMatrix again;
        if (!ReadMatrix(cam, &again)) return false;
        if (SameBits(again, *io)) return true;
        *io = again;
        YieldProcessor();
    }
    return true;
}

bool ReadFov(uint64_t cam, FovGroup* out) {
    for (size_t i = 0; i < kFovFieldCount; ++i)
        if (!TryRead(&out->v[i], cam + kFovFields[i], 4)) return false;
    return true;
}

bool WriteMatrix(uint64_t cam, const CamMatrix& m) {
    if (!TryWrite(cam + kCameraMatrixOffset, m.f, sizeof(m.f))) {
        g_writeFaults.fetch_add(1, std::memory_order_relaxed);
        g_lastFault.store(cam, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool WriteFov(uint64_t cam, const FovGroup& g, uint32_t mask) {
    for (size_t i = 0; i < kFovFieldCount; ++i) {
        if (!(mask & (1u << i))) continue;
        if (!TryWrite(cam + kFovFields[i], &g.v[i], 4)) {
            g_writeFaults.fetch_add(1, std::memory_order_relaxed);
            g_lastFault.store(cam, std::memory_order_relaxed);
            return false;
        }
    }
    return true;
}

// --- AC eyes: `near N`, as the FOV: a value that is not ours is the game's (the base); ours replaces it;
// 0 puts the game's back where ours still is. With the FOV's own guarded copies (the camera was checked
// by Resolve this pass; the bridge's reads stay off the watcher's path: run12).
bool ReadNear(uint64_t cam, NearGroup* out) {
    for (size_t i = 0; i < bridge::Camera::kNearCopies; ++i)
        if (!TryRead(&out->v[i], cam + bridge::layout::kNear[i], 4)) return false;
    return true;
}

bool WriteNear(uint64_t cam, const NearGroup& g) {
    for (size_t i = 0; i < bridge::Camera::kNearCopies; ++i) {
        if (!TryWrite(cam + bridge::layout::kNear[i], &g.v[i], 4)) {
            g_writeFaults.fetch_add(1, std::memory_order_relaxed);
            g_lastFault.store(cam, std::memory_order_relaxed);
            return false;
        }
    }
    return true;
}

void ApplyNear(CamState& st, float want) {
    if (!want && !st.nearWrittenOk) return;
    if (!bridge::Has(bridge::Feature::CameraWrite)) return;
    NearGroup cur;
    if (!ReadNear(st.ptr, &cur)) return;
    if (!(st.nearWrittenOk && SameNear(cur, st.nearWritten))) {
        st.nearBase = cur;
        st.nearBaseOk = true;
    }
    if (!want) {
        if (SameNear(cur, st.nearWritten)) WriteNear(st.ptr, st.nearBase);
        st.nearWrittenOk = false;
        return;
    }
    NearGroup w;
    for (float& v : w.v) v = want;
    if (!SameNear(cur, w) && !WriteNear(st.ptr, w)) return;
    st.nearWritten = w;
    st.nearWrittenOk = true;
}
// --- end AC eyes ---

CamMatrix Compose(const CamMatrix& base, const Settings& s) {
    CamPose p = FromMatrix(base);
    // --- AC eyes: the head moves from the AC's eyes instead of the game camera ---
    if (s.head && s.headCfg.anchorAc && g_haveAc)
        p = acEyes::EyeBase(p, g_ac, {s.headCfg.eyeForward, s.headCfg.eyeUp, s.headCfg.bodyFacing, s.headCfg.facingAuto}, &g_acUsedBody);
    // --- end AC eyes ---
    if (s.head && g_haveHead) {
        HeadDelta h = g_head;
        if (!s.headCfg.position) h.pos = {};
        p = HeadCamera(p, h, s.headCfg.scale);
    }
    if (s.test && s.cfg.hasOffset) p = Offset(p, {s.cfg.offset[0], s.cfg.offset[1], s.cfg.offset[2]});
    if (s.test && s.cfg.hasYaw) p = YawWorld(p, s.cfg.yawDeg * kDegToRad);
    return ToMatrix(p, base);
}

void Publish() {
    Published p;
    for (size_t c = 0; c < kCameraCount; ++c) {
        p.ptr[c] = g_cams[c].ptr;
        if (g_cams[c].haveWritten) {
            p.written[c] = g_cams[c].written;
            p.mask |= 1u << c;
        }
    }
    g_published.Write(p);
}

void UpdateHead(const Settings& s) {
    g_haveHead = false;
    if (!s.head) return;
    stereo::HeadSnapshot snap;
    if (!xrstereo::ReadPose(&snap) || !snap.valid) {
        g_noHead.store(true, std::memory_order_relaxed);
        return;
    }
    if (!g_haveRef) {
        g_ref = snap.head;
        g_haveRef = true;
    }
    g_head = HeadFromXr(g_ref, snap.head);
    g_headFrame = snap.frameId;
    g_haveHead = true;
    g_noHead.store(false, std::memory_order_relaxed);
}

// One pass over the cameras: notice the game's writes and, when `src` is a write point of the timing,
// write ours. Under g_camLock.
void ApplyLocked(Source src) {
    const Settings& s = g_settings;
    if (!s.test && !s.head) return;
    Resolved r;
    if (!Resolve(&r)) return;
    UpdateHead(s);
    const bool write = (s.cfg.timing & kSourceTiming[src]) != 0;
    const uint32_t fovMask = s.test && s.cfg.hasFov ? s.cfg.fovMask : 0;
    bool published = false;
    bool acKicked = false;  // AC eyes: the anchor thread asked once per game write
    bool acGated = false;   // AC eyes: the gate decided once per pass
    UpdateAcEyes(s);        // AC eyes: the newest published anchor (a copy, no game memory)
    for (size_t c = 0; c < kCameraCount; ++c) {
        CamState& st = g_cams[c];
        if (st.ptr != r.cam[c]) {
            st = CamState{};
            st.ptr = r.cam[c];
            published = true;
        }
        if (!r.ok[c]) continue;
        if (s.cfg.camMask && !(s.cfg.camMask & (1u << c))) continue;
        CamMatrix cur;
        if (!ReadMatrix(st.ptr, &cur)) continue;
        const bool ours = st.haveWritten && SameBits(cur, st.written);
        int64_t seenAt = 0;
        if (!ours && !(st.haveSeen && SameBits(cur, st.seen))) {
            // A value that is neither ours nor the last one seen: the game wrote its camera.
            seenAt = Qpc();
            if (!ReadStable(st.ptr, &cur)) continue;
            st.seen = cur;
            st.haveSeen = true;
            st.base = cur;
            st.haveBase = true;
            NoteGameWrite(seenAt);
            g_pacer.OnGameWrite(Ms(seenAt));
            if (!acKicked && s.head && s.headCfg.anchorAc) {  // --- AC eyes: read the frame's anchor ---
                acEyes::Kick();
                acKicked = true;
            }
            // --- AC eyes: the gate, from one camera only (cam1, the game's; another when it is not live):
            // 22d8e1f decided per camera and flipped between them every few ms ---
            if (!acGated && s.head && s.headCfg.anchorAc && (c == 1 || !r.ok[1])) {
                DecideAcGate(s, st);
                acGated = true;
            }
        }
        if (!write || !st.haveBase) continue;
        // --- AC eyes: not in play: the game's camera stays the game's (and its near plane) ---
        if (!AcEyesAllow(s)) {
            if (st.nearWrittenOk) ApplyNear(st, 0.0f);
            if (st.haveWritten) published = true;
            st.haveWritten = false;
            continue;
        }
        // --- end AC eyes ---
        if (!(s.cfg.camMask ? IsRigid(st.base) : IsLiveCamera(st.base))) continue;
        const CamMatrix target = Compose(st.base, s);
        if (!SameBits(target, cur)) {
            if (!WriteMatrix(st.ptr, target)) continue;
            const int64_t done = Qpc();
            NoteOurWrite(done, src, seenAt ? Ms(done - seenAt) * 1000.0 : -1.0);
        }
        if (!st.haveWritten || !SameBits(st.written, target)) published = true;
        st.written = target;
        st.haveWritten = true;
        st.seen = target;
        st.haveSeen = true;
        // --- AC eyes: the near plane, at each game write (or when ours is not in place yet) ---
        const float wantNear = s.head ? s.headCfg.nearPlane : 0.0f;
        if (seenAt || st.nearWrittenOk != (wantNear > 0) || (st.nearWrittenOk && st.nearWritten.v[0] != wantNear))
            ApplyNear(st, wantNear);

        // The FOV fields, the same way: the game's value is the base; ours replaces the masked fields.
        if (!fovMask && !st.fovWrittenOk) continue;
        FovGroup fov;
        if (!ReadFov(st.ptr, &fov)) continue;
        if (!(st.fovWrittenOk && SameFov(fov, st.fovWritten)) && !(st.fovSeenOk && SameFov(fov, st.fovSeen))) {
            st.fovBase = fov;
            st.fovBaseOk = true;
            st.fovSeen = fov;
            st.fovSeenOk = true;
        }
        if (!st.fovBaseOk) continue;
        FovGroup want = st.fovBase;
        for (size_t i = 0; i < kFovFieldCount; ++i)
            if (fovMask & (1u << i)) want.v[i] = s.cfg.fov;
        if (!SameFov(want, fov) && !WriteFov(st.ptr, want, (1u << kFovFieldCount) - 1)) continue;
        st.fovWritten = want;
        st.fovWrittenOk = fovMask != 0;
        st.fovSeen = want;
        st.fovSeenOk = true;
    }
    if (published) Publish();
}

// The game's values back where ours still are (the write turned off), then the state is forgotten.
void RestoreLocked() {
    Resolved r;
    const bool ok = Resolve(&r);
    for (size_t c = 0; c < kCameraCount; ++c) {
        CamState& st = g_cams[c];
        if (ok && r.ok[c] && r.cam[c] == st.ptr) {
            CamMatrix cur;
            if (st.haveWritten && st.haveBase && ReadMatrix(st.ptr, &cur) && SameBits(cur, st.written))
                WriteMatrix(st.ptr, st.base);
            FovGroup fov;
            if (st.fovWrittenOk && st.fovBaseOk && ReadFov(st.ptr, &fov) && SameFov(fov, st.fovWritten))
                WriteFov(st.ptr, st.fovBase, (1u << kFovFieldCount) - 1);
            if (st.nearWrittenOk && st.nearBaseOk) ApplyNear(st, 0.0f);  // --- AC eyes ---
        }
        st = CamState{};
    }
    Publish();
}

struct CamLock {
    CamLock() { AcquireSRWLockExclusive(&g_camLock); }
    ~CamLock() { ReleaseSRWLockExclusive(&g_camLock); }
};

void Apply(Source src) {
    CamLock lock;
    ApplyLocked(src);
}

// Whether the cameras hold our values now: 1 yes, 0 the game's, -1 nothing of ours to compare. No lock.
int HeldOurs() {
    Published p;
    if (!g_published.Read(&p) || !p.mask) return -1;
    for (size_t c = 0; c < kCameraCount; ++c) {
        if (!(p.mask & (1u << c)) || !p.ptr[c]) continue;
        CamMatrix cur;
        if (!ReadMatrix(p.ptr[c], &cur)) return -1;
        if (!SameBits(cur, p.written[c])) return 0;
    }
    return 1;
}

// ---- Threads: which is GXRenderThread ---------------------------------------------------------------------

using PFN_GetThreadDescription = HRESULT(WINAPI*)(HANDLE, PWSTR*);
PFN_GetThreadDescription g_getThreadDescription = nullptr;
thread_local int t_kind = 0;  // 0 not looked at, 1 GXRenderThread, 2 another thread

bool IsGxThread() {
    if (!t_kind) {
        t_kind = 2;
        PWSTR name = nullptr;
        if (g_getThreadDescription && SUCCEEDED(g_getThreadDescription(GetCurrentThread(), &name)) && name) {
            if (wcscmp(name, L"GXRenderThread") == 0) t_kind = 1;
            LocalFree(name);
        }
    }
    return t_kind == 1;
}

// ---- ExecuteCommandLists, our own hook when the probe's is not there ----------------------------------------

using PFN_Ecl = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
SafetyHookInline g_eclHook;
std::atomic<PFN_Ecl> g_ecl{nullptr};
std::atomic<bool> g_eclInstalled{false};

void STDMETHODCALLTYPE HkEcl(ID3D12CommandQueue* self, UINT n, ID3D12CommandList* const* lists) {
    PFN_Ecl call = g_ecl.load(std::memory_order_acquire);
    while (!call) {
        YieldProcessor();
        call = g_ecl.load(std::memory_order_acquire);
    }
    OnExecuteCommandLists(self);
    call(self, n, lists);
}

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        if (size) name[0] = '\0';
        return false;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
    strncpy_s(name, size, hooktarget::BaseName(narrow), _TRUNCATE);
    return true;
}

void InstallEclHook(ID3D12CommandQueue* queue) {
    if (!queue || g_eclInstalled.exchange(true)) return;
    if (nsprobe::Enabled()) {
        Log("cam: the probe hooks ExecuteCommandLists and reports each call here (no second hook)");
        return;
    }
    void* target = (*reinterpret_cast<void***>(queue))[rv_d3d12_slots.queueExecuteCommandLists];
    char name[MAX_PATH]{};
    const bool inModule = target && ModuleName(target, name, sizeof(name));
    if (!target || InsideGameExe(reinterpret_cast<uintptr_t>(target)) || !inModule || !hooktarget::AllowedModule(name)) {
        Log("cam: ExecuteCommandLists at %p is in %s: NOT hooked (only the D3D12 runtime; never the game's exe); "
            "no render-thread timing",
            target, inModule ? name : "no module");
        return;
    }
    g_eclHook = safetyhook::create_inline(target, reinterpret_cast<void*>(&HkEcl));
    if (!g_eclHook) {
        Log("cam: FAILED to hook ExecuteCommandLists at %p (%s): no render-thread timing", target, name);
        return;
    }
    g_ecl.store(g_eclHook.original<PFN_Ecl>(), std::memory_order_release);
    Log("cam: ID3D12CommandQueue::ExecuteCommandLists hooked at %p (%s), for the frame's timing", target, name);
}

// ---- The switch files and the watcher thread --------------------------------------------------------------

bool ReadText(const wchar_t* name, std::string* out) {
    HANDLE f = CreateFileW((g_dir + name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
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

std::string Joined(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
    return s.empty() ? "defaults" : s;
}

// Re-reads both files; on a change, the settings are swapped under the lock (and the game's values put
// back when the write turns off).
void CheckFiles(bool first) {
    static bool hadTest = false, hadHead = false;
    static std::string lastTest, lastHead;
    std::string test, head;
    const bool hasTest = ReadText(kTestFile, &test);
    const bool hasHead = ReadText(kHeadFile, &head);
    if (!first && hasTest == hadTest && hasHead == hadHead && test == lastTest && head == lastHead) return;
    const bool headChanged = hasHead != hadHead || head != lastHead;
    hadTest = hasTest;
    hadHead = hasHead;
    lastTest = test;
    lastHead = head;

    Settings next;
    if (hasTest) {
        const ParseResult p = ParseCamConfig(test, false);
        next.cfg = p.config;
        next.test = p.config.Any();
        Log("cam: %ls: %s%s%s", kTestFile, Joined(p.notes).c_str(), p.errors.empty() ? "" : "; IGNORED: ",
            p.errors.empty() ? "" : Joined(p.errors).c_str());
        if (!next.test) Log("cam: %ls edits nothing (no offset, yaw or fov): no test write", kTestFile);
    }
    if (hasHead) {
        const ParseResult p = ParseCamConfig(head, true);
        next.headCfg = p.config;
        next.head = true;
        if (!hasTest) next.cfg = p.config;  // timing, cams, window from the head file
        Log("cam: %ls: the head-tracked camera ON (%s%s%s); the head is re-centred on its next pose", kHeadFile,
            Joined(p.notes).c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.empty() ? "" : Joined(p.errors).c_str());
    }
    const bool active = next.test || next.head;
    {
        CamLock lock;
        const bool wasActive = g_settings.test || g_settings.head;
        if (!active && wasActive) RestoreLocked();
        g_settings = next;
        if (headChanged) g_haveRef = false;
        g_pacer = WritePacer{};
    }
    g_timing.store(next.cfg.timing, std::memory_order_relaxed);
    g_active.store(active, std::memory_order_release);
    {
        FrameLock lock;
        g_detailCount = 0;
        g_detailWanted = active ? kDetailFrames : 0;
    }
    if (active) {
        const uint32_t t = next.cfg.timing;
        Log("cam: write ON: timing%s%s%s%s, cameras %s, watcher %s",
            (t & kTimingThread) ? " thread" : "", (t & kTimingPresent) ? " present" : "", (t & kTimingMain) ? " main" : "",
            (t & kTimingGx) ? " gx" : "", next.cfg.camMask ? "as listed" : "every live one (rigid, not identity)",
            next.cfg.windowMs > 0 ? "spins near each expected game write" : "spins all the time (one core)");
    } else if (!first) {
        Log("cam: write OFF (no edit in either file): the game's values are back where ours were");
    }
}

const char* StatusText(int s) {
    switch (s) {
        case kStatusOk: return "ok";
        case kStatusSlotUnreadable: return "the CSCamera slot or object is not readable";
        case kStatusCsNull: return "the CSCamera pointer is null (loading?): waiting";
        case kStatusCsVtable: return "CSCamera's vtable is not 0x1437D4200: NOT writing";
        case kStatusCamVtable: return "a camera's vtable is not 0x1438D7050: NOT writing";
        case kStatusNotWritable: return "a camera object is not writable memory: NOT writing";
    }
    return "?";
}

void LogSecond(double seconds, double cpuPercent, uint64_t polls) {
    TimingStats s;
    uint64_t presents = 0, bySource[4] = {};
    FrameTimes detail[kDetailFrames];
    int details = 0;
    {
        FrameLock lock;
        s = g_stats;
        g_stats = TimingStats{};
        presents = g_presents;
        g_presents = 0;
        for (int i = 0; i < 4; ++i) {
            bySource[i] = g_writesBySource[i];
            g_writesBySource[i] = 0;
        }
        if (g_detailWanted && g_detailCount >= g_detailWanted) {  // the first frames, once
            details = g_detailCount;
            for (int i = 0; i < details; ++i) detail[i] = g_detail[i];
            g_detailWanted = 0;
            g_detailCount = 0;
        }
    }
    for (int i = 0; i < details; ++i) Log("cam: frame %d after the switch: %s", i, FrameText(detail[i]).c_str());
    Log("cam: %s; presents %llu; writes by thread %llu, present %llu, main %llu, gx %llu; watcher %llu polls, CPU %.0f%% "
        "of a core",
        SummaryText(s, seconds).c_str(), static_cast<unsigned long long>(presents),
        static_cast<unsigned long long>(bySource[0]), static_cast<unsigned long long>(bySource[1]),
        static_cast<unsigned long long>(bySource[2]), static_cast<unsigned long long>(bySource[3]),
        static_cast<unsigned long long>(polls), cpuPercent);

    // The game's camera and ours, for the first live camera: drift shows here (the game building on our
    // value would move its own position by our offset every frame).
    CamState st;
    int cam = -1;
    bool haveHead = false;
    HeadDelta head;
    // --- AC eyes ---
    bool acOn = false, haveAc = false, acBody = false;
    float acFov = 0;
    acEyes::Anchor ac;
    // --- end AC eyes ---
    {
        CamLock lock;
        acOn = g_settings.head && g_settings.headCfg.anchorAc;  // --- AC eyes ---
        acFov = g_acGameFov;
        haveAc = g_haveAc;
        ac = g_ac;
        acBody = g_acUsedBody;
        for (size_t c = 0; c < kCameraCount; ++c) {
            if (g_cams[c].haveWritten) {
                st = g_cams[c];
                cam = static_cast<int>(c);
                break;
            }
        }
        haveHead = g_haveHead;
        head = g_head;
    }
    if (cam >= 0) {
        const CamPose g = FromMatrix(st.base), o = FromMatrix(st.written);
        Log("cam: cam%d game pos=(%.3f,%.3f,%.3f) fwd=(%.3f,%.3f,%.3f) fov %.5f | ours pos=(%.3f,%.3f,%.3f) "
            "fwd=(%.3f,%.3f,%.3f) fov %.5f%s",
            cam, g.pos.x, g.pos.y, g.pos.z, g.fwd.x, g.fwd.y, g.fwd.z, st.fovBaseOk ? st.fovBase.v[0] : 0.0f, o.pos.x,
            o.pos.y, o.pos.z, o.fwd.x, o.fwd.y, o.fwd.z, st.fovWrittenOk ? st.fovWritten.v[0] : 0.0f,
            st.fovWrittenOk ? "" : " (the game's FOV)");
    }
    // --- AC eyes ---
    if (acOn && haveAc && cam >= 0) {
        const CamPose o = FromMatrix(st.written), g = FromMatrix(st.base);
        Log("cam: AC eyes: '%s' (%s pose) at (%.2f,%.2f,%.2f), the AC at (%.2f,%.2f,%.2f); ours %.2f m from the bone, %.2f m "
            "from the game camera; facing %s%s; near game %.3f ours %s%.3f; the game's FOV %.5f",
            ac.boneName, ac.fromPose ? "moving" : "rest", ac.bone.x, ac.bone.y, ac.bone.z, ac.acPos.x, ac.acPos.y, ac.acPos.z,
            Len(o.pos - ac.bone), Len(o.pos - g.pos),
            acBody ? "the body" : "the camera", ac.hasBodyFwd ? "" : " (the body's yaw not known)",
            st.nearBaseOk ? st.nearBase.v[0] : -1.0f, st.nearWrittenOk ? "" : "the game's ",
            st.nearWrittenOk ? st.nearWritten.v[0] : (st.nearBaseOk ? st.nearBase.v[0] : -1.0f), acFov);
    }
    // --- end AC eyes ---
    if (haveHead) {
        Log("cam: head from its start: pos=(%.3f,%.3f,%.3f) m, rotation q=(%.3f,%.3f,%.3f,%.3f) (game axes)",
            head.pos.x, head.pos.y, head.pos.z, head.q.x, head.q.y, head.q.z, head.q.w);
    }
}

uint64_t ThreadCpu100ns() {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    const uint64_t kk = (static_cast<uint64_t>(k.dwHighDateTime) << 32) | k.dwLowDateTime;
    const uint64_t uu = (static_cast<uint64_t>(u.dwHighDateTime) << 32) | u.dwLowDateTime;
    return kk + uu;
}

DWORD WINAPI Watcher(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                          TIMER_ALL_ACCESS);
    Log("cam: the watcher thread runs (priority highest; %s timer for its sleeps)", timer ? "a high-resolution" : "no high-resolution");
    uint64_t lastFiles = 0, lastSecond = GetTickCount64(), cpuAt = ThreadCpu100ns(), polls = 0;
    int lastStatus = kStatusOk;
    bool lastNoHead = false;
    uint64_t lastFaults = 0;
    int lastAcState = 0;  // AC eyes
    uint64_t lastAcLog = 0;
    for (;;) {
        const uint64_t tick = GetTickCount64();
        if (tick - lastFiles >= 250) {
            lastFiles = tick;
            CheckFiles(false);
        }
        const int status = g_status.load(std::memory_order_relaxed);
        if (status != lastStatus) {
            Log("cam: %s (0x%llX)", StatusText(status),
                static_cast<unsigned long long>(g_statusDetail.load(std::memory_order_relaxed)));
            lastStatus = status;
        }
        const bool noHead = g_noHead.load(std::memory_order_relaxed);
        if (noHead != lastNoHead) {
            Log("cam: %s", noHead ? "no head pose (the headset's session not running?): the head is not applied"
                                  : "head pose there: the head is applied");
            lastNoHead = noHead;
        }
        // --- AC eyes: one line each way ---
        const int acState = g_acState.load(std::memory_order_relaxed);
        if (acState != lastAcState && tick - lastAcLog >= 500) {  // at most twice a second
            lastAcLog = tick;
            if (acState == 1)
                Log("cam: AC eyes ON: the head camera sits at the AC's head (body/AcEyes.h)");
            else if (acState == 2)
                Log("cam: AC eyes: no anchor (%s): the game's camera is left alone",
                    g_acWhy.load(std::memory_order_relaxed));
            else if (acState == 4)
                Log("cam: AC eyes: the game camera has the garage's FOV (%.5f): the game's camera is left alone",
                    acEyes::kGarageFovY);
            else if (acState == 3)
                Log("cam: AC eyes: the game camera is over %.0f m from the AC (a scene's camera?): the game's camera is "
                    "left alone",
                    acEyes::kInPlayRange);
            else if (lastAcState)
                Log("cam: AC eyes off (anchor camera)");
            lastAcState = acState;
        }
        // --- end AC eyes ---
        const uint64_t faults = g_writeFaults.load(std::memory_order_relaxed);
        if (faults != lastFaults) {
            Log("cam: %llu write(s) FAULTED (the last at camera 0x%llX): skipped", static_cast<unsigned long long>(faults - lastFaults),
                static_cast<unsigned long long>(g_lastFault.load(std::memory_order_relaxed)));
            lastFaults = faults;
        }
        if (!g_active.load(std::memory_order_acquire)) {
            Sleep(50);
            lastSecond = GetTickCount64();
            cpuAt = ThreadCpu100ns();
            polls = 0;
            continue;
        }
        if (tick - lastSecond >= 1000) {
            const uint64_t cpu = ThreadCpu100ns();
            const double wallMs = static_cast<double>(tick - lastSecond);
            LogSecond(wallMs / 1000.0, static_cast<double>(cpu - cpuAt) / 100.0 / wallMs, polls);
            lastSecond = tick;
            cpuAt = cpu;
            polls = 0;
        }
        // Poll: notices the game's writes always (the timing log), writes only with "timing thread".
        double sleepMs = 0;
        {
            CamLock lock;
            ApplyLocked(kFromThread);
            sleepMs = g_pacer.SleepMs(Ms(Qpc()), g_settings.cfg.windowMs);
        }
        ++polls;
        if (sleepMs >= 0.5 && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>(sleepMs * 10000.0);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        } else if (sleepMs >= 1.0) {
            Sleep(1);
        } else {
            for (int i = 0; i < 32; ++i) YieldProcessor();
            SwitchToThread();
        }
    }
}

}  // namespace

bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }

void Start(bool vrScreen) {
    g_dir = ExeDir();
    const bool test = GetFileAttributesW((g_dir + kTestFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool head = GetFileAttributesW((g_dir + kHeadFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!test && !head) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;

    // The camera's addresses are 1.9.0.0's, at its fixed base (no ASLR).
    g_imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_imageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_imageBase + dos->e_lfanew);
    g_imageSize = nt->OptionalHeader.SizeOfImage;
    if (g_imageBase != 0x140000000ull || kCameraSlot + 8 > g_imageBase + g_imageSize) {
        Log("cam: %ls/%ls is there, but the exe is not the image the camera's addresses are for (0x%llX, size 0x%llX): "
            "the camera write stays OFF",
            kTestFile, kHeadFile, static_cast<unsigned long long>(g_imageBase), static_cast<unsigned long long>(g_imageSize));
        return;
    }
    if (HMODULE k = GetModuleHandleW(L"kernelbase.dll"))
        g_getThreadDescription = reinterpret_cast<PFN_GetThreadDescription>(GetProcAddress(k, "GetThreadDescription"));
    Log("cam: the camera write is ARMED (%ls %s, %ls %s; re-read every 250 ms): data writes into the camera objects "
        "only, nothing in the exe's code",
        kTestFile, test ? "there" : "absent", kHeadFile, head ? "there" : "absent");
    g_enabled.store(true, std::memory_order_release);
    CheckFiles(true);
    if (!vrScreen) {
        Log("cam: flat mode: the camera write hooks Present itself (frame timing)");
        presenthook::Install();
    }
    if (ID3D12CommandQueue* q = presenthook::Queue()) InstallEclHook(q);
    if (HANDLE t = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr)) CloseHandle(t);
}

void OnSwapchain(ID3D12CommandQueue* queue) {
    if (!Enabled()) return;
    InstallEclHook(queue);
}

void OnPresent() {
    if (!g_enabled.load(std::memory_order_relaxed)) return;
    const int64_t now = Qpc();
    CloseFrame(now);
    g_gxSeen.store(false, std::memory_order_relaxed);
    g_mainSeen.store(false, std::memory_order_relaxed);
    if (!g_active.load(std::memory_order_acquire)) return;
    if (g_timing.load(std::memory_order_relaxed) & kTimingPresent) Apply(kFromPresent);
}

void OnExecuteCommandLists(ID3D12CommandQueue* queue) {
    if (!g_enabled.load(std::memory_order_relaxed) || !g_active.load(std::memory_order_relaxed)) return;
    if (IsGxThread()) {
        if (g_gxSeen.exchange(true, std::memory_order_relaxed)) return;
        const int64_t now = Qpc();
        if (g_timing.load(std::memory_order_relaxed) & kTimingGx) Apply(kFromGx);
        NoteMarker(true, now, HeldOurs());
        return;
    }
    if (queue != presenthook::Queue()) return;
    if (g_mainSeen.exchange(true, std::memory_order_relaxed)) return;
    const int64_t now = Qpc();
    if (g_timing.load(std::memory_order_relaxed) & kTimingMain) Apply(kFromMain);
    NoteMarker(false, now, HeldOurs());
}

}  // namespace rv::camwrite
