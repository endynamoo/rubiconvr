// M3's head hide (src/body/HeadHide.h) over fake memory shaped like the player's objects: debug names,
// parts by model name, the walk from the player, the draw-parameter block's shape and its ranking across
// parts, the switch files, and the toggle's writes (held, counted when the game reverts, put back). Run:
//   build\bin\head_hide_selftest.exe
#include <algorithm>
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

    // ---- run14: a block place that every part reaches through one shared pointer is not per model ----
    {
        std::vector<PartPlaces> shared(2);
        shared[0].part = Part::Head;
        shared[1].part = Part::Core;
        shared[0].kind = shared[1].kind = "CSModelDispEntity";
        shared[0].places.push_back({0x80, 0, 128, heap + 0x9000});
        shared[1].places.push_back({0x80, 0, 128, heap + 0x9000});  // the same address: one object for both
        shared[0].places.push_back({-1, 0x40, 64, heap + 0x100});
        shared[1].places.push_back({-1, 0x40, 64, heap + 0x200});
        const std::vector<RankedPlace> r = RankPlaces(shared);
        Check(r.size() == 2 && !r[0].shared && r[0].place.hop == -1 && r[1].shared,
              "rank: a place reached through one shared object ranks last, marked shared");
    }

    // ---- The part entities, shaped like run14: player+0x50 -> a block -> X; X+0x18 -> an array of entities
    //      (slot 0 empty, then head, core, arms, legs, a weapon); player+0x58 -> Y; Y+0x18 -> c0001's entity ----
    bridgetest::FakeSpace es;
    es.Add(heap, 0x80000, true, true, false);
    rv::bridge::Memory em(&es, img);
    const uint64_t kVtEntity = B + 0x3A73A78, kVtExp = B + 0x3A7C240, kVtX = B + 0x3940000;
    const uint64_t p2 = heap + 0x1000, blk = heap + 0x2000, X = heap + 0x3000, arr = heap + 0x4000, Y = heap + 0x5000;
    es.Put<uint64_t>(p2, kVtPlayer);
    es.Put<uint64_t>(p2 + 0x50, blk);
    es.Put<uint64_t>(blk, X);
    es.Put<uint64_t>(X, kVtX);
    es.Put<uint64_t>(X + 0x18, arr);
    es.Put<uint64_t>(p2 + 0x58, Y);
    es.Put<uint64_t>(Y, kVtX + 0x100);
    const char* models[6] = {"HD_M_4010", "BD_M_1010", "AM_M_1400", "LG_M_1400", "WP_R_1820", "c0001"};
    uint64_t ents[6];
    for (int i = 0; i < 6; ++i) {
        const uint64_t e = heap + 0x10000 + i * 0x2000, exp = e + 0x1000;
        ents[i] = e;
        es.Put<uint64_t>(e, kVtEntity);
        es.Put<uint64_t>(e + disp::kExporter, exp);
        es.Put<uint64_t>(exp, kVtExp);
        const std::string name = std::string("CSModelDispEntity(") + models[i] + ").m_aabbExporter";
        PutName(es, exp + 0x48, name.c_str(), exp + 0x400);
        for (int k = 0; k < disp::kStates; ++k) es.Put<int8_t>(e + disp::kState + k, -1);
        es.Put<uint64_t>(e + disp::kCatMask, ~0ull);
        es.Put<uint64_t>(e + disp::kCatMask + 8, 0x80000000FFFFFFFFull);
        for (int k = 0; k < 4; ++k) es.Put<float>(e + disp::kColor + k * 4, 1.0f);
        es.Put<uint32_t>(e + disp::kFlags, 0x0F);
        es.Put<float>(e + disp::kFade, 1.0f);
        for (int k = 0; k < 4; ++k) es.Put<uint64_t>(e + disp::kGroupMask + k * 8, ~0ull);
        if (i < 5) es.Put<uint64_t>(arr + 8 + i * 8, e);
    }
    es.Put<uint64_t>(Y + 0x18, ents[5]);
    // A look-alike whose exporter is named something else: not an entity.
    const uint64_t fake = heap + 0x30000, fakeExp = fake + 0x1000;
    es.Put<uint64_t>(fake, kVtEntity);
    es.Put<uint64_t>(fake + disp::kExporter, fakeExp);
    es.Put<uint64_t>(fakeExp, kVtExp);
    PutName(es, fakeExp + 0x48, "CSModelIns(HD_M_4010).m_locatePose", fakeExp + 0x400);
    es.Put<uint64_t>(arr + 0x40, fake);

    Entity ent;
    Check(ReadEntity(em, ents[0], &ent) && ent.part == Part::Head && ent.model == "HD_M_4010" && ent.vtable == kVtEntity,
          "entity: known by its exporter's name, the model and part read from it");
    Check(!ReadEntity(em, fake, &ent) && !ReadEntity(em, X, &ent), "entity: another name, or no exporter, is not one");
    Check(ModelOfName("CSModelDispEntity(BD_M_1010).m_aabbExporter") == "BD_M_1010" && ModelOfName("x").empty(),
          "entity: the model between the brackets");

    WalkStats es0;
    const std::vector<EntitySet> sets = FindEntitySets(em, p2, WalkSkip{}, &es0);
    Check(sets.size() == 2 && IsPlayerSet(sets[0]) && sets[0].ents.size() == 5 && sets[0].frameParts == 4 &&
              sets[0].array && sets[0].holder == X && sets[0].off == 0x18,
          "entity sets: the player's AC is the array at X+0x18 with all four frame parts");
    Check(sets.size() == 2 && !IsPlayerSet(sets[1]) && sets[1].ents.size() == 1 && sets[1].ents[0].model == "c0001" &&
              !sets[1].array,
          "entity sets: c0001's lone entity is a set of its own, not the player's");
    Check(!sets.empty() && sets[0].ents[0].via == 8 && sets[0].ents[0].part == Part::Head, "entity sets: the head's slot");

    uint8_t eb[kMostRawOffset] = {};
    em.ReadBytes(static_cast<uintptr_t>(ents[0]), eb, sizeof(eb));
    EntityValues ev = ReadEntityValues(eb);
    Check(EntityLayoutProblem(ev).empty() && ev.state[0] == -1 && ev.color[3] == 1.0f && ev.fade == 1.0f &&
              (ev.flags & 1) && ev.groups[3] == ~0ull && ev.cat[1] == 0x80000000FFFFFFFFull,
          "entity values: read as laid out, the layout check passes");
    {
        EntityValues bad = ev;
        bad.state[2] = 7;
        Check(!EntityLayoutProblem(bad).empty(), "layout check: a state of 7 fails");
        bad = ev;
        bad.cat[0] = heap + 0x100;
        Check(!EntityLayoutProblem(bad).empty(), "layout check: a pointer in the category mask fails");
        bad = ev;
        bad.fade = std::nanf("");
        Check(!EntityLayoutProblem(bad).empty(), "layout check: a NaN fade fails");
        bad = ev;
        bad.color[3] = 2.0f;
        Check(!EntityLayoutProblem(bad).empty(), "layout check: a colour alpha over 1 fails");
    }

    // ---- The switch files ----
    HideConfig c = ParseHideConfig("");
    Check(c.fields.empty() && !c.allParts && c.error.empty(), "hide file: empty asks for nothing");
    c = ParseHideConfig("ALL coloralpha 0\r\n");
    Check(c.allParts && c.fields.size() == 1 && c.fields[0].off == disp::kColorAlpha && c.fields[0].size == 4 &&
              c.fields[0].value == 0 && c.error.empty(),
          "hide file: all, colour alpha 0");
    c = ParseHideConfig("state 0 2");
    Check(c.fields.size() == 1 && c.fields[0].off == disp::kState && c.fields[0].value == 2, "hide file: one state");
    c = ParseHideConfig("state all -1");
    Check(c.fields.size() == 4 && c.fields[3].off == disp::kState + 3 && c.fields[3].value == 0xFF,
          "hide file: every state, -1 as a byte");
    c = ParseHideConfig("drawn 0 fade 0.5 translucent 1");
    float fv = 0;
    std::memcpy(&fv, &c.fields[1].value, 4);
    Check(c.fields.size() == 3 && c.fields[0].mask == 1 && c.fields[0].value == 0 && fv == 0.5f &&
              c.fields[2].off == disp::kTranslucent && c.error.empty(),
          "hide file: drawn owns bit 0 only; fade; translucent");
    c = ParseHideConfig("catmask ffffffff 80000000");
    Check(c.fields.size() == 2 && c.fields[0].value == 0xFFFFFFFFull && c.fields[1].value == 0x80000000ull &&
              c.fields[0].dirty == disp::kDirtyCat,
          "hide file: the category mask, with its own dirty flag");
    c = ParseHideConfig("groups 0");
    Check(c.fields.size() == 4 && c.fields[0].off == disp::kGroupMask && c.fields[0].value == 0, "hide file: groups off");
    c = ParseHideConfig("raw 1a0 u8 1 raw 1a4 f32 0.5");
    Check(c.fields.size() == 2 && c.fields[0].off == 0x1A0 && c.fields[0].size == 1 && c.fields[1].size == 4 &&
              c.error.empty(),
          "hide file: raw u8 and f32");
    Check(!ParseHideConfig("raw 1a1 u32 5").error.empty() && !ParseHideConfig("raw 400 u8 1").error.empty(),
          "hide file: a misaligned or too far raw field is refused");
    Check(!ParseHideConfig("state 4 2").error.empty() && !ParseHideConfig("state 0 9").error.empty() &&
              !ParseHideConfig("fade 2").error.empty() && !ParseHideConfig("hide").error.empty() &&
              !ParseHideConfig("state 0").error.empty(),
          "hide file: bad index, value, range, unknown or incomplete words are reported");
    std::string err;
    ProbeConfig pc = ParseProbeConfig("deep depth 8 nodes 50000 span 400", &err);
    Check(err.empty() && pc.deep && pc.lim.maxDepth == 8 && pc.lim.maxNodes == 50000 && pc.lim.span == 0x400,
          "probe file: deep and its limits");
    pc = ParseProbeConfig("", &err);
    Check(err.empty() && !pc.deep, "probe file: empty is the entities only");
    pc = ParseProbeConfig("depth 99", &err);
    Check(!err.empty() && pc.lim.maxDepth == WalkLimits{}.maxDepth, "probe file: a bad depth is refused");

    // ---- The writes ----
    {
        const uint64_t e = ents[0];
        std::vector<WriteOp> ops = OpsForEntity(ParseHideConfig("coloralpha 0 drawn 0 state 1 2"), e, kVtEntity, eb, sizeof(eb));
        Check(ops.size() == 3 && ops[0].dirty == e + disp::kDirty, "ops: three fields, each with the dirty flag");
        HoldStats hs;
        bool ok = true;
        for (const WriteOp& op : ops) ok &= Enforce(em, op, true, &hs);
        uint8_t now[disp::kSize] = {};
        em.ReadBytes(static_cast<uintptr_t>(e), now, sizeof(now));
        EntityValues v = ReadEntityValues(now);
        Check(ok && v.color[3] == 0.0f && v.flags == 0x0E && v.state[1] == 2 && v.state[0] == -1 && v.dirty == 1 &&
                  hs.writes == 3,
              "enforce: alpha 0, only bit 0 of the flags cleared, state[1] 2, the dirty flag raised");
        es.Put<uint8_t>(e + disp::kDirty, 0);  // the game consumed it
        es.Put<float>(e + disp::kColorAlpha, 1.0f);  // and put its alpha back
        es.Put<uint32_t>(e + disp::kFlags, 0x0E | 0x10);  // and changed a bit that is not ours
        for (const WriteOp& op : ops) Enforce(em, op, false, &hs);
        em.ReadBytes(static_cast<uintptr_t>(e), now, sizeof(now));
        v = ReadEntityValues(now);
        Check(hs.reverted == 1 && v.color[3] == 0.0f && v.flags == 0x1E && v.dirty == 1,
              "enforce: a revert is counted and written again; the game's other bits kept");
        for (const WriteOp& op : ops) Restore(em, op);
        em.ReadBytes(static_cast<uintptr_t>(e), now, sizeof(now));
        v = ReadEntityValues(now);
        Check(v.color[3] == 1.0f && v.flags == 0x1F && v.state[1] == -1 && v.dirty == 1,
              "restore: the game's values (and only our bits) back, dirty raised");
        es.Put<uint64_t>(e, kVtOther);
        Check(!Enforce(em, ops[0], false, &hs) && hs.refused == 1 && !Restore(em, ops[0]),
              "enforce/restore: refused once the object changed class");
        es.Put<uint64_t>(e, kVtEntity);

        WriteOp code;
        code.object = e;
        code.vtable = kVtEntity;
        code.address = B + 0x1000;  // the exe's code: the bridge refuses
        code.size = 1;
        code.ours = 0xCC;
        code.mask = 0xFF;
        HoldStats cs;
        Check(!Enforce(em, code, true, &cs) && cs.refused == 1, "writes: the exe's code is refused by the bridge");
    }

    {
        const uint8_t a[8] = {1, 0, 0, 0, 5, 0, 0, 0};
        const uint8_t b2[8] = {1, 0, 0, 0, 6, 0, 0, 0};
        const std::vector<Change> d = Diff(a, b2, 8, 10);
        Check(d.size() == 1 && d[0].off == 4 && d[0].was == 5 && d[0].now == 6, "diff: the changed dword");
    }

    // ---- The probe's extras: the sets from one walk to the next, and where an entity's pointers lead ----
    {
        const std::vector<SetMark> before = {{0x1000, {0x10, 0x20, 0x30}}, {0x2000, {0x40}}};
        Check(SetsChange({}, before) == "the first walk with a player", "sets: the first walk has nothing to compare");
        Check(SetsChange(before, before) == "set 0 the same (3 entities); set 1 the same (1 entities)", "sets: nothing changed");
        const std::vector<SetMark> moved = {{0x1000, {0x10, 0x20, 0x30}}, {0x2800, {0x48}}};
        Check(SetsChange(before, moved) ==
                  "set 0 the same (3 entities); set 1 CHANGED: holder NEW, 0 of 1 entities at the same addresses (1 before)",
              "sets: the second set is a new object with a new entity");
        const std::vector<SetMark> swapped = {{0x1000, {0x10, 0x20, 0x38}}};
        Check(SetsChange(before, swapped) ==
                  "set 0 CHANGED: holder the same, 2 of 3 entities at the same addresses (3 before); 1 set(s) GONE",
              "sets: one entity replaced in place, one set gone");
        const std::vector<SetMark> more = {{0x1000, {0x10, 0x20, 0x30}}, {0x2000, {0x40}}, {0x3000, {0x50, 0x60}}};
        Check(SetsChange(before, more).find("set 2 NEW (holder 0x3000, 2 entities)") != std::string::npos, "sets: a new third set");

        const uint64_t obj = heap + 0x40000, a = heap + 0x41000, b = heap + 0x42000;
        es.Put<uint64_t>(obj, kVtEntity);
        es.Put<uint64_t>(obj + 0x10, a);
        es.Put<uint64_t>(obj + 0x20, b);
        es.Put<uint64_t>(obj + 0x28, 0x3F8000003F800000ull);  // two floats, not a pointer
        es.Put<uint64_t>(obj + 0x30, obj);                    // itself
        es.Put<uint64_t>(obj + 0x38, B + 0x3A73A78);          // into the exe
        es.Put<uint64_t>(obj + 0x40, heap + 0x90000);         // not readable
        es.Put<uint64_t>(a, kVtExp);
        PutName(es, a + 0x48, "CSModelDispEntity(HD_M_4010).m_aabbExporter", a + 0x400);
        PutBlock(es, b + 0x30);
        const std::vector<EntityPointer> ptrs = EntityPointers(em, obj);
        Check(ptrs.size() == 2 && ptrs[0].off == 0x10 && ptrs[0].target == a && ptrs[0].vtable == kVtExp &&
                  ptrs[0].name == "CSModelDispEntity(HD_M_4010).m_aabbExporter",
              "pointers: an object with a class and a name");
        Check(ptrs.size() == 2 && ptrs[1].off == 0x20 && ptrs[1].target == b && ptrs[1].vtable == 0 && ptrs[1].name.empty() &&
                  std::find(ptrs[1].ctxAt.begin(), ptrs[1].ctxAt.end(), 0x30u) != ptrs[1].ctxAt.end(),
              "pointers: a plain block where the draw-parameter shape fits at +0x30");
        Check(EntityPointers(em, heap + 0x90000).empty(), "pointers: an unreadable object gives none");
    }

    std::printf("%s (%d failure(s))\n", bridgetest::g_failures ? "FAILED" : "all passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
