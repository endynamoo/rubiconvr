// M3, the AC's own head out of the VR view: the probe and the toggle (body/HeadHide.h, docs/HEAD-HIDE.md).
// One thread of our own; every game access goes through the game bridge (data only, never the exe's code).
// Nothing runs without a switch file next to the game:
//   rubiconvr_head_probe.txt  read-only: the player's part entities (CSModelDispEntity) and their fields, every
//                             10 s, and their changes every second; "deep" adds run14's full walk
//                             -> rubiconvr_head_probe.log
//   rubiconvr_head_hide.txt   writes fields of the head's entity (or every part's with "all"), validated
//                             first (HeadHide.h ParseHideConfig); removing the file puts the game's values back
// Both are checked every 250 ms (switched live). While either is there, one compact `headhide: 1s:` line a
// second in rubiconvr.log.
#include "body/HeadHide.h"

#include <windows.h>

#include <share.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "bridge/Bridge.h"
#include "body/DrawHide.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "render/CamWrite.h"

namespace rv::headhide {
namespace {

std::wstring g_dir;
std::atomic<bool> g_started{false};
FILE* g_probeLog = nullptr;

constexpr DWORD kFileCheckMs = 250;
constexpr uint64_t kProbeWalkMs = 10000;   // the entities found again (and the deep walk) every 10 s
constexpr uint64_t kProbeDiffMs = 1000;    // their changes every second
constexpr uint64_t kHideCheckMs = 500;     // the hide's file, player and objects checked twice a second
constexpr uint64_t kHideRebuildMs = 5000;  // a search for a missing target at most every 5 s
constexpr uint64_t kHideReportMs = 10000;
constexpr uint64_t kHideReadBackMs = 1000; // the validation's read-back, a second after the first write
constexpr DWORD kHideTickMs = 2;
constexpr size_t kMostWatches = 32;
constexpr uint32_t kDiffFrom = 0x100;      // the entity's fields compared (the transforms after +0x2C0 move)
constexpr uint32_t kDiffTo = 0x2A0;

bool FileThere(const wchar_t* name) {
    return GetFileAttributesW((g_dir + name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// The file's text (at most 4 KB), "" when it is empty or missing.
std::string FileText(const wchar_t* name) {
    std::string s;
    FILE* f = _wfsopen((g_dir + name).c_str(), L"rb", _SH_DENYNO);
    if (!f) return s;
    char buf[4096];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    s.assign(buf, n);
    return s;
}

void P(_Printf_format_string_ const char* fmt, ...) {
    if (!g_probeLog) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_probeLog, fmt, args);
    va_end(args);
}

uint64_t Rva(uint64_t a) {
    const uintptr_t base = bridge::Mem().Image().base;
    return bridge::Mem().Image().Inside(static_cast<uintptr_t>(a)) ? a - base : 0;
}

void HexDump(const uint8_t* b, size_t n) {
    for (size_t row = 0; row < n; row += 16) {
        char line[128];
        int at = std::snprintf(line, sizeof(line), "    +%03zX:", row);
        for (size_t k = 0; k < 16 && row + k < n; ++k)
            at += std::snprintf(line + at, sizeof(line) - at, "%s%02X", (k % 4) ? "" : " ", b[row + k]);
        P("%s\n", line);
    }
}

uint64_t PlayerAddress() {
    const bridge::Player p = bridge::Player::Find(bridge::Mem(), bridge::Table());
    return p.Valid() ? p.Address() : 0;
}

WalkSkip OtherCharacters() {
    WalkSkip skip;
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::WorldChrManVtable);
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::PlayerInsVtable);
    return skip;
}

// ---- The part entities -------------------------------------------------------------------------------------

struct Sets {
    uint64_t player = 0;
    std::vector<EntitySet> sets;
    WalkStats stats;
    uint64_t ms = 0;
};

Sets TakeSets() {
    Sets s;
    const uint64_t t0 = GetTickCount64();
    s.player = PlayerAddress();
    if (!s.player) return s;
    s.sets = FindEntitySets(bridge::Mem(), s.player, OtherCharacters(), &s.stats);
    s.ms = GetTickCount64() - t0;
    return s;
}

bool ReadEntityBytes(uint64_t addr, uint8_t* b, size_t n) {
    return bridge::Mem().ReadBytes(static_cast<uintptr_t>(addr), b, n);
}

// ---- The deep walk (run14's): every named object and the draw-parameter block's places ------------------------

struct Look {
    uint64_t player = 0;
    std::vector<Node> nodes;
    WalkStats stats;
    std::vector<Anchor> anchors;
    std::vector<PartPlaces> places;  // per anchor owner
    std::vector<RankedPlace> ranked;
    uint64_t ms = 0;
};

Look TakeLook(const WalkLimits& lim) {
    Look look;
    const uint64_t t0 = GetTickCount64();
    look.player = PlayerAddress();
    if (!look.player) return look;
    look.nodes = Walk(bridge::Mem(), look.player, lim, OtherCharacters(), &look.stats);
    look.anchors = FindAnchors(look.nodes);
    for (const Anchor& a : look.anchors) {
        if (a.owner < 0) continue;
        PartPlaces pp;
        pp.part = a.part;
        pp.kind = a.kind;
        pp.places = FindPlaces(bridge::Mem(), look.nodes[a.owner].addr);
        look.places.push_back(std::move(pp));
    }
    look.ranked = RankPlaces(look.places);
    look.ms = GetTickCount64() - t0;
    return look;
}

// ---- The probe ---------------------------------------------------------------------------------------------

struct ProbeState {
    bool on = false;
    uint64_t lastWalk = 0, lastDiff = 0;
    int walks = 0;
    std::vector<uint64_t> dumped;  // objects already hex-dumped
    std::vector<uint64_t> pointersOf;  // head entities whose pointers are listed already
    std::vector<SetMark> lastSets;     // the last walk's sets (with a player)
    bool lastGate = false;
    struct Watch {
        uint64_t addr = 0;
        uint64_t vtable = 0;
        std::vector<uint8_t> last;
        std::string label;
    };
    std::vector<Watch> watches;
} g_probe;

bool OpenProbeLog() {
    if (g_probeLog) return true;
    g_probeLog = _wfsopen((g_dir + kProbeLogFile).c_str(), L"w", _SH_DENYWR);
    if (!g_probeLog) {
        Log("headhide: cannot write %ls", kProbeLogFile);
        return false;
    }
    P("Rubicon Eyes head probe (M3, docs/HEAD-HIDE.md). Read-only: the player's objects through the game bridge.\n"
      "Part entities: CSModelDispEntity objects (exporter +0x210 named CSModelDispEntity(<model>)). Fields:\n"
      "translucent +0x141, state[4] +0x142, cat +0x160 (hi lo), colour +0x170, dirty +0x208/+0x209, flags +0x230,\n"
      "fade +0x234, groups +0x250 (last..first qword). HD_M_ head, BD_M_ core, AM_M_ arms, LG_M_ legs.\n\n");
    std::fflush(g_probeLog);
    return true;
}

void LogLook(const Look& look, const WalkLimits& lim) {
    P("== deep walk %d at %llu ms: player 0x%llX, %d objects (%d plain blocks passed), %d named, %s, %llu ms; limits "
      "depth %d nodes %d span 0x%X root 0x%X\n",
      g_probe.walks, static_cast<unsigned long long>(GetTickCount64()), static_cast<unsigned long long>(look.player),
      look.stats.nodes, look.stats.blocks, look.stats.named, look.stats.capped ? "CAPPED (raise nodes)" : "complete",
      static_cast<unsigned long long>(look.ms), lim.maxDepth, lim.maxNodes, lim.span, lim.rootSpan);
    char depths[256];
    int at = 0;
    for (int d = 0; d <= lim.maxDepth && d < 16; ++d)
        at += std::snprintf(depths + at, sizeof(depths) - at, " d%d=%d", d, look.stats.perDepth[d]);
    P("  per depth:%s\n", depths);
    // Every named object (the kinds tell where the model objects are).
    int shown = 0;
    for (int i = 1; i < static_cast<int>(look.nodes.size()) && shown < 400; ++i) {
        const Node& n = look.nodes[i];
        if (n.name.empty()) continue;
        ++shown;
        const Node& owner = look.nodes[n.parent];
        P("  name '%s' at 0x%llX vt +0x%llX | owner 0x%llX vt +0x%llX via +0x%X | %s %s\n", n.name.c_str(),
          static_cast<unsigned long long>(n.addr), static_cast<unsigned long long>(Rva(n.vtable)),
          static_cast<unsigned long long>(owner.addr), static_cast<unsigned long long>(Rva(owner.vtable)), n.off,
          PartText(PartOfName(n.name)), PathText(look.nodes, i).c_str());
    }
    P("  %d part anchors\n", static_cast<int>(look.anchors.size()));
    for (size_t k = 0; k < look.anchors.size() && k < look.places.size(); ++k) {
        const Anchor& a = look.anchors[k];
        std::string list;
        for (const CtxPlace& pl : look.places[k].places) {
            if (!list.empty()) list += " ";
            list += PlaceText(pl);
            if (list.size() > 600) {
                list += " ...";
                break;
            }
        }
        P("  part %s kind %s owner 0x%llX: %d block places: %s\n", PartText(a.part), a.kind.c_str(),
          static_cast<unsigned long long>(look.nodes[a.owner].addr), static_cast<int>(look.places[k].places.size()),
          list.c_str());
    }
    P("  ranked places (head included; trusted at %d+ parts):\n", kTrustParts);
    for (size_t r = 0; r < look.ranked.size() && r < 12; ++r) {
        const RankedPlace& rp = look.ranked[r];
        P("    #%zu %s in %s: %d parts%s\n", r + 1, PlaceText(rp.place).c_str(), rp.kind.c_str(), rp.parts,
          rp.shared ? " (SHARED: one object for several parts, not per model)" : "");
    }
    // The block's values per part at the best place, and a hex dump of each head owner (once each).
    if (!look.ranked.empty()) {
        const RankedPlace& best = look.ranked[0];
        for (const Anchor& a : look.anchors) {
            if (a.kind != best.kind || a.owner < 0) continue;
            const uint64_t blk = PlaceAddress(bridge::Mem(), look.nodes[a.owner].addr, best.place);
            uint8_t b[ctx::kSize] = {};
            if (!blk || !bridge::Mem().ReadBytes(static_cast<uintptr_t>(blk), b, sizeof(b))) continue;
            const CtxValues v = ReadCtx(b);
            P("    %s block 0x%llX: fade %u shadowFade %u replace %u camFadeId %d alpha %.3f colMul %.3f mask "
              "%016llX %016llX\n",
              PartText(a.part), static_cast<unsigned long long>(blk), v.ditherFade, v.shadowDitherFade,
              v.replaceShader, v.camFadeId, v.alpha, v.colMul, static_cast<unsigned long long>(v.maskHi),
              static_cast<unsigned long long>(v.maskLo));
        }
    }
    for (const Anchor& a : look.anchors) {
        if (a.part != Part::Head || a.owner < 0) continue;
        const uint64_t owner = look.nodes[a.owner].addr;
        bool done = false;
        for (uint64_t d : g_probe.dumped) done |= d == owner;
        if (done) continue;
        g_probe.dumped.push_back(owner);
        std::vector<uint8_t> b(kOwnerSpan);
        if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(owner), b.data(), b.size())) continue;
        P("  head owner %s 0x%llX vt +0x%llX, first 0x%X bytes:\n", a.kind.c_str(), static_cast<unsigned long long>(owner),
          static_cast<unsigned long long>(Rva(look.nodes[a.owner].vtable)), kOwnerSpan);
        HexDump(b.data(), b.size());
    }
    std::fflush(g_probeLog);
}


void LogSets(const Sets& s) {
    P("== entities %d at %llu ms: player 0x%llX, %d objects looked at, %d sets, %llu ms\n", g_probe.walks,
      static_cast<unsigned long long>(GetTickCount64()), static_cast<unsigned long long>(s.player), s.stats.nodes,
      static_cast<int>(s.sets.size()), static_cast<unsigned long long>(s.ms));
    for (size_t k = 0; k < s.sets.size(); ++k) {
        const EntitySet& set = s.sets[k];
        P("  set %zu%s: %s 0x%llX +0x%X, %d entities, frame parts %d/4, %s\n", k,
          (k == 0 && IsPlayerSet(set)) ? " (THE PLAYER'S AC)" : "", set.array ? "array at" : "object",
          static_cast<unsigned long long>(set.holder), set.off, static_cast<int>(set.ents.size()), set.frameParts,
          set.oneVtable ? "one class" : "MIXED classes");
        for (const Entity& e : set.ents) {
            uint8_t b[disp::kSize] = {};
            if (!ReadEntityBytes(e.addr, b, sizeof(b))) {
                P("    %-7s %-14s 0x%llX: unreadable\n", PartText(e.part), e.model.c_str(), static_cast<unsigned long long>(e.addr));
                continue;
            }
            const EntityValues v = ReadEntityValues(b);
            const std::string problem = EntityLayoutProblem(v);
            P("    %-7s %-14s 0x%llX vt +0x%llX slot %d: %s%s%s\n", PartText(e.part), e.model.c_str(),
              static_cast<unsigned long long>(e.addr), static_cast<unsigned long long>(Rva(e.vtable)), e.via,
              EntityValuesText(v).c_str(), problem.empty() ? "" : " | LAYOUT: ", problem.c_str());
        }
    }
    // Against the last walk: which set's objects change from one sortie to the next (the garage has no player,
    // so its AC is none of these), with the AC eyes' gate then and now.
    const bool gate = camwrite::AcEyesOn();
    const std::vector<SetMark> marks = MarksOf(s.sets);
    P("  vs the last walk (AC eyes' gate %s then, %s now): %s\n", g_probe.lastSets.empty() ? "-" : g_probe.lastGate ? "ON" : "off",
      gate ? "ON" : "off", SetsChange(g_probe.lastSets, marks).c_str());
    g_probe.lastSets = marks;
    g_probe.lastGate = gate;
    // The head's pointers, once per head object: its per-part draw parameters would be behind one of them.
    if (!s.sets.empty() && IsPlayerSet(s.sets[0])) {
        for (const Entity& e : s.sets[0].ents) {
            if (e.part != Part::Head) continue;
            bool done = false;
            for (uint64_t d : g_probe.pointersOf) done |= d == e.addr;
            if (done || g_probe.pointersOf.size() > 8) continue;
            g_probe.pointersOf.push_back(e.addr);
            const std::vector<EntityPointer> ptrs = EntityPointers(bridge::Mem(), e.addr);
            P("  the head %s 0x%llX: %d pointers in its first 0x%X bytes (target, class, name, where the draw-parameter "
              "block's shape fits, its first 0x40 bytes):\n",
              e.model.c_str(), static_cast<unsigned long long>(e.addr), static_cast<int>(ptrs.size()), kOwnerSpan);
            for (const EntityPointer& p : ptrs) {
                std::string fits;
                for (size_t k = 0; k < p.ctxAt.size() && k < 6; ++k) {
                    char t[16];
                    std::snprintf(t, sizeof(t), " +0x%X", p.ctxAt[k]);
                    fits += t;
                }
                char vt[32] = "no class";
                if (p.vtable) std::snprintf(vt, sizeof(vt), "vt +0x%llX", static_cast<unsigned long long>(Rva(p.vtable)));
                P("    +0x%03X -> 0x%llX %s '%s' block shape:%s\n", p.off, static_cast<unsigned long long>(p.target), vt,
                  p.name.c_str(), fits.empty() ? " none" : fits.c_str());
                HexDump(p.first, sizeof(p.first));
            }
        }
    }
    // One dump of each set's first entity of a kind not seen yet (the head, and any part not in the player's
    // set, e.g. the hidden base model c0001), to compare their fields.
    for (const EntitySet& set : s.sets) {
        for (const Entity& e : set.ents) {
            if (e.part != Part::Head && IsPlayerSet(set)) continue;
            bool done = false;
            for (uint64_t d : g_probe.dumped) done |= d == e.addr;
            if (done || g_probe.dumped.size() > 24) continue;
            g_probe.dumped.push_back(e.addr);
            uint8_t b[disp::kSize] = {};
            if (!ReadEntityBytes(e.addr, b, sizeof(b))) continue;
            P("  dump %s %s 0x%llX (0x%X bytes):\n", PartText(e.part), e.model.c_str(), static_cast<unsigned long long>(e.addr),
              disp::kSize);
            HexDump(b, sizeof(b));
        }
    }
    std::fflush(g_probeLog);
}

// Every entity of the first sets, compared each second (the fields only, not the transforms).
void SetWatches(const Sets& s) {
    g_probe.watches.clear();
    for (const EntitySet& set : s.sets) {
        for (const Entity& e : set.ents) {
            if (g_probe.watches.size() >= kMostWatches) return;
            ProbeState::Watch w;
            w.addr = e.addr;
            w.vtable = e.vtable;
            w.label = std::string(PartText(e.part)) + " " + e.model;
            g_probe.watches.push_back(w);
        }
    }
}

void DiffWatches() {
    for (auto& w : g_probe.watches) {
        if (!bridge::Mem().HasVtable(w.addr, w.vtable)) continue;
        std::vector<uint8_t> now(kDiffTo);
        if (!ReadEntityBytes(w.addr, now.data(), now.size())) continue;
        if (!w.last.empty()) {
            const std::vector<Change> ch = Diff(w.last.data(), now.data(), kDiffTo, 24, kDiffFrom);
            std::string text;
            for (const Change& c : ch) {
                if (c.off == 0x2A4 || c.off == 0x2A8) continue;  // frame stamps
                char t[96];
                float f = 0;
                std::memcpy(&f, &c.now, 4);
                std::snprintf(t, sizeof(t), " +%X:%08X>%08X(%.4g)", c.off, c.was, c.now, f);
                text += t;
            }
            if (!text.empty())
                P("  diff %llu ms %s 0x%llX:%s\n", static_cast<unsigned long long>(GetTickCount64()), w.label.c_str(),
                  static_cast<unsigned long long>(w.addr), text.c_str());
        }
        w.last.swap(now);
    }
    std::fflush(g_probeLog);
}

void ProbeTick(uint64_t now) {
    if (!g_probe.on) {
        if (!OpenProbeLog()) return;
        g_probe.on = true;
        g_probe.lastWalk = 0;
        Log("headhide: %ls is next to the game: the head probe is ON (read-only) -> %ls", kProbeFile, kProbeLogFile);
    }
    if (!g_probe.lastWalk || now - g_probe.lastWalk >= kProbeWalkMs) {
        g_probe.lastWalk = now;
        ++g_probe.walks;
        std::string err;
        const ProbeConfig cfg = ParseProbeConfig(FileText(kProbeFile), &err);
        if (!err.empty()) P("  (%ls: %s; using the rest)\n", kProbeFile, err.c_str());
        const Sets s = TakeSets();
        if (!s.player) {
            P("== no player (WorldChrMan +0xA5A0 is not a PlayerIns): the garage has none? Try AC TEST or a mission\n");
            std::fflush(g_probeLog);
            g_probe.watches.clear();
            return;
        }
        LogSets(s);
        SetWatches(s);
        const bool player = !s.sets.empty() && IsPlayerSet(s.sets[0]);
        Log("headhide: probe %d: %d entity sets, the player's AC %s (%d entities), %llu ms", g_probe.walks,
            static_cast<int>(s.sets.size()), player ? "found" : "NOT found", player ? static_cast<int>(s.sets[0].ents.size()) : 0,
            static_cast<unsigned long long>(s.ms));
        if (cfg.deep) {
            const Look look = TakeLook(cfg.lim);
            LogLook(look, cfg.lim);
        }
    }
    if (now - g_probe.lastDiff >= kProbeDiffMs) {
        g_probe.lastDiff = now;
        DiffWatches();
    }
}

void ProbeOff() {
    if (!g_probe.on) return;
    g_probe.on = false;
    g_probe.watches.clear();
    P("== probe off at %llu ms (%ls removed)\n", static_cast<unsigned long long>(GetTickCount64()), kProbeFile);
    std::fflush(g_probeLog);
    Log("headhide: the head probe is off (%ls removed)", kProbeFile);
}

// ---- The toggle ----------------------------------------------------------------------------------------------

struct HideState {
    bool on = false;
    std::string text;           // the switch file's text the ops were made from
    HideConfig config;
    uint64_t player = 0;
    std::vector<WriteOp> ops;
    std::vector<uint64_t> targets;  // the entities written, for the read-back
    bool first = true;
    HoldStats hold;
    uint64_t lastCheck = 0, lastBuild = 0, lastReport = 0, builtAt = 0;
    bool readBack = false;
    bool saidNoTarget = false;
    const char* waitWhy = "";   // the newest Wait() reason, for the per-second line
} g_hide;

void RestoreAll(const char* why) {
    int back = 0;
    for (const WriteOp& op : g_hide.ops) back += Restore(bridge::Mem(), op) ? 1 : 0;
    if (!g_hide.ops.empty())
        Log("headhide: %s: put back %d of %d fields (writes %llu, reverted by the game %llu, refused %llu)", why, back,
            static_cast<int>(g_hide.ops.size()), static_cast<unsigned long long>(g_hide.hold.writes),
            static_cast<unsigned long long>(g_hide.hold.reverted), static_cast<unsigned long long>(g_hide.hold.refused));
    g_hide.ops.clear();
    g_hide.targets.clear();
    g_hide.hold = HoldStats{};
    g_hide.first = true;
}

void Wait(const char* why) {
    if (!g_hide.saidNoTarget) Log("headhide: hide waits: %s", why);
    g_hide.saidNoTarget = true;
    g_hide.waitWhy = why;
}

// Each second while a switch file is there: one compact line in rubiconvr.log (the probe's detail is in its
// own log; the hide's events in this one as before).
void LogCompact(bool probeFile, bool hideFile) {
    static HoldStats last;
    char probe[96], hide[224];
    if (probeFile && g_probe.on)
        std::snprintf(probe, sizeof(probe), "probe ON (%d entities watched, %d sweeps)", static_cast<int>(g_probe.watches.size()),
                      g_probe.walks);
    else
        std::snprintf(probe, sizeof(probe), "probe %s", probeFile ? "starting" : "off");
    const HoldStats& h = g_hide.hold;
    const auto delta = [](uint64_t now, uint64_t before) { return static_cast<unsigned long long>(now >= before ? now - before : now); };
    if (!hideFile) {
        std::snprintf(hide, sizeof(hide), "hide off");
    } else if (g_hide.ops.empty()) {
        std::snprintf(hide, sizeof(hide), "hide WAITING (%s)", g_hide.waitWhy[0] ? g_hide.waitWhy : "no target yet");
    } else {
        std::snprintf(hide, sizeof(hide), "hide ON: %d fields on %d entit%s (%s): writes +%llu, reverted by the game +%llu, "
                      "refused +%llu",
                      static_cast<int>(g_hide.ops.size()), static_cast<int>(g_hide.targets.size()),
                      g_hide.targets.size() == 1 ? "y" : "ies", g_hide.config.allParts ? "all parts" : "the head",
                      delta(h.writes, last.writes), delta(h.reverted, last.reverted), delta(h.refused, last.refused));
    }
    last = h;
    Log("headhide: 1s: %s; %s", probe, hide);
}

// Finds the player's AC, validates its entities' layout, and makes the ops from their current bytes.
void BuildOps() {
    const HideConfig& c = g_hide.config;
    if (c.fields.empty()) {
        Wait("the file asks for no field (docs/HEAD-HIDE.md 5: e.g. 'all coloralpha 0')");
        return;
    }
    const Sets s = TakeSets();
    g_hide.player = s.player;
    if (!s.player) {
        Wait("no player (the garage has none? AC TEST or a mission)");
        return;
    }
    if (s.sets.empty() || !IsPlayerSet(s.sets[0])) {
        Wait("the player's AC was not found (no set with a head and 3 of 4 frame parts of one class)");
        return;
    }
    const EntitySet& set = s.sets[0];
    std::vector<WriteOp> ops;
    std::vector<uint64_t> targets;
    for (const Entity& e : set.ents) {
        if (!c.allParts && e.part != Part::Head) continue;
        std::vector<uint8_t> b(kMostRawOffset);
        if (!ReadEntityBytes(e.addr, b.data(), b.size())) {
            Log("headhide: %s %s 0x%llX: unreadable, skipped", PartText(e.part), e.model.c_str(),
                static_cast<unsigned long long>(e.addr));
            continue;
        }
        const EntityValues v = ReadEntityValues(b.data());
        const std::string problem = EntityLayoutProblem(v);
        if (!problem.empty()) {
            Log("headhide: %s %s 0x%llX REFUSED, layout check failed (%s): %s", PartText(e.part), e.model.c_str(),
                static_cast<unsigned long long>(e.addr), problem.c_str(), EntityValuesText(v).c_str());
            continue;
        }
        Log("headhide: %s %s 0x%llX was: %s", PartText(e.part), e.model.c_str(), static_cast<unsigned long long>(e.addr),
            EntityValuesText(v).c_str());
        for (WriteOp& op : OpsForEntity(c, e.addr, e.vtable, b.data(), b.size())) ops.push_back(std::move(op));
        targets.push_back(e.addr);
    }
    if (ops.empty()) {
        Wait("no entity passed the checks");
        return;
    }
    g_hide.saidNoTarget = false;
    g_hide.ops = std::move(ops);
    g_hide.targets = std::move(targets);
    g_hide.first = true;
    g_hide.readBack = false;
    g_hide.builtAt = GetTickCount64();
    std::string fields;
    for (const FieldEdit& f : c.fields) fields += (fields.empty() ? "" : ", ") + f.what;
    Log("headhide: validated: the player's AC is the set at 0x%llX +0x%X (%d entities, %d/4 frame parts, one class "
        "vt +0x%llX, exporters named CSModelDispEntity(<model>)); every target passed the layout check",
        static_cast<unsigned long long>(set.holder), set.off, static_cast<int>(set.ents.size()), set.frameParts,
        static_cast<unsigned long long>(Rva(set.ents[0].vtable)));
    Log("headhide: HIDE ON: %d fields on %d entit%s (%s): %s; remove %ls to put them back",
        static_cast<int>(g_hide.ops.size()), static_cast<int>(g_hide.targets.size()),
        g_hide.targets.size() == 1 ? "y" : "ies", c.allParts ? "all parts" : "the head", fields.c_str(), kHideFile);
}

// A second after the first write: what the fields hold now (the game may undo or follow them).
void ReadBack() {
    for (uint64_t t : g_hide.targets) {
        uint8_t b[disp::kSize] = {};
        if (!ReadEntityBytes(t, b, sizeof(b))) continue;
        Log("headhide: read-back 0x%llX: %s", static_cast<unsigned long long>(t), EntityValuesText(ReadEntityValues(b)).c_str());
    }
}

void HideTick(uint64_t now) {
    if (!g_hide.on) {
        g_hide.on = true;
        g_hide.text = "\x01";  // forces a parse
        Log("headhide: %ls is next to the game: the head hide is armed", kHideFile);
    }
    if (now - g_hide.lastCheck >= kHideCheckMs) {
        // The file's words, the player, and the target's objects still of their class.
        g_hide.lastCheck = now;
        const std::string text = FileText(kHideFile);
        const bool changed = text != g_hide.text;
        bool stale = !g_hide.ops.empty() && PlayerAddress() != g_hide.player;
        for (const WriteOp& op : g_hide.ops) stale |= !bridge::Mem().HasVtable(op.object, op.vtable);
        if (changed) {
            g_hide.text = text;
            // The draw-level words (body/DrawHide.h: learn, draws, radius, shadows, key) are the draw hide's.
            g_hide.config = ParseHideConfig(drawhide::ParseConfig(text).rest);
            if (!g_hide.config.error.empty()) Log("headhide: %ls: %s", kHideFile, g_hide.config.error.c_str());
            g_hide.saidNoTarget = false;
        }
        if (changed || stale) RestoreAll(changed ? "new settings" : "the target changed");
        // A search: at once after a change, else at most every 5 s while there is no target.
        if (changed || stale || (g_hide.ops.empty() && now - g_hide.lastBuild >= kHideRebuildMs)) {
            g_hide.lastBuild = now;
            BuildOps();
        }
    }
    for (const WriteOp& op : g_hide.ops) Enforce(bridge::Mem(), op, g_hide.first, &g_hide.hold);
    g_hide.first = false;
    if (!g_hide.ops.empty() && !g_hide.readBack && now - g_hide.builtAt >= kHideReadBackMs) {
        g_hide.readBack = true;
        ReadBack();
    }
    if (!g_hide.ops.empty() && now - g_hide.lastReport >= kHideReportMs) {
        g_hide.lastReport = now;
        Log("headhide: holding %d fields: writes %llu, reverted by the game %llu, refused %llu",
            static_cast<int>(g_hide.ops.size()), static_cast<unsigned long long>(g_hide.hold.writes),
            static_cast<unsigned long long>(g_hide.hold.reverted), static_cast<unsigned long long>(g_hide.hold.refused));
    }
}

void HideOff() {
    if (!g_hide.on) return;
    RestoreAll("hide off");
    g_hide = HideState{};
    Log("headhide: the head hide is off (%ls removed)", kHideFile);
}

DWORD WINAPI Thread(LPVOID) {
    const exiting::ThreadScope scope("head hide");
    const bool reads = bridge::Has(bridge::Feature::PlayerRead);
    const bool writes = reads && bridge::Table().knownBuild;
    Log("headhide: ready (player reads %s, writes %s); switches %ls (probe), %ls (hide)", reads ? "on" : "OFF",
        writes ? "on" : "OFF (needs the known build)", kProbeFile, kHideFile);
    if (!reads) return 0;
    uint64_t lastFiles = 0, lastCompact = 0;
    bool probeFile = false, hideFile = false;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - lastFiles >= kFileCheckMs) {
            lastFiles = now;
            probeFile = FileThere(kProbeFile);
            hideFile = writes && FileThere(kHideFile);
            if (!probeFile) ProbeOff();
            if (!hideFile) HideOff();
        }
        if ((probeFile || hideFile) && now - lastCompact >= 1000) {
            lastCompact = now;
            LogCompact(probeFile, hideFile);
        }
        if (probeFile) ProbeTick(now);
        if (hideFile) HideTick(now);
        Sleep(hideFile ? kHideTickMs : kFileCheckMs);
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
    if (!bridge::Started()) {
        Log("headhide: the game bridge did not start: off");
        return;
    }
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

}  // namespace rv::headhide
