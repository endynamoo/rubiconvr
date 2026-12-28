// M2 step P2: the first camera write (render/CamWrite.h; docs/NATIVE-STEREO-RESEARCH.md section 6).
// The hook pattern (inline in the system DLL, a published trampoline the detour waits for, the guard
// against the game's exe) is NsProbe.cpp's and PresentHook.cpp's. Written new for this step.
//
// Threads and locks:
// - g_camLock (SRW, exclusive) guards the cameras' state and the settings. Apply() takes it: from the
//   watcher (our thread), and from Present / ExecuteCommandLists when the timing asks for a write there.
// - g_frameLock guards the frame's timeline and the second's stats; held for a few stores.
// - The "is ours there?" checks at ExecuteCommandLists read a lock-free copy of what we wrote (SeqBox).
// - Everything is logged from the keeper's thread (ours, beside the watcher, which only polls); the game's
//   threads never format or write the log.
#include "render/CamWrite.h"
#include "common/Switches.h"

#include <windows.h>
#include <d3d12.h>
#include <tlhelp32.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <safetyhook.hpp>

// --- AC eyes (M3, docs/AC-EYES.md) ---
#include "body/AcEyes.h"
#include "body/LivePlace.h"
#include "body/LockOn.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
// --- end AC eyes ---
#include "camwrite/CamConfig.h"
#include "camwrite/CamMath.h"
#include "camwrite/CamTiming.h"
#include "camwrite/FaceLook.h"
#include "camwrite/OwnCores.h"
#include "camwrite/StereoConfig.h"
#include "comfort/Turning.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "director/DirectorLive.h"  // --- The director ---
#include "input/StickFrame.h"
#include "launcher/GraphicsConfig.h"
#include "nstereo/ListNotes.h"
#include "platform/WindowsModule.h"
#include "probe/CameraScan.h"
#include "probe/D3D12Slots.h"
#include "render/AcPathLive.h"  // --- The camera's path ---
#include "render/CamTraceLive.h"  // --- Cam trace ---
#include "render/FaceLook.h"
#include "render/HookTarget.h"
#include "render/LongFrameLive.h"
#include "render/NsProbe.h"
#include "render/Palette.h"
#include "render/PresentHook.h"
#include "body/Vrik.h"  // --- VRIK ---
#include "comfort/MotionLive.h"  // --- Comfort ---
#include "comfort/SteadyLive.h"  // --- Comfort ---
#include "roomscale/RoomScaleLive.h"  // --- Room scale ---
#include "xr/AerTag.h"
#include "xr/EyeInputsLive.h"  // --- Each eye's temporal inputs ---
#include "xr/EyeFrustum.h"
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

// Committed and writable over [a, a + n), and not the exe's. By the bridge, which knows the region already: a VirtualQuery of our
// own for each camera, twice a second, walked 2 GB of the game's memory every time (5 to 8 ms, bridge/Memory.h).
bool Accessible(uintptr_t a, size_t n, bool write) {
    if (bridge::Mem().Image().base) return bridge::Mem().CheckWrite(a, n) == bridge::WriteVerdict::Ok;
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
    bool test = false;    // rubiconvr_cam_test.txt is there and edits something
    bool head = false;    // rubiconvr_cam_head.txt is there
    bool stereo = false;  // rubiconvr_stereo.txt is there (M2 P3; the two test files are then ignored)
    CamConfig cfg;        // the test file's (timing/cams/window: the test file's if both are there)
    CamConfig headCfg;    // the head file's scale/position
    StereoConfig st;      // the stereo file's
};

SRWLOCK g_camLock = SRWLOCK_INIT;
Settings g_settings;                  // g_camLock
std::atomic<bool> g_active{false};    // test || head
std::atomic<uint32_t> g_timing{kTimingThread};

// ---- The cameras' state (g_camLock) ---------------------------------------------------------------------

// The lens fields written with the matrix: the five FOV copies (bits 0..4, CamConfig.h kFovFields) and,
// for stereo, the five aspect copies (bits 5..9: the block at +0x74, run6's probe log: 1.7778).
constexpr uint32_t kLensFields[] = {0x54, 0x58, 0x5C, 0x6C, 0x70, 0x78, 0x7C, 0x80, 0x90, 0x94};
constexpr size_t kLensCount = sizeof(kLensFields) / sizeof(kLensFields[0]);
constexpr uint32_t kLensAll = (1u << kLensCount) - 1;
constexpr uint32_t kFovBits = (1u << kFovFieldCount) - 1;
constexpr uint32_t kAspectBits = kLensAll & ~kFovBits;
constexpr size_t kAspectIndex = kFovFieldCount;  // the first aspect copy
static_assert(kFovFieldCount == 5, "the lens bits assume five FOV copies");

struct FovGroup {
    float v[kLensCount] = {};
};

bool SameFov(const FovGroup& a, const FovGroup& b) { return std::memcmp(a.v, b.v, sizeof(a.v)) == 0; }

// --- AC eyes: the near plane's five copies ---
struct NearGroup {
    float v[bridge::Camera::kNearCopies] = {};
};
bool SameNear(const NearGroup& a, const NearGroup& b) { return std::memcmp(a.v, b.v, sizeof(a.v)) == 0; }
// --- end AC eyes ---

// --- Each eye's temporal inputs (docs/EYE-TEMPORAL.md): the camera's lens shift, right and up, in the image's height. ---
struct ShiftGroup {
    float x[bridge::layout::kShiftCopies] = {}, y[bridge::layout::kShiftCopies] = {};
};
bool SameShift(const ShiftGroup& a, const ShiftGroup& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

struct CamState {
    uint64_t ptr = 0;
    bool haveSeen = false, haveBase = false, haveWritten = false;
    CamMatrix seen, base, written;
    bool fovSeenOk = false, fovBaseOk = false, fovWrittenOk = false;
    FovGroup fovSeen, fovBase, fovWritten;
    // Stereo: the lens this camera holds for the frame of its last matrix write (kept on the passes
    // between game writes, so a lens rewrite by the game is undone with the same frame's values).
    FovGroup lensWant;
    uint32_t lensMask = 0;
    bool nearBaseOk = false, nearWrittenOk = false;  // AC eyes: `near N`
    NearGroup nearBase, nearWritten;
    bool shiftBaseOk = false, shiftWrittenOk = false;  // Each eye's temporal inputs: the jitter
    ShiftGroup shiftBase, shiftWritten;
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
stereo::HeadSnapshot g_snap;  // the newest pose snapshot (stereo uses both eyes)
bool g_haveSnap = false;
// --- Room scale: the runtime's recentre (RecentreHead, from the XR thread): the XrTime from which the poses are
// in the new space (0: none asked), when it was asked, and how many re-takes were done (for the log) ---
std::atomic<int64_t> g_recentreAt{0};
std::atomic<uint64_t> g_recentreTick{0};
std::atomic<uint32_t> g_headRecentres{0};
// --- end Room scale ---

// --- Face-look (render/FaceLook.h): the reference published for its thread (counted, with its yaw), a
// recenter it asked for, and the yaw the head camera last turned from. ---
struct RefPub {
    stereo::Pose ref;
    uint32_t generation = 0;
    float yaw = 0;
};
stereo::SeqBox<RefPub> g_refPub;  // one writer: UpdateHead, under g_camLock
uint32_t g_refGen = 0;            // g_camLock
float g_refYaw = 0;               // g_camLock
std::atomic<bool> g_recenter{false};
std::atomic<uint32_t> g_facingBits{0};
std::atomic<bool> g_haveFacing{false};
std::atomic<float> g_acEyeForward{0};  // --- VRIK: the head file's eye_forward while its anchor is the AC ---
std::atomic<float> g_eyeScale{1};      // --- Aim dots: the eyes' scale in force ---

// The head turns from face-look's yaw base while it holds one (never from the rig it writes: no loop),
// else from `p`'s own; the yaw used is published for face-look's engage (no jump in the view).
// `bodyLockYaw`: the body lock's own base (the anchor's viewYaw; body/BodyLock.h) when it holds one: the
// view turns from it, not from the mech's front, so the auto-turn never turns the view.
CamPose FaceLookBase(CamPose p, const float* bodyLockYaw) {
    float yaw = 0;
    if (g_haveRef && facelook::ViewYaw(g_refGen, g_refYaw, &yaw)) p = facelook::WithYaw(p, yaw);
    else if (bodyLockYaw) p = facelook::WithYaw(p, yaw = *bodyLockYaw);
    else yaw = facelook::YawOf(p.fwd, facelook::YawOf(p.up));
    uint32_t bits = 0;
    std::memcpy(&bits, &yaw, 4);
    g_facingBits.store(bits, std::memory_order_relaxed);
    g_haveFacing.store(true, std::memory_order_release);
    return p;
}
// --- end Face-look ---

// ---- Native stereo: the cameras the renderer may draw from (CameraCandidates) ---------------------------------

SRWLOCK g_candLock = SRWLOCK_INIT;
CameraCandidate g_cand[kCandidates];
size_t g_candNext = 0, g_candCount = 0;

void AddCandidate(const CamMatrix& m, uint8_t source, size_t slot, uint64_t frame) {
    const uint8_t bit = static_cast<uint8_t>(1u << (slot & 7));
    AcquireSRWLockExclusive(&g_candLock);
    for (size_t i = 0; source != 0 && i < g_candCount; ++i) {  // the game's copy of a value of ours is not the game's
        if (g_cand[i].source == 0 && std::memcmp(g_cand[i].world, m.f, sizeof(m.f)) == 0) {
            ReleaseSRWLockExclusive(&g_candLock);
            return;
        }
    }
    for (size_t i = 0; i < g_candCount; ++i) {  // the same value again: not a new candidate (its slot is noted)
        CameraCandidate& c = g_cand[(g_candNext + kCandidates - 1 - i) % kCandidates];
        if ((c.source != 0) == (source != 0) && std::memcmp(c.world, m.f, sizeof(c.world)) == 0) {
            c.slots |= bit;
            c.frame = frame;
            ReleaseSRWLockExclusive(&g_candLock);
            return;
        }
        if (i >= 8) break;
    }
    CameraCandidate& c = g_cand[g_candNext];
    std::memcpy(c.world, m.f, sizeof(c.world));
    c.source = source;
    c.slots = bit;
    c.frame = frame;
    g_candNext = (g_candNext + 1) % kCandidates;
    if (g_candCount < kCandidates) ++g_candCount;
    ReleaseSRWLockExclusive(&g_candLock);
}

// ---- Stereo (M2 P3): the frame clock, the write log, the frustum --------------------------------------

std::atomic<int64_t> g_gameCamAt{0};    // when the game last wrote its camera (GameCameraQuiet)
std::atomic<uint64_t> g_presentSeq{0};  // real Presents since start (frame k = after Present k)
std::atomic<bool> g_stereoOn{false};
std::atomic<int> g_lag{2};
SRWLOCK g_logLock = SRWLOCK_INIT;      // the write log: exclusive to note (watcher), shared to tag (Present)
stereo::aer::WriteLog<64> g_log;
float g_gameAspect = 16.0f / 9.0f;     // the game's own aspect field (g_camLock), for `aspect off`
stereo::RenderFrustum g_frustum;       // the last one written (g_camLock), for the log
uint64_t g_lastNotedFrame = 0;         // g_camLock
uint64_t g_eyeFrames[2] = {}, g_keptFrames = 0;  // g_camLock, per second
uint64_t g_stereoNoPose = 0;           // g_camLock, per second: game writes left because no pose yet

WritePacer g_pacer;  // g_camLock
WriteRest g_rest;    // g_camLock
CoreBook g_book;     // g_camLock: what the watcher did with its core between two game writes
CoreBook::Slow g_slow[8];                      // g_camLock: long gaps, for the keeper's lines
uint32_t g_slowCount = 0, g_slowMissed = 0;    // g_camLock
std::atomic<bool> g_napping{false};            // the watcher is in a nap: the visits stand in for it (Covered)
std::atomic<double> g_restUntil{0}, g_restShortest{0};  // for the log

// --- AC eyes (M3, docs/AC-EYES.md; g_camLock): the newest anchor the AC eyes' own thread published
// (acEyes::Kick at each game write asks it for the frame's; this thread never reads the game's memory
// for it: run12's flicker). The state for the log: 0 off, 1 at the AC's eyes, 2 no anchor, 3 the game
// camera away from the AC (garage, menus): in 2 and 3 the game's camera is left alone.
bool g_haveAc = false;
bool g_acGateOn = false;  // the head camera has the game's cameras (DecideAcGate)
acEyes::Anchor g_ac;      // as the camera uses it: g_acRead brought to the frame's place (PlaceAnchor)
acEyes::Anchor g_acRead;  // as the anchor thread read it
bool g_acUsedBody = false;
std::atomic<int> g_acState{0};
std::atomic<const char*> g_acWhy{""};
// A missed read is held, not dropped (run31, 2026-12-22, the owner: "still a little bit of flicker"): the
// anchor's sequence lock gives up when its writer is preempted mid-write, and the newest read can pass
// 100 ms when that thread starves; each such frame used to hand the camera back to the game's chase camera
// for a frame. The last good anchor holds for up to kAcHoldMs; only a longer loss lets the game's camera in.
constexpr uint64_t kAcHoldMs = 250;
uint64_t g_acLastGood = 0;
std::atomic<uint64_t> g_acHeld{0}, g_acLost{0};  // per second: frames held, losses past the hold
bool g_trAcHeld = false;  // Cam trace: the anchor in use is a held one (g_camLock)
V3 g_trStep;              // Cam trace: the step ahead added to the anchor in use (g_camLock)

// --- The camera's path (body/LivePlace.h, docs/CAMERA-PATH.md; g_camLock): the AC's place as this thread read it when
// it last saw the game write its cameras (TakePlace): the one the frame's AC is drawn at. ---
struct TakenPlace {
    uint64_t physics = 0;  // the module it was read from (0: it could not be)
    body::Xf at;
    bool hasYaw = false;
    float yawDeg = 0;
};
TakenPlace g_taken;
comfort::StepLatch g_stepLatch;  // --- Comfort: the snap turns' steps this frame shows ---
acpath::MoveWatch g_moveWatch;  // `path csv`: when the place changes

bool ReadPlace(const liveplace::Source& src, body::Xf* at) {
    uint8_t b[liveplace::kBlock];
    return src.physics && TryRead(b, static_cast<uintptr_t>(src.physics), sizeof(b)) && liveplace::FromBlock(b, sizeof(b), src, at);
}

// g_acRead brought to the frame's place: the taken one, else a step ahead by the AC's velocity.
void PlaceAnchor(const Settings& s) {
    g_ac = g_acRead;
    const liveplace::Step mode = static_cast<liveplace::Step>(s.headCfg.step);
    const liveplace::Source& src = g_acRead.live;
    if (mode == liveplace::Step::Live && src.physics && g_taken.physics == src.physics && liveplace::Reachable(src, g_taken.at)) {
        liveplace::Carry(&g_ac.live, g_taken.at, &g_ac.acPos, &g_ac.bone, &g_ac.boneX, &g_ac.boneY, &g_ac.boneZ);
        if (g_ac.ownEye) g_ac.eyeAxis = liveplace::CarryPoint(src, g_taken.at, g_acRead.eyeAxis);
        if (g_taken.hasYaw && g_ac.hasBodyFwd) {
            const float yaw = g_taken.yawDeg * kDegToRad;
            g_ac.bodyFwd = {std::sin(yaw), 0, std::cos(yaw)};
        }
    } else {
        const double perSec = g_qpcPerMs * 1000.0;
        const V3 step = mode == liveplace::Step::Old ? liveplace::OldAheadBy(g_ac.vel, g_ac.qpc, Qpc(), perSec)
                                                     : liveplace::AheadBy(src, Qpc(), perSec);
        g_ac.acPos = g_ac.acPos + step;
        g_ac.bone = g_ac.bone + step;
        g_ac.eyeAxis = g_ac.eyeAxis + step;
    }
    // The body lock's view base of a read that missed this frame (liveplace::BaseNow).
    if (g_ac.hasViewYaw && (src.baseFollows || src.baseTurn != 0)) {
        const double age = src.qpc && !src.baseFollows ? static_cast<double>(Qpc() - src.qpc) / (g_qpcPerMs * 1000.0) : 0.0;
        g_ac.viewYaw = liveplace::BaseNow(src, g_acRead.viewYaw, src.physics && g_taken.physics == src.physics && g_taken.hasYaw, g_taken.yawDeg, age);
    }
    // --- Comfort: a snap turn taken between this frame's cameras waits for the next frame (comfort/Turning.h) ---
    if (g_ac.hasViewYaw) g_ac.viewYaw -= g_stepLatch.Early(g_acRead.stepped) * kDegToRad;
    g_trStep = g_ac.acPos - g_acRead.acPos;  // Cam trace
}

// The game has just written a camera: the AC's place (and the yaw its eyes face) as they are now, from the addresses
// the anchor thread checked a frame ago (two or three guarded copies, under a microsecond together).
void TakePlace(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc || !g_haveAc || s.headCfg.step != static_cast<int>(liveplace::Step::Live)) return;
    const liveplace::Source& src = g_acRead.live;
    g_taken.physics = ReadPlace(src, &g_taken.at) ? src.physics : 0;
    g_stepLatch.Write(g_acRead.stepped, static_cast<double>(Qpc()) / g_qpcPerMs);  // --- Comfort ---
    g_taken.hasYaw = false;
    if (g_taken.physics) {
        uint64_t vt = 0;
        float radians = 0;
        const bool have = src.yawFrom == liveplace::YawFrom::Address && TryRead(&vt, static_cast<uintptr_t>(src.yawObject), 8) &&
                          vt == src.yawVt && TryRead(&radians, static_cast<uintptr_t>(src.yawObject + src.yawAt), 4);
        g_taken.hasYaw = liveplace::YawOf(src, g_taken.at, have, radians, &g_taken.yawDeg);
    }
    PlaceAnchor(s);
}

// The drawn camera (slot 0) has its value for this frame: where it was put, and where the AC is, read again now.
void NotePath(const Settings& s, uint64_t frame) {
    if (!s.head || !s.headCfg.anchorAc || !g_haveAc || !g_acGateOn) return;
    acpath::Note n;
    n.qpc = Qpc();
    n.present = frame;
    n.used = g_ac.acPos - V3{0, lockon::kPointUp, 0};
    body::Xf at;
    n.bodyOk = ReadPlace(g_acRead.live, &at);
    n.body = at.t;
    n.step = static_cast<uint8_t>(s.headCfg.step);
    n.taken = s.headCfg.step == static_cast<int>(liveplace::Step::Live) && g_taken.physics && g_taken.physics == g_acRead.live.physics;
    n.readQpc = g_acRead.qpc;
    n.ahead = Len(g_trStep);
    if (g_haveSnap) {
        n.displayTime = g_snap.displayTime;
        n.headFrame = g_snap.frameId;
    }
    if (s.headCfg.pathCsv) g_moveWatch.Take(&n);
    acpath::Push(n);
}

// `path csv`: whether the AC's place changed since the poll before.
void WatchPlace(const Settings& s) {
    if (!s.headCfg.pathCsv || !g_haveAc || !g_acRead.live.physics) return;
    V3 p;
    if (TryRead(&p, static_cast<uintptr_t>(g_acRead.live.physics + liveplace::kPosAt), sizeof(p)) && g_moveWatch.Changed(p))
        g_moveWatch.Moved(Qpc());
}
// --- end The camera's path ---

// --- VRIK: the eye of this frame's camera (DrawnEye), noted where the camera is made and published once per game frame. ---
stereo::SeqBox<DrawnEye> g_eyePub;  // one writer, under g_camLock
DrawnEye g_eyeNow;                  // g_camLock
bool g_eyeNoted = false;            // g_camLock: noted in this pass

// `base`: the view's base at the AC's eyes; `moved`: the head from there, in the base's own axes, AC metres.
void NoteEye(const Settings& s, const CamPose& base, V3 moved) {
    if (!s.head || !s.headCfg.anchorAc || !g_haveAc || !g_haveSnap || !g_haveRef || !g_ac.live.physics) return;
    g_eyeNow.centre = base.pos + base.right * moved.x + base.up * moved.y + base.fwd * moved.z;
    g_eyeNow.base = base.pos;
    g_eyeNow.at = g_ac.live.at;
    g_eyeNow.at.t = g_ac.acPos + (g_acRead.live.at.t - g_acRead.acPos);  // (`step ahead` moves the place alone)
    g_eyeNow.yaw = facelook::YawOf(base.fwd);
    g_eyeNow.ref = g_ref;
    g_eyeNow.head = g_snap.head;
    g_eyeNow.refGen = g_refGen;
    g_eyeNow.headFrame = g_snap.frameId;
    g_eyeNow.displayTime = g_snap.displayTime;
    g_eyeNoted = true;
}
void PublishEye() {
    if (!g_eyeNoted) return;
    g_eyeNoted = false;
    g_eyeNow.frame = g_presentSeq.load(std::memory_order_relaxed);
    g_eyeNow.qpc = Qpc();
    g_eyePub.Write(g_eyeNow);
    comfort::OnEye(g_eyeNow, AcEyesOn());  // --- Comfort: what moves the view (docs/COMFORT.md) ---
}
// --- end VRIK ---

void UpdateAcEyes(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc) {
        g_haveAc = false;
        g_acState.store(0, std::memory_order_relaxed);
        return;
    }
    const char* why = "";
    const uint64_t now = GetTickCount64();
    acEyes::SetSource(s.headCfg.headSource);  // the head file's `source` word (two atomic stores)
    if (acEyes::Latest(&g_acRead, s.headCfg.bone.c_str(), &why)) {  // writes g_acRead only when it succeeds
        g_haveAc = true;
        g_acLastGood = now;
        g_trAcHeld = false;  // Cam trace
        PlaceAnchor(s);
        return;
    }
    if (g_haveAc && now - g_acLastGood <= kAcHoldMs) {
        g_acHeld.fetch_add(1, std::memory_order_relaxed);
        g_trAcHeld = true;  // Cam trace
        // The last good read, brought to the frame's place like any other (`step old`: left where the poll before put it).
        if (s.headCfg.step != static_cast<int>(liveplace::Step::Old)) PlaceAnchor(s);
        return;
    }
    if (g_haveAc) g_acLost.fetch_add(1, std::memory_order_relaxed);
    g_haveAc = false;
    g_acState.store(2, std::memory_order_relaxed);
    g_acWhy.store(why, std::memory_order_relaxed);
}

// Whether the head camera may take this camera: always without `anchor ac`; with it, only with an
// anchor and the game camera following the AC (in play).
// The gate, decided once per game write from the GAME's camera (the value it wrote, before ours) and its
// FOV: an anchor (a sortie's player), not the garage's FOV, the camera within 100 m of the AC (no facing
// test: run27); with hysteresis (on after 1 s of passing, off after 0.5 s of failing).
acEyes::Hysteresis g_acGate;
float g_acGameFov = 0;
acEyes::MoveArm g_acArm;  // the AC must have really moved (run30: a garage screen with another FOV)

void DecideAcGate(const Settings& s, const CamState& st) {
    if (!s.head || !s.headCfg.anchorAc) {
        g_acGate.Reset();
        g_acArm.Reset();
        g_acGateOn = false;
        return;
    }
    float fov = 0;
    TryRead(&fov, st.ptr + kFovFields[0], 4);
    if (!(st.fovWrittenOk && fov == st.fovWritten.v[0])) g_acGameFov = fov;  // ours never counts as the game's
    if (director::On()) return;  // TakeDirector has the gate
    const bool garage = acEyes::GarageFov(g_acGameFov);
    if (!g_haveAc || garage) g_acArm.Reset();
    else g_acArm.Update(g_ac.acPos);
    const bool pass = g_haveAc && !garage && g_acArm.armed && acEyes::InPlay(FromMatrix(st.base), g_ac);
    const bool wasOn = g_acGateOn;
    g_acGateOn = g_acGate.Update(pass, GetTickCount64());
    // The head camera taking over recentres (run38, the owner: in native stereo the AC's front was behind
    // them: the eye images sit where they were drawn, so the AC's front lands on the reference's yaw).
    if (g_acGateOn && !wasOn) g_haveRef = false;
    if (g_acGateOn) g_acState.store(1, std::memory_order_relaxed);
    else if (g_haveAc) g_acState.store(garage ? 4 : !g_acArm.armed ? 5 : 3, std::memory_order_relaxed);
}

bool AcEyesAllow(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc) return true;
    return g_haveAc && g_acGateOn;
}

// --- The director (docs/DIRECTOR.md): while it decides, its answer is the gate, in every pass: also while the game
// writes no camera, and without the AC having to move first. ---
void TakeDirector(const Settings& s) {
    if (!director::On() || !s.head || !s.headCfg.anchorAc) return;
    const bool on = g_haveAc && director::Allows(director::Part::Camera);
    if (on && !g_acGateOn) g_haveRef = false;  // handed back: the AC's front is where the head looks now
    g_acGateOn = on;
    if (on) g_acState.store(1, std::memory_order_relaxed);
    else if (g_haveAc) g_acState.store(6, std::memory_order_relaxed);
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
std::atomic<uint64_t> g_writeFreed{0};  // not done: the camera was no longer one (MayWrite)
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
    longframe::Stamp(longframe::kCamera, q);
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
    for (size_t i = 0; i < kLensCount; ++i)
        if (!TryRead(&out->v[i], cam + kLensFields[i], 4)) return false;
    return true;
}

// Right before every write: the game is not closing, and the object is still a camera. Resolve checked it at the
// pass's start, up to tens of microseconds ago (the compose is in between); a camera freed since then is a block of
// the game's heap, its first 8 bytes the heap's own links, and a matrix written at +0x10 damages that heap (the
// game's crash in its own free-block tree while closing, run52, 2026-12-22, could be this: not proven).
bool MayWrite(uint64_t cam) {
    if (exiting::Quiet()) return false;
    uint64_t vt = 0;
    if (TryRead(&vt, cam, 8) && vt == kPerspVtable) return true;
    g_writeFreed.fetch_add(1, std::memory_order_relaxed);
    return false;
}

bool WriteMatrix(uint64_t cam, const CamMatrix& m) {
    if (!MayWrite(cam)) return false;
    if (!TryWrite(cam + kCameraMatrixOffset, m.f, sizeof(m.f))) {
        g_writeFaults.fetch_add(1, std::memory_order_relaxed);
        g_lastFault.store(cam, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool WriteFov(uint64_t cam, const FovGroup& g, uint32_t mask) {
    if (!MayWrite(cam)) return false;
    for (size_t i = 0; i < kLensCount; ++i) {
        if (!(mask & (1u << i))) continue;
        if (!TryWrite(cam + kLensFields[i], &g.v[i], 4)) {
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
    if (!MayWrite(cam)) return false;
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

// --- Each eye's temporal inputs: the frame's jitter as the camera's lens shift (`jitter on` in rubiconvr_upscale.txt), as the
// near plane above: a value that is not ours is the game's, and goes back when no jitter is wanted. Nothing is written unless what
// is there looks like a lens shift: ten finite numbers of nearly 0, the same in every copy. ---
upscale::temporal::ShiftBook g_shifts;  // g_camLock
ShiftGroup GroupOf(upscale::temporal::LensShift s) {
    ShiftGroup g;
    for (size_t i = 0; i < bridge::layout::kShiftCopies; ++i) g.x[i] = s.x, g.y[i] = s.y;
    return g;
}
bool ReadShift(uint64_t cam, ShiftGroup* out) {
    for (size_t i = 0; i < bridge::layout::kShiftCopies; ++i)
        if (!TryRead(&out->x[i], cam + bridge::layout::kShiftX[i], 4) || !TryRead(&out->y[i], cam + bridge::layout::kShiftY[i], 4)) return false;
    return true;
}
bool WriteShift(uint64_t cam, const ShiftGroup& g) {
    if (!MayWrite(cam)) return false;
    for (size_t i = 0; i < bridge::layout::kShiftCopies; ++i) {
        if (!TryWrite(cam + bridge::layout::kShiftX[i], &g.x[i], 4) || !TryWrite(cam + bridge::layout::kShiftY[i], &g.y[i], 4)) {
            g_writeFaults.fetch_add(1, std::memory_order_relaxed);
            g_lastFault.store(cam, std::memory_order_relaxed);
            return false;
        }
    }
    return true;
}
bool LooksLikeShift(const ShiftGroup& g) {
    for (size_t i = 0; i < bridge::layout::kShiftCopies; ++i) {
        if (!(std::fabs(g.x[i]) < 0.02f && std::fabs(g.y[i]) < 0.02f)) return false;  // NaN fails too
        if (std::fabs(g.x[i] - g.x[0]) > 1e-4f || std::fabs(g.y[i] - g.y[0]) > 1e-4f) return false;
    }
    return true;
}
// `want` nullptr: the game's own back.
void ApplyShift(CamState& st, const upscale::temporal::LensShift* want) {
    if (!want && !st.shiftWrittenOk) return;
    if (!bridge::Has(bridge::Feature::CameraWrite)) return;
    ShiftGroup cur;
    if (!ReadShift(st.ptr, &cur)) return;
    // Ours: what we put here, or into another slot from which the game has copied it since.
    const upscale::temporal::LensShift there{cur.x[0], cur.y[0]};
    const bool here = st.shiftWrittenOk && SameShift(cur, st.shiftWritten);
    const bool ours = here || (SameShift(cur, GroupOf(there)) && g_shifts.Ours(there));
    if (ours && !here) st.shiftBase = GroupOf(g_shifts.Games(there));
    if (!want) {
        if (ours) WriteShift(st.ptr, st.shiftBase);
        st.shiftWrittenOk = false;
        return;
    }
    if (!ours) {
        if (!LooksLikeShift(cur)) {
            st.shiftWrittenOk = false;
            eyeinputs::Live().NoteShift(2);
            return;
        }
        st.shiftBase = cur;
    }
    st.shiftBaseOk = true;
    ShiftGroup w;
    for (size_t i = 0; i < bridge::layout::kShiftCopies; ++i) {
        w.x[i] = st.shiftBase.x[i] + want->x;
        w.y[i] = st.shiftBase.y[i] + want->y;
    }
    if (!SameShift(cur, w) && !WriteShift(st.ptr, w)) return;
    g_shifts.Note({w.x[0], w.y[0]}, {st.shiftBase.x[0], st.shiftBase.y[0]});
    st.shiftWritten = w;
    st.shiftWrittenOk = true;
    eyeinputs::Live().NoteShift(1);
}
// The jitter of game frame `frame`, on the image the game draws now. False: none is wanted.
bool ShiftOfFrame(uint64_t frame, upscale::temporal::LensShift* out) {
    upscale::Jitter j;
    if (!eyeinputs::Live().JitterFor(frame, &j)) return false;
    const uint32_t h = eyeinputs::Live().ImageHeight();
    if (!h) return false;
    *out = upscale::temporal::ShiftOf(j, h);
    return true;
}
// --- end Each eye's temporal inputs ---

// --- Room scale (roomscale/RoomScaleLive.h, docs/ROOM-SCALE.md): the head's centre held inside the AC's reach
// from a recentred room origin (and, standing, the AC walked after it), in place of the head's raw movement times
// `scale`. `game`: the game's own camera (the left stick's yaw; the AC's place without the AC's eyes); `eyeBase`:
// the camera the head moves from (its yaw is the room's frame). False (room scale off, no head pose, `position
// off`): the camera does as before. g_camLock held; the room steps at most every 2 ms (several cameras share one).
bool RoomView(const Settings& s, const CamPose& game, const CamPose& eyeBase, V3* out) {
    const bool position = s.stereo ? s.st.position : s.headCfg.position;
    if (!s.head || !s.headCfg.room.on || !g_haveHead || !position) return false;
    roomscale::CameraIn in;
    in.head[0] = g_head.pos.x;
    in.head[1] = g_head.pos.y;
    in.head[2] = g_head.pos.z;
    in.q = g_head.q;
    const V3 ac = s.headCfg.anchorAc && g_haveAc ? g_ac.acPos : game.pos;
    in.acValid = true;
    in.ac[0] = ac.x;
    in.ac[1] = ac.y;
    in.ac[2] = ac.z;
    in.frameYaw = roomscale::YawFromForward(eyeBase.fwd.x, eyeBase.fwd.z);
    // The yaw the left stick walks along: the game camera's, turned as the input hooks turn the stick
    // (input/StickFrame.h, docs/LOCK-ON.md 3.4), or the follow would be turned twice.
    in.stickYaw = roomscale::YawFromForward(game.fwd.x, game.fwd.z) +
                  stickframe::MoveDeg(static_cast<uint32_t>(GetTickCount64())) * 0.017453292f;
    in.eyeScale = s.stereo ? s.st.scale : s.headCfg.scale;
    in.inPlay = s.headCfg.anchorAc && g_haveAc && g_acGateOn;  // a step may move the AC only from its own eyes
    float v[3];
    if (!roomscale::OnCamera(in, v)) return false;
    *out = {v[0], v[1], v[2]};
    return true;
}
// --- end Room scale ---

// --- Cam trace (camtrace/CamTrace.h, docs/CAM-TRACE.md): what the last Compose / ComposeEye was made of
// (g_camLock; a few stores), and the record of one camera of one pass. ---
bool g_trRoomOn = false;
V3 g_trRoom;

void Put3(float* out, V3 v) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}

struct TracePass {
    bool kicked = false, timedOut = false;
    uint32_t waitUs = 0;
};

struct StereoPass;
void TraceEye(camtrace::Record* r, const StereoPass& sp);

// Only called while the trace records (camtrace::On()). `game`: the game's value (the base); `ours`: what
// was written this pass, or null; `sp`: the eye's pass when stereo wrote it.
void TraceNote(size_t c, uint32_t src, int64_t seenAt, const CamMatrix& game, const CamMatrix* ours, const Settings& s,
               const StereoPass* sp, const TracePass& tp, float gameFov) {
    const int64_t q = seenAt ? seenAt : Qpc();
    camtrace::Record* r = camtrace::g_ring.Begin(q);
    if (!r) return;
    const uint32_t seq = r->seq;
    *r = camtrace::Record{};
    r->seq = seq;
    r->qpc = q;
    r->present = g_presentSeq.load(std::memory_order_relaxed);
    r->cam = static_cast<uint8_t>(c);
    r->source = static_cast<uint8_t>(src);
    r->acState = static_cast<uint8_t>(g_acState.load(std::memory_order_relaxed));
    r->waitUs = tp.waitUs;
    r->gameFov = gameFov;
    uint32_t flags = (seenAt ? camtrace::kGameWrite : 0u) | (ours ? camtrace::kWrote : 0u) |
                     (tp.kicked ? camtrace::kKicked : 0u) | (tp.timedOut ? camtrace::kKickTimeout : 0u) |
                     (g_acGateOn ? camtrace::kGateOn : 0u);
    const CamPose g = FromMatrix(game);
    Put3(r->game, g.pos);
    Put3(r->game + 3, g.fwd);
    if (ours) {
        const CamPose o = FromMatrix(*ours);
        Put3(r->ours, o.pos);
        Put3(r->ours + 3, o.fwd);
        const uint32_t bits = g_facingBits.load(std::memory_order_relaxed);
        std::memcpy(&r->baseYaw, &bits, 4);  // the yaw FaceLookBase turned this camera from
        if (g_trRoomOn) {
            flags |= camtrace::kRoomOn;
            Put3(r->room, g_trRoom);
        }
        if (g_acUsedBody) flags |= camtrace::kBodyFacing;
    }
    if (s.head && s.headCfg.anchorAc && g_haveAc) {
        const acEyes::Anchor& a = g_ac;
        flags |= camtrace::kHaveAnchor | (a.fromPose ? camtrace::kFromPose : 0u) |
                 (g_trAcHeld ? camtrace::kAnchorHeld : 0u) | (a.tr.rigOk ? camtrace::kRigOk : 0u) |
                 (a.hasViewYaw ? camtrace::kViewYawLock : 0u);
        Put3(r->bone, a.bone);
        Put3(r->acPos, a.acPos);
        Put3(r->rawBone, a.tr.rawBone);
        Put3(r->rawAc, a.tr.rawAc);
        Put3(r->rig, a.tr.rig);
        Put3(r->rigOff, a.tr.rigOff);
        Put3(r->step, g_trStep);
        r->anchorQpc = a.tr.qpc;
        r->anchorSeq = a.tr.seq;
        r->anchorKick = a.tr.kick;
        r->lockState = a.tr.lockState;
        r->lockBase = a.tr.lockBase;
        r->mechYaw = a.tr.mechYaw;
        r->inject = a.tr.inject;
        r->lockHead = a.tr.lockHead;
    }
    if (g_haveHead) {
        flags |= camtrace::kHaveHead;
        Put3(r->headPos, g_head.pos);
        r->headQ[0] = g_head.q.x;
        r->headQ[1] = g_head.q.y;
        r->headQ[2] = g_head.q.z;
        r->headQ[3] = g_head.q.w;
        r->headFrame = static_cast<uint32_t>(g_headFrame);
    }
    if (sp) {
        flags |= camtrace::kStereo;
        TraceEye(r, *sp);
    }
    r->flags = flags | r->flags;
    camtrace::g_ring.End();
}
// --- end Cam trace ---

// The body lock's view base, when the head camera sits at the AC's eyes and the anchor carries one.
const float* BodyLockYaw(const Settings& s) {
    return s.head && s.headCfg.anchorAc && g_haveAc && g_ac.hasViewYaw ? &g_ac.viewYaw : nullptr;
}

// Comfort's `steady` (comfort/SteadyEye.h): the eye alone, up or down, by some decimetres of the AC at most. After NoteEye: the hands, the guns and the
// measure of what moves the view keep the eye's own place.
V3 SteadyUp(const Settings& s) {
    if (!s.head || !s.headCfg.anchorAc || !g_haveAc) return {};
    return {0, comfort::steady::EyeUp({g_ac.acPos.x, g_ac.acPos.y, g_ac.acPos.z}, g_acGateOn), 0};
}

CamMatrix Compose(const CamMatrix& base, const Settings& s) {
    const CamPose game = FromMatrix(base);
    CamPose p = game;
    // --- AC eyes: the head moves from the AC's eyes instead of the game camera ---
    if (s.head && s.headCfg.anchorAc && g_haveAc)
        p = acEyes::EyeBase(p, g_ac, {s.headCfg.eyeForward, s.headCfg.eyeUp, s.headCfg.bodyFacing, s.headCfg.facingAuto, s.headCfg.ownEyes},
                            &g_acUsedBody);
    // --- end AC eyes ---
    if (s.head) p = FaceLookBase(p, BodyLockYaw(s));  // --- Face-look, body lock ---
    if (s.head && g_haveHead) {
        HeadDelta h = g_head;
        if (!s.headCfg.position) h.pos = {};
        V3 room;
        g_trRoomOn = RoomView(s, game, p, &room);  // --- Room scale --- (kept for the cam trace)
        NoteEye(s, p, g_trRoomOn ? room : h.pos * s.headCfg.scale);  // --- VRIK ---
        p.pos = p.pos + SteadyUp(s);  // --- Comfort ---
        if (g_trRoomOn) {
            g_trRoom = room;
            p = RoomCamera(p, h.q, room, V3{});
        } else {
            p = HeadCamera(p, h, s.headCfg.scale);
        }
    } else {
        g_trRoomOn = false;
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
    g_haveSnap = false;
    if (!s.head && !s.stereo) return;
    stereo::HeadSnapshot snap;
    if (!xrstereo::ReadPose(&snap) || !snap.valid) {
        g_noHead.store(true, std::memory_order_relaxed);
        return;
    }
    if (g_recenter.exchange(false, std::memory_order_acq_rel)) g_haveRef = false;  // --- Face-look: `recenter` ---
    // --- Room scale: the runtime's recentre re-takes the head's reference once the poses are in the new space
    // (or after 1 s), with room scale on: the view back at the AC's eyes, facing its front ---
    const int64_t recentreAt = g_recentreAt.load(std::memory_order_acquire);
    if (recentreAt && (snap.displayTime >= recentreAt ||
                       GetTickCount64() - g_recentreTick.load(std::memory_order_relaxed) > 1000)) {
        int64_t expected = recentreAt;
        if (g_recentreAt.compare_exchange_strong(expected, 0, std::memory_order_acq_rel) && s.head &&
            s.headCfg.room.on) {
            g_haveRef = false;
            g_headRecentres.fetch_add(1, std::memory_order_relaxed);
        }
    }
    // --- end Room scale ---
    if (!g_haveRef) {
        g_ref = snap.head;
        // The reference's orientation is the room's own forward (OpenXR LOCAL, what the headset's recentre
        // sets), not wherever the head pointed at this moment (run40, 2026-12-22: the owner had turned to the
        // desk; the view sat 45..135 degrees off the heading and every offset was right once).
        {  // upright, the head's own yaw at this moment (run42, 2026-12-22: the room's forward was behind the owner;
            // the reference is retaken when the head camera takes over, on a recentre and on a head-file save)
            const float n = std::sqrt(snap.head.q.y * snap.head.q.y + snap.head.q.w * snap.head.q.w);
            g_ref.q = n > 1e-4f ? stereo::Quat{0, snap.head.q.y / n, 0, snap.head.q.w / n} : stereo::Quat{};
        }
        g_haveRef = true;
        // --- Face-look: the new reference, counted, for its thread ---
        g_refYaw = facelook::RefYaw(g_ref);
        g_refPub.Write({g_ref, ++g_refGen, g_refYaw});
        // --- end Face-look ---
        roomscale::Recentre();  // --- Room scale: the room's origin with the head's new reference ---
    }
    g_head = HeadFromXr(g_ref, snap.head);
    g_headFrame = snap.frameId;
    g_haveHead = true;
    g_snap = snap;
    g_haveSnap = true;
    g_noHead.store(false, std::memory_order_relaxed);
}

// ---- Stereo (M2 P3): one eye per game frame --------------------------------------------------------------

struct StereoPass {
    uint64_t frame = 0;     // the Present count now: this frame
    int eye = stereo::aer::kLeft;
    stereo::Pose pose;      // the eye's effective pose in LOCAL (what the camera is drawn from)
    stereo::EyeView view;   // that pose and the FOV the image covers: what the layer submits
    uint64_t headFrame = 0;
    FovGroup lens;          // the lens fields for this eye
    uint32_t lensMask = 0;
    // Native stereo (rubiconvr_native.txt `eyes`): the left eye is written; the right eye's view and its
    // distance along the camera's right axis go into the record for the replay (render/NsReplay.cpp).
    bool native = false;
    stereo::EyeView other;
    float shift = 0;
    stereo::Vec3 eyeOffset;  // Room scale: the written eye's offset from the head (LOCAL), times ipd and scale
};

// This pass's eye (the frame's own if already written, else the other of the last frame's), its pose
// and lens. False: no pose yet (the game's camera is left as it is).
bool PrepareStereo(const Settings& s, StereoPass* sp) {
    sp->frame = g_presentSeq.load(std::memory_order_acquire);
    if (!g_haveSnap || !g_haveRef) return false;
    const stereo::HeadSnapshot& snap = g_snap;
    stereo::RenderFrustum f = stereo::Covering(snap.eye[0].fov, snap.eye[1].fov, s.st.marginDeg);
    if (!f.Valid()) return false;
    if (s.st.fovScale != 1.0f) {
        f.tanH *= s.st.fovScale;
        f.tanV *= s.st.fovScale;
        f.fovY = 2.0f * std::atan(f.tanV);
    }
    if (s.st.fitWidth && g_gameAspect > 0.5f) {
        // `fit width`: the game keeps its own aspect (run20: 16:9), so cover the eyes' WIDTH with it and let the
        // top and bottom of their view go: more pixels per degree than covering their height.
        f.tanV = f.tanH / g_gameAspect;
        f.fovY = 2.0f * std::atan(f.tanV);
        f.aspect = f.tanH / f.tanV;
    }
    g_frustum = f;
    sp->native = s.st.eyes;
    sp->eye = sp->native ? stereo::aer::kLeft : g_log.EyeFor(sp->frame);
    // The eye's place: the head's movement since the start (unless `position off`) plus the eye's own
    // offset from the head (times `ipd`), all times `scale`, from the start's position.
    const stereo::Pose& eye = snap.eye[sp->eye].pose;
    const stereo::Vec3 offset = stereo::Scale(stereo::Sub(eye.p, snap.head.p), s.st.ipd);
    const stereo::Vec3 moved = s.st.position ? stereo::Sub(snap.head.p, g_ref.p) : stereo::Vec3{};
    sp->pose.q = eye.q;
    sp->pose.p = stereo::Add(g_ref.p, stereo::Scale(stereo::Add(moved, offset), s.st.scale));
    sp->eyeOffset = stereo::Scale(offset, s.st.scale);  // --- Room scale ---
    sp->view.pose = sp->pose;
    sp->view.fov = stereo::ImageFov(f, s.st.aspect, g_gameAspect);
    if (sp->native) {
        const stereo::Pose& rightEye = snap.eye[stereo::aer::kRight].pose;
        const stereo::Vec3 rightOffset = stereo::Scale(stereo::Sub(rightEye.p, snap.head.p), s.st.ipd);
        sp->other.pose.q = rightEye.q;
        sp->other.pose.p = stereo::Add(g_ref.p, stereo::Scale(stereo::Add(moved, rightOffset), s.st.scale));
        sp->other.fov = sp->view.fov;
        sp->shift = stereo::Length(stereo::Sub(sp->other.pose.p, sp->pose.p));
    }
    sp->headFrame = snap.frameId;
    const float fovY = s.st.check && !sp->native && sp->eye == stereo::aer::kRight ? stereo::CheckFovY(f) : f.fovY;
    for (size_t i = 0; i < kFovFieldCount; ++i) sp->lens.v[i] = fovY;
    for (size_t i = kAspectIndex; i < kLensCount; ++i) sp->lens.v[i] = f.aspect;
    sp->lensMask = kFovBits | (s.st.aspect ? kAspectBits : 0u);
    return true;
}

// The game camera turned and moved to the eye: its yaw frame, then the eye's pose relative to the start. With
// the head file's `anchor ac` (AC eyes), the AC's eyes take the game camera's place first. With `roomscale on`,
// the head's centre is where the room puts it and the eye its own (scaled) offset from there: the same room
// offset for both eyes (native stereo's right eye is this camera moved by sp.shift along its right axis).
CamMatrix ComposeEye(const CamMatrix& base, const StereoPass& sp, const Settings& s) {
    const CamPose game = FromMatrix(base);
    CamPose p = game;
    if (s.head && s.headCfg.anchorAc && g_haveAc)
        p = acEyes::EyeBase(p, g_ac, {s.headCfg.eyeForward, s.headCfg.eyeUp, s.headCfg.bodyFacing, s.headCfg.facingAuto, s.headCfg.ownEyes},
                            &g_acUsedBody);
    p = FaceLookBase(p, BodyLockYaw(s));  // --- Face-look, body lock ---
    const HeadDelta eye = HeadFromXr(g_ref, sp.pose);
    V3 room;  // --- Room scale ---
    g_trRoomOn = RoomView(s, game, p, &room);  // (kept for the cam trace)
    NoteEye(s, p, g_trRoomOn ? room : s.st.position ? g_head.pos * s.st.scale : V3{});  // --- VRIK ---
    p.pos = p.pos + SteadyUp(s);  // --- Comfort ---
    if (g_trRoomOn) {
        g_trRoom = room;
        return ToMatrix(RoomCamera(p, eye.q, room, InStartFrame(g_ref, sp.eyeOffset)), base);
    }
    return ToMatrix(HeadCamera(p, eye, 1.0f), base);
}

// --- Cam trace: the eye's part of a record ---
void TraceEye(camtrace::Record* r, const StereoPass& sp) {
    r->eye = static_cast<int8_t>(sp.eye == stereo::aer::kRight ? 1 : 0);
    r->shift = sp.shift;
    if (sp.native) r->flags |= camtrace::kNative;
}
// --- end Cam trace ---

// After a pass's writes: what the game itself wrote into each camera, and ours in slot 3 (director/CameraWord.h). Slot 1 alone
// says nothing while the head camera is ours: the game copies it from slot 3, a moment after our write.
void TellDirector(const Resolved& r, const int64_t (&gameSeen)[kCameraCount]) {
    static_assert(kCameraCount == 4);
    const CamState& chase = g_cams[director::kChaseSlot];
    const bool ours = r.ok[director::kChaseSlot] && chase.haveWritten;
    if (!gameSeen[1] && !gameSeen[2] && !gameSeen[3]) {
        director::NoteOurs(ours);
        return;
    }
    director::Cameras c;
    for (size_t i = 0; i < kCameraCount; ++i) {
        c.slot[i].have = r.ok[i] && g_cams[i].haveBase;
        c.slot[i].seen = gameSeen[i] != 0;
        c.slot[i].game = g_cams[i].base;
    }
    c.ours = ours;
    c.written = chase.written;
    // The lens the same way: a copy of ours is not the game's.
    float fov = g_acGameFov;
    for (const CamState& st : g_cams)
        if (st.fovWrittenOk && fov == st.fovWritten.v[0]) fov = chase.fovBaseOk ? chase.fovBase.v[0] : fov;
    director::NoteCameras(c, fov);
}

// One pass over the cameras: notice the game's writes and, when `src` is a write point of the timing,
// write ours. Under g_camLock. Stereo writes a camera only in the pass that saw the game's own write (right
// after it, for the eye of that frame), never between: a frame's camera never changes after it was set.
void ApplyLocked(Source src) {
    const Settings& s = g_settings;
    if ((!s.test && !s.head && !s.stereo) || exiting::Quiet()) return;
    Resolved r;
    if (!Resolve(&r)) return;
    UpdateHead(s);
    const bool write = Covers(s.cfg.timing, kSourceTiming[src], kTimingThread, src != kFromThread && g_napping.load(std::memory_order_acquire));
    const uint32_t testFovMask = s.test && s.cfg.hasFov ? s.cfg.fovMask : 0;
    // Stereo: this frame's eye, pose and lens, worked out once, in the first pass that needs them (the
    // watcher polls about a million times a second; only a pass that saw a game write needs them).
    StereoPass sp;
    int stereoState = -1;  // -1 not worked out, 0 no pose, 1 ready
    auto stereoReady = [&] {
        if (stereoState < 0) stereoState = PrepareStereo(s, &sp) ? 1 : 0;
        return stereoState == 1;
    };
    bool wroteEye = false, keptGame = false;
    bool published = false;
    CamMatrix eyeWorld;  // the first camera written for the eye this pass (the native record's)
    CamMatrix eyeGame;   // ... the game's own value it replaced, and the game's FOV there (the camera guard's)
    float eyeGameFov = 0;
    bool haveEyeWorld = false;
    bool acGated = false;   // AC eyes: the gate decided once per pass
    bool placeTaken = false;  // The camera's path: the AC's place read once per pass that saw a game write
    TracePass trPass;         // Cam trace: this pass's wait for the anchor
    // Between seeing the game's value in a camera and ours landing in it there is only what the write needs.
    // The renderer reads the camera on its own clock, and a read inside that gap draws a whole frame from the
    // game's camera (runs 45-49: the rate follows the gap's length, about gap x game writes a second). So the
    // bookkeeping (the timing log, the candidates, the pacer) and the wake-ups of the other threads (three
    // SetEvent calls) wait until every camera of this pass is written: `gameSeen`, `ourDone`.
    int64_t gameSeen[kCameraCount] = {}, ourDone[kCameraCount] = {};
    UpdateAcEyes(s);        // AC eyes: the newest published anchor (a copy, no game memory)
    TakeDirector(s);        // The director's gate, when it decides
    WatchPlace(s);          // The camera's path, `path csv` only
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
            gameSeen[c] = seenAt;  // noted after the cameras are written (below the loop)
            if (!placeTaken) {  // The camera's path: this frame's place of the AC, not the anchor thread's last one
                placeTaken = true;
                TakePlace(s);
            }
            if (s.head && s.headCfg.anchorAc && camtrace::On()) trPass.kicked = true;  // --- Cam trace ---
            // --- AC eyes: the gate, from one camera only (cam1, the game's; another when it is not live):
            // 22d8e1f decided per camera and flipped between them every few ms ---
            if (!acGated && s.head && s.headCfg.anchorAc && (c == 1 || !r.ok[1])) {
                DecideAcGate(s, st);
                acGated = true;
            }
        }
        // --- AC eyes: not in play: the game's camera stays the game's (its near plane and lens too) ---
        const bool acAllow = !(write && st.haveBase) || AcEyesAllow(s);
        if (write && st.haveBase && !acAllow) {
            if (st.nearWrittenOk) ApplyNear(st, 0.0f);
            if (st.shiftWrittenOk) ApplyShift(st, nullptr);  // Each eye's temporal inputs
            if (st.haveWritten) published = true;
            // The director let go without a write of the game's (a movie, a load): its own camera goes back.
            if (director::On() && st.haveWritten && SameBits(cur, st.written) && WriteMatrix(st.ptr, st.base)) {
                st.seen = st.base;
                st.haveSeen = true;
            }
            st.haveWritten = false;
            st.lensMask = 0;  // the lens code below puts the game's back
            if (s.stereo && seenAt) keptGame = true;  // this frame is the game's camera: no eye images
        }
        // --- end AC eyes ---
        bool trWrote = false, trEye = false;  // Cam trace: ours was written this pass (a new value, or at a game write)
        if (write && st.haveBase && acAllow && (s.cfg.camMask ? IsRigid(st.base) : IsLiveCamera(st.base))) {
            bool doWrite = true;
            CamMatrix target;
            if (s.stereo) {
                if (!seenAt) {
                    doWrite = false;  // the frame's camera is already set (or the game's, noted then)
                } else if (!stereoReady()) {
                    doWrite = false;  // no pose yet: this frame draws the game's own camera
                    keptGame = true;
                    ++g_stereoNoPose;
                } else {
                    target = ComposeEye(st.base, sp, s);
                }
            } else {
                target = Compose(st.base, s);
            }
            if (doWrite) {
                bool landed = true;
                if (!SameBits(target, cur)) {
                    if (WriteMatrix(st.ptr, target)) {
                        ourDone[c] = Qpc();  // noted after the cameras are written (below the loop)
                    } else {
                        landed = false;
                        keptGame = keptGame || s.stereo;
                    }
                }
                if (landed) {
                    trWrote = seenAt != 0 || !st.haveWritten || !SameBits(st.written, target);  // Cam trace
                    trEye = s.stereo;
                    if (!st.haveWritten || !SameBits(st.written, target)) published = true;
                    st.written = target;
                    st.haveWritten = true;
                    st.seen = target;
                    st.haveSeen = true;
                    if (s.stereo) {
                        wroteEye = true;
                        st.lensWant = sp.lens;
                        st.lensMask = sp.lensMask;
                        if (!haveEyeWorld) {
                            eyeWorld = target;
                            eyeGame = st.base;
                            eyeGameFov = st.fovBaseOk ? st.fovBase.v[0] : g_acGameFov;
                            haveEyeWorld = true;
                        }
                    }
                    // --- AC eyes: the near plane, at each game write (or when ours is not in place yet) ---
                    const float wantNear = s.head ? s.headCfg.nearPlane : 0.0f;
                    if (seenAt || st.nearWrittenOk != (wantNear > 0) ||
                        (st.nearWrittenOk && st.nearWritten.v[0] != wantNear))
                        ApplyNear(st, wantNear);
                    // --- Each eye's temporal inputs: this frame's jitter, at each game write ---
                    upscale::temporal::LensShift jitter;
                    const bool jittered = s.stereo && sp.native && ShiftOfFrame(sp.frame, &jitter);
                    if (seenAt && nstereo::g_storyOn.load(std::memory_order_relaxed)) {  // `temporal probe`: a look, no write
                        ShiftGroup there;
                        if (ReadShift(st.ptr, &there)) eyeinputs::Live().NoteShiftSeen(there.x[0], there.y[0], LooksLikeShift(there));
                    }
                    if ((seenAt && jittered) || (!jittered && st.shiftWrittenOk)) ApplyShift(st, jittered ? &jitter : nullptr);
                }
            }
        }

        // --- Cam trace: one record per game write of this camera, and per new value of ours ---
        if ((seenAt || trWrote) && camtrace::On() && st.haveBase)
            TraceNote(c, src, seenAt, st.base, trWrote ? &st.written : nullptr, s, trEye ? &sp : nullptr, trPass,
                      st.fovBaseOk ? st.fovBase.v[0] : 0.0f);
        // --- end Cam trace ---

        // The lens fields, the same way: the game's value is the base; ours replaces the masked fields.
        uint32_t lensMask = testFovMask;
        FovGroup lensValues;
        if (s.stereo) {
            lensMask = st.lensMask;
            lensValues = st.lensWant;
        } else {
            for (size_t i = 0; i < kFovFieldCount; ++i) lensValues.v[i] = s.cfg.fov;
        }
        if (!lensMask && !st.fovWrittenOk) continue;
        FovGroup fov;
        if (!ReadFov(st.ptr, &fov)) continue;
        if (!(st.fovWrittenOk && SameFov(fov, st.fovWritten)) && !(st.fovSeenOk && SameFov(fov, st.fovSeen))) {
            st.fovBase = fov;
            st.fovBaseOk = true;
            st.fovSeen = fov;
            st.fovSeenOk = true;
            // Only the game's own aspect (run38, 2026-12-22: the field still held ours, 0.96 from `fit cover`,
            // when the game rewrote only its FOV; `fit width` then computed cover's 110 degrees).
            const float aspect = fov.v[kAspectIndex];
            const bool ours = st.fovWrittenOk && aspect == st.fovWritten.v[kAspectIndex] && (st.lensMask & kAspectBits);
            if (aspect > 0.5f && aspect < 4.0f && !ours) g_gameAspect = aspect;
        }
        if (!st.fovBaseOk) continue;
        FovGroup want = st.fovBase;
        for (size_t i = 0; i < kLensCount; ++i)
            if (lensMask & (1u << i)) want.v[i] = lensValues.v[i];
        if (!SameFov(want, fov) && !WriteFov(st.ptr, want, kLensAll)) {
            keptGame = keptGame || (s.stereo && seenAt);
            continue;
        }
        st.fovWritten = want;
        st.fovWrittenOk = lensMask != 0;
        st.fovSeen = want;
        st.fovSeenOk = true;
    }
    if (published) Publish();
    if (gameSeen[0]) NotePath(s, g_presentSeq.load(std::memory_order_relaxed));  // The camera's path: slot 0 is the drawn one
    // What waited for the writes: each game write and each of ours for the timing log, the native scan's
    // candidates and the pacer; last of all (below) the other threads' wake-ups, once per pass with a game write.
    bool anyGame = false;
    const bool candidates = s.stereo && s.st.eyes;
    const uint64_t candFrame = stereoState >= 0 ? sp.frame : g_presentSeq.load(std::memory_order_acquire);
    for (size_t c = 0; c < kCameraCount; ++c) {
        if (!gameSeen[c]) continue;
        anyGame = true;
        NoteGameWrite(gameSeen[c]);
        if (candidates) AddCandidate(g_cams[c].base, static_cast<uint8_t>(1 + c), c, candFrame);
        g_pacer.OnGameWrite(Ms(gameSeen[c]));
        g_gameCamAt.store(gameSeen[c], std::memory_order_relaxed);
        if (CoreBook::Slow slow; g_book.OnGameWrite(Ms(gameSeen[c]), g_rest.UsualMs(), g_rest.OverdueMs(),
                                                       src == kFromThread ? GetCurrentProcessorNumber() : CoreBook::kSameCore, &slow)) {
            if (g_slowCount < std::size(g_slow)) g_slow[g_slowCount++] = slow;
            else ++g_slowMissed;
        }
        g_rest.OnGameWrite(Ms(gameSeen[c]));
    }
    for (size_t c = 0; c < kCameraCount; ++c) {
        if (!ourDone[c]) continue;
        if (candidates) AddCandidate(g_cams[c].written, 0, c, candFrame);
        NoteOurWrite(ourDone[c], src, gameSeen[c] ? Ms(ourDone[c] - gameSeen[c]) * 1000.0 : -1.0);
    }
    if (s.stereo && (wroteEye || keptGame)) {
        stereoReady();  // sp.frame is set either way
        AcquireSRWLockExclusive(&g_logLock);
        if (wroteEye) g_log.Note(sp.frame, sp.eye, sp.view, sp.headFrame);
        if (wroteEye && sp.native && haveEyeWorld)
            g_log.NoteNative(sp.frame, sp.other, eyeWorld.f, sp.shift, eyeGame.f, eyeGameFov);
        if (wroteEye && sp.native && g_eyeNoted && eyeinputs::Live().WantsDepth()) {  // --- Each eye's temporal inputs: the AC's place ---
            const body::Xf& at = g_eyeNow.at;
            const float m[16] = {at.r0.x, at.r0.y, at.r0.z, 0, at.r1.x, at.r1.y, at.r1.z, 0, at.r2.x, at.r2.y, at.r2.z, 0, at.t.x, at.t.y, at.t.z, 1};
            g_log.NoteBody(sp.frame, m);
        }
        if (keptGame) g_log.NoteGameKept(sp.frame);
        ReleaseSRWLockExclusive(&g_logLock);
        if (sp.frame != g_lastNotedFrame) {
            g_lastNotedFrame = sp.frame;
            if (keptGame) ++g_keptFrames;
            else ++g_eyeFrames[sp.eye == stereo::aer::kRight ? 1 : 0];
        }
    }
    if (director::Listening() && s.head && s.headCfg.anchorAc) TellDirector(r, gameSeen);  // after the writes: a few reads
    if (anyGame) {
        PublishEye();  // --- VRIK: before its Kick ---
        // --- AC eyes: read the next frame's anchor. No wait (runs 47-48: waiting up to 1 ms for a fresh read
        // left the game's own third-person camera in place, and whole frames were drawn from it, 4 a second).
        // The camera write reads the AC's place itself instead (TakePlace; docs/CAMERA-PATH.md). ---
        if (s.head && s.headCfg.anchorAc) acEyes::Kick();
        facelook::Kick(g_presentSeq.load(std::memory_order_relaxed));  // --- Face-look: the rig's update has run ---
        vrik::Kick(g_presentSeq.load(std::memory_order_relaxed));      // --- VRIK: its `camera` hook point ---
        palette::Kick(g_presentSeq.load(std::memory_order_relaxed));   // --- Bone palettes: the pose this frame is drawn from ---
    }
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
                WriteFov(st.ptr, st.fovBase, kLensAll);
            if (st.nearWrittenOk && st.nearBaseOk) ApplyNear(st, 0.0f);  // --- AC eyes ---
            if (st.shiftWrittenOk && st.shiftBaseOk) ApplyShift(st, nullptr);  // --- Each eye's temporal inputs ---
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
// Whether the visit at `timing` has something to do: its own word, or the watcher naps (CamTiming.h, WriteRest).
bool Covered(uint32_t timing) {
    return Covers(g_timing.load(std::memory_order_relaxed), timing, kTimingThread, g_napping.load(std::memory_order_acquire));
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
    if (!target || InsideGameExe(reinterpret_cast<uintptr_t>(target)) || !inModule || !hooktarget::AllowedModule(name, winmodule::FromWindows(target))) {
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

bool ReadText(const wchar_t* name, std::string* out) { return switches::Read(g_dir + name, out); }

std::string Joined(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
    return s.empty() ? "defaults" : s;
}

// The game's own settings that matter to alternate-eye rendering, logged when stereo turns on: TAA and
// motion blur see the camera jump between the eyes every frame (docs/NATIVE-STEREO-RESEARCH.md 7c).
void LogGameGraphics() {
    wchar_t dir[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH)) return;
    const std::wstring path = std::wstring(dir) + L"\\ArmoredCore6\\GraphicsConfig.xml";
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        Log("cam: stereo: the game's GraphicsConfig.xml is not readable: its anti-aliasing is unknown");
        return;
    }
    std::string bytes(65536, '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(f);
    if (!ok) return;
    bytes.resize(got);
    const gfx::XmlText x = gfx::Decode(bytes);
    auto value = [&](const wchar_t* name) {
        const auto v = gfx::ElementValue(x.text, name);
        return v ? *v : std::wstring(L"?");
    };
    const std::wstring aa = value(L"Antialiasing"), blur = value(L"MotionBlur");
    Log("cam: stereo: the game's settings: Antialiasing %ls, MotionBlur %ls, DepthOfField %ls, SSAO %ls, "
        "VolumetricEffectQuality %ls%s",
        aa.c_str(), blur.c_str(), value(L"DepthOfField").c_str(), value(L"SSAO").c_str(),
        value(L"VolumetricEffectQuality").c_str(),
        (aa == L"DISABLE" && blur == L"DISABLE") ? ""
        : (aa == L"OFF" || blur == L"OFF")
            ? ": the game does not know OFF for these and takes HIGH instead: write DISABLE"
            : ": the game's TAA and motion blur blend each frame with the last, which was the OTHER eye: expect "
              "ghosting or smearing until they are off (gamesetting Antialiasing DISABLE, gamesetting MotionBlur "
              "DISABLE, applied by the launcher)");
}

// Re-reads the files; on a change, the settings are swapped under the lock (and the game's values put
// back when the write turns off).
void CheckFiles(bool first) {
    static bool hadTest = false, hadHead = false, hadStereo = false;
    static std::string lastTest, lastHead, lastStereo;
    std::string test, head, stereoText, nativeText;
    const bool hasTest = ReadText(kTestFile, &test);
    const bool hasHead = ReadText(kHeadFile, &head);
    bool hasStereo = ReadText(kStereoFile, &stereoText);
    // Native stereo's `eyes` (rubiconvr_native.txt) drives the same per-eye write, the left eye every frame;
    // it takes precedence over the alternating-eye file.
    if (ReadText(kNativeFile, &nativeText) && ParseStereoConfig(nativeText).config.eyes) {
        stereoText = nativeText + "\n# native";
        hasStereo = true;
    }
    if (!first && hasTest == hadTest && hasHead == hadHead && hasStereo == hadStereo && test == lastTest &&
        head == lastHead && stereoText == lastStereo)
        return;
    const bool headChanged = hasHead != hadHead || head != lastHead || hasStereo != hadStereo;
    const bool stereoTurnedOn = hasStereo && !hadStereo;
    hadTest = hasTest;
    hadHead = hasHead;
    hadStereo = hasStereo;
    lastTest = test;
    lastHead = head;
    lastStereo = stereoText;

    Settings next;
    if (hasStereo) {
        const StereoParse p = ParseStereoConfig(stereoText);
        next.stereo = true;
        next.st = p.config;
        next.cfg = CamConfig{};
        if (p.config.eyes) {
            Log("cam: %ls: NATIVE STEREO eyes: every frame's cameras written for the LEFT eye (the game draws it); "
                "the right eye's view and its distance go to the replay, which draws it from the same frame",
                kNativeFile);
        }
        next.cfg.timing = kTimingThread;  // right after the game's own write, always
        next.cfg.windowMs = p.config.windowMs;
        next.cfg.rest = p.config.rest;
        next.cfg.ownCores = p.config.ownCores;
        Log("cam: %ls: STEREO (alternate-eye rendering): %s%s%s", kStereoFile, Joined(p.notes).c_str(),
            p.errors.empty() ? "" : "; IGNORED: ", p.errors.empty() ? "" : Joined(p.errors).c_str());
        if (!p.config.eyes)
        Log("cam: stereo: each game frame's cameras are written for one eye, left then right, right after the game "
            "writes them; the image at Present N is the eye written lag=%d Presents earlier%s%s",
            p.config.lag, p.config.check ? "; CHECK: the right eye is drawn wider (it should look smaller in the RIGHT "
                                           "eye; in the left one, the lag is one off)" : "",
            (hasTest || hasHead) ? "; the camera test files are ignored" : "");
        if (stereoTurnedOn) LogGameGraphics();
    } else if (hasTest) {
        const ParseResult p = ParseCamConfig(test, false);
        next.cfg = p.config;
        next.test = p.config.Any();
        Log("cam: %ls: %s%s%s", kTestFile, Joined(p.notes).c_str(), p.errors.empty() ? "" : "; IGNORED: ",
            p.errors.empty() ? "" : Joined(p.errors).c_str());
        if (!next.test) Log("cam: %ls edits nothing (no offset, yaw or fov): no test write", kTestFile);
    }
    if (hasHead) {
        // With stereo too: the head file's `anchor ac` (AC eyes) puts each eye at the AC's head; the stereo
        // file keeps its own timing (right after the game's write).
        const ParseResult p = ParseCamConfig(head, true);
        next.headCfg = p.config;
        next.head = true;
        if (!hasTest && !hasStereo) next.cfg = p.config;  // timing, cams, window from the head file
        Log("cam: %ls: the head-tracked camera ON (%s%s%s); the head is re-centred on its next pose", kHeadFile,
            Joined(p.notes).c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.empty() ? "" : Joined(p.errors).c_str());
        // --- Room scale: what would keep it from doing what the file says ---
        const roomscale::Settings& room = p.config.room;
        const float eyes = hasStereo ? next.st.scale : p.config.scale;
        if (room.on && !(hasStereo ? next.st.position : p.config.position))
            Log("cam: %ls: roomscale on, but %ls says `position off`: room scale needs the head's position, so it "
                "stays off", kHeadFile, hasStereo ? (next.st.eyes ? kNativeFile : kStereoFile) : kHeadFile);
        if (room.on && !room.scaleAuto && std::fabs(room.scale - eyes) > 1e-3f)
            Log("cam: %ls: roomscale_scale %.2f with the eyes at scale %.2f: a lean moves the view %.2f times what the "
                "eyes' distance expects (the world may seem to slide; `roomscale_scale auto` matches them)",
                kHeadFile, room.scale, eyes, room.scale / (eyes > 0.0f ? eyes : 1.0f));
        // --- end Room scale ---
    }
    // --- Room scale: the head file's words to the room (off without the head file); it recentres ---
    if (first || headChanged) roomscale::Configure(next.headCfg.room);
    const bool active = next.test || next.head || next.stereo;
    {
        CamLock lock;
        const bool wasActive = g_settings.test || g_settings.head || g_settings.stereo;
        if (!active && wasActive) RestoreLocked();
        if (!next.stereo && g_settings.stereo) {
            // Stereo off: the cameras' lens back to the game's (the head mode may stay), the log forgotten.
            RestoreLocked();
        }
        g_settings = next;
        acpath::Configure(g_dir, next.head && next.headCfg.anchorAc && next.headCfg.pathCsv, next.headCfg.step);
        g_acEyeForward.store(next.head && next.headCfg.anchorAc ? next.headCfg.eyeForward : 0.0f, std::memory_order_relaxed);
        g_eyeScale.store(next.stereo ? next.st.scale : next.head ? next.headCfg.scale : 1.0f, std::memory_order_relaxed);
        if (headChanged) g_haveRef = false;
        g_pacer = WritePacer{};
        g_rest = WriteRest{};
        g_lastNotedFrame = 0;
    }
    if (!next.stereo || headChanged) {
        AcquireSRWLockExclusive(&g_logLock);
        g_log.Clear();
        ReleaseSRWLockExclusive(&g_logLock);
    }
    g_lag.store(next.st.lag, std::memory_order_relaxed);
    g_stereoOn.store(next.stereo, std::memory_order_release);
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
            next.cfg.windowMs > 0 ? "spins near each expected game write"
            : next.cfg.rest        ? "rests after each game write, for half of the shortest frame seen lately (`rest off`: never)"
                                   : "spins all the time (one core)");
    } else if (!first) {
        Log("cam: write OFF (no edit in any file): the game's values are back where ours were");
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
    uint32_t overdue = 0, soon = 0;
    double overdueMs = 0;
    {
        CamLock lock;
        g_book.Take(&overdue, &soon);
        overdueMs = g_rest.OverdueMs();
    }
    for (int i = 0; i < details; ++i) Log("cam: frame %d after the switch: %s", i, FrameText(detail[i]).c_str());
    Log("cam: %s; presents %llu; writes by thread %llu, present %llu, main %llu, gx %llu; watcher %llu polls, CPU %.0f%% "
        "of a core, rests until %.1f ms after a write (shortest frame of the last %d: %.1f ms); %u writes overdue (over %.1f ms), %u of them "
        "within %.0f ms of the watcher giving its core away",
        SummaryText(s, seconds).c_str(), static_cast<unsigned long long>(presents),
        static_cast<unsigned long long>(bySource[0]), static_cast<unsigned long long>(bySource[1]),
        static_cast<unsigned long long>(bySource[2]), static_cast<unsigned long long>(bySource[3]),
        static_cast<unsigned long long>(polls), cpuPercent, g_restUntil.load(std::memory_order_relaxed), WriteRest::kGaps,
        g_restShortest.load(std::memory_order_relaxed), overdue, overdueMs, soon, CoreBook::kSoonMs);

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
            "from the game camera; facing %s%s; near game %.3f ours %s%.3f; the game's FOV %.5f; missed reads held %llu, "
            "lost %llu",
            ac.boneName, ac.fromPose ? "moving" : "rest", ac.bone.x, ac.bone.y, ac.bone.z, ac.acPos.x, ac.acPos.y, ac.acPos.z,
            Len(o.pos - ac.bone), Len(o.pos - g.pos),
            acBody ? "the body" : "the camera", ac.hasBodyFwd ? "" : " (the body's yaw not known)",
            st.nearBaseOk ? st.nearBase.v[0] : -1.0f, st.nearWrittenOk ? "" : "the game's ",
            st.nearWrittenOk ? st.nearWritten.v[0] : (st.nearBaseOk ? st.nearBase.v[0] : -1.0f), acFov,
            static_cast<unsigned long long>(g_acHeld.exchange(0, std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_acLost.exchange(0, std::memory_order_relaxed)));
    }
    // --- end AC eyes ---
    if (haveHead) {
        Log("cam: head from its start: pos=(%.3f,%.3f,%.3f) m, rotation q=(%.3f,%.3f,%.3f,%.3f) (game axes)",
            head.pos.x, head.pos.y, head.pos.z, head.q.x, head.q.y, head.q.z, head.q.w);
    }
    if (g_stereoOn.load(std::memory_order_relaxed)) {
        uint64_t left = 0, right = 0, kept = 0, noPose = 0;
        stereo::RenderFrustum f;
        float gameAspect = 0;
        {
            CamLock lock;
            left = g_eyeFrames[0];
            right = g_eyeFrames[1];
            kept = g_keptFrames;
            noPose = g_stereoNoPose;
            g_eyeFrames[0] = g_eyeFrames[1] = g_keptFrames = g_stereoNoPose = 0;
            f = g_frustum;
            gameAspect = g_gameAspect;
        }
        Log("cam: stereo: frames written left %llu, right %llu; the game's camera kept in %llu (no pose %llu); lens "
            "fovY %.4f rad (%.1f deg) aspect %.4f (the game's own %.4f); lag %d",
            static_cast<unsigned long long>(left), static_cast<unsigned long long>(right),
            static_cast<unsigned long long>(kept), static_cast<unsigned long long>(noPose), f.fovY,
            f.fovY / stereo::kRad, f.aspect, gameAspect, g_lag.load(std::memory_order_relaxed));
    }
}

uint64_t ThreadCpu100ns(HANDLE thread) {
    FILETIME c, e, k, u;
    if (!thread || !GetThreadTimes(thread, &c, &e, &k, &u)) return 0;
    const uint64_t kk = (static_cast<uint64_t>(k.dwHighDateTime) << 32) | k.dwLowDateTime;
    const uint64_t uu = (static_cast<uint64_t>(u.dwHighDateTime) << 32) | u.dwLowDateTime;
    return kk + uu;
}

// A long gap between two camera writes of the game's: whether the watcher was in the way (run79), and whose window is in front.
void LogSlow() {
    CoreBook::Slow slow[std::size(g_slow)];
    uint32_t n = 0, missed = 0;
    {
        CamLock lock;
        n = g_slowCount;
        std::copy(g_slow, g_slow + n, slow);
        missed = g_slowMissed;
        g_slowCount = g_slowMissed = 0;
    }
    if (!n) return;
    DWORD process = 0;
    const HWND front = GetForegroundWindow();  // our own call: Windows' answer (platform/BackgroundFocus.cpp)
    if (front) GetWindowThreadProcessId(front, &process);
    char who[64];
    if (!front) std::snprintf(who, sizeof(who), "nobody's window");
    else if (process == GetCurrentProcessId()) std::snprintf(who, sizeof(who), "the game");
    else std::snprintf(who, sizeof(who), "another program's window (process %lu)", process);
    for (uint32_t i = 0; i < n; ++i) Log("cam: slow: %s; in front: %s", SlowText(slow[i]).c_str(), who);
    if (missed) Log("cam: slow: %u more", missed);
}

// The watcher only polls. Everything else it once did between polls (re-reading the switch files every 250 ms:
// four file opens; the state's log lines; the once-a-second lines) is on the keeper's thread: while the watcher
// did those it did not look at the cameras for 0.1 to 0.3 ms, and a game write in that time stayed the game's
// for as long (the camera guard's frames: docs/CAMERA-GUARD.md).
HANDLE g_watcherThread = nullptr;
std::atomic<bool> g_ownCores{false};  // the watcher is kept to processors no thread of the game's is tied to
std::atomic<uint64_t> g_polls{0};  // the watcher's passes since it started (one writer)

// Keeps the watcher to processors no other thread of the process is tied to (camwrite/OwnCores.h). Windows' own lists, on the keeper's
// thread: about 3 ms, the game waits for none of it.
void ChooseCores(bool wanted) {
    static uint64_t set = 0;  // what the watcher was given (0: any)
    static bool said = false;
    DWORD_PTR process = 0, system = 0;
    if (!g_watcherThread || !GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !process) return;
    const DWORD watcher = GetThreadId(g_watcherThread), pid = GetCurrentProcessId();
    GROUP_AFFINITY home{};
    GetThreadGroupAffinity(g_watcherThread, &home);
    std::vector<uint64_t> threads, cores;
    uint64_t own = 0;
    uint32_t tied = 0;
    if (wanted) {
        const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) return;
        THREADENTRY32 e{sizeof(e)};
        for (BOOL more = Thread32First(snap, &e); more; more = Thread32Next(snap, &e)) {
            if (e.th32OwnerProcessID != pid || e.th32ThreadID == watcher) continue;
            const HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID);
            if (!t) continue;
            GROUP_AFFINITY a{};
            if (GetThreadGroupAffinity(t, &a) && a.Group == home.Group) {
                threads.push_back(a.Mask);
                if ((a.Mask & process) != process) ++tied;
            }
            CloseHandle(t);
        }
        CloseHandle(snap);
        DWORD size = 0;
        GetLogicalProcessorInformation(nullptr, &size);
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(size / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1);
        size = static_cast<DWORD>(info.size() * sizeof(info[0]));
        if (GetLogicalProcessorInformation(info.data(), &size))
            for (size_t i = 0; i < size / sizeof(info[0]); ++i)
                if (info[i].Relationship == RelationProcessorCore) cores.push_back(info[i].ProcessorMask);
        own = OwnCores(process, threads, cores);
    }
    if (own != set) {
        if (!SetThreadAffinityMask(g_watcherThread, own ? static_cast<DWORD_PTR>(own) : process)) return;
        set = own;
        said = false;
    }
    g_ownCores.store(set != 0, std::memory_order_release);
    if (said) return;
    said = true;
    if (set)
        Log("cam: the watcher keeps to processors 0x%llX of 0x%llX: the game tied %u of its %zu threads to others, none to these; no naps in play",
            static_cast<unsigned long long>(set), static_cast<unsigned long long>(process), tied, threads.size());
    else
        Log("cam: the watcher may run on any processor (%s): it naps when a write is overdue",
            !wanted ? "`owncores off`" : tied ? "the game's threads are tied to every one of them" : "no thread of the game's is tied to one yet");
}

DWORD WINAPI Keeper(void*) {
    const exiting::ThreadScope scope("camera keeper");
    uint64_t lastCores = 0;
    uint64_t lastFiles = 0, lastSecond = GetTickCount64(), cpuAt = ThreadCpu100ns(g_watcherThread);
    uint64_t pollsAt = g_polls.load(std::memory_order_relaxed);
    int lastStatus = kStatusOk;
    bool lastNoHead = false;
    uint64_t lastFaults = 0, lastFreed = 0;
    int lastAcState = 0;  // AC eyes
    uint64_t lastAcLog = 0;
    uint32_t lastHeadRecentres = 0;  // Room scale
    while (!exiting::Leaving()) {
        Sleep(5);
        const uint64_t tick = GetTickCount64();
        if (tick - lastFiles >= 250) {
            lastFiles = tick;
            CheckFiles(false);
        }
        if (g_active.load(std::memory_order_acquire) && !exiting::Quiet() && (!lastCores || tick - lastCores >= 5000)) {
            lastCores = tick;
            bool wanted = false;
            {
                CamLock lock;
                wanted = g_settings.cfg.ownCores;
            }
            ChooseCores(wanted);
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
            else if (acState == 5)
                Log("cam: AC eyes: the AC has not moved %.0f m yet (the garage's never does; boost a little): the game's "
                    "camera is left alone",
                    acEyes::MoveArm::kArm);
            else if (acState == 3)
                Log("cam: AC eyes: the game camera is over %.0f m from the AC (a scene's camera?): the game's camera is "
                    "left alone",
                    acEyes::kInPlayRange);
            else if (acState == 6)
                Log("cam: AC eyes: the director gave the view to the game (its line says why): the game's camera is left alone");
            else if (lastAcState)
                Log("cam: AC eyes off (anchor camera)");
            lastAcState = acState;
        }
        // --- end AC eyes ---
        // --- Room scale: the runtime's recentre, once taken ---
        const uint32_t headRecentres = g_headRecentres.load(std::memory_order_relaxed);
        if (headRecentres != lastHeadRecentres) {
            Log("cam: the headset was recentred: the head's reference taken again in the new space (room scale): the "
                "view back at the eyes, facing the front");
            lastHeadRecentres = headRecentres;
        }
        // --- end Room scale ---
        const uint64_t faults = g_writeFaults.load(std::memory_order_relaxed);
        if (faults != lastFaults) {
            Log("cam: %llu write(s) FAULTED (the last at camera 0x%llX): skipped", static_cast<unsigned long long>(faults - lastFaults),
                static_cast<unsigned long long>(g_lastFault.load(std::memory_order_relaxed)));
            lastFaults = faults;
        }
        const uint64_t freed = g_writeFreed.load(std::memory_order_relaxed);
        if (freed != lastFreed) {
            Log("cam: %llu write(s) not done: the camera was freed between the look at it and the write",
                static_cast<unsigned long long>(freed - lastFreed));
            lastFreed = freed;
        }
        LogSlow();
        acpath::Tick();  // The camera's path: the notes since the last look, and the CSV
        if (!g_active.load(std::memory_order_acquire)) {
            lastSecond = tick;
            cpuAt = ThreadCpu100ns(g_watcherThread);
            pollsAt = g_polls.load(std::memory_order_relaxed);
            continue;
        }
        if (tick - lastSecond >= 1000) {
            const uint64_t cpu = ThreadCpu100ns(g_watcherThread);
            const uint64_t polls = g_polls.load(std::memory_order_relaxed);
            const double wallMs = static_cast<double>(tick - lastSecond);
            LogSecond(wallMs / 1000.0, static_cast<double>(cpu - cpuAt) / 100.0 / wallMs, polls - pollsAt);
            acpath::LogSecond();  // The camera's path: the `path:` line
            lastSecond = tick;
            cpuAt = cpu;
            pollsAt = polls;
        }
    }
    return 0;
}

DWORD WINAPI Watcher(void*) {
    const exiting::ThreadScope scope("camera");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // run39: preempted, it let the game's camera through
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */,
                                          TIMER_ALL_ACCESS);
    Log("cam: the watcher thread runs (priority highest; %s timer for its sleeps; it only polls: the files and the log "
        "are on a thread of their own)",
        timer ? "a high-resolution" : "no high-resolution");
    uint64_t polls = 0;
    double awayFrom = 0, awayTo = 0;  // the last time away from the core, for g_book
    bool wasOverdue = false;
    while (!exiting::Leaving()) {
        if (!g_active.load(std::memory_order_acquire) || exiting::Quiet()) {  // the game is closing: no more looks
            Sleep(50);
            continue;
        }
        // Poll: notices the game's writes always (the timing log), writes only with "timing thread".
        double sleepMs = 0;
        bool mayYield = false, nap = false;
        {
            CamLock lock;
            if (awayTo > 0) g_book.Away(awayFrom, awayTo, wasOverdue, GetCurrentProcessorNumber());
            awayTo = 0;
            ApplyLocked(kFromThread);
            const double now = Ms(Qpc());
            const bool window = g_settings.cfg.windowMs > 0;
            g_rest.OnOwnCores(g_ownCores.load(std::memory_order_acquire));
            sleepMs = window ? g_pacer.SleepMs(now, g_settings.cfg.windowMs) : g_settings.cfg.rest ? g_rest.SleepMs(now) : 0;
            if (sleepMs < 0.5) {
                sleepMs = g_rest.NapMs(now, g_settings.cfg.rest && !window);  // a write is overdue: with `rest off` too
                nap = sleepMs > 0;
            }
            wasOverdue = nap && g_pacer.lastMs >= 0 && now - g_pacer.lastMs >= g_rest.OverdueMs();
            g_restUntil.store(g_settings.cfg.rest ? g_rest.UntilMs() : 0, std::memory_order_relaxed);
            g_restShortest.store(g_rest.ShortestMs(), std::memory_order_relaxed);
            mayYield = MayYield(g_pacer.lastMs < 0 ? -1.0 : now - g_pacer.lastMs, g_rest.OverdueMs());
        }
        g_polls.store(++polls, std::memory_order_relaxed);
        if (sleepMs >= 0.5 && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>(sleepMs * 10000.0);
            if (nap) g_napping.store(true, std::memory_order_release);
            awayFrom = Ms(Qpc());
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
            awayTo = Ms(Qpc());
            if (nap) g_napping.store(false, std::memory_order_release);
        } else if (sleepMs >= 1.0) {
            Sleep(1);
        } else {
            // Spin; hand the core away only now and then (run39, 2026-12-22, the owner: "like the camera is going
            // back to default and then our mod rehooks it": with native stereo's load, a SwitchToThread every poll
            // gave the core away for whole time slices, and the render thread could take the game's camera before
            // ours replaced it). And only where a game write is least likely (camwrite/CamTiming.h MayYield): in
            // the 1 to 3 ms after this frame's cameras were written. Anywhere else a time slice given away is a time
            // the game's camera can sit in the slot. A write that is overdue: the naps above (WriteRest::NapMs).
            for (int i = 0; i < 32; ++i) YieldProcessor();
            if ((polls & 1023) == 0 && mayYield) SwitchToThread();
        }
    }
    return 0;
}

}  // namespace

bool Enabled() { return g_enabled.load(std::memory_order_relaxed); }

void Settle() {
    for (int i = 0; i < 20; ++i) {
        if (TryAcquireSRWLockExclusive(&g_camLock)) {
            ReleaseSRWLockExclusive(&g_camLock);
            return;
        }
        Sleep(1);
    }
}

void Start(bool vrScreen) {
    g_dir = ExeDir();
    const bool test = GetFileAttributesW((g_dir + kTestFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool head = switches::There(g_dir + kHeadFile);
    const bool stereoFile = GetFileAttributesW((g_dir + kStereoFile).c_str()) != INVALID_FILE_ATTRIBUTES ||
                            switches::There(g_dir + kNativeFile);
    if (!test && !head && !stereoFile) return;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerMs = static_cast<double>(f.QuadPart) / 1000.0;

    // The camera's addresses are 1.9.0.0's, at its fixed base (no ASLR).
    g_imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_imageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_imageBase + dos->e_lfanew);
    g_imageSize = nt->OptionalHeader.SizeOfImage;
    if (g_imageBase != 0x140000000ull || kCameraSlot + 8 > g_imageBase + g_imageSize) {
        Log("cam: %ls/%ls/%ls is there, but the exe is not the image the camera's addresses are for (0x%llX, size "
            "0x%llX): the camera write stays OFF",
            kTestFile, kHeadFile, kStereoFile, static_cast<unsigned long long>(g_imageBase),
            static_cast<unsigned long long>(g_imageSize));
        return;
    }
    if (HMODULE k = GetModuleHandleW(L"kernelbase.dll"))
        g_getThreadDescription = reinterpret_cast<PFN_GetThreadDescription>(GetProcAddress(k, "GetThreadDescription"));
    Log("cam: the camera write is ARMED (%ls %s, %ls %s, %ls %s; re-read every 250 ms): data writes into the camera "
        "objects only, nothing in the exe's code",
        kTestFile, test ? "there" : "absent", kHeadFile, head ? "there" : "absent", kStereoFile,
        stereoFile ? "there" : "absent");
    g_enabled.store(true, std::memory_order_release);
    camtrace::Start(g_dir);  // --- Cam trace: its own low-priority thread (rubiconvr_cam_trace.txt) ---
    CheckFiles(true);
    if (!vrScreen) {
        Log("cam: flat mode: the camera write hooks Present itself (frame timing)");
        presenthook::Install();
    }
    if (ID3D12CommandQueue* q = presenthook::Queue()) InstallEclHook(q);
    g_watcherThread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr);  // kept: the keeper reads its CPU time
    if (HANDLE t = CreateThread(nullptr, 0, Keeper, nullptr, 0, nullptr)) CloseHandle(t);
}

void OnSwapchain(ID3D12CommandQueue* queue) {
    if (!Enabled()) return;
    InstallEclHook(queue);
}

void OnPresent() {
    if (!g_enabled.load(std::memory_order_relaxed)) return;
    // The watcher naps: what the game wrote meanwhile still belongs to the frame that ends here.
    if (g_active.load(std::memory_order_acquire) && g_napping.load(std::memory_order_acquire) && Covered(kTimingPresent)) Apply(kFromPresent);
    g_presentSeq.fetch_add(1, std::memory_order_acq_rel);  // frame k begins: the watcher's writes now belong to it
    const int64_t now = Qpc();
    CloseFrame(now);
    g_gxSeen.store(false, std::memory_order_relaxed);
    g_mainSeen.store(false, std::memory_order_relaxed);
    if (!g_active.load(std::memory_order_acquire)) return;
    if (g_timing.load(std::memory_order_relaxed) & kTimingPresent) Apply(kFromPresent);
}

stereo::aer::Tag TagCurrentPresent() { return TagPresentBack(0); }

// --- Room scale ---
void RecentreHead(int64_t changeTime) {
    if (!g_enabled.load(std::memory_order_relaxed)) return;
    g_recentreTick.store(GetTickCount64(), std::memory_order_relaxed);
    g_recentreAt.store(changeTime > 0 ? changeTime : 1, std::memory_order_release);
}
// --- end Room scale ---

size_t CameraCandidates(CameraCandidate* out, size_t max) {
    AcquireSRWLockShared(&g_candLock);
    size_t n = 0;
    for (; n < g_candCount && n < max; ++n) out[n] = g_cand[(g_candNext + kCandidates - 1 - n) % kCandidates];
    ReleaseSRWLockShared(&g_candLock);
    return n;
}

stereo::aer::Tag TagPresentBack(int back) {
    stereo::aer::Tag tag;
    if (!g_enabled.load(std::memory_order_relaxed) || !g_stereoOn.load(std::memory_order_acquire)) return tag;
    const uint64_t now = g_presentSeq.load(std::memory_order_acquire);
    if (back < 0 || static_cast<uint64_t>(back) >= now) return tag;
    const uint64_t seq = now - static_cast<uint64_t>(back);
    AcquireSRWLockShared(&g_logLock);
    tag = stereo::aer::TagPresent(g_log, seq, g_lag.load(std::memory_order_relaxed));
    ReleaseSRWLockShared(&g_logLock);
    return tag;
}

stereo::aer::Tag TagOfFrame(uint64_t frame) {
    stereo::aer::Tag tag;
    if (!frame || !g_enabled.load(std::memory_order_relaxed) || !g_stereoOn.load(std::memory_order_acquire)) return tag;
    AcquireSRWLockShared(&g_logLock);
    tag = stereo::aer::TagPresent(g_log, frame, 0);
    ReleaseSRWLockShared(&g_logLock);
    if (tag.status != stereo::aer::TagStatus::Ok) tag.eye = stereo::aer::kNoEye;  // carried: another frame's
    return tag;
}

// --- Face-look ---
bool HeadReference(stereo::Pose* out, uint32_t* generation, float* refYaw) {
    RefPub r;
    if (!g_refPub.Read(&r) || !r.generation) return false;
    *out = r.ref;
    *generation = r.generation;
    *refYaw = r.yaw;
    return true;
}

void RequestRecenter() { g_recenter.store(true, std::memory_order_release); }

bool LastFacingYaw(float* out) {
    if (!g_haveFacing.load(std::memory_order_acquire)) return false;
    const uint32_t bits = g_facingBits.load(std::memory_order_relaxed);
    std::memcpy(out, &bits, 4);
    return true;
}

bool LastDrawnEye(DrawnEye* out) { return g_eyePub.Read(out); }

float AcEyeForward() { return g_acEyeForward.load(std::memory_order_relaxed); }

float EyeScale() { return g_eyeScale.load(std::memory_order_relaxed); }

bool HeadAtEyes() {
    return g_enabled.load(std::memory_order_relaxed) && g_active.load(std::memory_order_acquire) &&
           g_acState.load(std::memory_order_relaxed) == 1;
}

// One column of the director's table (director/Director.h): arms, aim, reloads, sword and turning.
bool AcEyesOn() { return HeadAtEyes() && director::Allows(director::Part::Arms); }

bool GameCameraQuiet() {
    const int64_t at = g_gameCamAt.load(std::memory_order_relaxed);
    return HeadAtEyes() && at && Ms(Qpc() - at) > 150.0;
}
// --- end Face-look ---

void OnExecuteCommandLists(ID3D12CommandQueue* queue) {
    if (!g_enabled.load(std::memory_order_relaxed) || !g_active.load(std::memory_order_relaxed)) return;
    if (IsGxThread()) {
        if (g_gxSeen.exchange(true, std::memory_order_relaxed)) return;
        vrik::OnRenderFirstList();  // --- VRIK: its `render` hook point (off: returns at once) ---
        const int64_t now = Qpc();
        longframe::Stamp(longframe::kRenderList, now);
        if (Covered(kTimingGx)) Apply(kFromGx);
        NoteMarker(true, now, HeldOurs());
        return;
    }
    if (queue != presenthook::Queue()) return;
    if (longframe::On() && !presenthook::InPresent()) longframe::Stamp(longframe::kFirstList);  // the game's; in the Present it is our own list
    if (g_mainSeen.exchange(true, std::memory_order_relaxed)) return;
    const int64_t now = Qpc();
    if (Covered(kTimingMain)) Apply(kFromMain);
    NoteMarker(false, now, HeldOurs());
}

}  // namespace rv::camwrite
