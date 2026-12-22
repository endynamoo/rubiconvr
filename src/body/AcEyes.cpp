// M3, the AC's eyes (body/AcEyes.h, docs/AC-EYES.md): the finder thread (the player, the walk, the
// skeleton, the pose; body/BodyFind.h), Latest() for the camera write, and the body probe's log.
// Read-only: every access through the bridge's guarded memory (bridge/Memory.h); nothing is written.
//
// Threads and locks: the finder is our own thread; it builds a Layout alone and swaps it in under
// g_lock (exclusive, a moment). Latest() follows the Layout under g_lock (shared) on the caller's
// thread (the camera write's watcher). The probe's file is written only by the finder.
#include "body/AcEyes.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/BodyFind.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Log.h"
#include "probe/MatrixScan.h"

namespace rv::acEyes {
namespace {

using namespace rv::body;

SRWLOCK g_lock = SRWLOCK_INIT;
Layout g_layout;  // g_lock
std::atomic<int> g_failStreak{0};
std::atomic<bool> g_rediscover{false};
std::once_flag g_once;
bool g_probe = false;  // set before the thread starts
FILE* g_probeLog = nullptr;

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

// The game camera's position (cams 1, 0, 3: the game's camera or ours, both at the AC).
bool CameraPos(V3* out) {
    if (!bridge::Has(bridge::Feature::CameraRead)) return false;
    const bridge::CameraManager mgr = bridge::CameraManager::Find(bridge::Mem(), bridge::Table());
    for (size_t i : {size_t{1}, size_t{0}, size_t{3}}) {
        float w[16];
        if (mgr.At(i).World(w)) {
            *out = {w[12], w[13], w[14]};
            return true;
        }
    }
    return false;
}

std::unordered_map<uint64_t, std::string> g_classes;  // the finder's thread

const std::string& ClassOf(uint64_t vt) {
    auto it = g_classes.find(vt);
    if (it != g_classes.end()) return it->second;
    return g_classes[vt] = RttiName(bridge::Mem(), vt);
}

bool Interesting(const std::string& s) {
    for (const char* k : {"Skeleton", "Pose", "Model", "Anim", "Dmypoly", "Parts", "Asm", "Physics", "Chr", "hka", "Behavior",
                          "Bone"}) {
        if (s.find(k) != std::string::npos) return true;
    }
    return false;
}

// ---- The probe's once-per-sortie logs -----------------------------------------------------------------

void LogWalk(const WalkResult& w) {
    int lines = 0, vt = 0;
    for (size_t i = 0; i < w.nodes.size(); ++i) {
        const WalkNode& n = w.nodes[i];
        if (!n.vtable) continue;
        ++vt;
        const std::string& cls = ClassOf(n.vtable);
        if (n.depth > 2 && !Interesting(cls)) continue;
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

// VRIK-BODIES.md 6, step 4b: below each arm joint, every bone with its parent and rest length.
void LogSubtree(const Skeleton& s, int i, int depth, int* lines) {
    if (*lines > 200) return;
    ++*lines;
    const float rest = i < static_cast<int>(s.refT.size()) ? camwrite::Len(s.refT[i]) : 0.0f;
    const int p = s.parents[i];
    PLog("arm: %*s%s (parent %s) rest %.3f m", depth * 2, "", s.bones[i].c_str(), p >= 0 ? s.bones[p].c_str() : "-", rest);
    for (int c : Children(s, i)) LogSubtree(s, c, depth + 1, lines);
}

void LogArms(const Skeleton& s) {
    for (const char* root : {"L_ArmJoint", "R_ArmJoint"}) {
        const int i = s.Find(root);
        if (i < 0) {
            PLog("arm: no bone '%s'", root);
            continue;
        }
        int lines = 0;
        LogSubtree(s, i, 0, &lines);
    }
}

// VRIK-BODIES.md 6, step 6: the model items' dummy-point poses (+0x650) and draw poses (+0x640):
// the rigid matrices in their first 0x400 bytes, nearest to the anchor bone (in the pose's frame).
void LogDummyPoints(const WalkResult& w, V3 anchorInFrame, const char* frame) {
    int items = 0;
    std::vector<uint8_t> buf;
    for (size_t i = 0; i < w.nodes.size() && items < 12; ++i) {
        const WalkNode& n = w.nodes[i];
        if (!n.vtable) continue;
        const std::string& cls = ClassOf(n.vtable);
        if (cls.find("ModelItem") == std::string::npos && cls.find("PartsModel") == std::string::npos) continue;
        ++items;
        PLog("dummy: %s at %s (0x%llX) name='%s'", cls.c_str(), PathText(PathTo(w, static_cast<int>(i))).c_str(),
             static_cast<unsigned long long>(n.addr), DebugName(bridge::Mem(), n.addr).c_str());
        for (uint32_t field : {0x650u, 0x640u}) {
            uint64_t p = 0;
            if (!bridge::Mem().Read(static_cast<uintptr_t>(n.addr + field), &p) || !PlausiblePointer(p)) {
                PLog("dummy:   +0x%X: no pointer", field);
                continue;
            }
            const size_t got = ReadNode(bridge::Mem(), p, 0x400, &buf);
            const auto hits = nsprobe::ScanBlob(buf.data(), got, 32);
            int rigid = 0;
            for (const auto& h : hits) {
                if (h.kind != nsprobe::MatKind::Rigid) continue;
                ++rigid;
                const nsprobe::Vec3 t = nsprobe::Row3(h.rigid.rows, 3);
                const float d = camwrite::Len(V3{t.x, t.y, t.z} - anchorInFrame);
                PLog("dummy:   +0x%X -> 0x%llX +0x%X: rigid%s at (%.3f, %.3f, %.3f), %.3f m from the anchor bone (%s)",
                     field, static_cast<unsigned long long>(p), h.offset, h.rigid.transposed ? " (transposed)" : "", t.x,
                     t.y, t.z, d, frame);
            }
            PLog("dummy:   +0x%X -> 0x%llX: %zu bytes, %d rigid matrices (%s)", field, static_cast<unsigned long long>(p),
                 got, rigid, DebugName(bridge::Mem(), p).c_str());
        }
    }
    if (!items) PLog("dummy: no model item (RTTI '...ModelItem' or '...PartsModel...') among the walked objects");
}

// ---- Finding ----------------------------------------------------------------------------------------------

struct Finder {
    uint64_t player = 0;
    bool detailed = false;  // the probe's detail logged for this player
    uint64_t lastTry = 0;
    std::string lastWhy;
};

void Publish(const Layout& L) {
    AcquireSRWLockExclusive(&g_lock);
    g_layout = L;
    ReleaseSRWLockExclusive(&g_lock);
    g_failStreak.store(0, std::memory_order_relaxed);
    g_rediscover.store(false, std::memory_order_relaxed);
}

bool HaveLayout() {
    AcquireSRWLockShared(&g_lock);
    const bool ok = g_layout.ok;
    ReleaseSRWLockShared(&g_lock);
    return ok;
}

// One line in both logs, only when it differs from the last one (a retry every few seconds).
void Fail(Finder& f, const std::string& why) {
    if (why != f.lastWhy) {
        Log("body: %s", why.c_str());
        PLog("find: %s", why.c_str());
        f.lastWhy = why;
    }
}

// `detail`: the walk, the bone list, the arms, the pose candidates and the dummy points into the probe's
// log (the first try for a player object only, so retries do not repeat them).
void Discover(Finder& f, const PlayerFind& pf, bool detail) {
    Memory& m = bridge::Mem();
    const auto& t = bridge::Table();
    const uint64_t playerVt = t.Get(bridge::Addr::PlayerInsVtable);
    const uint64_t skelVt = t.Get(bridge::Addr::HkaSkeletonVtable);
    const uint64_t t0 = GetTickCount64();
    V3 cam;
    const bool haveCam = CameraPos(&cam);
    PLog("find: player 0x%llX (WorldChrMan 0x%llX +0x%X%s); camera %s (%.2f, %.2f, %.2f)",
         static_cast<unsigned long long>(pf.player), static_cast<unsigned long long>(pf.wcm), pf.offset,
         pf.byScan ? ", FOUND BY SCAN, not at +0xA5A0" : ", as VRIK-BODIES.md 2.3 guessed", haveCam ? "at" : "UNREADABLE",
         cam.x, cam.y, cam.z);

    const WalkLimits limits;
    const WalkResult w = Walk(m, pf.player, limits, {playerVt, t.Get(bridge::Addr::WorldChrManVtable)}, {skelVt});
    if (detail) LogWalk(w);

    int failed = 0;
    std::string why;
    const std::vector<FoundSkeleton> skels = FindSkeletons(m, w, skelVt, &failed, &why);
    for (const auto& s : skels) {
        if (!detail) break;
        const Skeleton& k = s.skeleton;
        PLog("skeleton: at %s (0x%llX): '%s', %d bones, first '%s'%s", PathText(PathTo(w, s.node)).c_str(),
             static_cast<unsigned long long>(k.address), k.name.c_str(), k.Count(), k.bones.empty() ? "" : k.bones[0].c_str(),
             k.IsAcBody() ? ", has Neck and Pelvis: the AC's body" : "");
    }
    const int body = ChooseBodySkeleton(skels);
    if (body < 0) {
        char line[256];
        std::snprintf(line, sizeof(line),
                      "no AC skeleton (Neck + Pelvis) among %zu walked objects: %zu hkaSkeleton(s) parsed, %d not%s%s%s",
                      w.nodes.size(), skels.size(), failed, failed ? " (" : "", failed ? why.c_str() : "", failed ? ")" : "");
        Fail(f, line);
        return;
    }
    const Skeleton& skel = skels[body].skeleton;
    const int anchor = AnchorBone(skel, "");
    if (detail) {
        LogBones(skel);
        LogArms(skel);
    }

    std::vector<PoseCandidate> poses = FindPoses(m, w, limits, skel, anchor, cam);
    for (auto& c : poses)
        if (c.frame == Frame::Model) FindPlacement(m, w, limits, &c, cam);
    // Moving or not: two looks 300 ms apart.
    std::vector<std::vector<Xf>> first(poses.size());
    for (size_t i = 0; i < poses.size(); ++i) ReadBones(m, poses[i].data, skel.Count(), poses[i].rep, &first[i]);
    Sleep(300);
    for (size_t i = 0; i < poses.size(); ++i) {
        std::vector<Xf> again;
        poses[i].moved = ReadBones(m, poses[i].data, skel.Count(), poses[i].rep, &again) && PoseMoved(first[i], again);
    }
    std::stable_sort(poses.begin(), poses.end(), [&](const PoseCandidate& a, const PoseCandidate& b) { return BetterPose(a, b, w); });
    for (const auto& c : poses) {
        if (!detail) break;
        PLog("pose: at %s +0x%X -> 0x%llX: %s, %s (%d/%d at rest length, %d/%d at rest offset), %s%s, %s at "
             "(%.2f, %.2f, %.2f)%s",
             PathText(PathTo(w, c.node)).c_str(), c.off, static_cast<unsigned long long>(c.data), RepText(c.rep),
             SpaceText(c.fit.space), c.fit.hierOk, c.fit.checked, c.fit.localOk, c.fit.checked, FrameText(c.frame),
             c.placed ? " with a placement" : "", skel.bones[anchor].c_str(), c.anchor.t.x, c.anchor.t.y, c.anchor.t.z,
             c.moved ? ", MOVING" : ", still");
        if (c.placed)
            PLog("pose:   placement at %s +0x%X: (%.2f, %.2f, %.2f), forward (%.3f, %.3f, %.3f)",
                 PathText(PathTo(w, c.placeNode)).c_str(), c.placeOff, c.placement.t.x, c.placement.t.y, c.placement.t.z,
                 c.placement.r2.x, c.placement.r2.y, c.placement.r2.z);
    }
    if (detail) {
        const bool model = !poses.empty() && poses[0].frame == Frame::Model;
        LogDummyPoints(w, poses.empty() ? V3{} : poses[0].anchor.t, model ? "model space" : "the pose's frame");
    }
    if (poses.empty() || !poses[0].Usable()) {
        char line[256];
        std::snprintf(line, sizeof(line),
                      "the AC's skeleton found (%d bones, anchor '%s'), but no usable pose among %zu candidate(s)%s",
                      skel.Count(), anchor >= 0 ? skel.bones[anchor].c_str() : "none", poses.size(),
                      haveCam ? "" : " (the camera was unreadable: world or model space undecided)");
        Fail(f, line);
        return;
    }
    const PoseCandidate& best = poses[0];
    const Layout L = MakeLayout(w, pf.player, playerVt, skel, best);
    Publish(L);
    f.lastWhy.clear();
    Log("body: the AC's bones found in %llu ms: skeleton %d bones at %s; pose at %s +0x%X (%s, %s, %s%s); anchor "
        "'%s' at (%.2f, %.2f, %.2f)",
        static_cast<unsigned long long>(GetTickCount64() - t0), skel.Count(), PathText(PathTo(w, skels[body].node)).c_str(),
        PathText(L.poseOwner).c_str(), L.arrayOff, RepText(L.rep), SpaceText(L.space), FrameText(L.frame),
        L.placed ? " + placement" : "", skel.bones[anchor].c_str(), best.anchor.t.x, best.anchor.t.y, best.anchor.t.z);
    PLog("find: CHOSEN: the pose at %s +0x%X", PathText(L.poseOwner).c_str(), L.arrayOff);
}

// Each second in the probe: the bones in the world next to the camera.
void LogSecond() {
    static const char* kBones[] = {"Pelvis", "Spine1", "Neck", "Head", "L_Clavicle", "L_ArmJoint", "R_Clavicle", "R_ArmJoint"};
    AcquireSRWLockShared(&g_lock);
    const Layout L = g_layout;
    ReleaseSRWLockShared(&g_lock);
    if (!L.ok) return;
    V3 cam;
    const bool haveCam = CameraPos(&cam);
    std::string line;
    Xf place;
    bool placed = false;
    for (const char* name : kBones) {
        const int i = L.skeleton.Find(name);
        if (i < 0) continue;
        Xf x;
        const ReadFail r = ReadBoneWorld(bridge::Mem(), L, i, &x, &place, &placed);
        char part[96];
        if (r == ReadFail::None)
            std::snprintf(part, sizeof(part), " %s=(%.2f,%.2f,%.2f)", name, x.t.x, x.t.y, x.t.z);
        else
            std::snprintf(part, sizeof(part), " %s=FAILED(%s)", name, ReadFailText(r));
        line += part;
    }
    const int a = AnchorBone(L.skeleton, "");
    Xf ax;
    const bool haveA = ReadBoneWorld(bridge::Mem(), L, a, &ax) == ReadFail::None;
    PLog("bones:%s | camera (%.2f,%.2f,%.2f)%s, %.2f m from '%s'", line.c_str(), cam.x, cam.y, cam.z,
         haveCam ? "" : " UNREADABLE", haveA && haveCam ? camwrite::Len(ax.t - cam) : -1.0f, a >= 0 ? L.skeleton.bones[a].c_str() : "-");
    // The arms' chains (VRIK-BODIES.md 6, step 4): ArmJoint and two bones down, and the lengths.
    for (const char* root : {"L_ArmJoint", "R_ArmJoint"}) {
        int i = L.skeleton.Find(root);
        std::string chain;
        V3 prev;
        for (int k = 0; k < 3 && i >= 0; ++k) {
            Xf x;
            if (ReadBoneWorld(bridge::Mem(), L, i, &x) != ReadFail::None) break;
            char part[128];
            if (k)
                std::snprintf(part, sizeof(part), " -[%.3f m]- %s (%.2f,%.2f,%.2f)", camwrite::Len(x.t - prev),
                              L.skeleton.bones[i].c_str(), x.t.x, x.t.y, x.t.z);
            else
                std::snprintf(part, sizeof(part), "%s (%.2f,%.2f,%.2f)", L.skeleton.bones[i].c_str(), x.t.x, x.t.y, x.t.z);
            chain += part;
            prev = x.t;
            const std::vector<int> kids = Children(L.skeleton, i);
            i = kids.empty() ? -1 : kids[0];
        }
        if (!chain.empty()) PLog("arm: %s", chain.c_str());
    }
    if (placed) {
        const float body = YawDeg(place.r2);
        float w[16];
        const bridge::CameraManager mgr = bridge::CameraManager::Find(bridge::Mem(), bridge::Table());
        if (mgr.At(1).World(w))
            PLog("yaw: the AC's placement %.1f deg, the camera %.1f deg, difference %.1f deg", body, YawDeg(V3{w[8], w[9], w[10]}),
                 YawDiffDeg(body, YawDeg(V3{w[8], w[9], w[10]})));
    }
}

DWORD WINAPI FinderThread(void*) {
    Finder f;
    bool saidOff = false;
    uint64_t lastSecond = 0;
    for (;;) {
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
            Sleep(5000);
            continue;
        }
        const PlayerFind pf = FindPlayer(bridge::Mem(), bridge::Table());
        const uint64_t now = GetTickCount64();
        if (!pf.ok()) {
            if (f.player) {
                Publish(Layout{});
                f.player = 0;
            }
            Fail(f, std::string("no player: ") + pf.why);
            Sleep(1000);
            continue;
        }
        const bool newPlayer = pf.player != f.player;
        const bool again = g_rediscover.load(std::memory_order_relaxed);
        if ((newPlayer || again || !HaveLayout()) && (newPlayer || now - f.lastTry >= 3000)) {
            if (newPlayer) {
                Publish(Layout{});
                PLog("find: ---- a new player object (a new sortie?) ----");
            }
            if (again) PLog("find: the frame reads kept failing: finding again");
            if (newPlayer) f.detailed = false;
            f.player = pf.player;
            f.lastTry = now;
            g_rediscover.store(false, std::memory_order_relaxed);
            Discover(f, pf, g_probe && !f.detailed);
            f.detailed = true;
        }
        if (g_probe && now - lastSecond >= 1000) {
            lastSecond = now;
            LogSecond();
        }
        Sleep(250);
    }
}

void StartThread() {
    std::call_once(g_once, [] {
        if (HANDLE t = CreateThread(nullptr, 0, FinderThread, nullptr, 0, nullptr)) {
            CloseHandle(t);
            Log("body: the AC body finder runs (read-only; the probe's log %s)", g_probe ? "ON" : "off");
        }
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
    PLog("Rubicon Eyes body probe (docs/VRIK-BODIES.md 6, V1; docs/AC-EYES.md). Read-only.");
    StartThread();
}

bool Latest(Anchor* out, const char* bone, const char** why) {
    static const char* kUnused = nullptr;
    if (!why) why = &kUnused;
    StartThread();
    AcquireSRWLockShared(&g_lock);
    if (!g_layout.ok) {
        ReleaseSRWLockShared(&g_lock);
        *why = ReadFailText(ReadFail::NoLayout);
        return false;
    }
    const int i = bone && *bone ? g_layout.skeleton.Find(bone) : AnchorBone(g_layout.skeleton, "");
    if (i < 0) {
        ReleaseSRWLockShared(&g_lock);
        *why = "the AC's skeleton has no bone of that name";
        return false;
    }
    Xf x, place;
    bool placed = false;
    const ReadFail r = ReadBoneWorld(bridge::Mem(), g_layout, i, &x, &place, &placed);
    if (r == ReadFail::None) {
        out->bone = x.t;
        out->hasBodyFwd = placed;
        out->bodyFwd = place.r2;
        out->boneIndex = i;
        strncpy_s(out->boneName, g_layout.skeleton.bones[i].c_str(), _TRUNCATE);
    }
    ReleaseSRWLockShared(&g_lock);
    if (r != ReadFail::None) {
        // About a second of failed frames: the finder looks again.
        if (g_failStreak.fetch_add(1, std::memory_order_relaxed) > 90) g_rediscover.store(true, std::memory_order_relaxed);
        *why = ReadFailText(r);
        return false;
    }
    g_failStreak.store(0, std::memory_order_relaxed);
    return true;
}

}  // namespace rv::acEyes
