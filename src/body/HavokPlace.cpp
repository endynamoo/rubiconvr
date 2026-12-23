// The AC's place from the game's physics world (body/HavokPlace.h, docs/PLACE-HAVOK.md). Read only:
// every access through the bridge's guarded memory; nothing is written, nothing in the exe touched.
//
// Our thread, four looks a second (only with rubiconvr_place_havok.txt):
// - the world: [CSHavokMan] +0x78 -> the wrapper +0x10 -> hknpWorld (each step checked by its vtable);
// - once a second the census: every body in the world's array (0xA0 each, `id & 0xFFFFFF` must name its
//   index), the moving ones (motionId != 0) within 60 m of the game camera are watched;
// - every 10 s the characters: a walk from the world (Havok objects only, 4 steps) to the signal slots
//   naming hknpCharacter*, and the proxies / character rigid bodies they hold;
// - once per player object (again every 30 s while nothing links) the owner index: a walk from the
//   player's PlayerIns (5 steps, 12000 objects); a watched body or proxy the player's objects point at
//   (or whose userData points back at the player) is the player's own;
// - each look: the watched bodies' transforms with the camera read before and after; the chase-offset
//   classifier (HavokWorld.h) per body;
// - the choice (owner first, then chase), published through a sequence lock for Havok::Latest;
// - each second, one compact `havok place: 1s:` line in rubiconvr.log.
// Switched live (Havok::Switch, from body/PlaceProbes.cpp's thread): while the file is away the thread
// reads nothing of the game's and publishes nothing; back, it starts afresh.
#include "body/HavokPlace.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/BodyFind.h"
#include "body/Havok.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/CleanExit.h"
#include "xr/StereoPose.h"

namespace rv::acplace {
namespace {

using bridge::Memory;
using bridge::PlausiblePointer;

FILE* g_log = nullptr;
std::once_flag g_once;
std::atomic<bool> g_on{false};      // the switch file is there (Havok::Switch)
stereo::SeqBox<HavokPlace> g_place;
std::atomic<uint64_t> g_world{0};   // the hknpWorld our thread uses (for ReadNow)

constexpr float kWatchRange = 60.0f;   // moving bodies this near the camera are watched
constexpr size_t kMostWatched = 64;
constexpr int kLookMs = 250;
constexpr int kBodyChunk = 512;        // bodies read at once (80 KB)

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

// The probe's log: our thread only. The format is checked like Log's (tools/check_formats.ps1).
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

std::unordered_map<uint64_t, std::string> g_classes;  // our thread

const std::string& ClassOf(uint64_t vt) {
    auto it = g_classes.find(vt);
    if (it != g_classes.end()) return it->second;
    return g_classes[vt] = body::RttiName(bridge::Mem(), vt);
}

// "hknpCharacterProxy", "vt +0x38A9858" (a game class: no RTTI), or "-" (no vtable).
std::string ObjectText(uint64_t obj) {
    uint64_t vt = 0;
    if (!PlausiblePointer(obj) || !bridge::Mem().Read(static_cast<uintptr_t>(obj), &vt) ||
        !body::IsVtable(bridge::Mem().Image(), vt))
        return "-";
    const std::string& c = ClassOf(vt);
    if (!c.empty()) return c;
    char s[32];
    std::snprintf(s, sizeof(s), "vt +0x%X", Rva(vt));
    return s;
}

// The game camera (cams 1, 0, 3), only a live one; `fovY` 0 when unreadable.
bool GameCamera(CamPose* out, float* fovY = nullptr) {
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

// The garage's camera FOV (AC-EYES.md 1b, AcEyes.h): no chase choice there.
bool GarageFov(float fovY) { return std::fabs(fovY - 0.48869f) < 0.002f; }

// ---- The world -----------------------------------------------------------------------------------------

struct WorldFind {
    uint64_t hm = 0, wrapper = 0, world = 0;
    std::string how;
    std::string why;
};

WorldFind FindWorld(Memory& m) {
    WorldFind f;
    const uint64_t base = m.Image().base;
    const uint64_t hknpVt = base + rva1900::kHknpWorldVtable;
    if (!m.Read(static_cast<uintptr_t>(base + rva1900::kCSHavokMan), &f.hm) || !PlausiblePointer(f.hm)) {
        f.why = "CSHavokMan is null or unreadable";
        return f;
    }
    if (!m.HasVtable(f.hm, base + rva1900::kCSHavokManVtable)) {
        f.why = "CSHavokMan's object has another vtable";
        return f;
    }
    if (!m.Read(static_cast<uintptr_t>(f.hm + kHavokManWorld), &f.wrapper) || !PlausiblePointer(f.wrapper)) {
        f.why = "CSHavokMan +0x78 (the world) is null";
        return f;
    }
    if (m.HasVtable(f.wrapper, hknpVt)) {
        f.world = f.wrapper;
        f.how = "CSHavokMan +0x78 is the hknpWorld itself";
        return f;
    }
    uint64_t vt = 0;
    m.Read(static_cast<uintptr_t>(f.wrapper), &vt);
    char line[160];
    uint64_t w = 0;
    if (m.Read(static_cast<uintptr_t>(f.wrapper + kWrapperHknp), &w) && m.HasVtable(w, hknpVt)) {
        f.world = w;
        std::snprintf(line, sizeof(line), "CSHavokMan +0x78 (wrapper, vt +0x%X%s) +0x10", Rva(vt),
                      Rva(vt) == rva1900::kPhysWorldVtable ? ", as read" : ", NOT the vtable read in the exe");
        f.how = line;
        return f;
    }
    uint64_t q[0x200 / 8] = {};
    if (m.ReadBytes(static_cast<uintptr_t>(f.wrapper), q, sizeof(q))) {
        for (size_t i = 1; i < std::size(q); ++i) {
            if (PlausiblePointer(q[i]) && m.HasVtable(q[i], hknpVt)) {
                f.world = q[i];
                std::snprintf(line, sizeof(line), "CSHavokMan +0x78 (wrapper, vt +0x%X) +0x%zX, FOUND BY SCAN", Rva(vt), i * 8);
                f.how = line;
                return f;
            }
        }
    }
    f.why = "no hknpWorld at CSHavokMan +0x78, +0x78 +0x10, or in the wrapper's first 0x200 bytes";
    return f;
}

struct HkArr {
    uint64_t data = 0;
    int32_t size = 0;
    uint32_t cap = 0;
};

bool ReadArr(Memory& m, uint64_t at, HkArr* a, int most) {
    if (!m.Read(static_cast<uintptr_t>(at), a) || !PlausiblePointer(a->data) || a->size <= 0) return false;
    if (a->size > most) a->size = most;
    return true;
}

struct MovingBody {
    int index = 0;
    BodyView b;
    float dist = 0;
};

struct Census {
    int slots = 0, inUse = 0, moving = 0, failedChunks = 0;
    int motions = 0;
    uint64_t bodies = 0, motionData = 0;
    std::vector<MovingBody> nearby;   // moving, within kWatchRange of the camera, nearest first
    uint64_t ms = 0;
};

bool TakeCensus(Memory& m, uint64_t world, const CamPose& cam, Census* c) {
    *c = Census{};
    const uint64_t t0 = GetTickCount64();
    HkArr bodies, motions;
    if (!ReadArr(m, world + kWorldBodies, &bodies, kMostBodies)) return false;
    c->bodies = bodies.data;
    c->slots = bodies.size;
    if (ReadArr(m, world + kWorldMotions, &motions, kMostBodies)) {
        c->motionData = motions.data;
        c->motions = motions.size;
    }
    std::vector<uint8_t> buf(static_cast<size_t>(kBodyChunk) * kBodySize);
    for (int first = 0; first < bodies.size; first += kBodyChunk) {
        const int n = std::min(kBodyChunk, bodies.size - first);
        if (!m.ReadBytes(static_cast<uintptr_t>(bodies.data + static_cast<uint64_t>(first) * kBodySize), buf.data(),
                         static_cast<size_t>(n) * kBodySize)) {
            ++c->failedChunks;
            continue;
        }
        for (int k = 0; k < n; ++k) {
            BodyView b;
            ParseBody(buf.data() + static_cast<size_t>(k) * kBodySize, &b);
            if (!BodyInUse(b, first + k)) continue;
            ++c->inUse;
            if (!BodyMoves(b)) continue;
            ++c->moving;
            const float d = camwrite::Len(b.xf.t - cam.pos);
            if (d <= kWatchRange) c->nearby.push_back({first + k, b, d});
        }
    }
    std::sort(c->nearby.begin(), c->nearby.end(), [](const MovingBody& a, const MovingBody& b) { return a.dist < b.dist; });
    c->ms = GetTickCount64() - t0;
    return true;
}

bool ReadBody(Memory& m, uint64_t bodies, int index, BodyView* out) {
    uint8_t raw[kBodySize];
    if (!m.ReadBytes(static_cast<uintptr_t>(bodies + static_cast<uint64_t>(index) * kBodySize), raw, sizeof(raw))) return false;
    ParseBody(raw, out);
    return true;
}

bool ReadMotionAt(Memory& m, const Census& c, uint32_t id, MotionView* out) {
    if (!c.motionData || id == 0 || static_cast<int>(id) >= c.motions) return false;
    uint8_t raw[kMotionSize];
    return m.ReadBytes(static_cast<uintptr_t>(c.motionData + static_cast<uint64_t>(id) * kMotionSize), raw, sizeof(raw)) &&
           ParseMotion(raw, out);
}

// ---- The characters, from the world ------------------------------------------------------------------

struct Character {
    uint64_t addr = 0;
    std::string cls;
    std::string path;    // from the hknpWorld
    ProxyView proxy;     // when a proxy that parsed
    bool parsed = false;
    int body = -1;       // its body's index, when its id names a body in use
};

std::vector<Character> FindCharacters(Memory& m, uint64_t world) {
    body::WalkLimits L;
    L.maxNodes = 6000;
    L.maxDepth = 4;
    L.plainDepth = 1;
    L.rootScan = kWorldReadSize;
    L.vtScan = 0x100;
    L.plainScan = 0x100;
    body::WalkResult w = body::Walk(m, world, L, {}, [](uint64_t vt) { return body::HavokCharacterClass(ClassOf(vt)); });
    std::vector<int> nodes = body::AddHavokCharacters(m, &w, [](uint64_t vt) { return ClassOf(vt); });
    std::vector<Character> out;
    for (int i : nodes) {
        Character c;
        c.addr = w.nodes[i].addr;
        c.cls = ClassOf(w.nodes[i].vtable);
        const std::string p = body::PathText(body::PathTo(w, i));
        c.path = p == "the player itself" ? "the world itself" : p;
        out.push_back(std::move(c));
    }
    PLog("characters: %zu found by a walk of %zu objects from the hknpWorld%s", out.size(), w.nodes.size(),
         w.full ? " (STOPPED at the object limit)" : "");
    return out;
}

// ---- The owner index: the player's objects -------------------------------------------------------------

struct OwnerIndex {
    uint64_t player = 0;
    body::WalkResult walk;
    std::unordered_map<uint64_t, int> at;   // object address -> its walk node
    uint64_t builtMs = 0;

    void Build(Memory& m, uint64_t p) {
        const auto& t = bridge::Table();
        body::WalkLimits L;
        L.maxNodes = 12000;
        L.maxDepth = 5;
        player = p;
        builtMs = GetTickCount64();
        walk = body::Walk(m, p, L, {t.Get(bridge::Addr::PlayerInsVtable), t.Get(bridge::Addr::WorldChrManVtable)},
                          [](uint64_t vt) { return ClassOf(vt).compare(0, 2, "hk") == 0; });
        at.clear();
        for (size_t i = 0; i < walk.nodes.size(); ++i) at.emplace(walk.nodes[i].addr, static_cast<int>(i));
        PLog("owner: the player 0x%llX: %zu objects within 5 steps%s (in %llu ms)", static_cast<unsigned long long>(p),
             walk.nodes.size(), walk.full ? " (STOPPED at the object limit)" : "",
             static_cast<unsigned long long>(GetTickCount64() - builtMs));
    }
    // The path from the player to `addr`, "" when the walk did not reach it; `steps` its length.
    std::string PathOf(uint64_t addr, int* steps) const {
        if (!addr) return {};
        auto it = at.find(addr);
        if (it == at.end()) return {};
        const body::NodePath p = body::PathTo(walk, it->second);
        *steps = p.steps;
        return body::PathText(p);
    }
};

// The object at `ud` (its first 0x100 bytes) holds a pointer to the player.
bool PointsBack(Memory& m, uint64_t ud, uint64_t player) {
    if (!PlausiblePointer(ud) || !player) return false;
    uint64_t q[0x100 / 8] = {};
    if (!m.ReadBytes(static_cast<uintptr_t>(ud), q, sizeof(q))) return false;
    return std::find(std::begin(q), std::end(q), player) != std::end(q);
}

// ---- The ground truth: PlayerIns +0x5F0 ------------------------------------------------------------------

struct WorldLite {
    uint64_t world = 0;
    std::string how;
};

// The primary world, and any other hknpWorld CSHavokMan's first 0x228 bytes reach (directly or through a
// wrapper's +0x10): the AC-eyes walk saw two physics worlds in run27.
std::vector<WorldLite> FindWorlds(Memory& m, const WorldFind& primary) {
    std::vector<WorldLite> out;
    if (primary.world) out.push_back({primary.world, primary.how});
    const uint64_t hknpVt = m.Image().base + rva1900::kHknpWorldVtable;
    uint64_t q[0x228 / 8] = {};
    if (!primary.hm || !m.ReadBytes(static_cast<uintptr_t>(primary.hm), q, sizeof(q))) return out;
    for (size_t i = 1; i < std::size(q); ++i) {
        if (!PlausiblePointer(q[i])) continue;
        uint64_t w = 0;
        char how[64];
        if (m.HasVtable(q[i], hknpVt)) {
            w = q[i];
            std::snprintf(how, sizeof(how), "CSHavokMan +0x%zX", i * 8);
        } else if (m.Read(static_cast<uintptr_t>(q[i] + kWrapperHknp), &w) && m.HasVtable(w, hknpVt)) {
            std::snprintf(how, sizeof(how), "CSHavokMan +0x%zX +0x10", i * 8);
        } else {
            continue;
        }
        bool have = false;
        for (const WorldLite& x : out) have |= x.world == w;
        if (!have) out.push_back({w, how});
    }
    return out;
}

struct TruthPick {
    uint64_t world = 0, bodies = 0;
    int index = -1;
    uint32_t id = 0;
    float dist = 1e9f;
    BodyView b;
    int inUse = 0, within = 0;
};

// The body in use (any motion) nearest `truth` in one world.
TruthPick NearestBody(Memory& m, uint64_t world, V3 truth) {
    TruthPick t;
    t.world = world;
    HkArr bodies;
    if (!ReadArr(m, world + kWorldBodies, &bodies, kMostBodies)) return t;
    t.bodies = bodies.data;
    std::vector<uint8_t> buf(static_cast<size_t>(kBodyChunk) * kBodySize);
    for (int first = 0; first < bodies.size; first += kBodyChunk) {
        const int n = std::min(kBodyChunk, bodies.size - first);
        if (!m.ReadBytes(static_cast<uintptr_t>(bodies.data + static_cast<uint64_t>(first) * kBodySize), buf.data(),
                         static_cast<size_t>(n) * kBodySize))
            continue;
        for (int k = 0; k < n; ++k) {
            BodyView b;
            ParseBody(buf.data() + static_cast<size_t>(k) * kBodySize, &b);
            if (!BodyInUse(b, first + k)) continue;
            ++t.inUse;
            const float d = camwrite::Len(b.xf.t - truth);
            if (d <= kTruthMatch) ++t.within;
            if (d < t.dist) {
                t.dist = d;
                t.index = first + k;
                t.id = b.id;
                t.b = b;
            }
        }
    }
    return t;
}

bool ReadTruth(Memory& m, uint64_t player, V3* out) {
    float f[3];
    if (!player || !m.ReadBytes(static_cast<uintptr_t>(player + kPlayerPos), f, sizeof(f))) return false;
    for (float v : f)
        if (!std::isfinite(v) || std::fabs(v) > 1e5f) return false;
    if (f[0] == 0 && f[1] == 0 && f[2] == 0) return false;
    *out = {f[0], f[1], f[2]};
    return true;
}

// ---- Watching ---------------------------------------------------------------------------------------------

struct Watched {
    int body = -1;        // a body's index (-1: a proxy without a body)
    uint32_t id = 0;
    uint64_t proxy = 0;   // the proxy it is or belongs to
    BodyView last;
    ProxyView lastProxy;
    MotionView motion;
    bool hasMotion = false;
    ChaseTrack track;
    std::string owner;    // the path from the player that reaches it ("" none)
    int ownerSteps = 99;  // its length (an enemy the player targets is further than its own parts)
    bool back = false;    // its userData points back at the player
    bool fresh = false;   // read at the newest look
    V3 Pos() const { return body >= 0 ? last.xf.t : lastProxy.xf.t; }
    const HkXf& Xf() const { return body >= 0 ? last.xf : lastProxy.xf; }
    uint64_t UserData() const { return body >= 0 ? last.userData : lastProxy.userData; }
    bool Owned() const { return !owner.empty() || back; }
};

uint64_t KeyOfBody(int index) { return static_cast<uint64_t>(index) + 1; }  // proxies: their address (never this small)

struct State {
    uint64_t player = 0;
    WorldFind wf;
    std::string lastWhy;
    Census census;
    bool haveCensus = false;
    std::vector<Character> chars;
    uint64_t charsMs = 0;
    OwnerIndex owner;
    std::unordered_map<uint64_t, Watched> watched;
    bool haveLook = false;
    CamPose lastCam;
    float fov = 0;
    uint64_t chosen = 0;  // the chosen watched key (0: none)
    How chosenHow = How::None;
    int cuts = 0;
    // The ground truth.
    std::vector<WorldLite> worlds;
    V3 truth, truthBefore;          // now, and a second ago
    bool haveTruth = false, haveBefore = false;
    TruthPick pick;                 // the body nearest the truth, over every world (each second)
    BodyView pickNow;               // read at the newest look
    MotionView pickMotion;
    bool pickMotionOk = false;
    bool pickFresh = false;         // read at the newest look and within kTruthMatch of the truth
};

void Note(State& s, const std::string& why) {
    if (why == s.lastWhy) return;
    s.lastWhy = why;
    PLog("world: %s", why.c_str());
    Log("havok place: %s", why.c_str());
}

void ResetWatch(State& s) {
    for (auto& [k, w] : s.watched) w.track.Reset();
}

// The census's moving bodies near the camera and every character join the watched set.
void UpdateWatched(State& s) {
    Memory& m = bridge::Mem();
    std::unordered_map<uint64_t, Watched> next;
    auto keep = [&](uint64_t key) -> Watched& {
        auto it = s.watched.find(key);
        if (it != s.watched.end()) return next[key] = std::move(it->second);
        return next[key];
    };
    for (const Character& c : s.chars) {
        if (!c.parsed) continue;
        Watched& w = keep(c.body >= 0 ? KeyOfBody(c.body) : c.addr);
        w.proxy = c.addr;
        if (c.body >= 0) {
            w.body = c.body;
        } else {
            w.lastProxy = c.proxy;
        }
    }
    for (const MovingBody& mb : s.census.nearby) {
        if (next.size() >= kMostWatched) break;
        const uint64_t key = KeyOfBody(mb.index);
        Watched& w = keep(key);
        if (w.id != mb.b.id) w.track.Reset();  // another body in the same slot
        w.body = mb.index;
        w.id = mb.b.id;
        w.last = mb.b;
    }
    s.watched = std::move(next);
    // Owner links and motions, once a second.
    for (auto& [key, w] : s.watched) {
        const uint64_t ud = w.UserData();
        w.ownerSteps = 99;
        w.owner = s.owner.PathOf(w.proxy, &w.ownerSteps);
        if (w.owner.empty()) w.owner = s.owner.PathOf(ud, &w.ownerSteps);
        if (w.owner.empty() && w.body >= 0)
            w.owner = s.owner.PathOf(s.census.bodies + static_cast<uint64_t>(w.body) * kBodySize, &w.ownerSteps);
        w.back = PointsBack(m, ud, s.player) || (w.proxy && PointsBack(m, w.lastProxy.userData, s.player));
        w.hasMotion = w.body >= 0 && ReadMotionAt(m, s.census, w.last.motionId, &w.motion);
    }
}

// One look: the watched bodies with the camera read before and after.
void Look(State& s, bool chaseAllowed) {
    Memory& m = bridge::Mem();
    CamPose before, after;
    float fov = 0;
    if (!GameCamera(&before, &fov)) return;
    for (auto& [key, w] : s.watched) {
        w.fresh = false;
        if (w.body >= 0) {
            BodyView b;
            if (!ReadBody(m, s.census.bodies, w.body, &b) || !BodyInUse(b, w.body) || (w.id && b.id != w.id)) continue;
            w.last = b;
            w.id = b.id;
            w.fresh = true;
        } else if (w.proxy) {
            uint8_t raw[kProxyReadSize];
            ProxyView p;
            if (!m.ReadBytes(static_cast<uintptr_t>(w.proxy), raw, sizeof(raw)) || !ParseProxy(raw, &p)) continue;
            w.lastProxy = p;
            w.fresh = true;
        }
    }
    if (!GameCamera(&after) || camwrite::Len(after.pos - before.pos) > 3.0f) return;
    CamPose cam = after;
    cam.pos = (before.pos + after.pos) * 0.5f;
    s.fov = fov;
    if (s.haveLook && camwrite::Len(cam.pos - s.lastCam.pos) > kCutJump) {
        ++s.cuts;
        ResetWatch(s);
        PLog("look: the camera jumped %.1f m: a cut or a load, every track starts again",
             camwrite::Len(cam.pos - s.lastCam.pos));
    }
    s.lastCam = cam;
    s.haveLook = true;
    if (!chaseAllowed) return;
    for (auto& [key, w] : s.watched)
        if (w.fresh) w.track.Add(cam, w.Pos());
}

// The choice: the player's own first, then the chase camera's; a chosen one is kept while it still
// holds (owned, or steady in the chase box).
void Choose(State& s, bool chaseAllowed) {
    auto stillGood = [&](const Watched& w, How how) {
        if (!w.fresh) return false;
        if (how == How::Owner) return w.Owned();
        return chaseAllowed && ChaseTrack::Holds(w.track.Get());
    };
    if (s.chosen) {
        auto it = s.watched.find(s.chosen);
        if (it != s.watched.end() && stillGood(it->second, s.chosenHow)) return;
    }
    uint64_t best = 0;
    How how = How::None;
    float bestScore = 1e9f;
    for (const auto& [key, w] : s.watched) {
        if (!w.fresh || !w.Owned()) continue;
        // Its userData pointing back at the player first, then the shortest path from the player (an enemy
        // the player targets is reached too, further away), then a character, then the nearest to where a
        // chase camera has the AC.
        const float score = (w.back ? 0.0f : 1e6f) + (w.back ? 0 : w.ownerSteps) * 1e4f + (w.proxy ? 0.0f : 1000.0f) +
                            camwrite::Len(CameraLocal(s.lastCam, w.Pos()) - V3{0, 0, 12});
        if (score < bestScore) {
            bestScore = score;
            best = key;
            how = How::Owner;
        }
    }
    if (!best && chaseAllowed) {
        for (const auto& [key, w] : s.watched) {
            if (!w.fresh) continue;
            const ChaseTrack::Stats st = w.track.Get();
            if (!ChaseTrack::Qualifies(st)) continue;
            const float score = st.spread + (w.proxy ? 0.0f : 0.5f);
            if (score < bestScore) {
                bestScore = score;
                best = key;
                how = How::Chase;
            }
        }
    }
    if (best == s.chosen && how == s.chosenHow) return;
    s.chosen = best;
    s.chosenHow = how;
    if (!best) {
        PLog("player: no choice (nothing linked from the player, nothing qualifies as the chase camera's)");
        return;
    }
    const Watched& w = s.watched[best];
    const V3 p = w.Pos();
    const V3 l = CameraLocal(s.lastCam, p);
    PLog("player: CHOSEN %s #%d (id 0x%X%s%s) as %s: at (%.2f, %.2f, %.2f), in the camera's frame (%.1f, %.1f, %.1f)%s%s",
         w.body >= 0 ? "body" : "proxy without a body", w.body, w.id, w.proxy ? ", a character " : "",
         w.proxy ? ObjectText(w.proxy).c_str() : "", HowText(how), p.x, p.y, p.z, l.x, l.y, l.z,
         w.owner.empty() ? "" : "; the player reaches it at ", w.owner.c_str());
    Log("havok place: the player's body chosen as %s: body #%d at (%.1f, %.1f, %.1f)", HowText(how), w.body, p.x, p.y, p.z);
}

void PublishChoice(const State& s) {
    HavokPlace p;
    p.tick = GetTickCount64();
    if (s.pickFresh) {
        p.how = How::Truth;
        p.body = s.pick.index;
        p.bodyId = s.pick.id;
        p.world = s.pick.world;
        p.pos = s.pickNow.xf.t;
        p.fwd = s.pickNow.xf.z;
        p.hasYaw = BodyYaw(s.pickNow.xf, &p.yawDeg);
        p.vel = s.pickMotionOk ? s.pickMotion.vel : V3{};
    } else if (s.chosen) {
        auto it = s.watched.find(s.chosen);
        if (it != s.watched.end() && it->second.fresh) {
            const Watched& w = it->second;
            p.how = s.chosenHow;
            p.body = w.body;
            p.bodyId = w.id;
            p.proxy = w.proxy;
            p.world = s.wf.world;
            p.pos = w.Pos();
            p.fwd = w.Xf().z;
            p.hasYaw = BodyYaw(w.Xf(), &p.yawDeg);
            p.vel = w.hasMotion ? w.motion.vel : w.lastProxy.vel;
        }
    }
    g_place.Write(p);
}

// ---- The log, once a second ---------------------------------------------------------------------------------

void LogSecond(const State& s, bool chaseAllowed) {
    const Census& c = s.census;
    const CamPose& cam = s.lastCam;
    PLog("world: hknpWorld 0x%llX; bodies %d slots, %d in use, %d moving, %zu within %.0f m of the camera (read in %llu ms%s); "
         "motions %d; camera (%.2f, %.2f, %.2f) facing %.1f deg, fov %.5f%s; %d cuts",
         static_cast<unsigned long long>(s.wf.world), c.slots, c.inUse, c.moving, c.nearby.size(), kWatchRange,
         static_cast<unsigned long long>(c.ms), c.failedChunks ? ", SOME CHUNKS UNREADABLE" : "", c.motions, cam.pos.x,
         cam.pos.y, cam.pos.z, YawOf(cam.fwd), s.fov, chaseAllowed ? "" : " (the garage's: no chase choice)", s.cuts);
    // The watched, nearest first; at most 16 lines.
    std::vector<const Watched*> list;
    for (const auto& [key, w] : s.watched) list.push_back(&w);
    std::sort(list.begin(), list.end(), [&](const Watched* a, const Watched* b) {
        return camwrite::Len(a->Pos() - cam.pos) < camwrite::Len(b->Pos() - cam.pos);
    });
    int lines = 0;
    for (const Watched* w : list) {
        if (++lines > 16) break;
        const V3 p = w->Pos();
        const V3 l = CameraLocal(cam, p);
        float yaw = 0;
        const bool hasYaw = BodyYaw(w->Xf(), &yaw);
        const V3 v = w->hasMotion ? w->motion.vel : w->lastProxy.vel;
        const ChaseTrack::Stats st = w->track.Get();
        char yawText[24], chase[160];
        if (hasYaw)
            std::snprintf(yawText, sizeof(yawText), "%.1f deg", yaw);
        else
            std::snprintf(yawText, sizeof(yawText), "none");
        std::snprintf(chase, sizeof(chase), "chase: %d looks, mean (%.1f, %.1f, %.1f), spread %.2f m, travel %.1f m, %.0f%% in the box%s",
                      st.looks, st.meanLocal.x, st.meanLocal.y, st.meanLocal.z, st.spread, st.travel, st.inBox * 100,
                      ChaseTrack::Qualifies(st) ? ", QUALIFIES" : (ChaseTrack::Holds(st) ? ", steady (not travelled)" : ""));
        const uint64_t key = w->body >= 0 ? KeyOfBody(w->body) : w->proxy;
        PLog("body #%d id 0x%X motion %u flags 0x%X filter 0x%X%s: at (%.2f, %.2f, %.2f), yaw %s, v (%.1f, %.1f, %.1f) %.1f m/s; "
             "%.1f m from the camera, in its frame (%.1f, %.1f, %.1f); userData 0x%llX (%s)%s%s%s%s%s; %s%s",
             w->body, w->id, w->last.motionId, w->last.flags, w->last.filter, w->fresh ? "" : " (NOT READ at the last look)",
             p.x, p.y, p.z, yawText, v.x, v.y, v.z, camwrite::Len(v), camwrite::Len(p - cam.pos), l.x, l.y, l.z,
             static_cast<unsigned long long>(w->UserData()), ObjectText(w->UserData()).c_str(), w->proxy ? "; character " : "",
             w->proxy ? ObjectText(w->proxy).c_str() : "", w->owner.empty() ? "" : "; OWNER: the player reaches it at ",
             w->owner.c_str(), w->back ? "; its userData POINTS BACK at the player" : "", chase,
             key == s.chosen ? "  <== THE PLAYER" : "");
    }
    for (const Character& ch : s.chars) {
        PLog("character 0x%llX %s at the world %s: %s", static_cast<unsigned long long>(ch.addr), ch.cls.c_str(), ch.path.c_str(),
             ch.parsed ? "" : "(its transform did not parse)");
        if (!ch.parsed) continue;
        const V3 p = ch.proxy.xf.t;
        PLog("character   at (%.2f, %.2f, %.2f), v (%.1f, %.1f, %.1f), body id 0x%X (%s), userData 0x%llX (%s), %.1f m from the camera",
             p.x, p.y, p.z, ch.proxy.vel.x, ch.proxy.vel.y, ch.proxy.vel.z, ch.proxy.bodyId,
             ch.body >= 0 ? "a body in use" : "names no body in use", static_cast<unsigned long long>(ch.proxy.userData),
             ObjectText(ch.proxy.userData).c_str(), camwrite::Len(p - cam.pos));
    }
    HavokPlace p;
    if (g_place.Read(&p) && p.how != How::None) {
        const V3 l = CameraLocal(cam, p.pos);
        PLog("player: %s body #%d at (%.2f, %.2f, %.2f), yaw %.1f deg%s, v %.1f m/s; %.1f m from the camera, in its frame "
             "(%.1f, %.1f, %.1f); the camera faces %.1f deg",
             p.how == How::Truth ? "TRUTH (+0x5F0)" : (p.how == How::Owner ? "OWNER" : "CHASE"), p.body, p.pos.x, p.pos.y, p.pos.z, p.hasYaw ? p.yawDeg : 0.0f,
             p.hasYaw ? "" : " (none: the rotation is the identity)", camwrite::Len(p.vel), camwrite::Len(p.pos - cam.pos), l.x,
             l.y, l.z, YawOf(cam.fwd));
    }
}

const char* HowShort(How h) {
    return h == How::Truth ? "TRUTH (+0x5F0)" : h == How::Owner ? "OWNER" : h == How::Chase ? "CHASE" : "none";
}

// Each second, the compact line in rubiconvr.log (the details are in the probe's own log).
void LogCompact(const State& s) {
    if (!s.wf.world || !s.haveCensus) {
        Log("havok place: 1s: %s", s.lastWhy.empty() ? "looking for the world" : s.lastWhy.c_str());
        return;
    }
    const Census& c = s.census;
    HavokPlace p;
    if (!g_place.Read(&p) || p.how == How::None || GetTickCount64() - p.tick > 1500) {
        Log("havok place: 1s: no player body (PlayerIns +0x5F0 %s); %d bodies in use, %d moving, %zu watched; census %llu ms",
            s.haveTruth ? "read, no body within 3 m" : "unreadable", c.inUse, c.moving, s.watched.size(),
            static_cast<unsigned long long>(c.ms));
        return;
    }
    char yaw[16];
    if (p.hasYaw) std::snprintf(yaw, sizeof(yaw), "%.1f", p.yawDeg);
    else std::snprintf(yaw, sizeof(yaw), "none");
    Log("havok place: 1s: %s body #%d (%.1f, %.1f, %.1f) yaw %s, %.1f m/s; %d bodies in use, %d moving, %zu watched; census "
        "%llu ms",
        HowShort(p.how), p.body, p.pos.x, p.pos.y, p.pos.z, yaw, camwrite::Len(p.vel), c.inUse, c.moving, s.watched.size(),
        static_cast<unsigned long long>(c.ms));
}

// The characters' views: proxies parsed (a character rigid body's layout is not reflected: its body id
// is looked for in its first 0x80 bytes, a uint32 naming a moving body in use).
void ReadCharacters(State& s) {
    Memory& m = bridge::Mem();
    for (Character& c : s.chars) {
        c.parsed = false;
        c.body = -1;
        uint8_t raw[kProxyReadSize];
        if (!m.ReadBytes(static_cast<uintptr_t>(c.addr), raw, sizeof(raw))) continue;
        if (c.cls == "hknpCharacterProxy") {
            c.parsed = ParseProxy(raw, &c.proxy);
            const int idx = static_cast<int>(c.proxy.bodyId & kIdMask);
            BodyView b;
            if (c.parsed && idx < s.census.slots && ReadBody(m, s.census.bodies, idx, &b) && BodyInUse(b, idx) && b.id == c.proxy.bodyId)
                c.body = idx;
        } else {
            for (uint32_t off = 8; off + 4 <= 0x80 && c.body < 0; off += 4) {
                uint32_t id = 0;
                std::memcpy(&id, raw + off, 4);
                const int idx = static_cast<int>(id & kIdMask);
                BodyView b;
                if (id == 0 || idx >= s.census.slots || !ReadBody(m, s.census.bodies, idx, &b) || !BodyInUse(b, idx) ||
                    b.id != id || !BodyMoves(b))
                    continue;
                c.body = idx;
                c.proxy.xf = b.xf;
                c.proxy.bodyId = id;
                c.parsed = true;
                PLog("character 0x%llX %s: its body id 0x%X at +0x%X", static_cast<unsigned long long>(c.addr), c.cls.c_str(), id, off);
            }
        }
    }
}

// Each second: the body nearest PlayerIns +0x5F0 in every world, logged with its turn and velocity, and
// the PlayerIns's own turn candidates around +0x5F0 against the heading it moved in.
void TruthSecond(State& s) {
    Memory& m = bridge::Mem();
    s.truthBefore = s.truth;
    s.haveBefore = s.haveTruth;
    s.haveTruth = ReadTruth(m, s.player, &s.truth);
    if (!s.haveTruth) {
        PLog("truth: PlayerIns +0x5F0 unreadable or zero (player 0x%llX)", static_cast<unsigned long long>(s.player));
        s.pick = TruthPick{};
        return;
    }
    s.worlds = FindWorlds(m, s.wf);
    TruthPick best;
    for (const WorldLite& w : s.worlds) {
        const TruthPick t = NearestBody(m, w.world, s.truth);
        float yaw = 0;
        const bool hasYaw = t.index >= 0 && BodyYaw(t.b.xf, &yaw);
        PLog("truth: world 0x%llX (%s): %d bodies in use, %d within %.0f m of +0x5F0; nearest #%d id 0x%X motion %u flags 0x%X "
             "filter 0x%X, %.2f m off, at (%.2f, %.2f, %.2f), yaw %.1f%s, userData 0x%llX (%s)",
             static_cast<unsigned long long>(w.world), w.how.c_str(), t.inUse, t.within, kTruthMatch, t.index, t.id, t.b.motionId,
             t.b.flags, t.b.filter, t.dist, t.b.xf.t.x, t.b.xf.t.y, t.b.xf.t.z, yaw, hasYaw ? "" : " (none: identity)",
             static_cast<unsigned long long>(t.b.userData), ObjectText(t.b.userData).c_str());
        if (t.dist < best.dist) best = t;
    }
    if (best.index != s.pick.index || best.world != s.pick.world) {
        PLog("truth: the player's body is now #%d in world 0x%llX (%.2f m from +0x5F0%s)", best.index,
             static_cast<unsigned long long>(best.world), best.dist, best.dist <= kTruthMatch ? "" : ": TOO FAR, not used");
        if (best.dist <= kTruthMatch)
            Log("havok place: the AC's body found: #%d in world 0x%llX, %.2f m from PlayerIns +0x5F0", best.index,
                static_cast<unsigned long long>(best.world), best.dist);
    }
    s.pick = best;
    // The heading it moved in over the last second (more than 3 m), to tell which turn is the AC's.
    float heading = 0;
    bool moving = false;
    if (s.haveBefore) {
        const V3 d = s.truth - s.truthBefore;
        moving = std::sqrt(d.x * d.x + d.z * d.z) > 3.0f;
        if (moving) heading = YawOf(d);
    }
    std::string line;
    char part[64];
    float bodyYaw = 0;
    if (best.index >= 0 && BodyYaw(best.b.xf, &bodyYaw)) {
        std::snprintf(part, sizeof(part), " body #%d +Z %.1f", best.index, bodyYaw);
        line += part;
        if (moving) {
            std::snprintf(part, sizeof(part), " (off %.0f)", body::YawDiffDeg(bodyYaw, heading));
            line += part;
        }
        line += ";";
    }
    uint8_t raw[kTurnScanTo - kTurnScanFrom];
    TurnCandidate c[24];
    int n = 0;
    if (m.ReadBytes(static_cast<uintptr_t>(s.player + kTurnScanFrom), raw, sizeof(raw)))
        n = TurnCandidates(raw, sizeof(raw), kTurnScanFrom, c, 24);
    for (int i = 0; i < n; ++i) {
        std::snprintf(part, sizeof(part), " +0x%X %s %.1f", c[i].off, c[i].kind == TurnKind::Quat ? "quat" : "rows", c[i].yawDeg);
        line += part;
        if (moving) {
            std::snprintf(part, sizeof(part), " (off %.0f)", body::YawDiffDeg(c[i].yawDeg, heading));
            line += part;
        }
    }
    PLog("turn: +0x5F0 at (%.2f, %.2f, %.2f), %s%.1f deg; the camera faces %.1f; candidates:%s%s", s.truth.x, s.truth.y, s.truth.z,
         moving ? "moving toward " : "standing (no heading), ", moving ? heading : 0.0f, YawOf(s.lastCam.fwd), line.c_str(),
         n ? "" : " PlayerIns +0x500..+0x700: no quaternion or rotation rows");
}

// Each look: the picked body, kept while within kTruthMatch of the truth.
void TruthLook(State& s) {
    s.pickFresh = false;
    if (s.pick.index < 0 || s.pick.dist > kTruthMatch || !s.pick.bodies) return;
    Memory& m = bridge::Mem();
    BodyView b;
    if (!ReadBody(m, s.pick.bodies, s.pick.index, &b) || !BodyInUse(b, s.pick.index) || b.id != s.pick.id) return;
    V3 truth;
    if (!ReadTruth(m, s.player, &truth) || camwrite::Len(b.xf.t - truth) > kTruthMatch) return;
    s.pickNow = b;
    s.pickFresh = true;
    s.pickMotionOk = false;
    HkArr motions;
    uint8_t raw[kMotionSize];
    if (b.motionId && ReadArr(m, s.pick.world + kWorldMotions, &motions, kMostBodies) && static_cast<int>(b.motionId) < motions.size &&
        m.ReadBytes(static_cast<uintptr_t>(motions.data + static_cast<uint64_t>(b.motionId) * kMotionSize), raw, sizeof(raw)))
        s.pickMotionOk = ParseMotion(raw, &s.pickMotion);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("physics probe");
    State s;
    uint64_t lastSecond = 0, lastWorldTry = 0, lastCompact = 0;
    bool saidOff = false, wasOn = false;
    while (!exiting::Leaving()) {
        Sleep(kLookMs);
        // The switch: off, nothing of the game's is read and nothing published; on again, a fresh start.
        if (!g_on.load(std::memory_order_acquire)) {
            if (wasOn) {
                g_place.Write(HavokPlace{});  // how None: Latest says no
                g_world.store(0, std::memory_order_relaxed);
                PLog("world: ---- switched OFF (%ls removed): nothing read ----", kHavokProbeFile);
                Log("havok place: switched OFF (%ls removed): the probe reads nothing", kHavokProbeFile);
                wasOn = false;
            }
            continue;
        }
        if (!wasOn) {
            s = State{};
            lastSecond = lastWorldTry = lastCompact = 0;
            saidOff = false;
            wasOn = true;
            PLog("world: ---- switched ON (%ls there) ----", kHavokProbeFile);
        }
        if (GetTickCount64() - lastCompact >= 1000) {  // the state the last looks left
            lastCompact = GetTickCount64();
            LogCompact(s);
        }
        if (!bridge::Started()) continue;
        Memory& m = bridge::Mem();
        if (!bridge::Table().knownBuild || !bridge::Has(bridge::Feature::CameraRead) || !bridge::Has(bridge::Feature::PlayerRead)) {
            if (!saidOff) {
                Note(s, "OFF: not the known build (the Havok offsets are 1.9.0.0's, no signatures yet) or no camera / "
                        "player read (rubiconvr_bridge_status.txt)");
                saidOff = true;
            }
            cleanexit::Pause(5000);
            continue;
        }
        const uint64_t now = GetTickCount64();
        // The world, checked each second (a load makes a new one).
        if (!s.wf.world || now - lastWorldTry >= 1000) {
            lastWorldTry = now;
            WorldFind f = FindWorld(m);
            if (f.world != s.wf.world) {
                s.watched.clear();
                s.chars.clear();
                s.charsMs = 0;
                s.chosen = 0;
                s.chosenHow = How::None;
                s.haveCensus = false;
                if (f.world) {
                    PLog("world: ---- hknpWorld 0x%llX: [CSHavokMan 0x%llX] %s ----", static_cast<unsigned long long>(f.world),
                         static_cast<unsigned long long>(f.hm), f.how.c_str());
                    s.lastWhy.clear();
                }
            }
            s.wf = f;
            g_world.store(f.world, std::memory_order_relaxed);
            if (!f.world) {
                Note(s, f.why);
                g_place.Write(HavokPlace{now});
                continue;
            }
        }
        // The player and its owner index.
        const body::PlayerFind pf = body::FindPlayer(m, bridge::Table());
        if (pf.player != s.player) {
            s.player = pf.player;
            s.chosen = 0;
            s.chosenHow = How::None;
            if (s.player) {
                PLog("owner: ---- a new player object 0x%llX ----", static_cast<unsigned long long>(s.player));
                s.owner.Build(m, s.player);
            } else {
                s.owner = OwnerIndex{};
                PLog("owner: no player (%s)", pf.why);
            }
        }
        float fov = 0;
        CamPose cam;
        if (!GameCamera(&cam, &fov)) {
            Note(s, "no live game camera");
            continue;
        }
        const bool chaseAllowed = !GarageFov(fov);
        const bool second = now - lastSecond >= 1000;
        if (second) {
            lastSecond = now;
            if (!TakeCensus(m, s.wf.world, cam, &s.census)) {
                Note(s, "the world's body array is unreadable");
                continue;
            }
            s.haveCensus = true;
            if (now - s.charsMs >= 10000) {
                s.charsMs = now;
                s.chars = FindCharacters(m, s.wf.world);
            }
            ReadCharacters(s);
            bool anyOwned = false;
            for (const auto& [k, w] : s.watched) anyOwned |= w.Owned();
            if (s.player && !anyOwned && now - s.owner.builtMs >= 30000) s.owner.Build(m, s.player);
            UpdateWatched(s);
        }
        if (!s.haveCensus) continue;
        if (second) TruthSecond(s);
        TruthLook(s);
        Look(s, chaseAllowed);
        Choose(s, chaseAllowed);
        PublishChoice(s);
        if (second) LogSecond(s, chaseAllowed);
    }
    return 0;
}

}  // namespace

// The switch thread only (one caller): the first `on` opens the log and starts our thread.
void Havok::Switch(bool on) {
    static bool started = false;
    if (!on) {
        g_on.store(false, std::memory_order_release);
        return;
    }
    if (started && !g_on.load(std::memory_order_relaxed)) Log("havok place: %ls is back: the probe runs again", kHavokProbeFile);
    started = true;
    g_on.store(true, std::memory_order_release);
    std::call_once(g_once, [] {
        const std::wstring dir = ExeDir();
        g_log = _wfopen((dir + kHavokProbeLog).c_str(), L"w");
        Log("havok place: %ls is there: the AC's place from the physics world (read-only, %ls %s)", kHavokProbeFile,
            kHavokProbeLog, g_log ? "open" : "COULD NOT BE OPENED");
        PLog("Rubicon Eyes: the AC's place from Havok's world (docs/PLACE-HAVOK.md). Read-only. [CSHavokMan +0x%X] +0x78 "
             "-> wrapper +0x10 -> hknpWorld (vt +0x%X); bodies at +0x38 (0x%X each), motions at +0x168 (0x%X each)",
             rva1900::kCSHavokMan, rva1900::kHknpWorldVtable, kBodySize, kMotionSize);
        if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    });
}

bool Havok::Latest(HavokPlace* out) {
    HavokPlace p;
    if (!g_on.load(std::memory_order_acquire) || !g_place.Read(&p) || p.how == How::None || GetTickCount64() - p.tick > 300)
        return false;
    *out = p;
    return true;
}

bool Havok::Latest(V3* pos, float* yawDeg) {
    HavokPlace p;
    if (!Latest(&p)) return false;
    *pos = p.pos;
    *yawDeg = p.hasYaw ? p.yawDeg : std::nanf("");
    return true;
}

bool Havok::ReadNow(HavokPlace* out) {
    HavokPlace p;
    if (!g_on.load(std::memory_order_acquire) || !g_place.Read(&p) || p.how == How::None) return false;
    Memory& m = bridge::Mem();
    const uint64_t world = p.world ? p.world : g_world.load(std::memory_order_relaxed);
    HkXf xf;
    if (p.body >= 0) {
        uint64_t bodies = 0;
        if (!world || !m.Read(static_cast<uintptr_t>(world + kWorldBodies), &bodies) || !PlausiblePointer(bodies)) return false;
        BodyView b;
        if (!ReadBody(m, bodies, p.body, &b) || !BodyInUse(b, p.body) || b.id != p.bodyId) return false;
        xf = b.xf;
    } else {
        uint8_t raw[kProxyReadSize];
        ProxyView v;
        if (!p.proxy || !m.ReadBytes(static_cast<uintptr_t>(p.proxy), raw, sizeof(raw)) || !ParseProxy(raw, &v)) return false;
        xf = v.xf;
        p.vel = v.vel;
    }
    p.pos = xf.t;
    p.fwd = xf.z;
    p.hasYaw = BodyYaw(xf, &p.yawDeg);
    p.tick = GetTickCount64();
    *out = p;
    return true;
}

}  // namespace rv::acplace
