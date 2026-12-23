// M3, the AC's eyes: the head's true transform, the running module (body/HeadXf.h, docs/HEAD-TRANSFORM.md).
// One thread of our own. It is woken by the anchor thread's read (once per game frame) and by Present, and:
// - takes the anchor thread's reads (a ring, one writer) and the detours' draw samples (a buffer the
//   recording threads only ever TRY to lock: a sample is dropped rather than waited for);
// - keeps the tracker (HeadXf.h): which drawn matrix sits on the head, and how steadily against each
//   memory source, under two pairings (the read just before the draw, and the one before that);
// - publishes what the detours look near, which keys they look at every frame, and the drawn head for the
//   head file's `source draw`;
// - with rubiconvr_head_xf.txt next to the game (checked every 250 ms): one block of lines a second in
//   rubiconvr_head_xf.log, and the head part's box and matrices (its CSModelDispEntity, body/HeadHide.h).
// Read-only: game memory through the bridge only, on this thread and the anchor thread (never the camera
// watcher's); nothing in the game is written, nothing in its exe is hooked.
#include "body/HeadXf.h"

#include <windows.h>
#include <share.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "body/BodyFind.h"
#include "body/HeadHide.h"
#include "bridge/Bridge.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "render/ListMirror.h"
#include "xr/StereoPose.h"

namespace rv::headxf {
namespace {

std::atomic<bool> g_started{false};
std::atomic<int> g_source{0};
std::atomic<bool> g_probe{false}, g_wantDraws{false};
std::atomic<uint64_t> g_entity{0};
std::atomic<uint32_t> g_frame{0};
std::atomic<int> g_credit{0};
HANDLE g_wake = nullptr;
std::wstring g_dir;
FILE* g_log = nullptr;  // our thread only
double g_qpcPerSec = 1;

// The anchor thread's reads: one writer, one reader.
constexpr uint32_t kRing = 256;
FrameRead g_ring[kRing];
std::atomic<uint32_t> g_ringW{0}, g_ringR{0};

// The detours' samples.
constexpr size_t kMostSamples = 2048;
SRWLOCK g_drawLock = SRWLOCK_INIT;
Sample g_samples[kMostSamples];  // g_drawLock
size_t g_sampleN = 0;            // g_drawLock
std::atomic<uint64_t> g_dropped{0}, g_looks{0}, g_hits{0};

stereo::SeqBox<Refs> g_refs;                 // our thread writes
std::atomic<uint64_t> g_refsTick{0};
stereo::SeqBox<DrawHead> g_draw;             // our thread writes
constexpr size_t kTrackedSize = 256;         // two places a key (its low bytes)
std::atomic<uint64_t> g_tracked[kTrackedSize];

int64_t Qpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

// The probe's log: our thread only. The format is checked like Log's (tools/check_formats.ps1).
void P(_Printf_format_string_ const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    std::vfprintf(g_log, fmt, a);
    va_end(a);
    std::fputc('\n', g_log);
}

void SetTracked(const std::vector<uint64_t>& keys) {
    uint64_t next[kTrackedSize] = {};
    for (uint64_t k : keys) {
        const size_t a = static_cast<size_t>(k) & (kTrackedSize - 1), b = static_cast<size_t>(k >> 8) & (kTrackedSize - 1);
        if (!next[a]) next[a] = k;
        else if (!next[b]) next[b] = k;
    }
    for (size_t i = 0; i < kTrackedSize; ++i) g_tracked[i].store(next[i], std::memory_order_relaxed);
}

// ---- The head part's entity (the probe only) -------------------------------------------------------------

struct PartFind {
    uint64_t player = 0;
    uint64_t entity = 0;
    std::string model;
    uint64_t lastTry = 0;
};

// The player's head part: its CSModelDispEntity (HeadHide.h; run41: HD_M_4010, the first set).
void FindHeadPart(PartFind* pf, uint64_t player, uint64_t now) {
    if (pf->player == player && (pf->entity || now - pf->lastTry < 10000)) return;
    pf->player = player;
    pf->entity = 0;
    pf->model.clear();
    pf->lastTry = now;
    g_entity.store(0, std::memory_order_relaxed);
    if (!player || !bridge::Has(bridge::Feature::BodyRead)) return;
    headhide::WalkSkip skip;
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::WorldChrManVtable);
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::PlayerInsVtable);
    headhide::WalkStats stats;
    const uint64_t t0 = GetTickCount64();
    const std::vector<headhide::EntitySet> sets = headhide::FindEntitySets(bridge::Mem(), player, skip, &stats);
    if (!sets.empty() && headhide::IsPlayerSet(sets[0])) {
        for (const headhide::Entity& e : sets[0].ents) {
            if (e.part != headhide::Part::Head) continue;
            pf->entity = e.addr;
            pf->model = e.model;
            break;
        }
    }
    g_entity.store(pf->entity, std::memory_order_relaxed);
    if (pf->entity)
        P("part: the head part %s: its entity 0x%llX (%d objects walked in %llu ms): its box (+0x40, +0x50) is read each frame, "
          "its matrices (+0x280..+0x680) each second",
          pf->model.c_str(), static_cast<unsigned long long>(pf->entity), stats.nodes,
          static_cast<unsigned long long>(GetTickCount64() - t0));
    else
        P("part: no head part entity found from the player (%zu sets, %d objects walked): tried again in 10 s", sets.size(),
          stats.nodes);
}

// The entity's rigid matrices near the head, once a second.
void LogPartMatrices(const PartFind& pf, const Refs& refs, const FrameRead& fr) {
    if (!pf.entity) return;
    constexpr uint32_t kFrom = 0x280, kBytes = 0x400;
    alignas(16) float buf[kBytes / 4];
    if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(pf.entity + kFrom), buf, kBytes)) return;
    std::string line;
    int shown = 0;
    ScanBlock(buf, kBytes / 4, 0, refs, nullptr, 0, [&](const Hit& h) {
        if (h.interp != kWorld || shown >= 6) return;
        const uint32_t off = kFrom + ((h.place >> 2) & 0x3FF) * 16;
        const V3 from = fr.poseChrOk ? fr.poseChr.t : fr.restChr.t;
        char t[160];
        std::snprintf(t, sizeof(t), "%s+0x%X %s (%.2f,%.2f,%.2f) %.2f m from the %s head", shown ? "; " : "", off,
                      drawhide::FormText(static_cast<int>(h.place & 3)), static_cast<double>(h.xf.t.x),
                      static_cast<double>(h.xf.t.y), static_cast<double>(h.xf.t.z),
                      static_cast<double>(camwrite::Len(h.xf.t - from)), fr.poseChrOk ? "pose" : "rest(chr)");
        line += t;
        ++shown;
    });
    P("part: %s's matrices within %.0f m of a head candidate: %s", pf.model.c_str(), static_cast<double>(kNear),
      line.empty() ? "none" : line.c_str());
}

// ---- The log ------------------------------------------------------------------------------------------------

struct Extra {
    StepStat poseModel;  // the pose's head in model space
    StepStat sim;        // PlayerIns +0x5F0 against the physics position
    StepStat rig;        // the camera rig's latched place (follow +0x160) against the physics position
    StepStat box;        // the head part's box centre against the pose (else the rest pose on the matrix)
    uint32_t reads = 0;
    void Reset() { *this = Extra{}; }
};

std::string JitterText(const StepStat& s) {
    char t[48];
    const float j = s.Jitter();
    if (j < 0) std::snprintf(t, sizeof(t), "-");
    else std::snprintf(t, sizeof(t), "%.3f", static_cast<double>(j));
    return t;
}

void LogSecond(const Tracker& tr, const FrameRead& fr, const Extra& ex, const DrawHead& best, int bestSlot) {
    if (!fr.valid) {
        P("heads: no read of the AC yet (%s)", fr.poseWhy && fr.poseWhy[0] ? fr.poseWhy : "the AC eyes have no anchor");
        return;
    }
    const V3 d5 = fr.acPos - fr.physPos, dr = fr.rigPos - fr.physPos;
    char phys[360] = "the physics module not read (no character matrix: body, pose and draw fall back)";
    if (fr.hasPhys) {
        char rig[96] = "the rig's latched place NOT READ (the matrix sits on the physics position)";
        if (fr.hasRig)
            std::snprintf(rig, sizeof(rig), "the rig's latched place = origin + (%.2f,%.2f,%.2f)", static_cast<double>(dr.x),
                          static_cast<double>(dr.y), static_cast<double>(dr.z));
        std::snprintf(phys, sizeof(phys), "origin (physics +0x60%s) (%.2f,%.2f,%.2f), the AC's front (its -Z) yaw %.0f; +0x5F0 = "
                      "origin + (%.2f,%.2f,%.2f); %s",
                      fr.offsetOn ? ", height offset ON" : "", static_cast<double>(fr.physPos.x), static_cast<double>(fr.physPos.y),
                      static_cast<double>(fr.physPos.z), static_cast<double>(body::YawDeg(FrontOf(fr.rec.chr))),
                      static_cast<double>(d5.x), static_cast<double>(d5.y), static_cast<double>(d5.z), rig);
    }
    P("heads: '%s' | %s | speed %.1f m/s | camera source %s, using %s", fr.bone, phys, static_cast<double>(fr.rec.speed),
      SourceText(SourceOf(fr.source)), UsedText(static_cast<Used>(fr.used)));
    char pose[256], poseT[96] = "-", box[160] = "-";
    if (fr.poseChrOk)
        std::snprintf(pose, sizeof(pose), "(%.2f,%.2f,%.2f) model (%.2f,%.2f,%.2f) [%s; %d of the pose's bones stale; its flags 0x%X%s]",
                      static_cast<double>(fr.poseChr.t.x), static_cast<double>(fr.poseChr.t.y), static_cast<double>(fr.poseChr.t.z),
                      static_cast<double>(fr.poseModel.x), static_cast<double>(fr.poseModel.y), static_cast<double>(fr.poseModel.z),
                      body::PoseHowText(static_cast<body::PoseHow>(fr.poseHow)), fr.poseDirty, fr.poseFlag,
                      fr.poseFlags ? "" : " (no flags array)");
    else
        std::snprintf(pose, sizeof(pose), "- (%s)", fr.poseWhy && fr.poseWhy[0] ? fr.poseWhy : "no moving pose found yet");
    if (fr.hasPoseToday)
        std::snprintf(poseT, sizeof(poseT), "(%.2f,%.2f,%.2f)", static_cast<double>(fr.poseToday.x),
                      static_cast<double>(fr.poseToday.y), static_cast<double>(fr.poseToday.z));
    if (fr.hasBox) {
        const V3 c = (fr.boxMin + fr.boxMax) * 0.5f, sz = fr.boxMax - fr.boxMin;
        std::snprintf(box, sizeof(box), "centre (%.2f,%.2f,%.2f) size (%.2f,%.2f,%.2f)", static_cast<double>(c.x),
                      static_cast<double>(c.y), static_cast<double>(c.z), static_cast<double>(sz.x), static_cast<double>(sz.y),
                      static_cast<double>(sz.z));
    }
    P("heads: rest(today) (%.2f,%.2f,%.2f) | pose(today) %s | rest(chr) %s(%.2f,%.2f,%.2f) | pose(chr) %s | head part box %s",
      static_cast<double>(fr.restToday.x), static_cast<double>(fr.restToday.y), static_cast<double>(fr.restToday.z), poseT,
      fr.rec.hasChr ? "" : "NOT READ ", static_cast<double>(fr.restChr.t.x), static_cast<double>(fr.restChr.t.y),
      static_cast<double>(fr.restChr.t.z), pose, box);
    if (fr.poseChrOk || fr.rec.hasChr) {
        const Xf& h = fr.poseChrOk ? fr.poseChr : fr.restChr;
        P("heads: the %s head's axes in the world: X (%.2f,%.2f,%.2f) yaw %.0f | Y (%.2f,%.2f,%.2f) yaw %.0f | Z (%.2f,%.2f,%.2f) "
          "yaw %.0f (the AC's front: yaw %.0f)",
          fr.poseChrOk ? "pose" : "rest(chr)", static_cast<double>(h.r0.x), static_cast<double>(h.r0.y),
          static_cast<double>(h.r0.z), static_cast<double>(body::YawDeg(h.r0)), static_cast<double>(h.r1.x),
          static_cast<double>(h.r1.y), static_cast<double>(h.r1.z), static_cast<double>(body::YawDeg(h.r1)),
          static_cast<double>(h.r2.x), static_cast<double>(h.r2.y), static_cast<double>(h.r2.z),
          static_cast<double>(body::YawDeg(h.r2)), static_cast<double>(body::YawDeg(FrontOf(fr.rec.chr))));
    }
    const V3 bm = ex.box.Mean();
    P("steady: std-dev of the frame-to-frame step while moving (m; - = under 2 steps): the pose's head in model space %s (%d "
      "steps) | +0x5F0 against the physics position %s, wander %.3f (%d steps) | the rig's latched place against the physics "
      "position %s, wander %.3f (%d steps) | the head part's box centre against the %s head %s, wander %.3f (%d steps), on "
      "average (%.2f,%.2f,%.2f) from it in the AC's axes | %u reads",
      JitterText(ex.poseModel).c_str(), ex.poseModel.steps, JitterText(ex.sim).c_str(), static_cast<double>(ex.sim.Spread()),
      ex.sim.steps, JitterText(ex.rig).c_str(), static_cast<double>(ex.rig.Spread()), ex.rig.steps,
      ex.box.n && fr.poseChrOk ? "pose" : "rest(chr)", JitterText(ex.box).c_str(),
      static_cast<double>(ex.box.Spread()), ex.box.steps, static_cast<double>(bm.x), static_cast<double>(bm.y),
      static_cast<double>(bm.z), ex.reads);

    std::vector<int> shared;
    const std::vector<int> top = tr.Top(10, &shared);
    size_t live = 0;
    for (const Slot& s : tr.Slots()) live += tr.Live(s) ? 1 : 0;
    P("draws: %s; %llu looks, %llu matrices near a head, %llu samples dropped this second; %zu live places, the nearest %zu "
      "(each `from`: the mean offset in the AC's axes x, up, forward, how far it wanders (std-dev) and the std-dev of its "
      "frame-to-frame step while the AC moves, against the read just before the draw / the same against the read before "
      "that):",
      !listmirror::Installed()                    ? "the list mirror is not installed (native stereo's hooks: rubiconvr_native.txt): no draws"
      : g_wantDraws.load(std::memory_order_relaxed) ? "looking" : "not looking (no fresh read of the AC)",
      static_cast<unsigned long long>(g_looks.exchange(0, std::memory_order_relaxed)),
      static_cast<unsigned long long>(g_hits.exchange(0, std::memory_order_relaxed)),
      static_cast<unsigned long long>(g_dropped.exchange(0, std::memory_order_relaxed)), live, top.size());
    for (size_t i = 0; i < top.size(); ++i) {
        const Slot& s = tr.Slots()[static_cast<size_t>(top[i])];
        std::string refs;
        for (int r = 0; r < kRefs; ++r) {
            const StepStat& a = s.st[0][r];
            if (!a.n) continue;
            const V3 m = a.Mean();
            char t[256];
            const V3 m1 = s.st[1][r].Mean();
            std::snprintf(t, sizeof(t), " | from %s (%.2f,%.2f,%.2f) %.2f m wander %.3f step %s / (%.2f,%.2f,%.2f) wander %.3f step %s (%d steps)",
                          s.interp == kRoot ? "the origin" : RefText(r), static_cast<double>(m.x), static_cast<double>(m.y),
                          static_cast<double>(m.z), static_cast<double>(camwrite::Len(m)), static_cast<double>(a.Spread()),
                          JitterText(a).c_str(), static_cast<double>(m1.x), static_cast<double>(m1.y), static_cast<double>(m1.z),
                          static_cast<double>(s.st[1][r].Spread()), JitterText(s.st[1][r]).c_str(), a.steps);
            refs += t;
            if (s.interp == kRoot) break;
        }
        P("draw #%zu%s: IB 0x%llX count %u first %u, %s, %s: at (%.2f,%.2f,%.2f); %d frames (%d this second); x%d draws at this "
          "place%s",
          i + 1, top[i] == bestSlot ? " (THE CAMERA'S with source draw)" : "",
          static_cast<unsigned long long>(s.ib), s.count, s.first, PlaceText(s.place).c_str(), InterpText(s.interp),
          static_cast<double>(s.last.t.x), static_cast<double>(s.last.t.y), static_cast<double>(s.last.t.z), s.frames, s.recent,
          shared[i], refs.c_str());
    }
    if (best.ok)
        P("draws: the drawn head for `source draw`: %s %s, (%.2f,%.2f,%.2f) in the AC's axes from its origin",
          PlaceText(best.place).c_str(), InterpText(best.interp), static_cast<double>(best.local.t.x),
          static_cast<double>(best.local.t.y), static_cast<double>(best.local.t.z));
    else
        P("draws: no drawn head for `source draw` yet (it needs a place seen in 20 frames a second within %.1f m of the %s head)",
          static_cast<double>(Tracker::kBestWithin), fr.poseChrOk ? "pose" : "rest(chr)");
    std::fflush(g_log);
}

// ---- Our thread ----------------------------------------------------------------------------------------------

void PollFile(uint64_t now) {
    static uint64_t last = 0;
    if (now - last < 250) return;
    last = now;
    const bool there = GetFileAttributesW((g_dir + kProbeFile).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (there == g_probe.load(std::memory_order_relaxed)) return;
    if (there) {
        if (!g_log) g_log = _wfsopen((g_dir + kProbeLog).c_str(), L"w", _SH_DENYNO);
        Log("headxf: %ls is there: the head transform probe %s (read-only -> %ls)", kProbeFile,
            g_log ? "ON" : "could not open its log", kProbeLog);
        if (!g_log) return;
        P("Rubicon Eyes head transform probe (docs/HEAD-TRANSFORM.md). Read-only. Every candidate for the head bone in the "
          "world, side by side, once a second.");
        P("today = on PlayerIns +0x5F0, the bone's height only (the eyes until now: `source rest`); chr = on the character's own "
          "matrix (the physics module's quaternion at the camera rig's latched copy of its position, else at the position "
          "itself): rest(chr) is `source body`, pose(chr) is `source pose`. draw #N = a rigid matrix in a draw's constants.");
    } else {
        Log("headxf: %ls is gone: the head transform probe OFF", kProbeFile);
        if (g_log) std::fflush(g_log);
        g_entity.store(0, std::memory_order_relaxed);
    }
    g_probe.store(there, std::memory_order_release);
}

DWORD WINAPI Thread(LPVOID) {
    const exiting::ThreadScope scope("head transform");
    Tracker tr;
    Extra ex;
    PartFind part;
    FrameRead fr;       // the newest read
    uint64_t frTick = 0, lastLog = 0, lastKeys = 0;
    uint64_t player = 0;
    std::vector<Sample> samples;
    samples.reserve(kMostSamples);
    while (!exiting::Leaving()) {
        WaitForSingleObject(g_wake, 20);
        const uint64_t now = GetTickCount64();
        PollFile(now);
        const bool probe = g_probe.load(std::memory_order_relaxed);
        const int source = g_source.load(std::memory_order_relaxed);
        // The anchor thread's reads.
        uint32_t r = g_ringR.load(std::memory_order_relaxed);
        const uint32_t w = g_ringW.load(std::memory_order_acquire);
        if (w - r > kRing) r = w - kRing;  // fell behind: the oldest are gone
        for (; r != w; ++r) {
            fr = g_ring[r % kRing];
            frTick = now;
            if (fr.player != player) {
                player = fr.player;
                tr.Reset();
                ex.Reset();
                if (probe) P("heads: ---- a new player object 0x%llX: starting again ----", static_cast<unsigned long long>(player));
            }
            if (!fr.valid) continue;
            tr.AddRead(fr.rec, g_qpcPerSec);
            fr.rec.speed = tr.Reads().back().speed;
            ++ex.reads;
            const bool moving = fr.rec.speed >= kMovingSpeed;
            if (fr.poseChrOk) ex.poseModel.Add(fr.poseModel, ex.reads, moving);
            if (fr.rec.hasChr) {
                ex.sim.Add(body::ToLocalDir(fr.rec.chr, fr.acPos - fr.physPos), ex.reads, moving);
                if (fr.hasRig) ex.rig.Add(body::ToLocalDir(fr.rec.chr, fr.rigPos - fr.physPos), ex.reads, moving);
                if (fr.hasBox)
                    ex.box.Add(body::ToLocalDir(fr.rec.chr, (fr.boxMin + fr.boxMax) * 0.5f - (fr.poseChrOk ? fr.poseChr.t : fr.restChr.t)),
                               ex.reads, moving);
            }
        }
        g_ringR.store(r, std::memory_order_release);
        // The detours' samples.
        samples.clear();
        AcquireSRWLockExclusive(&g_drawLock);
        samples.assign(g_samples, g_samples + g_sampleN);
        g_sampleN = 0;
        ReleaseSRWLockExclusive(&g_drawLock);
        for (const Sample& s : samples) tr.AddSample(s);
        // What the detours look near, and whether they look at all.
        const bool fresh = fr.valid && now - frTick <= 500;
        const bool want = (probe || source == static_cast<int>(Source::Draw)) && fresh && listmirror::Installed();
        if (want) {
            Refs refs;
            for (int i = 0; i < kRefs; ++i)
                if (fr.rec.has[i]) refs.centre[refs.n++] = fr.rec.ref[i];
            refs.hasOrigin = fr.rec.hasChr;
            refs.origin = fr.rec.chr.t;
            refs.hasRest = true;
            refs.restHead = fr.restModel;
            g_refs.Write(refs);
            g_refsTick.store(now, std::memory_order_relaxed);
        }
        g_wantDraws.store(want, std::memory_order_release);
        if (now - lastKeys >= 250) {
            lastKeys = now;
            SetTracked(want ? tr.Keys(kMostTracked) : std::vector<uint64_t>{});
        }
        // The drawn head for the camera.
        const int bestSlot = want ? tr.Best() : -1;
        const DrawHead best = tr.Head(bestSlot);
        g_draw.Write(best);
        if (probe && bridge::Started() && player) FindHeadPart(&part, player, now);
        if (now - lastLog >= 1000) {
            lastLog = now;
            if (probe) {
                if (now - frTick > 1500) fr.valid = false;
                LogSecond(tr, fr, ex, best, bestSlot);
                if (fresh) {
                    Refs refs;
                    if (g_refs.Read(&refs)) LogPartMatrices(part, refs, fr);
                }
            }
            tr.EndSecond();
        }
    }
    return 0;
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) g_dir.resize(slash + 1);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcPerSec = static_cast<double>(f.QuadPart);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void SetSource(int source) { g_source.store(source, std::memory_order_relaxed); }
int CurrentSource() { return g_source.load(std::memory_order_relaxed); }
bool ProbeOn() { return g_probe.load(std::memory_order_relaxed); }
bool WantDraws() { return g_wantDraws.load(std::memory_order_relaxed); }
uint64_t HeadEntity() { return g_entity.load(std::memory_order_relaxed); }
uint32_t Frame() { return g_frame.load(std::memory_order_relaxed); }

void PushRead(const FrameRead& r) {
    if (!g_started.load(std::memory_order_relaxed)) return;
    const uint32_t w = g_ringW.load(std::memory_order_relaxed);
    if (w - g_ringR.load(std::memory_order_acquire) >= kRing) return;  // our thread is stuck: this read is not kept
    g_ring[w % kRing] = r;
    g_ringW.store(w + 1, std::memory_order_release);
    if (g_wake) SetEvent(g_wake);
}

bool DrawRefs(Refs* out) { return g_refs.Read(out, 4); }

bool Tracked(uint64_t key) {
    return g_tracked[static_cast<size_t>(key) & (kTrackedSize - 1)].load(std::memory_order_relaxed) == key ||
           g_tracked[static_cast<size_t>(key >> 8) & (kTrackedSize - 1)].load(std::memory_order_relaxed) == key;
}

bool TakeLook() {
    return g_credit.load(std::memory_order_relaxed) > 0 && g_credit.fetch_sub(1, std::memory_order_relaxed) > 0;
}

void PushDraws(uint64_t ib, uint32_t count, uint32_t first, const Hit* hits, size_t n) {
    g_looks.fetch_add(1, std::memory_order_relaxed);
    if (!n) return;
    g_hits.fetch_add(n, std::memory_order_relaxed);
    Sample s;
    s.ib = ib;
    s.count = count;
    s.first = first;
    s.frame = g_frame.load(std::memory_order_relaxed);
    s.qpc = Qpc();
    if (!TryAcquireSRWLockExclusive(&g_drawLock)) {
        g_dropped.fetch_add(n, std::memory_order_relaxed);
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        if (g_sampleN >= kMostSamples) {
            g_dropped.fetch_add(n - i, std::memory_order_relaxed);
            break;
        }
        s.hit = hits[i];
        g_samples[g_sampleN++] = s;
    }
    ReleaseSRWLockExclusive(&g_drawLock);
}

void OnPresent() {
    if (!g_wantDraws.load(std::memory_order_relaxed)) return;
    g_frame.fetch_add(1, std::memory_order_relaxed);
    g_credit.store(kLooksPerFrame, std::memory_order_relaxed);
    if (g_wake) SetEvent(g_wake);
}

bool LatestDraw(DrawHead* out) {
    DrawHead d;
    if (!g_draw.Read(&d, 8) || !d.ok) return false;
    if (static_cast<double>(Qpc() - d.qpc) > 0.25 * g_qpcPerSec) return false;
    *out = d;
    return true;
}

}  // namespace rv::headxf
