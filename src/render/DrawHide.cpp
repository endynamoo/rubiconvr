// M3, the AC's own head out of the view at the draw level: the running module (body/DrawHide.h,
// docs/HEAD-HIDE.md 9). Written new. Two parts:
// - OnEvent, called from the list mirror's detours in D3D12Core.dll (render/ListMirror.h SetDrawEvent) on the
//   threads that record the game's lists: it keeps what each list has bound, looks at a few draws a frame
//   (their constants, read from the probe's own mapping of the game's upload memory), and says which indexed
//   draws are left out. Nothing in the game's exe is hooked, read or written.
// - one thread of our own: the switch file (rubiconvr_head_hide.txt, every 250 ms), the AC eyes' gate and the
//   head's steadiness (every 50 ms), the table's upkeep and the log (once a second while a draw word is there).
#include "body/DrawHide.h"

#include <windows.h>

#include <emmintrin.h>
#include <share.h>
#include <smmintrin.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/AcEyes.h"
#include "body/HeadXf.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"

namespace rv::drawhide {
namespace {

constexpr const wchar_t* kFile = L"rubiconvr_head_hide.txt";  // HeadHide.h kHideFile: one file, two sets of words
constexpr DWORD kTickMs = 50;
constexpr uint64_t kFileMs = 250;
constexpr uint64_t kForgetMs = 5000;  // the gate off this long: the keys are a past sortie's

std::wstring g_dir;
std::atomic<bool> g_started{false};

// ---- What the detours read (set by our thread) ---------------------------------------------------------------

std::atomic<bool> g_active{false};  // a draw word in the file AND the AC eyes' gate on
std::atomic<bool> g_learn{false}, g_draws{false}, g_hideShadows{false}, g_steady{false};
std::atomic<float> g_radius{kDefaultRadius};
std::atomic<uint32_t> g_epoch{1};   // raised when the lists' kept state must be dropped
std::atomic<bool> g_listening{false};  // the detours kept the lists' state in the last event
std::atomic<int> g_frameCredit{0};  // looks left this frame (OnPresent refills it)
// The file's `key` (first kMostForced) and `keep` (the rest) lists.
std::atomic<uint64_t> g_listIb[kMostForced * 2];
std::atomic<uint32_t> g_listCount[kMostForced * 2];
std::atomic<uint32_t> g_forcedN{0}, g_keptN{0};

KeyTable g_keys;
PlaceStats g_places;

// The per-second counts (relaxed; the draw counts only while `learn` is on).
std::atomic<uint64_t> g_drawsIn[static_cast<int>(Pass::Count)];  // indexed draws by Pass
std::atomic<uint64_t> g_otherDraws{0}, g_instanced{0}, g_looks{0}, g_blind{0}, g_skipped{0}, g_full{0}, g_noAnchor{0};

// ---- A list's kept state -----------------------------------------------------------------------------------

struct ListState {
    uint64_t ib = 0;
    uint64_t cbv[kRoots] = {};
    uint64_t table[kRoots] = {};
    Pass pass = Pass::Unknown;
    uint32_t drawNo = 0;
    uint32_t xfNo = 0;  // the head transform's own draw counter
    uint32_t epoch = 0;
};

SRWLOCK g_listLock = SRWLOCK_INIT;
std::unordered_map<void*, ListState*> g_lists;  // never freed: the game makes few lists
thread_local void* t_list = nullptr;
thread_local ListState* t_state = nullptr;

// A list is recorded by one thread at a time, so its state needs no lock; the hot path is one compare.
ListState* StateOf(void* list) {
    if (list == t_list) return t_state;
    AcquireSRWLockShared(&g_listLock);
    auto it = g_lists.find(list);
    ListState* s = it != g_lists.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_listLock);
    if (!s) {
        AcquireSRWLockExclusive(&g_listLock);
        ListState*& slot = g_lists[list];
        if (!slot) slot = new ListState;
        s = slot;
        ReleaseSRWLockExclusive(&g_listLock);
    }
    t_list = list;
    t_state = s;
    return s;
}

// ---- One look ---------------------------------------------------------------------------------------------------

// Upload memory is write-combined on the CPU side: streaming loads (NsReplay.cpp's way). Guarded: the game may
// free a buffer while we read our mapping's neighbour.
bool StreamRead(float* dst, const uint8_t* src, size_t bytes) {
    __try {
        if (reinterpret_cast<uintptr_t>(src) & 15) {
            std::memcpy(dst, src, bytes);
        } else {
            auto* d = reinterpret_cast<__m128i*>(dst);
            auto* s = reinterpret_cast<__m128i*>(const_cast<uint8_t*>(src));
            for (size_t i = 0; i < bytes / 16; ++i) _mm_store_si128(d + i, _mm_stream_load_si128(s + i));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

void Block(uint64_t va, uint32_t limit, int source, P3 head, float radius, const P3* cameras, size_t nCameras, Look* look) {
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!va || !nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) return;  // GPU-only memory: not readable here
    size_t bytes = avail < limit ? avail : limit;
    if (bytes > kReadBytes) bytes = kReadBytes;
    bytes &= ~static_cast<size_t>(15);
    if (bytes < 48) return;
    alignas(16) float buf[kReadBytes / 4];
    if (!StreamRead(buf, cpu, bytes)) return;
    LookAt(buf, bytes / 4, source, head, radius, cameras, nCameras, &g_places, look);
}

void LookNow(const ListState* s, int at) {
    acEyes::Anchor anchor;
    if (!acEyes::Peek(&anchor)) {
        g_noAnchor.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const P3 head{anchor.bone.x, anchor.bone.y, anchor.bone.z};
    const float radius = g_radius.load(std::memory_order_relaxed);
    // The cameras written lately (ours and the game's own values): their matrices are not an object's.
    camwrite::CameraCandidate cand[kMostCameras];
    P3 cameras[kMostCameras];
    const size_t nCameras = camwrite::CameraCandidates(cand, kMostCameras);
    for (size_t i = 0; i < nCameras; ++i) cameras[i] = {cand[i].world[12], cand[i].world[13], cand[i].world[14]};
    Look look;
    for (int root = 0; root < kRoots; ++root) {
        if (s->cbv[root]) Block(s->cbv[root], kReadBytes, SourceOfRoot(root), head, radius, cameras, nCameras, &look);
        if (!s->table[root]) continue;
        for (int k = 0; k < kTableCbvs; ++k) {
            uint64_t va = 0;
            uint32_t size = 0;
            if (nsreplay::TableCbv(s->table[root], static_cast<unsigned>(k), &va, &size))
                Block(va, size, SourceOfTable(root, k), head, radius, cameras, nCameras, &look);
        }
    }
    KeyStat& st = g_keys.Stat(at);
    st.allLooks.fetch_add(1, std::memory_order_relaxed);
    g_looks.fetch_add(1, std::memory_order_relaxed);
    if (look.blocks == 0) {
        st.blind.fetch_add(1, std::memory_order_relaxed);
        g_blind.fetch_add(1, std::memory_order_relaxed);
    }
    if (look.place >= 0) {
        st.last.store(look.nearest, std::memory_order_relaxed);
        if (look.nearest < st.nearest.load(std::memory_order_relaxed)) {
            st.nearest.store(look.nearest, std::memory_order_relaxed);
            st.place.store(look.place, std::memory_order_relaxed);
        }
    }
    if (Counts(look)) g_keys.Count(at, IsHit(look, radius));
}

// ---- The head's transform from the draws (body/HeadXf.h, docs/HEAD-TRANSFORM.md) ---------------------------------
// Only while its probe is on or the head file says `source draw`: a few draws a frame in the view's passes are
// looked at for rigid matrices near the head candidates; what is found goes to its tracker. Never skips a draw.

void XfBlock(uint64_t va, uint32_t limit, int source, const headxf::Refs& refs, const P3* cameras, size_t nCameras,
             headxf::Hit* hits, size_t most, size_t* n) {
    uint8_t* cpu = nullptr;
    size_t avail = 0;
    if (!va || !nsprobe::UploadCpu(va, &cpu, &avail) || !cpu) return;
    size_t bytes = avail < limit ? avail : limit;
    if (bytes > headxf::kReadBytes) bytes = headxf::kReadBytes;
    bytes &= ~static_cast<size_t>(15);
    if (bytes < 48) return;
    alignas(16) float buf[headxf::kReadBytes / 4];
    if (!StreamRead(buf, cpu, bytes)) return;
    headxf::ScanBlock(buf, bytes / 4, source, refs, cameras, nCameras, [&](const headxf::Hit& h) {
        if (*n < most) hits[(*n)++] = h;
    });
}

void XfDraw(ListState* s, uint32_t count, uint32_t first) {
    if (s->pass != Pass::View || !s->ib) return;
    const uint64_t key = KeyId(s->ib, count, first);
    if (!headxf::WantsLook(headxf::Tracked(key), ++s->xfNo, headxf::Frame()) || !headxf::TakeLook()) return;
    headxf::Refs refs;
    if (!headxf::DrawRefs(&refs)) return;
    camwrite::CameraCandidate cand[kMostCameras];
    P3 cameras[kMostCameras];
    const size_t nCameras = camwrite::CameraCandidates(cand, kMostCameras);
    for (size_t i = 0; i < nCameras; ++i) cameras[i] = {cand[i].world[12], cand[i].world[13], cand[i].world[14]};
    constexpr size_t kMostHits = 24;
    headxf::Hit hits[kMostHits];
    size_t n = 0;
    for (int root = 0; root < kRoots; ++root) {
        if (s->cbv[root]) XfBlock(s->cbv[root], headxf::kReadBytes, SourceOfRoot(root), refs, cameras, nCameras, hits, kMostHits, &n);
        if (!s->table[root]) continue;
        for (int k = 0; k < kTableCbvs; ++k) {
            uint64_t va = 0;
            uint32_t size = 0;
            if (nsreplay::TableCbv(s->table[root], static_cast<unsigned>(k), &va, &size))
                XfBlock(va, size, SourceOfTable(root, k), refs, cameras, nCameras, hits, kMostHits, &n);
        }
    }
    headxf::PushDraws(s->ib, count, first, hits, n);
}

// ---- The detours' side ------------------------------------------------------------------------------------------

bool OnDraw(ListState* s, uint32_t count, uint32_t first, uint32_t instances) {
    const bool learn = g_learn.load(std::memory_order_relaxed);
    const Pass pass = s->pass;
    if (learn) {
        g_drawsIn[static_cast<int>(pass)].fetch_add(1, std::memory_order_relaxed);
        if (instances > 1) g_instanced.fetch_add(1, std::memory_order_relaxed);
    }
    if (!Watched(pass, g_hideShadows.load(std::memory_order_relaxed)) || !s->ib) return false;
    bool made = false;
    const int at = g_keys.Find(KeyId(s->ib, count, first), &made);
    if (at < 0) {
        g_full.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    KeyStat& st = g_keys.Stat(at);
    if (made) {
        st.ib.store(s->ib, std::memory_order_relaxed);
        st.count.store(count, std::memory_order_relaxed);
        st.first.store(first, std::memory_order_relaxed);
        const uint32_t forced = g_forcedN.load(std::memory_order_acquire), kept = g_keptN.load(std::memory_order_acquire);
        for (uint32_t i = 0; i < kMostForced * 2; ++i) {
            const bool keepList = i >= kMostForced;
            if ((keepList ? i - kMostForced : i) >= (keepList ? kept : forced)) continue;
            if (g_listIb[i].load(std::memory_order_relaxed) == s->ib && g_listCount[i].load(std::memory_order_relaxed) == count)
                g_keys.OrFlags(at, keepList ? kFlagKept : kFlagForced);
        }
    }
    if (learn) st.seen.fetch_add(1, std::memory_order_relaxed);
    uint8_t flags = g_keys.Flags(at);
    if (WantsLook(flags, ++s->drawNo) && g_steady.load(std::memory_order_relaxed) &&
        g_frameCredit.load(std::memory_order_relaxed) > 0 && g_frameCredit.fetch_sub(1, std::memory_order_relaxed) > 0) {
        LookNow(s, at);
        flags = g_keys.Flags(at);
    }
    if (SkipKey(flags) && g_draws.load(std::memory_order_relaxed)) {
        g_skipped.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

bool OnEvent(void* list, int kind, uint64_t a, uint64_t b, uint64_t c) {
    const bool hide = g_active.load(std::memory_order_relaxed), xf = headxf::WantDraws();
    if (!hide && !xf) {
        if (g_listening.load(std::memory_order_relaxed)) g_listening.store(false, std::memory_order_relaxed);
        return false;
    }
    // Listening again after a pause (the head transform's looks come and go on their own): what the lists
    // bound meanwhile is unknown.
    if (!g_listening.load(std::memory_order_relaxed) && !g_listening.exchange(true, std::memory_order_relaxed))
        g_epoch.fetch_add(1, std::memory_order_relaxed);
    ListState* s = StateOf(list);
    const uint32_t epoch = g_epoch.load(std::memory_order_relaxed);
    if (s->epoch != epoch) {
        // Bound before we were on: unknown until the list binds it again.
        *s = ListState{};
        s->epoch = epoch;
    }
    switch (kind) {
        case listmirror::kEvTargets: {
            uint32_t w = 0, h = 0, sw = 0, sh = 0;
            const bool known = c && nsprobe::TargetSize(c, &w, &h);
            nsreplay::ScreenSize(&sw, &sh);
            s->pass = ClassifyPass(static_cast<unsigned>(a), c != 0, known, w, h, sw, sh);
            return false;
        }
        case listmirror::kEvRootSignature:
            std::memset(s->cbv, 0, sizeof(s->cbv));
            std::memset(s->table, 0, sizeof(s->table));
            return false;
        case listmirror::kEvIndexBuffer:
            s->ib = a;
            return false;
        case listmirror::kEvRootCbv:
            if (a < kRoots) s->cbv[a] = b;
            return false;
        case listmirror::kEvRootTable:
            if (a < kRoots) s->table[a] = b;
            return false;
        case listmirror::kEvDrawIndexed:
            if (xf) XfDraw(s, static_cast<uint32_t>(a), static_cast<uint32_t>(b));
            return hide && OnDraw(s, static_cast<uint32_t>(a), static_cast<uint32_t>(b), static_cast<uint32_t>(c));
        case listmirror::kEvDrawOther:
            if (g_learn.load(std::memory_order_relaxed)) g_otherDraws.fetch_add(1, std::memory_order_relaxed);
            return false;
        default:
            return false;
    }
}

// ---- Our thread --------------------------------------------------------------------------------------------------

std::string FileText() {
    std::string s;
    FILE* f = _wfsopen((g_dir + kFile).c_str(), L"rb", _SH_DENYNO);
    if (!f) return s;
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    s.assign(buf, n);
    return s;
}

void Forget(const char* why) {
    g_epoch.fetch_add(1, std::memory_order_relaxed);
    const size_t had = g_keys.Used();
    g_keys.Clear();
    g_places.Clear();
    if (had) Log("drawhide: %zu keys forgotten (%s)", had, why);
}

void Apply(const Config& c) {
    const uint32_t n = static_cast<uint32_t>(c.forced.size() < kMostForced ? c.forced.size() : kMostForced);
    const uint32_t k = static_cast<uint32_t>(c.kept.size() < kMostForced ? c.kept.size() : kMostForced);
    g_forcedN.store(0, std::memory_order_release);
    g_keptN.store(0, std::memory_order_release);
    for (uint32_t i = 0; i < n; ++i) {
        g_listIb[i].store(c.forced[i].ib, std::memory_order_relaxed);
        g_listCount[i].store(c.forced[i].count, std::memory_order_relaxed);
    }
    for (uint32_t i = 0; i < k; ++i) {
        g_listIb[kMostForced + i].store(c.kept[i].ib, std::memory_order_relaxed);
        g_listCount[kMostForced + i].store(c.kept[i].count, std::memory_order_relaxed);
    }
    g_forcedN.store(n, std::memory_order_release);
    g_keptN.store(k, std::memory_order_release);
    g_radius.store(c.radius, std::memory_order_relaxed);
    g_hideShadows.store(c.hideShadows, std::memory_order_relaxed);
    g_learn.store(c.learn, std::memory_order_relaxed);
    g_draws.store(c.draws, std::memory_order_relaxed);
}

struct Row {
    int at;
    float nearest;
    uint8_t flags;
};

void LogLearn(std::vector<uint32_t>* seenBefore) {
    std::vector<Row> rows;
    size_t head = 0, forced = 0, undecided = 0;
    for (size_t i = 0; i < KeyTable::kSize; ++i) {
        if (!g_keys.Id(static_cast<int>(i))) continue;
        const uint8_t f = g_keys.Flags(static_cast<int>(i));
        head += (f & kFlagHead) ? 1 : 0;
        forced += (f & kFlagForced) ? 1 : 0;
        undecided += (f & kFlagDecided) ? 0 : 1;
        const KeyStat& st = g_keys.Stat(static_cast<int>(i));
        if (st.allLooks.load(std::memory_order_relaxed) == 0 && !(f & (kFlagForced | kFlagKept))) continue;
        rows.push_back({static_cast<int>(i), st.nearest.load(std::memory_order_relaxed), f});
    }
    // The head's and the forced keys first, then by the nearest matrix.
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        const bool ha = (a.flags & (kFlagHead | kFlagForced)) != 0, hb = (b.flags & (kFlagHead | kFlagForced)) != 0;
        return ha != hb ? ha : a.nearest < b.nearest;
    });
    Log("drawhide: learn: %zu keys (%zu the head's, %zu forced, %zu undecided); the nearest %zu of %zu looked at:",
        g_keys.Used(), head, forced, undecided, rows.size() < 12 ? rows.size() : static_cast<size_t>(12), rows.size());
    for (size_t r = 0; r < rows.size() && r < 12; ++r) {
        const int at = rows[r].at;
        KeyStat& st = g_keys.Stat(at);
        const uint32_t seen = st.seen.load(std::memory_order_relaxed);
        const uint32_t before = (*seenBefore)[at];
        (*seenBefore)[at] = seen;
        const uint8_t f = rows[r].flags;
        const char* verdict = (f & kFlagKept)     ? ((f & kFlagHead) ? "KEPT (the head's by its matrix)" : "KEPT")
                              : (f & kFlagForced) ? "FORCED"
                              : (f & kFlagHead)   ? "HEAD"
                              : (f & kFlagDecided) ? "not the head" : "undecided";
        const int place = st.place.load(std::memory_order_relaxed);
        char where[96];
        if (place >= 0)
            std::snprintf(where, sizeof(where), "nearest matrix %.2f m from the head bone (last %.2f) at %s",
                          static_cast<double>(st.nearest.load(std::memory_order_relaxed)),
                          static_cast<double>(st.last.load(std::memory_order_relaxed)), PlaceText(place).c_str());
        else
            std::snprintf(where, sizeof(where), "no matrix found in its constants");
        Log("drawhide: learn: #%zu IB 0x%llX count %u first %u: %s; +%u draws; looks %u (hits %u of the last %u; %u blind); %s",
            r + 1, static_cast<unsigned long long>(st.ib.load(std::memory_order_relaxed)), st.count.load(std::memory_order_relaxed),
            st.first.load(std::memory_order_relaxed), verdict, seen >= before ? seen - before : seen,
            st.allLooks.load(std::memory_order_relaxed), st.hits.load(std::memory_order_relaxed),
            st.looks.load(std::memory_order_relaxed), st.blind.load(std::memory_order_relaxed), where);
    }
    // The places ignored as the camera's (in most draws' constants), and the sources still learning.
    std::string common;
    int shown = 0, learning = 0;
    for (int source = 0; source < kSources; ++source) {
        const uint32_t looks = g_places.sourceLooks[source].load(std::memory_order_relaxed);
        if (!looks) continue;
        if (!Ripe(looks)) ++learning;
        for (int k = 0; k < kSteps * kForms && shown < 6; ++k) {
            const int place = source * kSteps * kForms + k;
            const uint32_t hits = g_places.hits[place].load(std::memory_order_relaxed);
            if (!CommonPlace(hits, looks)) continue;
            char t[96];
            std::snprintf(t, sizeof(t), "%s%s (%u of %u looks)", shown ? "; " : "", PlaceText(place).c_str(), hits, looks);
            common += t;
            ++shown;
        }
    }
    Log("drawhide: learn: places ignored as the camera's (within the radius in most draws): %s; %d sources still learning "
        "their places (%u looks each first)",
        common.empty() ? "none" : common.c_str(), learning, kRipeLooks);
}

DWORD WINAPI Thread(LPVOID) {
    const exiting::ThreadScope scope("draw hide");
    std::string text = "\x01";
    Config cfg;
    uint64_t lastFile = 0, lastLog = 0, gateOffSince = 0, lastTick = 0;
    bool hadGate = false, saidNoMirror = false, havePrev = false;
    acEyes::V3 prev{};
    const char* why = "";
    std::vector<uint32_t> seenBefore(KeyTable::kSize, 0);
    uint64_t last[10] = {};
    while (!exiting::Leaving()) {
        Sleep(kTickMs);
        const uint64_t now = GetTickCount64();
        if (now - lastFile >= kFileMs) {
            lastFile = now;
            const std::string t = FileText();
            if (t != text) {
                text = t;
                const Config next = ParseConfig(t);
                if (!next.error.empty()) Log("drawhide: %ls: %s", kFile, next.error.c_str());
                if (next.Active() || cfg.Active())
                    Log("drawhide: %ls: learn %s, draws %s, radius %.2f m, shadows %s, %zu forced keys, %zu kept keys (the "
                        "head's draws are left out in D3D12Core's detours only: nothing in the game is written)",
                        kFile, next.learn ? "on" : "off", next.draws ? "ON" : "off", static_cast<double>(next.radius),
                        next.hideShadows ? "hide" : "keep", next.forced.size(), next.kept.size());
                if (!next.SameMatching(cfg)) {
                    g_active.store(false, std::memory_order_release);
                    Apply(next);
                    Forget("new radius or keys");
                } else {
                    Apply(next);
                }
                cfg = next;
            }
        }
        // The gate: a draw word, the mirror's detours, the AC eyes on (never the garage or a menu), an anchor.
        bool gate = false;
        acEyes::Anchor anchor;
        const char* peekWhy = "";
        if (!cfg.Active()) {
            why = "no draw word in the file";
        } else if (!listmirror::Installed()) {
            why = "the list mirror is not installed (native stereo's hooks: rubiconvr_native.txt)";
            if (!saidNoMirror) Log("drawhide: waiting: %s", why);
            saidNoMirror = true;
        } else if (!camwrite::HeadAtEyes()) {
            why = "the AC eyes' gate is off (the garage, a menu, no anchor)";
        } else if (!acEyes::Peek(&anchor, &peekWhy)) {
            why = peekWhy;
        } else {
            gate = true;
            why = "";
        }
        if (gate) {
            const float step = havePrev ? camwrite::Len(anchor.bone - prev) : 1e9f;
            g_steady.store(havePrev && Steady(step, now - lastTick, cfg.radius), std::memory_order_relaxed);
            prev = anchor.bone;
            havePrev = true;
            if (!hadGate) Log("drawhide: the gate is ON: the head bone at (%.2f %.2f %.2f)", static_cast<double>(anchor.bone.x),
                              static_cast<double>(anchor.bone.y), static_cast<double>(anchor.bone.z));
            gateOffSince = 0;
        } else {
            g_steady.store(false, std::memory_order_relaxed);
            havePrev = false;
            if (hadGate) {
                Log("drawhide: the gate is OFF (%s): every draw is forwarded", why);
                gateOffSince = now;
            }
            if (gateOffSince && now - gateOffSince >= kForgetMs && g_keys.Used()) {
                Forget("the gate was off for 5 s");
                gateOffSince = 0;
            }
        }
        lastTick = now;
        if (gate && !hadGate) g_epoch.fetch_add(1, std::memory_order_relaxed);  // what the lists bound meanwhile is unknown
        hadGate = gate;
        g_active.store(gate, std::memory_order_release);
        if (g_keys.Used() > KeyTable::kSize / 2) {
            const size_t had = g_keys.Used();
            const size_t kept = g_keys.Rebuild();
            Log("drawhide: the key table was half full (%zu keys): rebuilt, %zu kept (the head's and the forced)", had, kept);
            std::fill(seenBefore.begin(), seenBefore.end(), 0u);
        }
        if (cfg.Active() && now - lastLog >= 1000) {
            lastLog = now;
            const uint64_t v[10] = {g_drawsIn[static_cast<int>(Pass::View)].load(),
                                    g_drawsIn[static_cast<int>(Pass::Shadow)].load(),
                                    g_drawsIn[static_cast<int>(Pass::Unknown)].load(),
                                    g_otherDraws.load(),
                                    g_instanced.load(),
                                    g_looks.load(),
                                    g_blind.load(),
                                    g_skipped.load(),
                                    g_full.load(),
                                    g_drawsIn[static_cast<int>(Pass::Flat)].load()};
            uint64_t d[10];
            for (int i = 0; i < 10; ++i) {
                d[i] = v[i] - last[i];
                last[i] = v[i];
            }
            char pos[96] = "no head bone";
            if (gate)
                std::snprintf(pos, sizeof(pos), "the head bone (%.2f %.2f %.2f) %s", static_cast<double>(anchor.bone.x),
                              static_cast<double>(anchor.bone.y), static_cast<double>(anchor.bone.z),
                              g_steady.load() ? "steady" : "MOVING (no looks)");
            uint32_t sw = 0, sh = 0;
            nsreplay::ScreenSize(&sw, &sh);
            Log("drawhide: 1s: gate %s%s%s%s; %s; draws %s, radius %.2f m, shadows %s; screen %ux%u; looks +%llu (%llu blind: no "
                "readable constants); SKIPPED +%llu draws; keys %zu (not kept, table full: +%llu)",
                gate ? "ON" : "OFF", gate ? "" : " (", gate ? "" : why, gate ? "" : ")", pos, cfg.draws ? "ON" : "off",
                static_cast<double>(cfg.radius), cfg.hideShadows ? "hide" : "keep", sw, sh, static_cast<unsigned long long>(d[5]),
                static_cast<unsigned long long>(d[6]), static_cast<unsigned long long>(d[7]), g_keys.Used(),
                static_cast<unsigned long long>(d[8]));
            if (cfg.learn && gate) {
                Log("drawhide: learn: this second's indexed draws: %llu in view passes, %llu in shadow passes, %llu in flat "
                    "passes (no depth target: never looked at), %llu in passes of unknown targets (%llu of all with several "
                    "instances); %llu other draws (not indexed, or indirect: never matched)",
                    static_cast<unsigned long long>(d[0]), static_cast<unsigned long long>(d[1]),
                    static_cast<unsigned long long>(d[9]), static_cast<unsigned long long>(d[2]),
                    static_cast<unsigned long long>(d[4]), static_cast<unsigned long long>(d[3]));
                LogLearn(&seenBefore);
            }
        }
    }
    return 0;
}

}  // namespace

void OnPresent() { g_frameCredit.store(kLooksPerFrame, std::memory_order_relaxed); }

void Start() {
    if (g_started.exchange(true)) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) g_dir.resize(slash + 1);
    listmirror::SetDrawEvent(&OnEvent);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("drawhide: ready: the head's draws can be left out in D3D12Core's detours (words in %ls: learn, draws on|off, "
        "radius <m>, shadows keep|hide, key|keep <hex ib> <count>); off without them and while the AC eyes' gate is off",
        kFile);
}

}  // namespace rv::drawhide
