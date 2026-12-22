// M3's head hide (src/body/HeadHide.h) over fake memory shaped like the player's objects: debug names,
// parts by model name, the walk from the player, the draw-parameter block's shape and its ranking across
// parts, the switch files, and the toggle's writes (held, counted when the game reverts, put back). Run:
//   build\bin\head_hide_selftest.exe
#include <cstdio>
#include <cstring>
#include <string>

#include "body/HeadHide.h"
#include "bridge_fake.h"

using namespace rv::headhide;
using bridgetest::Check;

namespace {

const uintptr_t B = 0x140000000ull;
const uint64_t kVtPlayer = B + 0x38A9858, kVtAsm = B + 0x3900000, kVtOwner = B + 0x3910000,
               kVtExporter = B + 0x3920000, kVtOther = B + 0x3930000;

// A wide string's header at `at` (MSVC layout), the text inline (under 8 chars) or at `textAt`.
void PutName(bridgetest::FakeSpace& s, uint64_t at, const char* text, uint64_t textAt) {
    const size_t n = std::strlen(text);
    if (n < 8) {
        for (size_t i = 0; i < n; ++i) s.Put<uint16_t>(at + i * 2, static_cast<uint16_t>(text[i]));
        s.Put<uint64_t>(at + 16, n);
        s.Put<uint64_t>(at + 24, 7);
        return;
    }
    for (size_t i = 0; i < n; ++i) s.Put<uint16_t>(textAt + i * 2, static_cast<uint16_t>(text[i]));
    s.Put<uint64_t>(at, textAt);
    s.Put<uint64_t>(at + 16, n);
    s.Put<uint64_t>(at + 24, n | 7);
}

// The block's shape at `at`: fade off, shadow fade off, id -1, mask all ones, alpha 1.
void PutBlock(bridgetest::FakeSpace& s, uint64_t at) {
    s.Put<uint8_t>(at + ctx::kDitherFade, 0);
    s.Put<uint8_t>(at + ctx::kShadowDitherFade, 0);
    s.Put<int32_t>(at + ctx::kCameraDitherFadeId, -1);
    s.Put<uint64_t>(at + ctx::kDispMaskLo, ~0ull);
    s.Put<uint64_t>(at + ctx::kDispMaskHi, ~0ull);
    s.Put<float>(at + ctx::kDitherFadeAlpha, 1.0f);
    s.Put<float>(at + ctx::kColMul, 1.0f);
}

}  // namespace

int main() {
    // ---- Names and parts ----
    Check(PartOfName("CSModelDispEntity(HD_M_1010).m_aabbExporter") == Part::Head, "part: HD_M_ is the head");
    Check(PartOfName("CSPartsModelIns(bd_m_2000).locateAnimPose") == Part::Core, "part: bd_m_ (any case) is the core");
    Check(PartOfName("CSPartsModelIns(AM_M_1).x") == Part::Arms && PartOfName("LG_M_5") == Part::Legs,
          "part: arms and legs");
    Check(PartOfName("CSModelIns(c0000).m_locatePose") == Part::Unknown, "part: anything else is unknown");
    Check(NameKind("CSModelDispEntity(HD_M_1010).m_aabbExporter") == "CSModelDispEntity" && NameKind("plain") == "plain",
          "name kind: the class before the bracket");

    {
        uint8_t raw[32] = {};
        const uint16_t abc[] = {'A', 'b', 'c', 'd'};
        std::memcpy(raw, abc, sizeof(abc));
        uint64_t size = 4, cap = 7;
        std::memcpy(raw + 16, &size, 8);
        std::memcpy(raw + 24, &cap, 8);
        WideHeader h = ParseWideHeader(raw);
        Check(h.ok && h.inlineText && h.len == 4, "wide header: inline text");
        cap = 31;
        size = 20;
        const uint64_t p = 0x2A000001000ull;
        std::memcpy(raw, &p, 8);
        std::memcpy(raw + 16, &size, 8);
        std::memcpy(raw + 24, &cap, 8);
        h = ParseWideHeader(raw);
        Check(h.ok && !h.inlineText && h.ptr == p && h.len == 20, "wide header: text behind a pointer");
        size = 40;
        std::memcpy(raw + 16, &size, 8);
        Check(!ParseWideHeader(raw).ok, "wide header: a size over the capacity is refused");
        size = 20;
        cap = 1ull << 40;
        std::memcpy(raw + 16, &size, 8);
        std::memcpy(raw + 24, &cap, 8);
        Check(!ParseWideHeader(raw).ok, "wide header: a huge capacity is refused");
        std::string s;
        const uint16_t bad[] = {'a', 0x3042, 'b'};
        Check(!NarrowPrintable(bad, 3, &s) && NarrowPrintable(abc, 4, &s) && s == "Abcd", "narrow: printable ASCII only");
    }

    // ---- A fake player: PlayerIns -> +0x100 the assembled model -> +0x40 a plain array -> four part owners,
    //      each with its exporter at +0x210 (named at +0x48) and the block at +0x80. The head's owner also
    //      has a decoy shape at +0x200, and points at a second object of another class at +0x30.
    const rv::bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    const uint64_t heap = 0x2A000000000ull;
    space.Add(heap, 0x40000, true, true, false);
    rv::bridge::Memory m(&space, img);

    const uint64_t player = heap + 0x1000, asmModel = heap + 0x4000, array = heap + 0x5000;
    space.Put<uint64_t>(player, kVtPlayer);
    space.Put<uint64_t>(player + 0x100, asmModel);
    space.Put<uint64_t>(player + 0x108, player);  // a pointer back: never walked twice
    space.Put<uint64_t>(asmModel, kVtAsm);
    space.Put<uint64_t>(asmModel + 0x40, array);  // a plain block: no vtable
    space.Put<uint64_t>(array, 0x1234);           // not a pointer
    const char* names[4] = {"CSModelDispEntity(HD_M_1010).m_aabbExporter", "CSModelDispEntity(BD_M_2010).m_aabbExporter",
                            "CSModelDispEntity(AM_M_3010).m_aabbExporter", "CSModelDispEntity(LG_M_4010).m_aabbExporter"};
    uint64_t owners[4];
    for (int i = 0; i < 4; ++i) {
        const uint64_t owner = heap + 0x8000 + i * 0x2000, exporter = owner + 0x1000;
        owners[i] = owner;
        space.Put<uint64_t>(array + 8 + i * 8, owner);
        space.Put<uint64_t>(owner, kVtOwner);
        space.Put<uint64_t>(owner + 0x210, exporter);
        space.Put<uint64_t>(exporter, kVtExporter);
        PutName(space, exporter + 0x48, names[i], exporter + 0x400);
        PutBlock(space, owner + 0x80);
    }
    PutBlock(space, owners[0] + 0x200);  // the decoy, in the head only
    const uint64_t other = heap + 0x20000;
    space.Put<uint64_t>(other, kVtOther);
    space.Put<uint64_t>(owners[0] + 0x30, other);
    // An allocator-first name (the header 8 bytes on) on the assembled model.
    space.Put<uint64_t>(asmModel + 0x48, heap + 0x30000);  // the "allocator": a pointer, no header
    PutName(space, asmModel + 0x50, "CSChrAsmModelIns", heap + 0x30100);

    std::string nm;
    Check(ReadDebugName(m, asmModel + 0x48, &nm) && nm == "CSChrAsmModelIns", "debug name: allocator-first layout");

    WalkSkip skip;
    WalkStats st;
    std::vector<Node> nodes = Walk(m, player, WalkLimits{}, skip, &st);
    // player, asm, 4 owners, 4 exporters, other
    Check(st.nodes == 11 && st.blocks >= 1 && st.capped == 0, "walk: every object once, through the plain array");
    int head = -1;
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
        if (nodes[i].name == names[0]) head = i;
    Check(head > 0 && PathText(nodes, head) == "+0x100>+0x40[+0x8]>+0x210", "walk: the head exporter's path");
    Check(head > 0 && nodes[nodes[head].parent].addr == owners[0] && nodes[head].depth == 3, "walk: its owner and depth");

    WalkLimits small;
    small.maxNodes = 4;
    Walk(m, player, small, skip, &st);
    Check(st.nodes == 4 && st.capped > 0, "walk: capped at maxNodes, and says so");
    WalkLimits shallow;
    shallow.maxDepth = 1;
    Walk(m, player, shallow, skip, &st);
    Check(st.nodes == 2, "walk: maxDepth 1 stops at the player's direct objects");
    skip.vtables[skip.count++] = kVtAsm;
    Walk(m, player, WalkLimits{}, skip, &st);
    Check(st.nodes == 1, "walk: a skipped class is not entered");
    skip = WalkSkip{};
    Check(Walk(m, heap + 0x5000, WalkLimits{}, skip, &st).empty(), "walk: a root without a vtable gives nothing");

    const std::vector<Anchor> anchors = FindAnchors(nodes);
    Check(anchors.size() == 4 && anchors[0].kind == "CSModelDispEntity", "anchors: the four part exporters");
    int heads = 0;
    for (const Anchor& a : anchors) heads += (a.part == Part::Head && nodes[a.owner].addr == owners[0]) ? 1 : 0;
    Check(heads == 1, "anchors: the head's owner is its exporter's parent");

    std::vector<PartPlaces> all;
    for (const Anchor& a : anchors) {
        PartPlaces pp;
        pp.part = a.part;
        pp.kind = a.kind;
        pp.places = FindPlaces(m, nodes[a.owner].addr);
        all.push_back(pp);
    }
    Check(all[0].places.size() >= 2, "places: the head's owner has the block and the decoy");
    const std::vector<RankedPlace> ranked = RankPlaces(all);
    Check(!ranked.empty() && ranked[0].place.hop == -1 && ranked[0].place.at == 0x80 && ranked[0].parts == 4,
          "rank: the place found in all four parts first");
    bool decoyLow = false;
    for (const RankedPlace& r : ranked)
        if (r.place.hop == -1 && r.place.at == 0x200) decoyLow = r.parts == 1;
    Check(decoyLow && ranked[0].parts >= kTrustParts, "rank: the head-only decoy ranks with 1 part");
    Check(PlaceAddress(m, owners[0], {-1, 0x80, 0}) == owners[0] + 0x80 &&
              PlaceAddress(m, owners[0], {0x30, 0x10, 0}) == other + 0x10 && PlaceAddress(m, owners[0], {0x38, 0, 0}) == 0,
          "place address: in the owner, one pointer away, or none");
    {
        uint8_t b[ctx::kSize] = {};
        Check(!LooksLikeCtx(b), "shape: an empty mask is not the block");
        b[ctx::kDispMaskLo] = 1;
        Check(LooksLikeCtx(b), "shape: bools 0, alpha 0, a mask bit");
        b[ctx::kDitherFade] = 2;
        Check(!LooksLikeCtx(b), "shape: a bool of 2 is not");
        b[ctx::kDitherFade] = 0;
        const uint64_t ptr = 0x2A000001000ull;
        std::memcpy(b + ctx::kDispMaskLo, &ptr, 8);
        Check(!LooksLikeCtx(b), "shape: a pointer where the mask goes is not");
        const uint64_t one = 1;
        std::memcpy(b + ctx::kDispMaskLo, &one, 8);
        b[ctx::kDitherFade] = 1;
        const float nan = std::nanf("");
        std::memcpy(b + ctx::kDitherFadeAlpha, &nan, 4);
        Check(!LooksLikeCtx(b), "shape: a NaN alpha is not");
    }

    // ---- The switch files ----
    HideConfig c = ParseHideConfig("");
    Check(c.mode == HideMode::Fade && !c.allParts && c.alpha == 0.0f && !c.placeGiven && c.error.empty(),
          "hide file: empty is fade, the head, alpha 0");
    c = ParseHideConfig("MASK all\r\n");
    Check(c.mode == HideMode::Mask && c.allParts && c.error.empty(), "hide file: mask, all parts");
    c = ParseHideConfig("fade alpha 0.25 place - 80");
    Check(c.alpha == 0.25f && c.placeGiven && c.place.hop == -1 && c.place.at == 0x80, "hide file: alpha and place");
    c = ParseHideConfig("place 30 10");
    Check(c.placeGiven && c.place.hop == 0x30 && c.place.at == 0x10, "hide file: a place one pointer away");
    c = ParseHideConfig("raw 1a0 u8 1");
    Check(c.mode == HideMode::Raw && c.rawOff == 0x1A0 && c.rawSize == 1 && c.rawBits == 1 && c.error.empty(),
          "hide file: raw u8");
    c = ParseHideConfig("raw 1a4 f32 0.5");
    float f = 0;
    std::memcpy(&f, &c.rawBits, 4);
    Check(c.rawSize == 4 && f == 0.5f && c.error.empty(), "hide file: raw f32");
    Check(!ParseHideConfig("raw 1a1 u32 5").error.empty(), "hide file: a misaligned raw field is refused");
    Check(!ParseHideConfig("raw 400 u8 1").error.empty(), "hide file: a raw offset past 0x3FF is refused");
    Check(!ParseHideConfig("alpha 2").error.empty() && !ParseHideConfig("hide").error.empty(),
          "hide file: a bad alpha or an unknown word is reported");
    std::string err;
    WalkLimits lim = ParseProbeConfig("depth 8 nodes 50000 span 400", &err);
    Check(err.empty() && lim.maxDepth == 8 && lim.maxNodes == 50000 && lim.span == 0x400, "probe file: limits");
    lim = ParseProbeConfig("depth 99", &err);
    Check(!err.empty() && lim.maxDepth == WalkLimits{}.maxDepth, "probe file: a bad depth is refused");

    // ---- The writes ----
    {
        uint8_t b[ctx::kSize] = {};
        const uint64_t blk = owners[0] + 0x80;
        m.ReadBytes(static_cast<uintptr_t>(blk), b, sizeof(b));
        std::vector<WriteOp> ops = OpsForBlock(ParseHideConfig("fade"), owners[0], kVtOwner, blk, b);
        Check(ops.size() == 3, "fade: three fields");
        HoldStats hs;
        bool ok = true;
        for (const WriteOp& op : ops) ok &= Enforce(m, op, true, &hs);
        uint8_t now[ctx::kSize] = {};
        m.ReadBytes(static_cast<uintptr_t>(blk), now, sizeof(now));
        CtxValues v = ReadCtx(now);
        Check(ok && v.ditherFade == 1 && v.shadowDitherFade == 0 && v.alpha == 0.0f && hs.writes == 2 && hs.reverted == 0,
              "fade: written (fade on, shadow fade off, alpha 0); the field already ours is left");
        space.Put<float>(blk + ctx::kDitherFadeAlpha, 0.7f);  // the game puts its value back
        for (const WriteOp& op : ops) Enforce(m, op, false, &hs);
        Check(hs.reverted == 1 && hs.writes == 3, "fade: a revert is counted and written again");
        space.Put<uint64_t>(owners[0], kVtOther);  // the object freed and reused
        Check(!Enforce(m, ops[0], false, &hs) && hs.refused == 1, "fade: refused once the owner changed class");
        Check(!Restore(m, ops[0]), "restore: not into an object of another class");
        space.Put<uint64_t>(owners[0], kVtOwner);
        for (const WriteOp& op : ops) Restore(m, op);
        m.ReadBytes(static_cast<uintptr_t>(blk), now, sizeof(now));
        v = ReadCtx(now);
        Check(v.ditherFade == 0 && v.shadowDitherFade == 0 && v.alpha == 1.0f, "restore: the game's values back");

        std::vector<WriteOp> mask = OpsForBlock(ParseHideConfig("mask"), owners[0], kVtOwner, blk, now);
        for (const WriteOp& op : mask) Enforce(m, op, true, &hs);
        m.ReadBytes(static_cast<uintptr_t>(blk), now, sizeof(now));
        Check(mask.size() == 2 && ReadCtx(now).maskLo == 0 && ReadCtx(now).maskHi == 0, "mask: both halves cleared");
        for (const WriteOp& op : mask) Restore(m, op);
        m.ReadBytes(static_cast<uintptr_t>(blk), now, sizeof(now));
        Check(ReadCtx(now).maskLo == ~0ull, "mask: restored");

        uint8_t own[kOwnerSpan] = {};
        m.ReadBytes(static_cast<uintptr_t>(owners[0]), own, sizeof(own));
        const WriteOp raw = RawOp(ParseHideConfig("raw 84 u32 7"), owners[0], kVtOwner, own);
        Check(raw.address == owners[0] + 0x84 && raw.size == 4 && raw.ours == 7, "raw: the field on the owner");

        WriteOp code;
        code.object = owners[0];
        code.vtable = kVtOwner;
        code.address = B + 0x1000;  // the exe's code: the bridge refuses
        code.size = 1;
        code.ours = 0xCC;
        HoldStats cs;
        Check(!Enforce(m, code, true, &cs) && cs.refused == 1, "writes: the exe's code is refused by the bridge");
    }

    {
        const uint8_t a[8] = {1, 0, 0, 0, 5, 0, 0, 0};
        const uint8_t b2[8] = {1, 0, 0, 0, 6, 0, 0, 0};
        const std::vector<Change> d = Diff(a, b2, 8, 10);
        Check(d.size() == 1 && d[0].off == 4 && d[0].was == 5 && d[0].now == 6, "diff: the changed dword");
    }

    std::printf("%s (%d failure(s))\n", bridgetest::g_failures ? "FAILED" : "all passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
