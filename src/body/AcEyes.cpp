// M3, the AC's eyes (body/AcEyes.h, docs/AC-EYES.md): the finder thread (the player, the walk, the
// skeletons, the placement search, the pose; body/BodyFind.h, BodyPlace.h), the anchor thread (one read
// per game frame, published for the camera write), and the body probe's log.
// Read-only: every access through the bridge's guarded memory (bridge/Memory.h); nothing is written.
//
// Threads and locks:
// - the finder (our thread) builds a Layout alone and swaps it in under g_lock (exclusive, a moment);
// - the anchor thread wakes on Kick() (the camera watcher saw the game's write) or every 50 ms, follows
//   the Layout under g_lock (shared) and publishes into g_snap (a sequence lock: no waiting);
// - the camera watcher only reads g_snap (Latest): no game memory and no lock on its path.
// The probe's file is written only by the finder.
#include "body/AcEyes.h"
#include "body/AcLayout.h"

#include <windows.h>
#include <share.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/BodyFind.h"
#include "body/BodyLock.h"
#include "body/BodyPlace.h"
#include "body/BodyTurn.h"
#include "body/BoostSteerLive.h"
#include "body/CamRig.h"
#include "body/HeadXf.h"
#include "body/LegEyes.h"
#include "body/Legs.h"
#include "body/LivePlace.h"
#include "body/LockOn.h"
#include "bridge/Bridge.h"
#include "bridge/LifeObjects.h"
#include "bridge/Objects.h"
#include "camwrite/FaceLook.h"
#include "comfort/TurningLive.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "common/Switches.h"
#include "platform/CleanExit.h"
#include "input/PadSnapshot.h"
#include "input/StickFrame.h"
#include "input/TurnInject.h"
#include "probe/MatrixScan.h"
#include "render/CamWrite.h"
#include "roomscale/RoomScaleLive.h"
#include "xr/GameEyeSource.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"
#include "xr/StereoPose.h"

namespace rv::acEyes {
namespace {

using namespace rv::body;

SRWLOCK g_lock = SRWLOCK_INIT;
Layout g_layout;  // g_lock
std::atomic<int> g_failStreak{0};
std::atomic<bool> g_rediscover{false};
std::atomic<bool> g_skeletonAgain{false};  // ReadSkeletonAgain
std::once_flag g_once;
bool g_probe = false;  // set before the threads start
FILE* g_probeLog = nullptr;
HANDLE g_kick = nullptr;

// The bone the camera write asks for (its watcher sets it; the anchor thread reads it).
SRWLOCK g_boneLock = SRWLOCK_INIT;
char g_bone[32] = {};

// The newest anchor, for the watcher.
struct Snap {
    uint64_t tick = 0;  // GetTickCount64 of the read
    uint32_t valid = 0;
    uint32_t kick = 0;  // the newest Kick() this read came after (KickAndWait)
    const char* why = "";
    Anchor anchor;
};
NewestBox<Snap> g_snap;  // a reader always finds a whole one (common/NewestBox.h): no missed reads
std::atomic<int> g_source{0};  // the head file's `source` word (headxf::Source)
std::atomic<uint32_t> g_kickSeq{0};
std::atomic<int64_t> g_kickQpc{0};  // when: the camera write a read comes after (body/LivePlace.h Travel)

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

// The probe's log: the finder's thread only. The format is checked like Log's (tools/check_formats.ps1).
void PLog(_Printf_format_string_ const char* fmt, ...) {
    if (!g_probeLog) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_probeLog, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    std::vfprintf(g_probeLog, fmt, a);
    va_end(a);
    std::fputc('\n', g_probeLog);
    std::fflush(g_probeLog);
}

uint32_t Rva(uint64_t a) {
    const auto& img = bridge::Mem().Image();
    return img.Inside(static_cast<uintptr_t>(a)) ? static_cast<uint32_t>(a - img.base) : 0;
}

// The game camera (cams 1, 0, 3), only when it is a live one (rigid, not the identity: run12 read zeros
// while the garage loaded); `fovY` its vertical FOV (0 when unreadable).
bool GameCamera(camwrite::CamPose* out, float* fovY = nullptr) {
    if (!bridge::Has(bridge::Feature::CameraRead)) return false;
    const bridge::CameraManager mgr = bridge::CameraManager::Find(bridge::Mem(), bridge::Table());
    for (size_t i : {size_t{1}, size_t{0}, size_t{3}}) {
        camwrite::CamMatrix m;
        const bridge::Camera cam = mgr.At(i);
        if (cam.World(m.f) && camwrite::IsLiveCamera(m)) {
            *out = camwrite::FromMatrix(m);
            if (fovY && !cam.FovY(fovY)) *fovY = 0;
            return true;
        }
    }
    return false;
}

// The AC skeleton whose rest pose places the eyes until the AC's own pose is found: an AC's own copy of a skeleton
// ("..._CSSkeleton"), else the first that is not a base character's rig (c0000, c0001), else the first. The others are the
// game's stock for every kind of legs (runs 30 to 56 began with a tank's, head 6.84 m up, on two legs).
const Skeleton& RestSkeleton(const std::vector<FoundSkeleton>& skels, const std::vector<int>& ac) {
    for (int i : ac)
        if (skels[i].skeleton.name.find("_CSSkeleton") != std::string::npos) return skels[i].skeleton;
    for (int i : ac)
        if (!BaseCharacterRig(skels[i].skeleton.name.c_str())) return skels[i].skeleton;
    return skels[ac[0]].skeleton;
}

std::unordered_map<uint64_t, std::string> g_classes;  // the finder's thread

const std::string& ClassOf(uint64_t vt) {
    auto it = g_classes.find(vt);
    if (it != g_classes.end()) return it->second;
    return g_classes[vt] = RttiName(bridge::Mem(), vt);
}

// Havok's resources (RTTI "hk..."): the walk goes into them, not out of them, except the animated
// skeleton (an instance). The game's own classes have no RTTI [live, run12].
bool HavokLeaf(uint64_t vt, uint64_t skeletonVt) {
    if (vt == skeletonVt) return true;
    const std::string& c = ClassOf(vt);
    return c.compare(0, 2, "hk") == 0 && c != "hkaAnimatedSkeleton";
}

// ---- The probe's once-per-player logs ------------------------------------------------------------------

void LogWalk(const WalkResult& w) {
    int lines = 0, vt = 0;
    for (size_t i = 0; i < w.nodes.size(); ++i) {
        const WalkNode& n = w.nodes[i];
        if (!n.vtable) continue;
        ++vt;
        const std::string& cls = ClassOf(n.vtable);
        if (n.depth > 2 && cls.empty()) continue;
        if (++lines > 800) continue;
        const std::string name = DebugName(bridge::Mem(), n.addr);
        PLog("walk: d%u %s -> 0x%llX vt +0x%X %s%s%s", static_cast<unsigned>(n.depth), PathText(PathTo(w, static_cast<int>(i))).c_str(),
             static_cast<unsigned long long>(n.addr), Rva(n.vtable), cls.empty() ? "(no RTTI)" : cls.c_str(),
             name.empty() ? "" : " name=", name.c_str());
    }
    PLog("walk: %zu objects (%d with a vtable, %d logged)%s", w.nodes.size(), vt, lines > 800 ? 800 : lines,
         w.full ? "; STOPPED at the object limit" : "");
}

void LogBones(const Skeleton& s) {
    PLog("bones: %d in skeleton '%s' (arrays at +0x%X; reference pose %s)", s.Count(), s.name.c_str(), s.arraysAt,
         s.reference.empty() ? "unreadable" : "read");
    std::string line;
    for (int i = 0; i < s.Count(); ++i) {
        char part[96];
        std::snprintf(part, sizeof(part), "%s%d %s<%d", line.empty() ? "" : " | ", i, s.bones[i].c_str(), s.parents[i]);
        line += part;
        if ((i + 1) % 8 == 0 || i + 1 == s.Count()) {
            PLog("bones: %s", line.c_str());
            line.clear();
        }
    }
}

// VRIK-BODIES.md 6, step 6: objects whose debug name says they are a model (the game's classes have no
// RTTI): their +0x650 (m_mdlDmypolyPose) and +0x640 (m_drawPose) targets' rigid matrices.
void LogDummyPoints(const WalkResult& w) {
    int items = 0, looked = 0;
    std::vector<uint8_t> buf;
    for (size_t i = 0; i < w.nodes.size() && items < 12 && looked < 4000; ++i) {
        const WalkNode& n = w.nodes[i];
        if (!n.vtable || n.stopped) continue;
        ++looked;
        const std::string name = DebugName(bridge::Mem(), n.addr);
        if (name.find("Model") == std::string::npos) continue;
        ++items;
        PLog("dummy: '%s' at %s (0x%llX)", name.c_str(), PathText(PathTo(w, static_cast<int>(i))).c_str(),
             static_cast<unsigned long long>(n.addr));
        for (uint32_t field : {0x650u, 0x640u}) {
            uint64_t p = 0;
            if (!bridge::Mem().Read(static_cast<uintptr_t>(n.addr + field), &p) || !PlausiblePointer(p)) continue;
            const size_t got = ReadNode(bridge::Mem(), p, 0x400, &buf);
            int rigid = 0;
            for (const auto& h : nsprobe::ScanBlob(buf.data(), got, 32)) {
                if (h.kind != nsprobe::MatKind::Rigid || ++rigid > 8) continue;
                const nsprobe::Vec3 t = nsprobe::Row3(h.rigid.rows, 3);
                PLog("dummy:   +0x%X -> 0x%llX +0x%X: rigid at (%.3f, %.3f, %.3f)", field, static_cast<unsigned long long>(p),
                     h.offset, t.x, t.y, t.z);
            }
        }
    }
    if (!items) PLog("dummy: no object named '...Model...' among the first %d walked objects with a vtable", looked);
}

// ---- Finding ----------------------------------------------------------------------------------------------

// No looking in the first seconds after a new player object: the load's camera moves (run22 chose a
// point 18 m below the camera during the load into the AC test).
constexpr int kSettleMs = 8000;

struct Finder {
    uint64_t player = 0;
    uint64_t playerSince = 0;
    bool detailed = false;          // the probe's detail logged for this player
    std::string lastWhy;
    int emptyLooks = 0;             // so many looks for this player object ended without an AC skeleton (LookAgainForAc)
    WalkResult skelWalk;            // 1: the skeletons (its own budget, the known paths first)
    WalkResult walk;                // 2: the player's objects (the placement search, the poses)
    std::vector<FoundSkeleton> skels;  // from skelWalk
    std::vector<int> acSkels;       // indexes of the AC skeletons (Neck + Pelvis)
    std::vector<NodePath> placePaths;  // the watched objects: their paths from the player
    std::vector<uint64_t> placeAddrs;  // ... and addresses
    PlaceSearch search;
    uint64_t searchStart = 0, lastProgress = 0;
    bool placed = false;
    bool saidGarage = false;
    TurnSearch turn;                // the AC's facing next to its position (BodyTurn.h)
    bool turnFound = false;
    uint64_t lastTurnLog = 0;
    int poseTries = 0;
    uint64_t lastPoseTry = 0;
};

std::atomic<uint32_t> g_layoutGen{0};  // --- VRIK (body/AcLayout.h): counts every published layout ---

legs::EyeFit g_fit;  // under g_lock: where the published layout's eyes are (body/LegEyes.h)

void Publish(const Layout& L) {
    // What it stands on (body/Legs.h), only from the skeleton of its own pose: until then it may be another AC's.
    legs::Found found;
    if (L.ok && L.hasPose) found = legs::Find(L.skeleton.bones, L.skeleton.name);
    const legs::EyeFit fit = FitOf(L);
    AcquireSRWLockExclusive(&g_lock);
    g_layout = L;
    g_fit = fit;
    legs::g_kind.store(static_cast<uint8_t>(found.kind), std::memory_order_relaxed);
    g_layoutGen.fetch_add(1, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_lock);
    g_failStreak.store(0, std::memory_order_relaxed);
    g_rediscover.store(false, std::memory_order_relaxed);
}

Layout Current() {
    AcquireSRWLockShared(&g_lock);
    Layout L = g_layout;
    ReleaseSRWLockShared(&g_lock);
    return L;
}

// One line in both logs, only when it differs from the last one.
void Fail(Finder& f, const std::string& why) {
    if (why != f.lastWhy) {
        Log("body: %s", why.c_str());
        PLog("find: %s", why.c_str());
        f.lastWhy = why;
    }
}

// The walks' budgets. run24: one 20000-object walk spent itself before the AC's rig (six steps in, under
// +0x10/+0x28), so the skeletons get their own walk, known paths first, ending once an AC skeleton is in.
WalkLimits SkeletonWalkLimits() {
    WalkLimits l;
    l.maxNodes = 80000;
    l.maxDepth = 7;
    return l;
}
WalkLimits HavokWalkLimits() {
    WalkLimits l;
    l.maxNodes = 20000;
    l.maxDepth = 4;
    l.plainDepth = 3;
    l.rootScan = 0x800;
    return l;
}

void AddWatched(Finder& f, const NodePath& path, uint64_t addr, uint8_t depth, bool preferred, std::vector<uint8_t>* buf) {
    const size_t got = ReadNode(bridge::Mem(), addr, kPlaceScan, buf);
    if (!got) return;
    f.search.AddObject(static_cast<int>(f.placePaths.size()), depth, buf->data(), got, preferred);
    f.placePaths.push_back(path);
    f.placeAddrs.push_back(addr);
}

// Havok's characters, found from the physics world (hknpWorld, by RTTI, wherever the player's walk met
// it): a walk of its own into Havok's objects, and one step past the signal slots naming a character.
// Paths are the world's path from the player, then the character's from the world.
size_t WatchHavokCharacters(Finder& f, std::vector<uint8_t>* buf) {
    Memory& m = bridge::Mem();
    const auto& t = bridge::Table();
    std::vector<uint64_t> worlds;
    size_t added = 0, walked = 0;
    bool full = false;
    for (size_t i = 0; i < f.walk.nodes.size() && worlds.size() < 2; ++i) {
        const WalkNode& n = f.walk.nodes[i];
        if (!n.vtable || n.stopped || ClassOf(n.vtable) != "hknpWorld") continue;
        if (std::find(worlds.begin(), worlds.end(), n.addr) != worlds.end()) continue;
        worlds.push_back(n.addr);
        const NodePath worldPath = PathTo(f.walk, static_cast<int>(i));
        WalkResult hw = Walk(m, n.addr, HavokWalkLimits(),
                             {t.Get(bridge::Addr::PlayerInsVtable), t.Get(bridge::Addr::WorldChrManVtable)}, nullptr);
        walked += hw.nodes.size();
        full |= hw.full;
        for (int c : AddHavokCharacters(m, &hw, [](uint64_t vt) { return ClassOf(vt); })) {
            NodePath p;
            if (!ConcatPath(worldPath, PathTo(hw, c), &p)) continue;
            const WalkNode& cn = hw.nodes[c];
            PLog("proxy: %s at %s (0x%llX)", ClassOf(cn.vtable).c_str(), PathText(p).c_str(), static_cast<unsigned long long>(cn.addr));
            AddWatched(f, p, cn.addr, static_cast<uint8_t>(p.steps), true, buf);
            ++added;
        }
    }
    PLog("proxy: %zu Havok character(s) from %zu physics world(s) (%zu objects walked inside%s)", added, worlds.size(), walked,
         full ? ", STOPPED at that walk's limit" : "");
    if (worlds.empty()) PLog("proxy: no hknpWorld met in the player's walk: no Havok characters this time");
    return added;
}

// The facing search, around the position in its object (0x100 either side).
void StartTurn(Finder& f, const Layout& L) {
    const uint32_t lo = L.posOff > 0x100 ? L.posOff - 0x100 : 0;
    f.turn.Start(lo, L.posOff + 0x100);
    f.turnFound = false;
    f.lastTurnLog = GetTickCount64();
    PLog("turn: watching %zu ways of storing the AC's facing around +0x%X: boost in a few directions", f.turn.Candidates(),
         L.posOff);
}

// One look for the facing search; publishes the facing when found.
void SampleTurn(Finder& f) {
    Memory& m = bridge::Mem();
    Layout L = Current();
    if (!L.ok || L.hasTurn) return;
    uint64_t owner = 0;
    if (!FollowPath(m, L.player, L.placeOwner, &owner)) return;
    const size_t size = L.posOff + 0x100 + 48;
    std::vector<uint8_t> bytes(size);
    if (!m.ReadBytes(static_cast<uintptr_t>(owner), bytes.data(), size)) return;
    float p[3];
    std::memcpy(p, bytes.data() + L.posOff, 12);
    f.turn.Sample(bytes.data(), size, V3{p[0], p[1], p[2]});
    TurnChoice t;
    const uint64_t now = GetTickCount64();
    if (!f.turn.Best(&t)) {
        if (g_probe && now - f.lastTurnLog >= 10000) {
            f.lastTurnLog = now;
            PLog("turn: %d heading looks, still looking", f.turn.Looks());
            for (const TurnChoice& c : f.turn.Top(5))
                PLog("turn:   %s at +0x%X (axis %u%s%s%s): %.1f deg off the heading on average, turned %.0f deg, %d looks%s",
                     TurnText(c.src.kind), c.src.off, static_cast<unsigned>(c.src.axis), c.src.negate ? ", negated" : "",
                     c.src.swap ? ", cos/sin" : "", c.src.negX ? ", x negated" : "", c.meanErrDeg, c.turnedDeg, c.samples,
                     c.qualified ? ", QUALIFIES" : "");
        }
        return;
    }
    L.hasTurn = true;
    L.turn = t.src;
    Publish(L);
    f.turnFound = true;
    Log("body: the AC's facing found: %s at +0x%X (axis %u%s%s%s), %.1f deg off its heading on average over %d looks, turned "
        "%.0f deg; %d way(s) qualified: the view turns with the AC (facing auto)",
        TurnText(t.src.kind), t.src.off, static_cast<unsigned>(t.src.axis), t.src.negate ? ", negated" : "",
        t.src.swap ? ", cos/sin" : "", t.src.negX ? ", x negated" : "", t.meanErrDeg, t.samples, t.turnedDeg, t.qualified);
    PLog("find: CHOSEN facing %s at +0x%X", TurnText(t.src.kind), t.src.off);
}

// The walks, the skeletons, then the placement search's objects. `detail`: the probe's walk, bones and
// arms (once per player object). Which step ran out is logged once per player object.
void StartSearch(Finder& f, const PlayerFind& pf, bool detail) {
    Memory& m = bridge::Mem();
    const auto& t = bridge::Table();
    const uint64_t playerVt = t.Get(bridge::Addr::PlayerInsVtable);
    const uint64_t wcmVt = t.Get(bridge::Addr::WorldChrManVtable);
    const uint64_t skelVt = t.Get(bridge::Addr::HkaSkeletonVtable);
    const uint64_t t0 = GetTickCount64();
    f.searchStart = f.lastProgress = t0;
    f.placed = false;
    f.poseTries = 0;
    f.search.Reset();
    f.placePaths.clear();
    f.placeAddrs.clear();
    PLog("find: player 0x%llX (WorldChrMan 0x%llX +0x%X%s)", static_cast<unsigned long long>(pf.player),
         static_cast<unsigned long long>(pf.wcm), pf.offset, pf.byScan ? ", FOUND BY SCAN, not at +0xA5A0" : "");
    const auto leaf = [skelVt](uint64_t vt) { return HavokLeaf(vt, skelVt); };

    // 0. Both at their known places: the AC's pose with its skeleton, and where it stands. Then there is nothing to walk for.
    Layout known;
    known.player = pf.player;
    const char* noPose = "";
    float pos[3];
    const bridge::Player player(&m, pf.player, playerVt);
    const bool placed = player.Position(pos), posed = SetKnownPose(m, skelVt, &known, &noPose);

    // 1. The skeletons.
    const auto enough = [&m, skelVt](uint64_t addr, uint64_t vt) {
        if (vt != skelVt) return false;
        Skeleton k;
        std::string why;
        return ParseSkeleton(m, addr, &k, &why) && k.IsAcBody();
    };
    f.skelWalk = placed && posed && !detail ? WalkResult{} : Walk(m, pf.player, SkeletonWalkLimits(), {playerVt, wcmVt}, leaf, KnownFirst(), enough);
    PLog("find: step 1, skeletons: %zu objects walked (known paths +0x10 +0x28 +0x320 first)%s", f.skelWalk.nodes.size(),
         placed && posed && !detail ? ", none needed: the AC's own is at its known place" :
         f.skelWalk.satisfied ? ", ended at the first AC skeleton"
                              : f.skelWalk.full ? ", RAN OUT at its object limit without an AC skeleton" : ", all walked");
    int failed = 0;
    std::string why;
    f.skels = FindSkeletons(m, f.skelWalk, skelVt, &failed, &why);
    f.acSkels.clear();
    for (size_t i = 0; i < f.skels.size(); ++i) {
        const Skeleton& k = f.skels[i].skeleton;
        const bool ac = k.IsAcBody();
        if (ac) f.acSkels.push_back(static_cast<int>(i));
        if (!detail) continue;
        const int head = AnchorBone(k, "");
        const std::vector<Xf> rest = RestModel(k);
        PLog("skeleton: at %s (0x%llX): '%s', %d bones%s; rest '%s' at (%.2f, %.2f, %.2f)",
             PathText(PathTo(f.skelWalk, f.skels[i].node)).c_str(), static_cast<unsigned long long>(k.address),
             k.name.c_str(), k.Count(), ac ? ", an AC skeleton (Neck + Pelvis)" : "", head >= 0 ? k.bones[head].c_str() : "-",
             head >= 0 && head < static_cast<int>(rest.size()) ? rest[head].t.x : 0.0f,
             head >= 0 && head < static_cast<int>(rest.size()) ? rest[head].t.y : 0.0f,
             head >= 0 && head < static_cast<int>(rest.size()) ? rest[head].t.z : 0.0f);
    }
    if (f.acSkels.empty() && !(placed && posed)) {
        ++f.emptyLooks;
        char line[320];
        std::snprintf(line, sizeof(line),
                      "no AC skeleton (Neck + Pelvis) among %zu walked objects%s: %zu parsed, %d not%s%s%s; its model is probably still loading: looking again soon",
                      f.skelWalk.nodes.size(), f.skelWalk.full ? " (the skeleton walk RAN OUT)" : "", f.skels.size(), failed,
                      failed ? " (" : "", failed ? why.c_str() : "", failed ? ")" : "");
        Fail(f, line);
        return;
    }
    if (f.emptyLooks > 0) Log("body: the AC's skeleton is there now, %.1f s after its object", static_cast<double>(t0 - f.playerSince) / 1000);
    f.emptyLooks = 0;
    if (detail && !f.acSkels.empty()) LogBones(f.skels[f.acSkels[0]].skeleton);

    // 1b. The known place: PlayerIns +0x5F0 [live, run27]. Valid: the AC is placed now, no boost needed.
    f.turnFound = false;
    if (placed) {
        Layout L;
        L.ok = true;
        L.known = true;
        L.player = pf.player;
        L.playerVt = playerVt;
        if (!f.acSkels.empty()) {
            L.skeleton = RestSkeleton(f.skels, f.acSkels);
            L.restModel = RestModel(L.skeleton);
        }
        L.posOff = bridge::layout::kPlayerPosition;  // placeOwner: the player itself
        const bool own = SetKnownPose(m, skelVt, &L, &noPose);  // its own skeleton at once; else asked again each second (TryKnownPose)
        if (!own && f.acSkels.empty()) L.skeleton = known.skeleton, L.restModel = known.restModel;  // it moved between the two reads
        if (own)
            Log("body: the AC's moving pose found at its known place at once: skeleton '%s' %d bones, %s", L.skeleton.name.c_str(), L.skeleton.Count(),
                legs::KindText(legs::Find(L.skeleton.bones, L.skeleton.name).kind));
        Publish(L);
        f.placed = true;
        f.lastWhy.clear();
        StartTurn(f, L);
        Log("body: the AC's position from PlayerIns +0x%X (a known place): (%.2f, %.2f, %.2f); eyes from skeleton '%s' (%d "
            "bones); its facing is found once it boosts a little",
            bridge::layout::kPlayerPosition, pos[0], pos[1], pos[2], L.skeleton.name.c_str(), L.skeleton.Count());
        PLog("find: step 1b, the known place PlayerIns +0x%X: (%.2f, %.2f, %.2f): the placement search is skipped",
             bridge::layout::kPlayerPosition, pos[0], pos[1], pos[2]);
    } else {
        PLog("find: step 1b, the known place PlayerIns +0x%X is not a plausible position: searching by movement",
             bridge::layout::kPlayerPosition);
    }

    // 2. The player's objects, for the placement search and the poses (a budget of their own).
    f.walk = Walk(m, pf.player, WalkLimits{}, {playerVt, wcmVt}, leaf, KnownFirst());
    if (detail) LogWalk(f.walk);
    PLog("find: step 2, the player's objects: %zu walked%s", f.walk.nodes.size(), f.walk.full ? " (at its object limit)" : "");

    if (f.placed) return;  // the known place holds: no placement search

    // 3. Havok's characters through the physics world (preferred), then the player's objects.
    std::vector<uint8_t> buf;
    const size_t chars = WatchHavokCharacters(f, &buf);
    for (int node : PlaceObjects(f.walk))
        AddWatched(f, PathTo(f.walk, node), f.walk.nodes[node].addr, f.walk.nodes[node].depth, false, &buf);
    f.searchStart = f.lastProgress = GetTickCount64();
    PLog("find: step 3, watching %zu objects (%zu Havok characters; %zu positions) for the AC's placement, from %d s after "
         "the player appeared: boost 20 m or more for 3 s (steps 1-3 in %llu ms)",
         f.search.Objects(), chars, f.search.Slots(), kSettleMs / 1000, static_cast<unsigned long long>(GetTickCount64() - t0));
    Log("body: %zu AC skeleton(s) found; the AC's position is found once it moves (boost about 20 m)", f.acSkels.size());
}

void LogPlaceTop(const Finder& f, const char* what) {
    for (const PlaceChoice& c : f.search.Top(8)) {
        PLog("place: %s %s%s +0x%X: got %.1f m from where it started; in the camera's frame at (%.1f, %.1f, %.1f) "
             "(right, up, forward), wandering %.2f m; %.1f m from the camera on average; %d looks%s",
             what, f.search.ObjectAt(c.obj).preferred ? "(Havok character) " : "", PathText(f.placePaths[c.obj]).c_str(),
             c.off, c.extent, c.camLocal.x, c.camLocal.y, c.camLocal.z, c.spread, c.meanDist, c.samples,
             c.qualified ? ", QUALIFIES" : "");
    }
}

// One look for the placement search; publishes the layout when it has a choice. The camera is read
// just before and just after the objects; its pose is their midpoint (a look where it jumped is dropped).
void SamplePlacement(Finder& f, const PlayerFind& pf) {
    camwrite::CamPose before, after;
    float fov = 0;
    if (!GameCamera(&before, &fov)) return;
    // The garage's camera: never look for the AC there (run17, 22d8e1f: its camera moves, the AC not).
    if (GarageFov(fov)) {
        if (!f.saidGarage) PLog("place: the game camera has the garage's FOV (%.5f): not looking for the AC here", fov);
        f.saidGarage = true;
        return;
    }
    f.saidGarage = false;
    Memory& m = bridge::Mem();
    std::vector<std::vector<uint8_t>> bytes(f.placeAddrs.size());
    std::vector<const uint8_t*> ptrs(f.placeAddrs.size(), nullptr);
    for (size_t i = 0; i < f.placeAddrs.size(); ++i) {
        const auto& o = f.search.ObjectAt(static_cast<int>(i));
        if (o.dead) continue;
        bytes[i].resize(o.size);
        if (m.ReadBytes(static_cast<uintptr_t>(f.placeAddrs[i]), bytes[i].data(), o.size)) ptrs[i] = bytes[i].data();
    }
    if (!GameCamera(&after) || camwrite::Len(after.pos - before.pos) > 3.0f) return;
    camwrite::CamPose cam = after;
    cam.pos = (before.pos + after.pos) * 0.5f;
    f.search.Sample(cam, ptrs);
    const uint64_t now = GetTickCount64();
    PlaceChoice c;
    if (!f.search.Best(&c)) {
        if (now - f.lastProgress >= 10000) {
            f.lastProgress = now;
            PLog("place: %d looks (%d camera cuts), still looking (no position has got 15 m from its start while staying "
                 "where a chase camera has the AC)",
                 f.search.Samples(), f.search.Cuts());
            LogPlaceTop(f, "candidate");
        }
        return;
    }
    Layout L;
    L.ok = true;
    L.player = pf.player;
    L.playerVt = bridge::Table().Get(bridge::Addr::PlayerInsVtable);
    L.skeleton = RestSkeleton(f.skels, f.acSkels);
    L.restModel = RestModel(L.skeleton);
    L.placeOwner = f.placePaths[c.obj];
    L.posOff = c.off;
    L.rot = c.rot;
    L.rotOff = c.rotOff;
    Publish(L);
    f.placed = true;
    f.lastWhy.clear();
    if (L.rot == RotKind::None) StartTurn(f, L);
    else f.turnFound = true;
    LogPlaceTop(f, "candidate");
    const int head = AnchorBone(L.skeleton, "");
    Log("body: the AC found: its position at %s%s +0x%X (got %.0f m from where it started while staying at (%.1f, %.1f, "
        "%.1f) in the camera's frame, wandering %.2f m, over %d looks; %d of %zu positions qualified); its turn: %s; eyes "
        "from skeleton '%s' (%d bones), rest '%s' %.2f m up",
        f.search.ObjectAt(c.obj).preferred ? "(a Havok character) " : "", PathText(L.placeOwner).c_str(), L.posOff, c.extent,
        c.camLocal.x, c.camLocal.y, c.camLocal.z, c.spread, c.samples, c.qualified, f.search.Slots(), RotText(L.rot),
        L.skeleton.name.c_str(), L.skeleton.Count(), head >= 0 ? L.skeleton.bones[head].c_str() : "-",
        head >= 0 ? L.restModel[head].t.y : 0.0f);
    PLog("find: CHOSEN placement %s +0x%X, turn %s at +0x%X", PathText(L.placeOwner).c_str(), L.posOff, RotText(L.rot), L.rotOff);
}

// The moving pose: tried every 5 s, six times, once the placement is known; in both walks.
// The pose at its known place, asked for each second until it is there (a handful of reads).
void TryKnownPose(Finder& f, uint64_t now) {
    static uint64_t last = 0;
    static std::string said;
    if (now - last < 1000) return;
    last = now;
    Layout L = Current();
    if (!L.ok || L.hasPose) return;
    const char* why = "";
    if (SetKnownPose(bridge::Mem(), bridge::Table().Get(bridge::Addr::HkaSkeletonVtable), &L, &why)) {
        Publish(L);
        said.clear();
        Log("body: the AC's moving pose found at its known place: %s +0x%X, skeleton '%s' %d bones, %s", PathText(L.poseOwner).c_str(),
            L.arrayOff, L.skeleton.name.c_str(), L.skeleton.Count(), legs::KindText(legs::Find(L.skeleton.bones, L.skeleton.name).kind));
        return;
    }
    if (said != why) {
        said = why;
        Log("body: the AC's moving pose is not at its known place yet: %s (asked again each second)", why);
    }
    (void)f;
}

// Asked for by the arms: the skeleton at the known place is another one now. Not there any more: the whole search again.
void SkeletonAgain() {
    if (!g_skeletonAgain.exchange(false, std::memory_order_relaxed)) return;
    Layout L = Current();
    if (!L.ok || !L.hasPose) return;
    const char* why = "";
    if (SetKnownPose(bridge::Mem(), bridge::Table().Get(bridge::Addr::HkaSkeletonVtable), &L, &why)) {
        Publish(L);
        Log("body: the AC's skeleton was read again: '%s', %d bones", L.skeleton.name.c_str(), L.skeleton.Count());
    } else {
        Log("body: the AC's skeleton is not at its known place any more (%s): finding the AC again", why);
        g_rediscover.store(true, std::memory_order_relaxed);
    }
}

void TryPose(Finder& f, bool detail) {
    Memory& m = bridge::Mem();
    Layout L = Current();
    if (!L.ok || L.hasPose) return;
    Placement place;
    if (ReadPlace(m, L, &place) != ReadFail::None) return;
    std::vector<const Skeleton*> skels;
    for (int i : f.acSkels)
        if (!BaseCharacterRig(f.skels[i].skeleton.name.c_str())) skels.push_back(&f.skels[i].skeleton);
    if (skels.empty()) return;
    const WalkLimits limits;
    const uint64_t skelVt = bridge::Table().Get(bridge::Addr::HkaSkeletonVtable);
    const WalkResult* walks[2] = {&f.skelWalk, &f.walk};
    std::vector<PoseCandidate> poses;
    for (int w = 0; w < 2; ++w) {
        for (PoseCandidate c : FindPoses(m, *walks[w], limits, skels, skelVt, place.pos)) {
            c.walkId = w;
            poses.push_back(c);
        }
    }
    std::vector<std::vector<Xf>> first(poses.size());
    for (size_t i = 0; i < poses.size(); ++i)
        ReadBones(m, poses[i].data, skels[poses[i].skel]->Count(), poses[i].rep, &first[i]);
    Sleep(300);
    for (size_t i = 0; i < poses.size(); ++i) {
        std::vector<Xf> again;
        poses[i].moved = ReadBones(m, poses[i].data, skels[poses[i].skel]->Count(), poses[i].rep, &again) &&
                         PoseMoved(first[i], again);
    }
    std::stable_sort(poses.begin(), poses.end(), [](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b); });
    PLog("pose: try %d: %zu candidate buffer(s), the AC at (%.2f, %.2f, %.2f)", f.poseTries, poses.size(), place.pos.x,
         place.pos.y, place.pos.z);
    for (const auto& c : poses) {
        if (!detail) break;
        PLog("pose: at %s +0x%X -> 0x%llX: skeleton %d bones, %s, %s (%d/%d at rest length, %d/%d at rest offset), %s, pelvis "
             "(%.2f, %.2f, %.2f)%s",
             PathText(PathTo(*walks[c.walkId], c.node)).c_str(), c.off, static_cast<unsigned long long>(c.data),
             skels[c.skel]->Count(), RepText(c.rep), SpaceText(c.fit.space), c.fit.hierOk, c.fit.checked, c.fit.localOk,
             c.fit.checked, FrameText(c.frame), c.pelvis.x, c.pelvis.y, c.pelvis.z, c.moved ? ", MOVING" : ", still");
    }
    if (poses.empty() || !poses[0].Usable()) return;
    const PoseCandidate& best = poses[0];
    SetPose(&L, *walks[best.walkId], *skels[best.skel], best);
    Publish(L);
    Log("body: the AC's moving pose found: %s +0x%X (%s, %s, %s), skeleton '%s' %d bones: the eyes follow its animation",
        PathText(L.poseOwner).c_str(), L.arrayOff, RepText(L.rep), SpaceText(L.space), FrameText(L.frame),
        L.skeleton.name.c_str(), L.skeleton.Count());
    PLog("find: CHOSEN pose %s +0x%X", PathText(L.poseOwner).c_str(), L.arrayOff);
}

// Each second in the probe: the bones in the world next to the camera, the AC's position and yaw.
void LogSecond() {
    static const char* kBones[] = {"Pelvis", "Spine1", "Neck", "Head", "L_ArmJoint", "R_ArmJoint", "L_Hand", "R_Hand"};
    const Layout L = Current();
    if (!L.ok) return;
    camwrite::CamPose cam;
    const bool haveCam = GameCamera(&cam);
    std::string line;
    AnchorRead a;
    for (const char* name : kBones) {
        const int i = L.skeleton.Find(name);
        if (i < 0) continue;
        const ReadFail r = ReadAnchor(bridge::Mem(), L, i, &a, true);  // the moving pose when found, as the line says
        char part[96];
        if (r == ReadFail::None)
            std::snprintf(part, sizeof(part), " %s=(%.2f,%.2f,%.2f)", name, a.bone.x, a.bone.y, a.bone.z);
        else
            std::snprintf(part, sizeof(part), " %s=FAILED(%s)", name, ReadFailText(r));
        line += part;
    }
    PLog("bones (%s):%s | AC at (%.2f,%.2f,%.2f) | camera (%.2f,%.2f,%.2f)%s, %.2f m from the AC", L.hasPose ? "moving pose" : "rest pose",
         line.c_str(), a.acPos.x, a.acPos.y, a.acPos.z, cam.pos.x, cam.pos.y, cam.pos.z, haveCam ? "" : " (no live camera)",
         haveCam ? camwrite::Len(cam.pos - a.acPos) : -1.0f);
    if (a.hasRot && haveCam)
        PLog("yaw: the AC %.1f deg, the camera %.1f deg, difference %.1f deg", YawDeg(a.bodyFwd), YawDeg(cam.fwd),
             YawDiffDeg(YawDeg(a.bodyFwd), YawDeg(cam.fwd)));
}

// The menu flag hunt (AC-EYES.md 3b): CSMenuMan's first 0x800 bytes each second; a 4-byte word that was
// steady for 3 looks and then changed is logged (counters and timers change every look and are not).
void LogMenuFlips() {
    static std::vector<uint32_t> last;
    static std::vector<int> steady;
    if (!bridge::Has(bridge::Feature::MenuRead)) return;
    uint64_t obj = 0;
    if (!bridge::Mem().Read(bridge::Address(bridge::Addr::CSMenuMan), &obj) || !PlausiblePointer(obj)) return;
    std::vector<uint32_t> now(0x800 / 4);
    if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(obj), now.data(), 0x800)) return;
    if (last.size() != now.size()) {
        last = now;
        steady.assign(now.size(), 0);
        PLog("menu: watching CSMenuMan 0x%llX's first 0x800 bytes for flags that flip", static_cast<unsigned long long>(obj));
        return;
    }
    std::string line;
    int n = 0;
    for (size_t i = 0; i < now.size(); ++i) {
        if (now[i] == last[i]) {
            ++steady[i];
            continue;
        }
        if (steady[i] >= 3 && n < 16) {
            char part[48];
            std::snprintf(part, sizeof(part), " +0x%zX %X->%X", i * 4, last[i], now[i]);
            line += part;
            ++n;
        }
        steady[i] = 0;
    }
    last = now;
    if (n) PLog("menu: flips:%s", line.c_str());
}

DWORD WINAPI FinderThread(void*) {
    const exiting::ThreadScope scope("AC finder");
    Finder f;
    bool saidOff = false;
    uint64_t lastSecond = 0;
    while (!exiting::Leaving()) {
        if (!bridge::Started()) {
            Sleep(250);
            continue;
        }
        if (!bridge::Has(bridge::Feature::BodyRead)) {
            if (!saidOff) {
                Log("body: the bridge's body read is OFF (rubiconvr_bridge_status.txt says why): no AC eyes, no body probe");
                PLog("find: the bridge's body read is OFF: nothing to do");
                saidOff = true;
            }
            cleanexit::Pause(5000);
            continue;
        }
        const uint64_t now = GetTickCount64();
        if (g_probe && now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond();
            LogMenuFlips();
        }
        const PlayerFind pf = FindPlayer(bridge::Mem(), bridge::Table());
        if (!pf.ok()) {
            if (f.player) {
                Publish(Layout{});
                f.player = 0;
            }
            Fail(f, std::string("no player: ") + pf.why);
            cleanexit::Pause(1000);
            continue;
        }
        const bool newPlayer = pf.player != f.player;
        const bool again = g_rediscover.exchange(false, std::memory_order_relaxed);
        const bool stale = !f.placed && now - f.searchStart >= 120000;  // two minutes without a choice: walk again
        // Its model was not loaded yet at the last look: again as soon as it is there.
        bool loaded = false;
        if (!newPlayer && !f.placed && f.emptyLooks > 0) {
            Layout probe;
            probe.player = pf.player;
            const char* why = "";
            float at[3];
            const bool ready = bridge::Player(&bridge::Mem(), pf.player, bridge::Table().Get(bridge::Addr::PlayerInsVtable)).Position(at) &&
                               SetKnownPose(bridge::Mem(), bridge::Table().Get(bridge::Addr::HkaSkeletonVtable), &probe, &why);
            loaded = LookAgainForAc(ready, f.emptyLooks, now, f.searchStart);
        }
        if (newPlayer || again || stale || loaded) {
            Publish(Layout{});
            if (newPlayer) {
                PLog("find: ---- a new player object (a new sortie, the garage, a load) ----");
                f.detailed = false;
                f.playerSince = now;
                f.emptyLooks = 0;
            }
            if (again) PLog("find: the frame reads kept failing: finding again");
            if (stale) {
                LogPlaceTop(f, "unqualified");
                PLog("find: no placement in two minutes: walking again");
            }
            f.player = pf.player;
            StartSearch(f, pf, g_probe && !f.detailed);
            f.detailed = true;
        } else {
            if (!f.acSkels.empty() && !f.placed && now - f.playerSince >= static_cast<uint64_t>(kSettleMs)) SamplePlacement(f, pf);
            if (f.placed && !f.turnFound) SampleTurn(f);
            if (f.placed) TryKnownPose(f, now);
            SkeletonAgain();
            if (f.placed && f.poseTries < 6 && now - f.lastPoseTry >= 5000) {
                f.lastPoseTry = now;
                TryPose(f, g_probe && f.poseTries == 0);
                ++f.poseTries;
                if (f.poseTries == 1 && g_probe) LogDummyPoints(f.walk);
            }
        }
        Sleep(250);
    }
    return 0;
}

// ---- Live facing (rubiconvr_facing.txt; tuned live with the owner in the headset, 2026-12-22) ------------
// Which yaw the view's forward takes and an offset in degrees, re-read four times a second:
//   source physics|chrcam|camrot|camera   (physics: the physics module's +Z; chrcam: ChrCam's own camera
//                                          (+0x10), the heading the right stick sets; camrot: its follow
//                                          camera's m_camRot.y (+0x130 +0x1E4); camera: the game camera's)
//   offset <deg>                          (added, + turns the view right... as the game's yaw goes)
//   flip                                  (the source + 180)
// One `facing live:` line a second with every source's yaw, so the right one can be read off.
enum class FaceSrc : uint8_t { Physics, ChrCam, CamRot, Camera };
// Without the file: the setting verified live in the headset (2026-12-22): source camrot, flipped, offset 0.
// A file there starts from physics, not flipped, offset 0 (as before) and sets what it names.
struct FaceTune {
    FaceSrc src = FaceSrc::CamRot;
    float offsetDeg = 0;
    bool flip = false;
};
FaceTune g_tune;  // the anchor thread only
const char* FaceSrcText(FaceSrc s) {
    switch (s) {
        case FaceSrc::Physics: return "physics";
        case FaceSrc::ChrCam: return "chrcam";
        case FaceSrc::CamRot: return "camrot";
        case FaceSrc::Camera: return "camera";
    }
    return "?";
}

void PollFaceTune() {
    static uint64_t lastCheck = 0;
    static FILETIME lastWrite{};
    static bool had = false;
    const uint64_t now = GetTickCount64();
    if (now - lastCheck < 250) return;
    lastCheck = now;
    const std::wstring path = ExeDir() + L"rubiconvr_facing.txt";
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    const bool there = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) != 0;
    if (!there) {
        if (had) {
            g_tune = FaceTune{};
            Log("facing live: rubiconvr_facing.txt is gone: the default (source camrot, flipped, offset 0)");
        }
        had = false;
        return;
    }
    if (had && CompareFileTime(&fa.ftLastWriteTime, &lastWrite) == 0) return;
    had = true;
    lastWrite = fa.ftLastWriteTime;
    FaceTune t{FaceSrc::Physics, 0, false};  // a file starts from physics, not flipped: its words say the rest
    if (FILE* f = _wfopen(path.c_str(), L"r")) {
        char line[128];
        while (std::fgets(line, sizeof(line), f)) {
            char w[32] = {}, v[32] = {};
            const int n = std::sscanf(line, "%31s %31s", w, v);
            if (n < 1 || w[0] == '#') continue;
            if (!std::strcmp(w, "source") && n == 2) {
                if (!std::strcmp(v, "physics")) t.src = FaceSrc::Physics;
                else if (!std::strcmp(v, "chrcam")) t.src = FaceSrc::ChrCam;
                else if (!std::strcmp(v, "camrot")) t.src = FaceSrc::CamRot;
                else if (!std::strcmp(v, "camera")) t.src = FaceSrc::Camera;
            } else if (!std::strcmp(w, "offset") && n == 2) {
                const float d = static_cast<float>(std::atof(v));
                if (std::isfinite(d) && std::fabs(d) <= 360.0f) t.offsetDeg = d;
            } else if (!std::strcmp(w, "flip")) {
                t.flip = true;
            }
        }
        std::fclose(f);
    }
    g_tune = t;
    Log("facing live: source %s, offset %+.1f deg%s", FaceSrcText(t.src), t.offsetDeg, t.flip ? ", flipped" : "");
}

V3 YawToFwd(float deg) {
    const float r = deg * 0.017453292f;
    return V3{std::sin(r), 0, std::cos(r)};
}
float FwdYaw(V3 f) { return std::atan2(f.x, f.z) * 57.29578f; }

// ---- Body lock and auto-rotate (body/BodyLock.h, docs/BODY-LOCK.md; rubiconvr_body_lock.txt, re-read live) ---
// On the anchor thread, once per read of m_camRot: the view keeps its own yaw base, and when the head is
// over `threshold` degrees off the mech's front the mech is turned toward it with the right stick
// (input/TurnInject.h; the input hooks add it to what the game reads). Nothing is written to the game.
bodylock::Config g_blCfg;
bodylock::Controller g_bl;
std::string g_blText;
bool g_blHadFile = false;
const char* g_blWhy = nullptr;  // why it waits, as last logged
bodylock::State g_blState = bodylock::State::Waiting;
float g_blHeadRad = 0, g_blStick = 0, g_blMech = 0;
uint32_t g_blServed = 0, g_blTurned = 0;

// --- Lock-on (body/LockOn.h, docs/LOCK-ON.md): what this tick read about the target and the AC's place. ---
struct LockReads {
    bool frameOk = false;  // m_camRot.y was read: the yaw the game's left stick moves along, degrees
    float frame = 0;
    bool flagOk = false, flag = false;  // the follow camera's +0x5AA
    int32_t targetId = -1;              // its +0x5A0
    bool physOk = false;
    V3 phys;                            // the AC's feet
    lockon::PlaceOut place;             // the AC's place and the target's
    uint64_t chrCam = 0;
    bool camOk = false;                 // the rig's own camera looks ...
    V3 camFwd;                          // ... this way (body/BoostSteerLive.h)
};
lockon::AcPlace g_place;
lockon::SteerWatch g_steer;
lockon::StillWatch g_still;
lockon::Steer g_steerWas = lockon::Steer::None;
bool g_stillWas = false, g_targetWas = false;
// --- end Lock-on ---

std::atomic<bool> g_blOn{false};  // for TurnsAfterHead
std::atomic<float> g_blStart{15}, g_blDone{3};
void TellBodyLock() {
    g_blStart.store(g_blCfg.threshold, std::memory_order_relaxed);
    g_blDone.store(g_blCfg.release, std::memory_order_relaxed);
    g_blOn.store(g_blCfg.on, std::memory_order_release);
}

void PollBodyLock(uint64_t now) {
    static uint64_t lastCheck = 0;
    if (now - lastCheck < 250) return;
    lastCheck = now;
    std::string text;
    const bool has = switches::Read(ExeDir() + bodylock::kFile, &text);
    if (has == g_blHadFile && text == g_blText) return;
    g_blHadFile = has;
    g_blText = text;
    if (!has) {
        g_blCfg = bodylock::Config{};
        TellBodyLock();
        Log("turn: %ls is gone: body lock OFF (the view turns from the mech's front again)", bodylock::kFile);
        return;
    }
    const bodylock::ConfigParse p = bodylock::ParseConfig(text);
    g_blCfg = p.config;
    TellBodyLock();
    Log("turn: %ls: %s%s%s", bodylock::kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str());
}

// Lock-on's changes, one line each (at most two a second: a target's box may come and go).
void LogLockChanges(uint64_t now, const LockReads& lr, lockon::Steer by, bool still) {
    static uint64_t lastSteer = 0, lastTarget = 0;
    if (by != g_steerWas && (lockon::Locked(by) || lockon::Locked(g_steerWas)) && now - lastSteer >= 500) {
        lastSteer = now;
        if (lockon::Locked(by)) {
            Log("lock: ON (%s): the view keeps its own base %.1f deg; the right stick turns it (%.0f deg/s) and is withheld from "
                "the game%s; the mech's front %.1f is the game's",
                lockon::SteerText(by), g_bl.base(), g_blCfg.turnRate, g_blCfg.flick ? " but for a flick" : "",
                bodylock::Wrap(g_blMech));
        } else {
            Log("lock: off: the view stays at %.1f deg, the head %+.1f deg off the mech's front; the auto-turn starts gently",
                g_bl.base(), g_bl.off());
        }
        g_steerWas = by;
    } else if (!lockon::Locked(by) && !lockon::Locked(g_steerWas)) {
        g_steerWas = by;
    }
    if (still != g_stillWas) {
        g_stillWas = still;
        Log(still ? "lock: the game stands still (its pause menu?): nothing injected, the left stick as pushed, the view's base "
                    "stays %.1f deg"
                  : "lock: the game goes on: the view's base still %.1f deg, the auto-turn starts gently",
            g_bl.base());
    }
    if (lr.place.target != g_targetWas && now - lastTarget >= 500) {
        lastTarget = now;
        g_targetWas = lr.place.target;
        if (g_targetWas) {
            Log("lock: a target: PlayerIns +0x5F0 is (%.1f, %.1f, %.1f), %.1f m from the AC at (%.1f, %.1f, %.1f): the camera "
                "stays at the AC",
                lr.place.at.x, lr.place.at.y, lr.place.at.z, lr.place.apart, lr.place.ac.x, lr.place.ac.y, lr.place.ac.z);
        } else {
            Log("lock: no target (PlayerIns +0x5F0 is the AC's own again)");
        }
    }
}

// One tick. `mechOk`/`mechDeg`: the mech's front from the follow camera's m_camRot (the live facing's camrot
// source). True when the view turns from *viewYawDeg (the lock's own base).
bool BodyLockTick(uint64_t now, bool mechOk, float mechDeg, const LockReads& lr, float* viewYawDeg) {
    const uint64_t chrCam = lr.chrCam;
    static int64_t lastQpc = 0;
    static double qpcPerSec = 0;
    static uint64_t lastLine = 0;
    if (qpcPerSec == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        qpcPerSec = static_cast<double>(f.QuadPart);
    }
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    const float dt = lastQpc ? static_cast<float>(static_cast<double>(q.QuadPart - lastQpc) / qpcPerSec) : 0.0f;
    lastQpc = q.QuadPart;

    bodylock::Inputs in;
    in.dt = dt;
    in.mech = mechDeg;
    const char* why = nullptr;
    padmap::XPad vrPad;  // the player's own sticks (for the log), at rest while the pad is not live
    if (g_blCfg.on) {
        int32_t mode = -1;
        padsnapshot::Published pad;
        if (!camwrite::AcEyesOn()) {
            why = "the head camera is not at the AC's eyes (garage, menu, scene, loading)";
        } else if (!mechOk) {
            why = "the facing is not the follow camera's m_camRot (rubiconvr_facing.txt: source camrot), or it was not read";
        } else if (!chrCam || !bridge::Mem().Read(static_cast<uintptr_t>(chrCam + bridge::layout::kChrCamMode), &mode) ||
                   mode != bridge::layout::kChrCamModeFollow) {
            why = "the camera rig is not in Follow (mode 0)";
        } else if (!xrinput::NewestPad(pad) || !padsnapshot::Live(pad, now, 250)) {
            // The VR controls not live (a hitch, no focus): no auto-turn, but the view keeps its base (run44,
            // 2026-12-22: at 21 frames a second the pad went stale, the lock re-engaged and the view jumped: the
            // owner's "camera gets pushed after an interval").
            in.active = true;
            in.stick = 0;
        } else {
            in.active = true;
            vrPad = pad.pad;
            in.stick = pad.pad.rx / 32767.0f;
            stereo::Pose ref;
            uint32_t refGen = 0;
            float refYaw = 0;
            stereo::HeadSnapshot snap;
            if (camwrite::HeadReference(&ref, &refGen, &refYaw) && xrstereo::ReadPose(&snap) && snap.valid) {
                g_blHeadRad = facelook::HeadLook(ref, snap.head, g_blHeadRad).yaw;
                in.haveHead = true;
                in.head = g_blHeadRad * 57.29578f;
            }
        }
    }
    // --- Lock-on: who turns the mech, whether the game stands still, and what the sticks do about it. ---
    static V3 lastPhys;
    static float lastFrame = 0;
    const bool acMoved = lr.physOk && camwrite::Len(lr.phys - lastPhys) > 1e-4f;
    const bool turnedNow = lr.frameOk && std::fabs(bodylock::Wrap(lr.frame - lastFrame)) > 1e-3f;
    lastPhys = lr.phys;
    lastFrame = lr.frame;
    const float bearing = lr.place.target ? lockon::Bearing(lr.place.ac, lr.place.at) : 0.0f;
    lockon::Steer by = lockon::Steer::None;
    if (in.active) {
        in.still = g_still.Tick(stereo::gameeyes::SceneStill(), (vrPad.buttons & padmap::kStart) != 0, acMoved || turnedNow, dt);
        in.moving = acMoved || !lr.physOk;
        in.align = (vrPad.buttons & padmap::kLeftThumb) != 0;
        in.haveFrame = lr.frameOk;
        in.frame = lr.frame;
        comfort::turning::Before(now, lockon::Locked(g_steer.by()), &in);  // --- Comfort: snap turns, the turning speed (docs/COMFORT.md) ---
        lockon::SteerIn si;
        si.flagOk = lr.flagOk;
        si.flag = lr.flag;
        si.mech = mechDeg;
        si.target = lr.place.target;
        si.bearing = bearing;
        si.stick = std::fabs(in.stick) > std::fabs(g_bl.inject()) ? in.stick : g_bl.inject();
        si.still = in.still;
        si.dt = dt;
        by = g_steer.Tick(si);
        in.locked = lockon::Locked(by);
        in.turning = by == lockon::Steer::Turning;
    } else {
        g_steer.Reset();
    }
    // --- end Lock-on ---
    bodylock::Outputs o = g_bl.Tick(g_blCfg, in);
    // A destroyed AC moves no more: the sticks are the failed mission's menu's. The view stays as it is.
    static bridge::LifeWatch life;
    const uint64_t player = bridge::Player::Find(bridge::Mem(), bridge::Table()).Address();
    const bool down = player && life.Look(player, bridge::ReadLife(bridge::Mem(), player)) == 1;
    if (bridge::g_playerDown.exchange(down, std::memory_order_relaxed) != down && down) Log("turn: the AC is destroyed: the sticks are the game's own again");
    if (down) o = bodylock::LetGo(o);
    comfort::turning::After(now, mechDeg, in, o, g_bl);  // --- Comfort ---
    turninject::Publish(o.inject, static_cast<uint32_t>(now));
    stickframe::PublishMove(o.move, static_cast<uint32_t>(now));
    stickframe::PublishHold(o.hold, o.pass, static_cast<uint32_t>(now));
    g_blStick = in.stick;
    g_blMech = mechDeg;
    if (g_blCfg.on) LogLockChanges(now, lr, by, in.still);

    const bodylock::State st = g_bl.state();
    if (g_blCfg.on && (st != g_blState || (st == bodylock::State::Waiting && why != g_blWhy))) {
        if (st == bodylock::State::Waiting) {
            Log("turn: waiting: %s", why ? why : "?");
        } else if (g_blState == bodylock::State::Waiting) {
            Log("turn: body lock ON: the view's base %.1f deg (the mech's front now), the head %+.1f deg; the mech turns "
                "when the head is over %.0f deg off its front, until within %.0f",
                g_bl.base(), g_bl.head(), g_blCfg.threshold, g_blCfg.release);
        }
        if (st == bodylock::State::Turning) {
            Log("turn: turning: head off body by %+.1f deg (over %.0f): stick %+.2f", g_bl.off(), g_blCfg.threshold,
                g_bl.inject());
        } else if (st == bodylock::State::Idle && g_blState == bodylock::State::Turning) {
            Log("turn: idle: head off body by %+.1f deg (%s)", g_bl.off(),
                std::fabs(in.stick) > bodylock::kPlayerStick ? "the player's stick took over"
                : !in.haveHead                               ? "no head pose"
                : g_bl.stalled()                             ? "the stick turns nothing: let go until something moves"
                : in.turning                                 ? "the mech turns by itself"
                                                             : "within the release angle");
        }
    }
    if (!g_blCfg.on && g_blState != bodylock::State::Waiting) Log("turn: off: the view turns from the mech's front again");
    g_blState = st;
    g_blWhy = st == bodylock::State::Waiting ? why : nullptr;

    if (g_blCfg.on && now - lastLine >= 1000) {
        lastLine = now;
        const bodylock::Second s = g_bl.EndSecond();
        const uint32_t served = turninject::Served();
        if (st == bodylock::State::Waiting) {
            Log("turn: head off body by %+.1f deg; injecting %+.2f; cam rate %+.1f deg/s; state waiting (%s)", 0.0, 0.0, 0.0,
                why ? why : "?");
        } else {
            Log("turn: head off body by %+.1f deg; injecting %+.2f; cam rate %+.1f deg/s; state %s (mech %.1f, view base "
                "%.1f, head %+.1f deg%s; player stick %+.2f; a full stick turns %+.0f deg/s, %s; sign %+d; the game read "
                "the turned stick %u times)",
                g_bl.off(), g_bl.inject(), s.Rate(), bodylock::StateText(st), bodylock::Wrap(g_blMech), g_bl.base(),
                g_bl.head(), g_bl.haveHead() ? "" : " (NO head pose)", g_blStick,
                g_bl.measured() ? g_bl.slope() : g_bl.FullRate(g_blCfg),
                g_blCfg.rate > 0 ? "given" : (g_bl.measured() ? "measured" : "assumed until a turn is measured"),
                g_bl.Sign(g_blCfg), served - g_blServed);
            // Lock-on's own line (docs/LOCK-ON.md 5).
            char target[96];
            if (lr.place.target) {
                std::snprintf(target, sizeof(target), "target %.1f m at %.1f deg", static_cast<double>(lr.place.apart),
                              static_cast<double>(bearing));
            } else {
                std::snprintf(target, sizeof(target), "no target%s", lr.physOk ? "" : " known (the AC's physics is not read)");
            }
            float lx = vrPad.lx / 32767.0f, ly = vrPad.ly / 32767.0f;
            const float ix = lx, iy = ly;
            stickframe::Turn(&lx, &ly, o.move);
            const uint32_t turned = stickframe::Turned();
            const auto who = [&s](bodylock::By b) { return static_cast<double>(s.by[static_cast<int>(b)]); };
            Log("lock: %s (%s); game flag %s, id %d; %s; M %.1f, B %.1f, head %+.1f; left stick (%+.2f,%+.2f) -> (%+.2f,%+.2f), "
                "turned by %+.1f deg, the game read it %u times; M turned: player %+.1f, auto-turn %+.1f, game %+.1f, still "
                "%+.1f deg; right stick %s",
                lockon::Locked(by) ? "ON" : "OFF", lockon::SteerText(by), !lr.flagOk ? "?" : lr.flag ? "1" : "0",
                static_cast<int>(lr.targetId), target, bodylock::Wrap(g_blMech), g_bl.base(), g_bl.head(), ix, iy, lx, ly, o.move,
                turned - g_blTurned, who(bodylock::By::Player), who(bodylock::By::Auto), who(bodylock::By::Game),
                who(bodylock::By::Still), !o.hold ? "to the game" : o.pass != 0.0f ? "flick" : "withheld");
            g_blTurned = turned;
        }
        g_blServed = served;
    }
    if (!o.view) return false;
    *viewYawDeg = o.viewYaw;
    return true;
}

// This thread's switch files, each looked at every 250 ms. After the frame's anchor is out, never before: the game writes its three
// cameras within 40 to 80 microseconds, the first one wakes this thread and the last one is drawn; a look at the disk in between cost that
// frame its anchor (four frames a second: runs 85 to 88, docs/CAMERA-PATH.md).
void PollFiles() {
    const uint64_t now = GetTickCount64();
    PollFaceTune();
    PollBodyLock(now);
    booststeer::Poll(now);
}

// ---- The anchor thread -----------------------------------------------------------------------------------

DWORD WINAPI AnchorThread(void*) {
    const exiting::ThreadScope scope("AC eyes");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    PollFiles();
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_kick, 50);
        const uint32_t kickSeen = g_kickSeq.load(std::memory_order_acquire);
        const int64_t kickQpc = g_kickQpc.load(std::memory_order_relaxed);
        char bone[32];
        AcquireSRWLockShared(&g_boneLock);
        std::memcpy(bone, g_bone, sizeof(bone));
        ReleaseSRWLockShared(&g_boneLock);
        Snap s;
        s.tick = GetTickCount64();
        // The AC's facing from its physics module's rotation (CamRig.h's chain; run33, 2026-12-22: within
        // ~10 deg of its travel, steady 0.95, no fixed offset over 216 looks, same as Havok's body; the
        // module's +Z is forward (run35, the owner: -Z was "about 180 degs apart")). It wins over the turn search, whose run33 pick
        // (an angle at +0x5D0) never moved: the owner's "45 degrees off". (run51, docs/HEAD-TRANSFORM.md 2d: the
        // model's own front is its -Z, so this +Z is 180 deg from the chase camera's yaw: the facing file's `flip`
        // or its camrot source takes that.) Only when the rig's character is
        // the player (not a scene's). Unreadable: no body facing (the game camera's yaw, as before).
        acplace::RigRead rig;
        const auto& at = bridge::Table();
        const bool rigOk = acplace::ReadRig(bridge::Mem(), at.Get(bridge::Addr::WorldChrMan),
                                            at.Get(bridge::Addr::WorldChrManVtable), at.Get(bridge::Addr::PlayerInsVtable),
                                            at.Get(bridge::Addr::ChrCamVtable), &rig) == acplace::RigFail::None &&
                           rig.chrIsPlayer && rig.place.hasRot;
        // The head's own transform (HeadXf.h): the character's matrix as the game builds it, from the same
        // read (the physics module's position, with its height offset when its state says so, and quaternion).
        const int xfSource = g_source.load(std::memory_order_relaxed);
        const bool xfProbe = headxf::ProbeOn();
        const bool xfPush = xfProbe || xfSource == static_cast<int>(headxf::Source::Draw);
        Xf chr = rigOk ? PlaceXf(rig.place.pos, rig.place.rot) : Xf{};
        headxf::FrameRead fr;
        if (xfPush) {
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            fr.rec.qpc = q.QuadPart;
            fr.source = xfSource;
            fr.hasPhys = rigOk;
            fr.physPos = rig.place.pos;
            fr.physYaw = rig.place.yawDeg;
            fr.offsetOn = rig.place.offsetOn;
        }
        // The live facing's other sources: ChrCam's own camera (+0x10) and its follow camera's m_camRot.y.
        LockReads lr;
        lr.chrCam = rig.chrCam;
        bool chrCamOk = false, camRotOk = false, rigPosOk = false;
        V3 rigPos;
        uint64_t followCam = 0;  // the follow camera camRotYaw was read from
        float physYaw = 0, chrCamYaw = 0, camRotYaw = 0;
        if (rigOk) physYaw = FwdYaw(rig.place.fwd);
        if (rig.chrCam) {
            camwrite::CamMatrix cm;
            if (bridge::Mem().ReadBytes(static_cast<uintptr_t>(rig.chrCam + acplace::rig::kChrCamMatrix), cm.f, sizeof(cm.f)) &&
                camwrite::IsLiveCamera(cm)) {
                const V3 f = camwrite::FromMatrix(cm).fwd;
                lr.camOk = true;
                lr.camFwd = f;
                if (std::fabs(f.x) + std::fabs(f.z) > 1e-3f) {
                    chrCamOk = true;
                    chrCamYaw = FwdYaw(f);
                }
            }
            uint64_t follow = 0;
            float rad = 0;
            if (bridge::Mem().Read(static_cast<uintptr_t>(rig.chrCam + acplace::rig::kChrCamFollow), &follow) &&
                bridge::Mem().HasVtable(follow, at.Get(bridge::Addr::FollowCam2Vtable)) &&
                bridge::Mem().Read(static_cast<uintptr_t>(follow + bridge::layout::kFollowCamYaw), &rad) && std::isfinite(rad) &&
                std::fabs(rad) < 10.0f) {
                camRotOk = true;
                camRotYaw = rad * 57.29578f;
                followCam = follow;
                lr.frameOk = true;
                lr.frame = camRotYaw;
                // Target Assist, as the last update left it (docs/LOCK-ON.md 1.2).
                uint8_t locked = 0;
                lr.flagOk = bridge::Mem().Read(static_cast<uintptr_t>(follow + bridge::layout::kFollowCamLocked), &locked) && locked <= 1;
                lr.flag = lr.flagOk && locked == 1;
                if (!bridge::Mem().Read(static_cast<uintptr_t>(follow + bridge::layout::kFollowCamTargetId), &lr.targetId)) lr.targetId = -1;
                // The AC's place as the camera rig latched it for this frame (follow +0x160 [live, run33: it
                // follows the AC exactly]): written in the camera's update, so it belongs to the camera write
                // that kicked this read; PlayerIns +0x5F0 is written by the simulation at another moment.
                float f3[3];
                if (bridge::Mem().ReadBytes(static_cast<uintptr_t>(follow + 0x160), reinterpret_cast<uint8_t*>(f3), sizeof(f3)) &&
                    std::isfinite(f3[0]) && std::isfinite(f3[1]) && std::isfinite(f3[2])) {
                    rigPosOk = true;
                    rigPos = V3{f3[0], f3[1], f3[2]};
                }
            }
        }
        // The character's matrix sits at the physics module's own position. Measured against the drawn head's box in
        // 84 samples (run56, 2026-12-22): 8 to 14 cm at every speed. The camera rig's latched copy (follow +0x160)
        // trails: 2 m at 5-40 m/s and 8 m above 40 m/s; +0x5F0 is 0.8 m off at speed. Until then the rig's copy
        // placed the camera: the owner's "the camera disconnects from the head bone".
        if (xfPush) {
            fr.hasRig = rigPosOk;
            fr.rigPos = rigPos;
        }
        {
            static uint64_t lastLine = 0;
            if (s.tick - lastLine >= 1000) {
                lastLine = s.tick;
                Log("facing live: physics %s, chrcam %s, camrot %s | using %s %+.1f%s",
                    rigOk ? std::to_string(static_cast<int>(physYaw)).c_str() : "-",
                    chrCamOk ? std::to_string(static_cast<int>(chrCamYaw)).c_str() : "-",
                    camRotOk ? std::to_string(static_cast<int>(camRotYaw)).c_str() : "-", FaceSrcText(g_tune.src),
                    g_tune.offsetDeg, g_tune.flip ? " flipped" : "");
            }
        }
        bool tunedOk = false;
        float tunedYaw = 0;
        switch (g_tune.src) {
            case FaceSrc::Physics: tunedOk = rigOk; tunedYaw = physYaw; break;
            case FaceSrc::ChrCam: tunedOk = chrCamOk; tunedYaw = chrCamYaw; break;
            case FaceSrc::CamRot: tunedOk = camRotOk; tunedYaw = camRotYaw; break;
            case FaceSrc::Camera: tunedOk = false; break;
        }
        tunedYaw += g_tune.offsetDeg + (g_tune.flip ? 180.0f : 0.0f);
        // The AC's place (body/LockOn.h, docs/LOCK-ON.md 3.1): the physics module's, at any distance from PlayerIns
        // +0x5F0, which is the TARGET's point while there is one (run56: the camera stood at the enemy).
        bool placeRead = false;
        if (bridge::Mem().HasVtable(rig.player, at.Get(bridge::Addr::PlayerInsVtable))) {
            static int64_t lastQ = 0;
            LARGE_INTEGER q, f;
            QueryPerformanceCounter(&q);
            QueryPerformanceFrequency(&f);
            float pt[3];
            lockon::PlaceIn pi;
            pi.physOk = rigOk;
            pi.phys = rig.place.pos;
            pi.player = rig.player;
            pi.dt = lastQ ? static_cast<float>(static_cast<double>(q.QuadPart - lastQ) / static_cast<double>(f.QuadPart)) : 0.0f;
            const bool pointOk = bridge::Mem().ReadBytes(static_cast<uintptr_t>(rig.player + bridge::layout::kPlayerPosition),
                                                         reinterpret_cast<uint8_t*>(pt), sizeof(pt)) &&
                                 std::isfinite(pt[0]) && std::isfinite(pt[1]) && std::isfinite(pt[2]);
            if (pointOk) pi.point = V3{pt[0], pt[1], pt[2]};
            else pi.point = V3{rig.place.pos.x, rig.place.pos.y + lockon::kPointUp, rig.place.pos.z};
            if (pointOk || rigOk) {
                lr.place = g_place.Tick(pi);
                placeRead = true;
                lastQ = q.QuadPart;
            }
        }
        lr.physOk = rigOk;
        lr.phys = rig.place.pos;
        // Body lock: the view's own yaw base, and the auto-turn's stick (only from the camrot source: the
        // yaw the right stick turns).
        float lockYawDeg = 0;
        const bool lockView = BodyLockTick(s.tick, tunedOk && g_tune.src == FaceSrc::CamRot, tunedYaw, lr, &lockYawDeg);
        roomscale::GroundTick(rig.chrIsPlayer ? rig.player : 0, s.tick);  // --- Room scale (docs/ROOM-SCALE.md 3) ---
        {  // --- The assault boost steered with the head, up and down (body/BoostSteerLive.h, docs/BOOST-STEER.md) ---
            booststeer::Reads br;
            br.now = s.tick;
            br.player = rig.chrIsPlayer ? rig.player : 0;
            br.chrCam = rig.chrCam;
            br.camOk = lr.camOk;
            br.camFwd = lr.camFwd;
            br.locked = (lr.flagOk && lr.flag) || lockon::Locked(g_steer.by());
            br.target = lr.place.target;
            br.still = stereo::gameeyes::SceneStill() || g_bl.state() == bodylock::State::Still;
            booststeer::Tick(br);
        }
        bool matrixMissed = false;
        AcquireSRWLockShared(&g_lock);
        if (!g_layout.ok) {
            s.why = ReadFailText(ReadFail::NoLayout);
        } else {
            const int i = bone[0] ? g_layout.skeleton.Find(bone) : AnchorBone(g_layout.skeleton, "");
            if (i < 0) {
                s.why = "the AC's skeleton has no bone of that name";
            } else {
                // The head's own transform (HeadXf.h, docs/HEAD-TRANSFORM.md): the rest pose as before (the
                // default), or the rest pose, the moving pose or the drawn head on the character's own matrix
                // (the physics module's quaternion at the rig's latched place, read above). The moving pose is
                // read only when asked for.
                HeadRead a;
                const bool wantPose = xfProbe || xfSource == static_cast<int>(headxf::Source::Pose) ||
                                      xfSource == static_cast<int>(headxf::Source::Draw);
                // The default is the rest pose: steady. The animated head rises and falls ~0.3 m with the walk (run48).
                const ReadFail r = ReadHead(bridge::Mem(), g_layout, i, rigOk ? &chr : nullptr, wantPose, &a);
                if (r == ReadFail::None && placeRead && !lr.place.ok) {
                    // The physics is not read and +0x5F0 is a target's point, or nowhere the AC can be: a missed read
                    // (the camera holds its last anchor), never the enemy's place.
                    s.why = "the AC's physics module is not read, and PlayerIns +0x5F0 is not where the AC can be (a target's point?)";
                } else if (r == ReadFail::None && !rigOk && xfSource == static_cast<int>(headxf::Source::Body)) {
                    // Without the character's matrix the head would be put on +0x5F0, 6 m too high: a missed read as well.
                    s.why = "the AC's physics module is not read: its matrix places the eyes";
                    matrixMissed = true;
                } else if (r == ReadFail::None) {
                    headxf::DrawHead drawn;
                    const bool drawOk = xfSource == static_cast<int>(headxf::Source::Draw) && headxf::LatestDraw(&drawn);
                    const headxf::Choice pick = headxf::Choose(headxf::SourceOf(xfSource), a.restToday, a.hasChr, chr, a.restChr,
                                                               a.poseChrOk, a.poseChr, drawOk, drawn.local);
                    s.valid = 1;
                    s.anchor.bone = pick.pos;
                    s.anchor.used = static_cast<uint8_t>(pick.used);
                    s.anchor.hasBoneRot = pick.hasRot;
                    if (pick.hasRot) {
                        s.anchor.boneX = pick.rot.r0;
                        s.anchor.boneY = pick.rot.r1;
                        s.anchor.boneZ = pick.rot.r2;
                    }
                    // One line when the source in use changes (at most one a second: a drawn head may come and go).
                    {
                        static int lastSource = -1, lastUsed = -1;
                        static uint64_t lastLine = 0;
                        if ((xfSource != lastSource || static_cast<int>(pick.used) != lastUsed) && s.tick - lastLine >= 1000) {
                            lastLine = s.tick;
                            lastSource = xfSource;
                            lastUsed = static_cast<int>(pick.used);
                            Log("headxf: the eyes' source: %s (the head file's `source` word), using %s%s",
                                headxf::SourceText(headxf::SourceOf(xfSource)), headxf::UsedText(pick.used),
                                xfSource != 0 && !a.hasChr ? " (the character's matrix is not read: the physics module, or "
                                                             "the rig's character is not the player)"
                                                           : "");
                        }
                    }
                    s.anchor.acPos = a.acPos;
                    s.anchor.tr.rawBone = pick.pos;  // --- Cam trace ---
                    s.anchor.tr.rawAc = a.acPos;
                    // Everything on the physics position (above): +0x5F0 stands 6 m over it and trails at speed, or is
                    // the target's point (docs/LOCK-ON.md 1.1; a limit of 10 m here left the camera at the enemy, run56).
                    // A bone on the character's matrix is there already.
                    if (rigOk) {
                        const V3 shift = V3{chr.t.x, chr.t.y + lockon::kPointUp, chr.t.z} - a.acPos;
                        s.anchor.acPos = a.acPos + shift;
                        if (pick.used == headxf::Used::RestToday) s.anchor.bone = s.anchor.bone + shift;
                    }
                    // --- Live place (body/LivePlace.h): where the camera write finds this place itself ---
                    if (rigOk) {
                        static_assert(liveplace::kRotAt == acplace::rig::kPhysRot && liveplace::kPosAt == acplace::rig::kPhysPos);
                        liveplace::Source& live = s.anchor.live;
                        live.physics = rig.physics;
                        live.physicsVt = rig.physicsVt;
                        live.up = rig.place.pos.y - rig.place.raw.y;
                        live.at = chr;
                        live.turns = pick.used != headxf::Used::RestToday;
                        live.yawOffset = g_tune.offsetDeg + (g_tune.flip ? 180.0f : 0.0f);
                        if (g_tune.src == FaceSrc::Physics) {
                            live.yawFrom = liveplace::YawFrom::Physics;
                        } else if (g_tune.src == FaceSrc::CamRot && camRotOk) {
                            live.yawFrom = liveplace::YawFrom::Address;
                            live.yawObject = followCam;
                            live.yawVt = at.Get(bridge::Addr::FollowCam2Vtable);
                            live.yawAt = bridge::layout::kFollowCamYaw;
                        }
                    }
                    // Not on two legs: the eyes' own place (body/LegEyes.h), as far down as this AC was seen to stand.
                    if (g_fit.own && i == g_fit.head && pick.used == headxf::Used::RestChr) {
                        s.anchor.ownEye = true;
                        s.anchor.eyeAhead = g_fit.ahead;
                        s.anchor.eyeAxis = Apply(chr, g_fit.at - V3{0, legs::DownFor(g_fit.key), 0});
                    }
                    if (rigPosOk) {  // --- Cam trace: the rig's copy, for comparison only ---
                        s.anchor.tr.rigOk = true;
                        s.anchor.tr.rig = rigPos;
                        s.anchor.tr.rigOff = s.anchor.acPos - rigPos;
                    }
                    s.anchor.hasBodyFwd = a.hasRot;
                    s.anchor.bodyFwd = a.bodyFwd;
                    s.anchor.fromPose = pick.used == headxf::Used::PoseChr || pick.used == headxf::Used::Draw;
                    if (xfPush) {
                        fr.valid = true;
                        fr.used = static_cast<int>(pick.used);
                        fr.acPos = a.acPos;
                        fr.restToday = a.restToday;
                        fr.restModel = a.restModel;
                        fr.restChr = a.restChr;
                        fr.hasPoseToday = a.hasPose;
                        fr.poseToday = a.poseToday;
                        fr.poseChrOk = a.poseChrOk;
                        fr.poseChr = a.poseChr;
                        fr.poseModel = a.pose.model.t;
                        fr.poseHow = static_cast<int>(a.pose.how);
                        fr.poseComposed = a.pose.composed;
                        fr.poseDirty = a.pose.dirty;
                        fr.poseFlags = a.pose.hasFlags;
                        fr.poseFlag = a.pose.flag;
                        fr.poseWhy = !g_layout.hasPose ? "no moving pose found yet" : a.hasPose ? "" : ReadFailText(a.poseFail);
                        fr.rec.hasChr = a.hasChr;
                        fr.rec.chr = chr;
                        fr.rec.has[0] = a.poseChrOk;
                        fr.rec.ref[0] = a.poseChr.t;
                        fr.rec.has[1] = a.hasChr;
                        fr.rec.ref[1] = a.restChr.t;
                        fr.rec.has[2] = true;
                        fr.rec.ref[2] = a.restToday;
                        strncpy_s(fr.bone, g_layout.skeleton.bones[i].c_str(), _TRUNCATE);
                    }
                    s.anchor.boneIndex = i;
                    strncpy_s(s.anchor.boneName, g_layout.skeleton.bones[i].c_str(), _TRUNCATE);
                    if (tunedOk) {
                        s.anchor.hasBodyFwd = true;
                        s.anchor.bodyFwd = YawToFwd(tunedYaw);
                        s.anchor.facingFrom = g_tune.src == FaceSrc::Physics  ? "the physics module's rotation, +Z"
                                              : g_tune.src == FaceSrc::ChrCam ? "ChrCam's own camera"
                                                                              : "the follow camera's m_camRot.y";
                        s.anchor.facingOff = g_tune.src == FaceSrc::Physics  ? acplace::rig::kPhysRot
                                             : g_tune.src == FaceSrc::ChrCam ? acplace::rig::kChrCamMatrix
                                                                             : bridge::layout::kFollowCamYaw;
                        if (lockView) {
                            s.anchor.hasViewYaw = true;
                            s.anchor.viewYaw = lockYawDeg * 0.017453292f;
                            s.anchor.live.yawDeg = tunedYaw;
                            s.anchor.stepped = comfort::turning::Stepped();  // --- Comfort ---
                            s.anchor.live.baseFollows = g_bl.follows();
                            s.anchor.live.baseShare = g_bl.share();
                            s.anchor.live.baseTurn = g_bl.turning();
                        }
                    } else {
                        s.anchor.hasBodyFwd = false;  // never the turn search's pick (run33: a still angle)
                    }
                } else {
                    s.why = ReadFailText(r);
                }
            }
        }
        const bool hadLayout = g_layout.ok;
        fr.player = g_layout.player;
        ReleaseSRWLockShared(&g_lock);
        s.kick = kickSeen;
        // The AC's velocity (body/LivePlace.h, docs/CAMERA-PATH.md): between the camera writes the reads came after,
        // for a step ahead when the camera write cannot take the place itself; and as it was taken before
        // 2026-12-22, for `step old`.
        {
            static liveplace::Travel travel;
            static liveplace::OldTravel old;
            LARGE_INTEGER q, f;
            QueryPerformanceCounter(&q);
            QueryPerformanceFrequency(&f);
            const double perSec = static_cast<double>(f.QuadPart);
            if (s.valid) {
                s.anchor.vel = old.Read(s.anchor.acPos, q.QuadPart, perSec);
                s.anchor.qpc = q.QuadPart;
                s.anchor.live.vel = travel.Read(s.anchor.acPos, kickQpc, perSec);
                s.anchor.live.qpc = kickQpc;
            } else {
                old.Missed();
            }
        }
        {  // --- Cam trace: when and what this read was (camtrace/CamTrace.h) ---
            static uint32_t reads = 0;
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            s.anchor.tr.qpc = q.QuadPart;
            s.anchor.tr.seq = ++reads;
            s.anchor.tr.kick = kickSeen;
            s.anchor.tr.lockState = static_cast<uint8_t>(g_bl.state());
            s.anchor.tr.lockBase = g_bl.base();
            s.anchor.tr.mechYaw = g_blMech;
            s.anchor.tr.inject = g_bl.inject();
            s.anchor.tr.lockHead = g_bl.head();
        }
        g_snap.Write(s);
        PollFiles();
        // The head transform's tracker and probe (after the anchor is out: nothing here delays the camera).
        if (xfPush) {
            if (!fr.valid) fr.poseWhy = s.why;
            const uint64_t part = xfProbe ? headxf::HeadEntity() : 0;
            float box[8];
            // The head part's box (its CSModelDispEntity's "m_aabbExporter": min at +0x40, max at +0x50).
            if (part && fr.valid && bridge::Mem().ReadBytes(static_cast<uintptr_t>(part + 0x40), box, sizeof(box))) {
                const V3 lo{box[0], box[1], box[2]}, hi{box[4], box[5], box[6]};
                if (Finite(lo) && Finite(hi) && hi.x >= lo.x && hi.y >= lo.y && hi.z >= lo.z && camwrite::Len(hi - lo) < 50.0f) {
                    fr.hasBox = true;
                    fr.boxMin = lo;
                    fr.boxMax = hi;
                }
            }
            headxf::PushRead(fr);
        }
        // About a second of failed reads with a layout: the finder looks again (not when the layout itself was read well).
        if (s.valid || !hadLayout || matrixMissed) {
            g_failStreak.store(0, std::memory_order_relaxed);
        } else if (g_failStreak.fetch_add(1, std::memory_order_relaxed) > 90) {
            g_rediscover.store(true, std::memory_order_relaxed);
            g_failStreak.store(0, std::memory_order_relaxed);
        }
    }
    return 0;
}

void StartThreads() {
    std::call_once(g_once, [] {
        g_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (HANDLE t = CreateThread(nullptr, 0, FinderThread, nullptr, 0, nullptr)) CloseHandle(t);
        if (g_kick) {
            if (HANDLE t = CreateThread(nullptr, 0, AnchorThread, nullptr, 0, nullptr)) CloseHandle(t);
        }
        Log("body: the AC finder and anchor threads run (read-only; the probe's log %s)", g_probe ? "ON" : "off");
    });
}

}  // namespace

void Start() {
    const std::wstring dir = ExeDir();
    if (GetFileAttributesW((dir + kProbeFile).c_str()) == INVALID_FILE_ATTRIBUTES) return;
    g_probeLog = _wfopen((dir + kProbeLog).c_str(), L"w");
    g_probe = g_probeLog != nullptr;
    Log("body: %ls is there: the body probe %s (read-only, %ls)", kProbeFile, g_probe ? "ON" : "could not open its log",
        kProbeLog);
    PLog("Coral Eyes body probe (docs/VRIK-BODIES.md 6, V1; docs/AC-EYES.md). Read-only.");
    StartThreads();
}

void Kick() {
    StartThreads();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_kickQpc.store(now.QuadPart, std::memory_order_relaxed);
    g_kickSeq.fetch_add(1, std::memory_order_release);
    if (g_kick) SetEvent(g_kick);
}

// Kick, then wait (spinning, at most `micros`) for the anchor read made after it: the frame's own anchor
// (run46, 2026-12-22, the owner: "camera location being ping ponged slightly back and forth": stereo writes
// the camera once a frame, sometimes with the last frame's anchor, a frame of the AC's travel behind).
bool KickAndWait(uint32_t micros) {
    Kick();
    const uint32_t want = g_kickSeq.load(std::memory_order_acquire);
    LARGE_INTEGER f, t0, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const int64_t until = t0.QuadPart + f.QuadPart * micros / 1000000;
    for (;;) {
        Snap s;
        if (g_snap.Read(&s) && static_cast<int32_t>(s.kick - want) >= 0) return true;
        QueryPerformanceCounter(&t);
        if (t.QuadPart >= until) return false;
        YieldProcessor();
    }
}

bool Latest(Anchor* out, const char* bone, const char** why) {
    static const char* kUnused = nullptr;
    if (!why) why = &kUnused;
    StartThreads();
    // The bone asked for, handed to the anchor thread when it changes (the watcher is the only caller).
    static char asked[32] = {};
    const char* want = bone ? bone : "";
    if (std::strncmp(asked, want, sizeof(asked) - 1) != 0) {
        strncpy_s(asked, want, _TRUNCATE);
        AcquireSRWLockExclusive(&g_boneLock);
        std::memcpy(g_bone, asked, sizeof(g_bone));
        ReleaseSRWLockExclusive(&g_boneLock);
    }
    Snap s;
    if (!g_snap.Read(&s)) {
        *why = ReadFailText(ReadFail::NoLayout);
        return false;
    }
    if (!s.valid) {
        *why = s.why;
        return false;
    }
    if (GetTickCount64() - s.tick > 100) {
        *why = "the anchor thread's newest read is over 100 ms old";
        return false;
    }
    *out = s.anchor;
    return true;
}

void SetSource(int source) {
    g_source.store(source, std::memory_order_relaxed);
    headxf::SetSource(source);
}

// --- VRIK (body/AcLayout.h) ---
uint32_t LayoutGeneration() { return g_layoutGen.load(std::memory_order_acquire); }

uint32_t CopyLayout(body::Layout* out) {
    AcquireSRWLockShared(&g_lock);
    *out = g_layout;
    const uint32_t gen = g_layoutGen.load(std::memory_order_acquire);
    ReleaseSRWLockShared(&g_lock);
    return gen;
}

void ReadSkeletonAgain() { g_skeletonAgain.store(true, std::memory_order_relaxed); }
// --- end VRIK ---

bool Peek(Anchor* out, const char** why) {
    static const char* kUnused = nullptr;
    if (!why) why = &kUnused;
    Snap s;
    if (!g_snap.Read(&s)) {
        *why = "not running (no `anchor ac`, no body probe)";
        return false;
    }
    if (!s.valid) {
        *why = s.why;
        return false;
    }
    if (GetTickCount64() - s.tick > 1000) {
        *why = "its newest read is over 1 s old";
        return false;
    }
    *out = s.anchor;
    return true;
}

HeadTurn TurnsAfterHead() {
    return {g_blOn.load(std::memory_order_acquire), g_blStart.load(std::memory_order_relaxed), g_blDone.load(std::memory_order_relaxed)};
}

}  // namespace rv::acEyes
