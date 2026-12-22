// M3, the AC's own head out of the VR view: the probe and the first toggle (body/HeadHide.h,
// docs/HEAD-HIDE.md). One thread of our own; every game access goes through the game bridge (data only,
// never the exe's code). Nothing runs without a switch file next to the game:
//   rubiconvr_head_probe.txt  read-only: walks the player's objects, logs the part models, the draw-
//                             parameter blocks it finds and their changes -> rubiconvr_head_probe.log
//   rubiconvr_head_hide.txt   writes the head's block (HeadHide.h ParseHideConfig); removing the file
//                             puts the game's values back
#include "body/HeadHide.h"

#include <windows.h>

#include <share.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Log.h"

namespace rv::headhide {
namespace {

std::wstring g_dir;
std::atomic<bool> g_started{false};
FILE* g_probeLog = nullptr;

constexpr DWORD kFileCheckMs = 250;
constexpr uint64_t kProbeWalkMs = 10000;   // a full walk every 10 s while the probe is on
constexpr uint64_t kProbeDiffMs = 1000;    // the head's objects compared every second
constexpr uint64_t kHideCheckMs = 500;     // the hide's file, player and objects checked twice a second
constexpr uint64_t kHideRebuildMs = 5000;  // a walk for a missing target at most every 5 s
constexpr uint64_t kHideReportMs = 10000;
constexpr DWORD kHideTickMs = 2;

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

// ---- One look at the player's objects ----------------------------------------------------------------------

struct Look {
    uint64_t player = 0;
    std::vector<Node> nodes;
    WalkStats stats;
    std::vector<Anchor> anchors;
    std::vector<PartPlaces> places;  // per anchor owner
    std::vector<RankedPlace> ranked;
    uint64_t ms = 0;
};

uint64_t PlayerAddress() {
    const bridge::Player p = bridge::Player::Find(bridge::Mem(), bridge::Table());
    return p.Valid() ? p.Address() : 0;
}

Look TakeLook(const WalkLimits& lim) {
    Look look;
    const uint64_t t0 = GetTickCount64();
    look.player = PlayerAddress();
    if (!look.player) return look;
    WalkSkip skip;
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::WorldChrManVtable);
    skip.vtables[skip.count++] = bridge::Address(bridge::Addr::PlayerInsVtable);
    look.nodes = Walk(bridge::Mem(), look.player, lim, skip, &look.stats);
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
    std::vector<uint64_t> dumped;  // owners already hex-dumped
    // The head's watched objects (owner + the best block), their last bytes.
    struct Watch {
        uint64_t addr = 0;
        uint64_t vtable = 0;
        size_t size = 0;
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
      "Names are the engine's debug names (+0x48). Part models: HD_M_ head, BD_M_ core, AM_M_ arms, LG_M_ legs.\n"
      "Block = the draw-parameter shape (DitherFade +0x47, ShadowDitherFade +0x48, CameraDitherFadeID +0x58,\n"
      "DispMask +0x60/+0x68, DitherFadeAlpha +0xEC).\n\n");
    std::fflush(g_probeLog);
    return true;
}

void LogLook(const Look& look, const WalkLimits& lim) {
    ++g_probe.walks;
    P("== walk %d at %llu ms: player 0x%llX, %d objects (%d plain blocks passed), %d named, %s, %llu ms; limits "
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
        P("    #%zu %s in %s: %d parts\n", r + 1, PlaceText(rp.place).c_str(), rp.kind.c_str(), rp.parts);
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

// The head's objects to compare every second: each head owner, and the best block.
void SetWatches(const Look& look) {
    g_probe.watches.clear();
    for (const Anchor& a : look.anchors) {
        if (a.part != Part::Head || a.owner < 0) continue;
        ProbeState::Watch w;
        w.addr = look.nodes[a.owner].addr;
        w.vtable = look.nodes[a.owner].vtable;
        w.size = kOwnerSpan;
        w.label = "head " + a.kind;
        g_probe.watches.push_back(w);
        if (!look.ranked.empty() && look.ranked[0].kind == a.kind) {
            const uint64_t blk = PlaceAddress(bridge::Mem(), w.addr, look.ranked[0].place);
            if (blk) {
                ProbeState::Watch b;
                b.addr = blk;
                b.size = ctx::kSize;
                b.label = "head block " + PlaceText(look.ranked[0].place);
                g_probe.watches.push_back(b);
            }
        }
    }
}

void DiffWatches() {
    for (auto& w : g_probe.watches) {
        if (w.vtable && !bridge::Mem().HasVtable(w.addr, w.vtable)) continue;
        std::vector<uint8_t> now(w.size);
        if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(w.addr), now.data(), now.size())) continue;
        if (!w.last.empty()) {
            const std::vector<Change> ch = Diff(w.last.data(), now.data(), w.size, 24);
            if (!ch.empty()) {
                std::string text;
                for (const Change& c : ch) {
                    char t[96];
                    float f = 0;
                    std::memcpy(&f, &c.now, 4);
                    std::snprintf(t, sizeof(t), " +%X:%08X>%08X(%.4g)", c.off, c.was, c.now, f);
                    text += t;
                }
                P("  diff %llu ms %s 0x%llX:%s\n", static_cast<unsigned long long>(GetTickCount64()), w.label.c_str(),
                  static_cast<unsigned long long>(w.addr), text.c_str());
            }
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
        std::string err;
        const WalkLimits lim = ParseProbeConfig(FileText(kProbeFile), &err);
        if (!err.empty()) P("  (%ls: %s; using the rest)\n", kProbeFile, err.c_str());
        const Look look = TakeLook(lim);
        if (!look.player) {
            P("== no player (WorldChrMan +0xA5A0 is not a PlayerIns): the garage has none? Try AC TEST or a mission\n");
            std::fflush(g_probeLog);
            g_probe.watches.clear();
            return;
        }
        LogLook(look, lim);
        SetWatches(look);
        Log("headhide: probe walk %d: %d objects, %d named, %d part anchors, %d ranked places, %llu ms", g_probe.walks,
            look.stats.nodes, look.stats.named, static_cast<int>(look.anchors.size()),
            static_cast<int>(look.ranked.size()), static_cast<unsigned long long>(look.ms));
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
    bool first = true;
    HoldStats hold;
    uint64_t lastCheck = 0, lastBuild = 0, lastReport = 0;
    bool saidNoTarget = false;
} g_hide;

void RestoreAll(const char* why) {
    int back = 0;
    for (const WriteOp& op : g_hide.ops) back += Restore(bridge::Mem(), op) ? 1 : 0;
    if (!g_hide.ops.empty())
        Log("headhide: %s: put back %d of %d fields (writes %llu, reverted by the game %llu, refused %llu)", why, back,
            static_cast<int>(g_hide.ops.size()), static_cast<unsigned long long>(g_hide.hold.writes),
            static_cast<unsigned long long>(g_hide.hold.reverted), static_cast<unsigned long long>(g_hide.hold.refused));
    g_hide.ops.clear();
    g_hide.hold = HoldStats{};
    g_hide.first = true;
}

// Finds the head's block (or the owner, for raw) and makes the ops from its current bytes.
void BuildOps() {
    const Look look = TakeLook(WalkLimits{});
    g_hide.player = look.player;
    if (!look.player) {
        if (!g_hide.saidNoTarget) Log("headhide: hide waits: no player (the garage has none? AC TEST or a mission)");
        g_hide.saidNoTarget = true;
        return;
    }
    const HideConfig& c = g_hide.config;
    CtxPlace place;
    std::string kind;
    if (c.mode != HideMode::Raw) {
        if (c.placeGiven) {
            place = c.place;
            // The owner kind: the one the most anchors have for the head (the ranked list's, else the first).
            kind = !look.ranked.empty() ? look.ranked[0].kind : "";
            for (const Anchor& a : look.anchors)
                if (kind.empty() && a.part == Part::Head) kind = a.kind;
        } else if (!look.ranked.empty() && look.ranked[0].parts >= kTrustParts) {
            place = look.ranked[0].place;
            kind = look.ranked[0].kind;
        } else {
            if (!g_hide.saidNoTarget)
                Log("headhide: hide waits: no trusted block place (best %s in %d parts; %d anchors). Run the probe, "
                    "then give 'place <hop|-> <at>'",
                    look.ranked.empty() ? "none" : PlaceText(look.ranked[0].place).c_str(),
                    look.ranked.empty() ? 0 : look.ranked[0].parts, static_cast<int>(look.anchors.size()));
            g_hide.saidNoTarget = true;
            return;
        }
    } else {
        for (const Anchor& a : look.anchors)
            if (kind.empty() && a.part == Part::Head) kind = a.kind;
    }
    std::vector<WriteOp> ops;
    for (const Anchor& a : look.anchors) {
        if (a.owner < 0 || a.kind != kind) continue;
        if (!c.allParts && a.part != Part::Head) continue;
        const Node& owner = look.nodes[a.owner];
        if (c.mode == HideMode::Raw) {
            std::vector<uint8_t> b(kOwnerSpan);
            if (!bridge::Mem().ReadBytes(static_cast<uintptr_t>(owner.addr), b.data(), b.size())) continue;
            ops.push_back(RawOp(c, owner.addr, owner.vtable, b.data()));
            continue;
        }
        const uint64_t blk = PlaceAddress(bridge::Mem(), owner.addr, place);
        uint8_t b[ctx::kSize] = {};
        if (!blk || !bridge::Mem().ReadBytes(static_cast<uintptr_t>(blk), b, sizeof(b)) || !LooksLikeCtx(b)) {
            Log("headhide: %s owner 0x%llX: no block at %s", PartText(a.part), static_cast<unsigned long long>(owner.addr),
                PlaceText(place).c_str());
            continue;
        }
        for (WriteOp& op : OpsForBlock(c, owner.addr, owner.vtable, blk, b)) ops.push_back(op);
        const CtxValues v = ReadCtx(b);
        Log("headhide: %s %s 0x%llX block 0x%llX (%s): was fade %u shadowFade %u alpha %.3f mask %016llX %016llX",
            PartText(a.part), kind.c_str(), static_cast<unsigned long long>(owner.addr),
            static_cast<unsigned long long>(blk), PlaceText(place).c_str(), v.ditherFade, v.shadowDitherFade, v.alpha,
            static_cast<unsigned long long>(v.maskHi), static_cast<unsigned long long>(v.maskLo));
    }
    if (ops.empty()) {
        if (!g_hide.saidNoTarget) Log("headhide: hide waits: no %s object for the head found", kind.c_str());
        g_hide.saidNoTarget = true;
        return;
    }
    g_hide.saidNoTarget = false;
    g_hide.ops = ops;
    g_hide.first = true;
    const char* mode = c.mode == HideMode::Fade ? "fade" : c.mode == HideMode::Mask ? "mask" : "raw";
    Log("headhide: HIDE ON, mode %s%s, %d fields (alpha %.2f); remove %ls to put them back", mode,
        c.allParts ? " (all parts)" : " (head)", static_cast<int>(ops.size()), c.alpha, kHideFile);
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
            g_hide.config = ParseHideConfig(text);
            if (!g_hide.config.error.empty()) Log("headhide: %ls: %s", kHideFile, g_hide.config.error.c_str());
            g_hide.saidNoTarget = false;
        }
        if (changed || stale) RestoreAll(changed ? "new settings" : "the target changed");
        // A walk: at once after a change, else at most every 5 s while there is no target.
        if (changed || stale || (g_hide.ops.empty() && now - g_hide.lastBuild >= kHideRebuildMs)) {
            g_hide.lastBuild = now;
            BuildOps();
        }
    }
    for (const WriteOp& op : g_hide.ops) Enforce(bridge::Mem(), op, g_hide.first, &g_hide.hold);
    g_hide.first = false;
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
    const bool reads = bridge::Has(bridge::Feature::PlayerRead);
    const bool writes = reads && bridge::Table().knownBuild;
    Log("headhide: ready (player reads %s, writes %s); switches %ls (probe), %ls (hide)", reads ? "on" : "OFF",
        writes ? "on" : "OFF (needs the known build)", kProbeFile, kHideFile);
    if (!reads) return 0;
    uint64_t lastFiles = 0;
    bool probeFile = false, hideFile = false;
    for (;;) {
        const uint64_t now = GetTickCount64();
        if (now - lastFiles >= kFileCheckMs) {
            lastFiles = now;
            probeFile = FileThere(kProbeFile);
            hideFile = writes && FileThere(kHideFile);
            if (!probeFile) ProbeOff();
            if (!hideFile) HideOff();
        }
        if (probeFile) ProbeTick(now);
        if (hideFile) HideTick(now);
        Sleep(hideFile ? kHideTickMs : kFileCheckMs);
    }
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
