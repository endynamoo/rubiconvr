// The enemies' draws (docs/WRECK.md). The pure parts: whose a draw is by its matrices, a vertex by its pipeline's input layout, who is in the
// world. Then the running module (src/wreck/EnemyMesh.cpp) in a made-up game on Windows' software device (wreck_rig.h): its report of each kind
// of enemy, the meshes it copies out, and what goes on being drawn after a death. Run:
//   build\bin\enemy_mesh_selftest.exe          (`-v`: the module's log too)
// It writes rubiconvr_wreck.txt next to itself and deletes it again.
#include "wreck_rig.h"
#include "common/Switches.h"

#include <timeapi.h>

#include "bridge_fake.h"
#include "wreck/Roster.h"

namespace bridge = rv::bridge;
namespace wreck = rv::wreck;
namespace L = rv::bridge::layout;
using namespace rv::wreck::draws;

namespace rv::bridge {
Space& ProcessSpace() {
    static bridgetest::FakeSpace space;
    return space;
}
Memory& Mem() {
    static Memory m(&ProcessSpace(), bridgetest::Ac6Layout());
    return m;
}
}  // namespace rv::bridge

namespace {

bool Near(float a, float b, float by = 1e-3f) { return std::fabs(a - b) <= by; }
bool Near(V3 a, V3 b, float by = 1e-3f) { return VLen(VSub(a, b)) <= by; }

// ---- The pure parts ------------------------------------------------------------------------------------------------------------

void WordTests() {
    Words w = ParseWords("# a test\r\nprobe copy  # both\r\nRANGE 90\n");
    Check(w.probe && w.copy && w.range == 90 && w.unknown.empty(), "words: probe, copy, range, and a remark");
    w = ParseWords("probe\noff\nbroke");
    Check(!w.probe && !w.copy && w.unknown == "broke", "words: off, and one not known is named");
    Check(!ParseWords("").probe && ParseWords("range x").range == 200, "words: nothing means off; a range that is no number is not taken");
    w = ParseWords("deaths\npieces\nstab tear\nlife 30\nchunks = 9\nway submitted\n");
    Check(w.pieces && w.way == 2 && w.unknown.empty(), "words: those of the break, the motion and the watch on deaths are passed over");
}

void MatrixTests() {
    const M34 m = rig::Turned({1, 2, 3}, 77, {4, 5, 6}, {1000, 20, -300});
    float t44[16] = {}, r44[16] = {}, r43[12] = {};
    std::memcpy(t44, m.m, sizeof(m.m));
    t44[15] = r44[15] = 1;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c) r44[c * 4 + r] = r43[c * 3 + r] = m.m[r][c];
    M34 o;
    auto same = [&](const float* f, Form form) { return LoadMatrix(f, form, &o) && std::memcmp(o.m, m.m, sizeof(m.m)) == 0; };
    Check(same(&m.m[0][0], Form::T34) && same(t44, Form::T44) && same(r44, Form::R44) && same(r43, Form::R43), "a matrix in each of the four forms");
    float big[12];
    for (int i = 0; i < 12; ++i) big[i] = (&m.m[0][0])[i] * (i % 4 == 3 ? 1 : 1.7f);
    Check(LoadMatrix(big, Form::T34, &o), "a model drawn 1.7 times as big: still one");
    const float clip[12] = {0.8f, 0, 0.3f, 0, 0, 1.4f, 0.4f, 0, 0, 0, 0.0001f, 0.1f}, none[12] = {};
    Check(!LoadMatrix(clip, Form::T34, &o) && !LoadMatrix(none, Form::T34, &o), "a projection and zeros are none");

    std::vector<float> f(12 * 9, 0.0f);
    for (int i = 0; i < 7; ++i) {
        const M34 b = rig::Turned({0, 1, 0}, 10.0f * static_cast<float>(i), {0, 0, 0}, {5.0f * static_cast<float>(i), 0, 0});
        std::memcpy(f.data() + i * 12, b.m, sizeof(b.m));
    }
    MatrixRun run = RunAt(f.data(), f.size(), 0);
    std::vector<M34> all;
    LoadRun(f.data(), f.size(), run, &all);
    Check(run.count == 7 && run.form == Form::T34 && all.size() == 7 && Near(VPlace(all[6]), {30, 0, 0}), "a run of seven, as long as it is");
    run = RunAt(t44, 16, 0);
    Check(run.count == 1 && run.form == Form::T44, "one 4x4 is not taken for a 3x4");
}

void WhoseTests() {
    Char c[3];
    c[0] = {1, 0, 9000, 4, 10, {0, 0, 0}, true, false};
    c[1] = {2, 0, 500, 2.5f, 6, {30, 0, 0}, false, false};
    c[2] = {3, 0, 500, 2.5f, 6, {38, 0, 0}, false, false};
    // An arm raised at 90 degrees about a shoulder 5 m up: the bind's origin goes 7 m aside.
    std::vector<M34> e;
    for (int i = 0; i < 9; ++i) e.push_back(rig::Turned({0, 0, 1}, i > 6 ? 90.0f : 4.0f * static_cast<float>(i), {0, 5, 0}, c[2].at));
    Whose w = WhoseAre(e.data(), 9, c, 3);
    Check(w.who == 2 && w.nearest < 0.01f, "two of a kind 8 m apart, one with its arm up: its own");
    for (M34& m : e) m.m[0][3] += 200;
    Check(WhoseAre(e.data(), 9, c, 3).who == -1, "far from all: nobody's");
    std::vector<M34> one = {rig::Turned({0, 1, 0}, 30, {0, 0, 0}, {30, 1, 0})};
    for (int i = 0; i < 4; ++i) one.push_back(rig::Turned({0, 1, 0}, 30, {0, 0, 0}, {500, 1, 40.0f * static_cast<float>(i)}));
    Check(WhoseAre(one.data(), 5, c, 3).who == 1, "one matrix, and behind it in the ring what an earlier frame left: the one says it");
    M34 camera = rig::Turned({0, 1, 0}, 30, {0, 0, 0}, {0, 8, 0});
    Check(WhoseAre(&camera, 1, c, 3).who == 0, "the camera's own matrix is by the player");
}

void VertexTests() {
    InputElement e[] = {{"POSITION", 0, 0, 0, 10, false}, {"BLENDINDICES", 0, 0, kAppended, 30, false}, {"BLENDWEIGHT", 0, 1, kAppended, 13, false}, {"NORMAL", 0, 0, kAppended, 24, false}, {"INSTANCE", 0, 2, 0, 2, true}};
    FillOffsets(e, 5);
    VertexForm v;
    Check(e[1].offset == 8 && e[3].offset == 12 && e[2].offset == 0 && FormOf(e, 5, &v) && v.place.info.bits == 16 && v.joints[0].there && v.weights[0].slot == 1, "an input layout: offsets left out are filled in, slot by slot");
    float f[4];
    const uint16_t half[4] = {0x3C00, 0xC000, 0x3800, 0};
    ReadLanes(InfoOf(10), reinterpret_cast<const uint8_t*>(half), f);
    Check(f[0] == 1 && f[1] == -2 && f[2] == 0.5f && f[3] == 0, "halves");
    const int8_t s[4] = {127, -127, -128, 0};
    ReadLanes(InfoOf(31), reinterpret_cast<const uint8_t*>(s), f);
    Check(f[0] == 1 && f[1] == -1 && f[2] == -1 && f[3] == 0, "signed bytes");

    // A strip of two parts with a base vertex, and one triangle that names a vertex that is not there.
    struct P {
        float p[3];
        uint8_t j[4];
    } p[8] = {};
    for (int i = 0; i < 8; ++i) p[i] = {{static_cast<float>(i), static_cast<float>(i * i), 0}, {static_cast<uint8_t>(i), 0, 0, 0}};
    const uint16_t strip[] = {0, 1, 2, 3, 0xFFFF, 3, 4, 5, 0xFFFF, 0, 1, 90};
    InputElement q[] = {{"POSITION", 0, 0, 0, 6, false}, {"BLENDINDICES", 0, 0, 12, 30, false}};
    FormOf(q, 2, &v);
    MeshBytes b;
    b.vertex[0] = reinterpret_cast<const uint8_t*>(p), b.vertexBytes[0] = sizeof(p), b.stride[0] = sizeof(P);
    b.index = reinterpret_cast<const uint8_t*>(strip), b.indexBytes = sizeof(strip), b.count = 12, b.base = 2, b.strip = true;
    wreck::Part part;
    MeshFacts facts;
    std::vector<uint32_t> from;
    const bool ok = Decode(b, v, &part, &facts, &from);
    Check(ok && facts.triangles == 3 && facts.dropped == 1 && facts.least == 2 && facts.most == 7 && part.index == std::vector<uint32_t>({0, 1, 2, 2, 1, 3, 3, 4, 5}) && from == std::vector<uint32_t>({2, 3, 4, 5, 6, 7}) &&
              part.joint[3][0] == 5 && part.weight[3][0] == 1 && part.bind[5].y == 49,
          "a strip with cuts, a base vertex and bones without weights: triangles the right way round, the one with a vertex outside left out");
    b.indexBytes = 20;
    Check(!Decode(b, v, &part, &facts), "fewer indices than the draw asks for: not decoded");
}

// ---- Who is in the world -----------------------------------------------------------------------------------------------------------

struct World {
    static constexpr uintptr_t kHeap = 0x2A000000000ull;
    static constexpr uint64_t kWcm = kHeap + 0x1000, kSets = kHeap + 0x10000, kSet = kHeap + 0x10800, kPlaces = kHeap + 0x11000, kFirst = kHeap + 0x20000, kEach = 0x8000;
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    bridge::AddressTable t;
    bridge::Memory m;
    int count = 0;
    World() : m(&space, img) {
        space.Add(img.base + 0x4E0F000, 0x1000, true, true, false);
        space.Add(img.base + 0x4CB3000, 0x3000, true, true, false);
        space.Add(kHeap, 0x200000, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < bridge::kAddrCount; ++i) t.at[i] = {bridge::AddrState::Ok, bridge::Defs()[i].rva, ""};
        space.Put<uint64_t>(img.base + bridge::rva1900::kWorldChrMan, kWcm);
        space.Put<uint64_t>(kWcm, img.base + bridge::rva1900::kWorldChrManVtable);
        space.Put<int32_t>(kWcm + L::kWcmSetCount, 1);
        space.Put<uint64_t>(kWcm + L::kWcmSets, kSets);
        space.Put<uint64_t>(kSets, kSet);
        space.Put<uint64_t>(kSet, img.base + 0x3837A18);
        space.Put<uint64_t>(kSet + L::kSetPlaces, kPlaces);
    }
    uint64_t Add(uint32_t vt, int ap, V3 at) {
        const uint64_t c = kFirst + kEach * static_cast<uint64_t>(count);
        const uint64_t table = c + 0x1000, data = c + 0x1400, physics = c + 0x2000, entry = c + 0x2B00;
        space.Put<uint64_t>(c, img.base + vt);
        space.Put<uint64_t>(c + L::kChrHandle, 0x0000001410000001ull + static_cast<uint64_t>(count));
        space.Put<uint64_t>(c + L::kChrEntry, entry);
        space.Put<uint8_t>(entry + L::kEntryLoad, 4);
        space.Put<uint64_t>(c + L::kChrModules, table);
        space.Put<uint64_t>(table + L::kModuleData, data);
        space.Put<uint64_t>(data + L::kModuleChr, c);
        space.Put<uint64_t>(table + L::kModulePhysics, physics);
        space.Put<uint64_t>(physics + L::kModuleChr, c);
        space.Put<uint64_t>(data, img.base + bridge::rva1900::kChrDataVtable);
        space.Put<int32_t>(data + L::kDataAp, ap);
        space.Put<int32_t>(data + L::kDataApMax, ap);
        space.Put<uint32_t>(physics + L::kPhysicsStateMatch, 9);
        space.Put<float>(physics + L::kPhysicsHeight, 6);
        space.Put<float>(physics + L::kPhysicsRadius, 2);
        Move(c, at);
        space.Put<uint64_t>(kPlaces + static_cast<uint64_t>(count) * 0x10, c);
        space.Put<int32_t>(kSet + L::kSetCount, ++count);
        return c;
    }
    void Move(uint64_t c, V3 at) {
        const float p[3] = {at.x, at.y, at.z};
        for (int i = 0; i < 3; ++i) space.Put<float>(c + 0x2000 + L::kPhysicsPos + static_cast<uint64_t>(i) * 4, p[i]);
    }
    void Ap(uint64_t c, int ap) { space.Put<int32_t>(c + 0x1400 + L::kDataAp, ap); }
};

void RosterTests() {
    World w;
    wreck::Roster r;
    Check(r.Step(w.m, w.t, 1000, 200).empty(), "roster: no player, nobody");
    const uint64_t player = w.Add(bridge::rva1900::kPlayerInsVtable, 9000, {0, 0, 0});
    w.space.Put<uint64_t>(World::kWcm + L::kWorldChrManPlayer, player);
    const uint64_t a = w.Add(0x3833BB8, 500, {30, 0, 0});
    w.Add(0x3833BB8, 500, {0, 0, 900});
    for (int i = 0; i < 20; ++i) w.Add(0x3833BB8, 500, {0, 0, 40.0f + static_cast<float>(i)});
    size_t most = 0;
    uint64_t now = 1000;
    for (int i = 0; i < 40; ++i) most = std::max(most, r.Step(w.m, w.t, now += 14, 200).size());
    const auto& all = r.Step(w.m, w.t, now += 14, 200);
    Check(most == 22 && all.size() == 22 && all[0].c.mine && all[0].chr == player && all[1].chr == a && all[1].c.radius == 2 && Near(all[1].away, 30), "roster: the player first, then everybody within reach, the far one not");
    w.Move(a, {25, 1, 0});
    r.Step(w.m, w.t, now += 14, 200);
    Check(Near(all[1].c.at, {25, 1, 0}) && !all[1].deadMs, "roster: where each stands, every look");
    w.Ap(a, 0);
    r.Step(w.m, w.t, now += 14, 200);
    const uint64_t died = now;
    r.Step(w.m, w.t, now += 14, 200);
    Check(all[1].deadMs == died && all[1].c.dead && !all[1].goneMs, "roster: its AP gone: dead since that look");
    w.space.Put<uint64_t>(a + L::kChrHandle, ~0ull);
    r.Step(w.m, w.t, now += 14, 200);
    Check(all[1].goneMs == now && Near(all[1].c.at, {25, 1, 0}), "roster: ... then out of the world: its last place stays");
    const uint64_t b = all[2].chr;
    w.space.Put<uint64_t>(b + L::kChrHandle, 77);
    r.Step(w.m, w.t, now += 14, 200);
    Check(all.size() == 21 && all[2].chr != b, "roster: one that leaves alive is dropped");
    r.Step(w.m, w.t, now += 21000, 200);
    Check(std::none_of(all.begin(), all.end(), [&](const wreck::Person& p) { return p.chr == a; }), "roster: a dead one is kept for 20 s");
    w.space.Put<uint64_t>(World::kWcm + L::kWorldChrManPlayer, 0);
    Check(r.Step(w.m, w.t, now += 14, 200).empty(), "roster: the player gone: nobody");
}

// ---- The running module ---------------------------------------------------------------------------------------------------------------

rig::Game* g_game = nullptr;
std::mutex g_peopleMutex;
std::vector<wreck::Person> g_people;
void People(uint64_t, float range, std::vector<wreck::Person>* out) {
    std::lock_guard lock(g_peopleMutex);
    *out = g_people;
    out->erase(std::remove_if(out->begin(), out->end(), [&](const wreck::Person& p) { return p.away > range && !p.deadMs; }), out->end());
}
void Tell(const rig::Game& g) {
    std::lock_guard lock(g_peopleMutex);
    g_people.clear();
    V3 mine{};
    for (const rig::Body& b : g.body)
        if (b.mine) mine = b.at;
    for (const rig::Body& b : g.body) {
        if (!b.handle) continue;
        wreck::Person p;
        p.c = {b.handle, b.classRva, b.ap, b.radius, b.height, b.at, b.mine, b.deadMs != 0};
        p.deadMs = b.deadMs;
        p.goneMs = b.goneMs;
        p.away = VLen(VSub(b.at, mine));
        g_people.push_back(p);
    }
}
void Run(rig::Game& g, int frames, int ms = 6) {
    for (int i = 0; i < frames; ++i) {
        g.Frame();
        Tell(g);
        Sleep(static_cast<DWORD>(ms));
    }
}
// Frames until something is so: on a busy machine our thread comes late, and nothing is wrong with that. At most a minute.
template <class Fn>
bool Until(rig::Game& g, Fn&& so) {
    const uint64_t t0 = GetTickCount64();
    while (!so() && GetTickCount64() - t0 < 60000) Run(g, 5);
    return so();
}
std::wstring g_file;
void Write(const char* text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_file.c_str(), L"wb") || !f) return;
    std::fputs(text, f);
    std::fclose(f);
}
double Number(const std::string& line, const char* after) {
    const size_t at = line.find(after);
    return at == std::string::npos ? -1e9 : std::strtod(line.c_str() + at + std::strlen(after), nullptr);
}

// "3.9 draws a frame": all of them but for the first moments, in which not every pass was known yet.
bool FourDraws(const std::string& line) {
    const size_t at = line.find(" draws a frame"), from = at == std::string::npos ? at : line.rfind(' ', at - 1);
    const double n = from == std::string::npos ? 0 : std::strtod(line.c_str() + from, nullptr);
    return n > 3.2 && n < 4.05;
}
void LiveTests() {
    rig::Game g;
    g_game = &g;
    rv::effect::book::SetWanted(true);
    if (!g.Open()) {
        std::printf("SKIP: no software Direct3D 12 device\n");
        return;
    }
    if (!lm::Install(g.device.Get())) return Check(false, "the list hooks");
    // It ships switched on (common/ShippedSwitches.h): without a file it would be armed. Our way to keep a part off is a file renamed to .off.
    DeleteFileW(g_file.c_str());
    Check(rv::switches::There(g_file), "without a file it is on, as it ships");
    const std::wstring off = g_file + L".off", file = g_file;
    g_file = off;
    Write("");
    g_file = file;
    wreck::Start();
    Check(!wreck::Armed(), "with the file renamed to .off: nothing armed");
    DeleteFileW(off.c_str());
    Write("off\n");
    wreck::SetPeople(&People);
    wreck::Start();
    Check(wreck::Armed(), "with the file: armed");

    rig::Mesh hull = rig::Tower(11, 3, 6, 40), gun = rig::Tower(1, 0.5f, 3, 0), acBody = rig::Tower(38, 4, 10, 0), junk = rig::Tower(1, 4, 4, 0), wreckMesh = rig::Tower(1, 3, 2, 7), shard = rig::Tower(1, 0.7f, 0.7f, 0);
    for (rig::Mesh* m : {&hull, &gun, &acBody, &junk, &wreckMesh, &shard}) g.Load(*m);
    auto body = [&](uint64_t handle, uint32_t cls, int ap, std::vector<const rig::Mesh*> mesh, V3 at, V3 speed) {
        rig::Body b;
        b.handle = handle, b.classRva = cls, b.ap = ap, b.mesh = std::move(mesh), b.at = at, b.speed = speed;
        return b;
    };
    rig::Body me = body(0x1410000001, 0x3800000, 9000, {&acBody, &gun}, {1000, 20, -300}, {0, 0, 60});
    me.mine = true, me.radius = 4, me.height = 10;
    g.body.push_back(me);
    g.body.push_back(body(0x1410000002, 0x3833BB8, 470, {&hull, &gun}, {1014, 20, -290}, {0, 0, 60}));
    g.body.push_back(body(0x1410000003, 0x3833BB8, 470, {&hull, &gun}, {1023, 20, -286}, {0, 0, 60}));  // the same meshes, 10 m beside it
    rig::Body ac = body(0x1410000004, 0x38A9858, 8000, {&acBody, &gun}, {970, 20, -260}, {0, 0, 60});   // the player's own part
    ac.radius = 4, ac.height = 10;
    g.body.push_back(ac);
    for (int i = 0; i < 260; ++i) {  // things that stand about, some on the enemies' way
        rig::Body b = body(0, 0, 0, {&junk}, {900.0f + 11.0f * static_cast<float>(i % 20), 20, -320.0f + 23.0f * static_cast<float>(i / 20)}, {});
        b.still = true;
        g.scenery.push_back(b);
    }

    Run(g, 60);
    Check(Logged("wreck: KIND") == 0 && Logged("wreck: cost") == 0, "off: nothing is looked at");

    // ---- probe: what the enemies are ----
    Write("probe\n");
    Until(g, [] { return LineWith("wreck: KIND", "+0x3833BB8").find("2 meshes") != std::string::npos && LineWith("wreck: KIND", "+0x38A9858").find("2 meshes") != std::string::npos; });
    Run(g, 100);  // whatever else it takes for one
    const std::string kind = LineWith("wreck: KIND", "+0x3833BB8");
    Check(kind.find("2 meshes") != std::string::npos && FourDraws(kind) && kind.find("2 enemies") != std::string::npos,
          "the small ones: one kind of two enemies, 2 meshes, 4 draws a frame each (their shadow and their view)");
    const int number = static_cast<int>(Number(kind, "KIND "));
    const std::string id = std::to_string(number);
    char count[96];
    std::snprintf(count, sizeof(count), "count %u first 120 base 40, 16 bit, triangles", static_cast<unsigned>(hull.i.size() - 120));
    const std::string hullLine = LineWith(count);
    Check(!hullLine.empty() && hullLine.find("IB in the card's own memory") != std::string::npos && hullLine.find("stride 32") != std::string::npos, "the hull's draw, its buffers, where they are");
    const std::string bones = LineWith("wreck:     bones: root table 1, descriptor 1", "11 x 3x4");
    Check(!bones.empty(), "its bones: where they are bound, how many, in which form");
    Check(bones.find("0.0 to ") != std::string::npos, "... about its feet");
    const size_t before = bones.find("descriptor 2");
    const std::string was = before == std::string::npos ? "" : bones.substr(before);
    const double with = Number(was, "before's in "), of = was.empty() ? 0 : Number(was.substr(was.find("before's in ")), " of ");
    Check(with > 5 && with == of, "... and the third descriptor's are those of the frame before");
    Check(Number(bones, "they were there in ") > 20 && Number(bones, "not yet in ") == 0 && Number(bones, "elsewhere in ") == 0, "... there already as the draw is recorded");
    const std::string passes = LineWith("wreck:     passes:");
    Check(passes.find("shadow 0 targets") != std::string::npos && passes.find("view 3 targets (format 28) 320x180") != std::string::npos, "its passes");
    Check(!LineWith("wreck:     vertex: POSITION0 float3 @0:0, NORMAL0 snorm8x4 @0:12, BLENDINDICES0 ubyte4 @0:16, BLENDWEIGHT0 unorm8x4 @0:20, TEXCOORD0 float2 @0:24").empty(), "its vertices, the offsets that were left out filled in");
    const std::string acKind = LineWith("wreck: KIND", "+0x38A9858");
    Check(acKind.find("2 meshes") != std::string::npos && FourDraws(acKind), "the enemy AC, though it has the player's own part");
    Check(Logged("wreck: KIND") == Logged("class +0x3833BB8, AP 470, ") + Logged("class +0x38A9858, AP 8000, ") && Logged("COPIED") == 0, "nothing else is taken for an enemy, and nothing is copied yet");
    Check(std::find(rig::Game::order.begin(), rig::Game::order.end(), 9) == rig::Game::order.end(), "... no list of ours was submitted");

    // ---- copy: the meshes themselves ----
    rig::Game::order.clear();
    Write("probe copy\n");
    Until(g, [] { return Logged("wreck: COPIED") >= 4; });
    char want[256];
    std::snprintf(want, sizeof(want), ": %zu vertices, %zu triangles (0 left out), numbers 40..%zu; bind box (-1.50, 0.00, -1.50) to (1.50, 6.00, 1.50); bones to 10 of 11, weights whole in 100.0 %%", hull.v.size() - 40,
                  (hull.i.size() - 120) / 3, hull.v.size() - 1);
    const std::string copied = LineWith("COPIED " + id + ".", want);
    Check(!copied.empty(), "the hull copied out of the card's memory: every vertex, triangle and bone, from indices that begin on an odd word");
    const double top = copied.empty() ? 0 : std::strtod(copied.c_str() + copied.rfind(") to (") + 6 + copied.substr(copied.rfind(") to (") + 6).find(' '), nullptr);
    Check(top > 4.5 && top < 6.8, "... and its bones put it where the enemy stands, as high as it is");
    Check(Logged("wreck: COPIED") == 4 && Logged("does not decode") == 0 && Logged("is not copied") == 0, "each kind's meshes once");
    bool front = true;
    for (size_t i = 0; i < rig::Game::order.size(); ++i)
        if (rig::Game::order[i] == 9) front &= i + 1 < rig::Game::order.size() && rig::Game::order[i + 1] != 9;
    Check(front && std::count(rig::Game::order.begin(), rig::Game::order.end(), 9) == 4, "... in front of the very lists that draw them");

    // ---- a death: burning for 2 s, then a wreck and shards ----
    rig::Body& dying = g.body[1];
    dying.deadMs = GetTickCount64();
    const uint64_t dead = dying.deadMs;
    dying.speed = {};
    bool broken = false;
    size_t wreckAt = 0;
    while (GetTickCount64() - dead < 9000 && Logged("AFTER THE DEATH") == 0) {
        const uint64_t age = GetTickCount64() - dead;
        g.body[1].fall = std::min(80.0f, static_cast<float>(age) * 0.04f);
        if (age > 2000 && !broken) {
            broken = true;
            g.body[1].drawn = false;
            wreckAt = g.body.size();
            rig::Body w = body(0, 0, 0, {&wreckMesh}, g.body[1].at, {});
            w.still = true;
            g.body.push_back(w);
            for (int i = 0; i < 3; ++i) g.body.push_back(body(0, 0, 0, {&shard}, g.body[1].at, {4.0f * static_cast<float>(i - 1), 2, 3}));
        }
        if (age > 3000) g.body[1].goneMs = dead + 3000;
        if (age > 3500 && g.body.size() > wreckAt + 1) g.body.resize(wreckAt + 1);
        Run(g, 2);
    }
    const uint64_t told = GetTickCount64() + 16000;
    while (GetTickCount64() < told && Logged("AFTER THE DEATH") == 0) Run(g, 10);
    Check(Logged("wreck: DEATH of 10000002 (kind " + id) == 1, "a death is told at once");
    const std::string after = LineWith("AFTER THE DEATH of 10000002");
    Check(Near(static_cast<float>(Number(after, "left the world at ")), 3.0f, 0.4f), "... and when it was over: its character left the world after 3 s");
    const std::string end = LineWith("wreck:   drawn till");
    Check(Near(static_cast<float>(Number(end, "drawn till ")), 2.0f, 0.4f) && end.find(id + ".1") != std::string::npos && end.find(id + ".2") != std::string::npos && Logged("wreck:   drawn till") == 1, "both its meshes were drawn for 2 s more");
    Check(Number(end, "turned ") > 60, "... and it fell over");
    std::snprintf(count, sizeof(count), "count %u first 21 base 7", static_cast<unsigned>(wreckMesh.i.size() - 21));
    const std::string fresh = LineWith("wreck:   NEW at its place", count);
    Check(!fresh.empty() && Near(static_cast<float>(Number(fresh, "others,") < -1e8 ? Number(fresh, "shadows, ") : 0), 2.0f, 0.4f), "new at its place: the wreck, from the second it was put there");
    std::snprintf(count, sizeof(count), "count %u first 0 base 0", static_cast<unsigned>(shard.i.size()));
    const std::string shards = LineWith("wreck:   NEW at its place", count);
    Check(!shards.empty() && Near(static_cast<float>(Number(shards, " to ")), 3.5f, 0.5f), "... and the shards, till they were gone");
    Check(Logged("wreck:   NEW at its place") == 2, "... and nothing that stood there before");
    Check(Logged("wreck: DEATH") == 1, "the others live on");

    // ---- a game that writes the bones after it has recorded the draws ----
    g.late = true;
    g.body.push_back(body(0x1410000009, 0x3844444, 333, {&hull}, VAdd(g.body[0].at, {20, 0, 5}), {0, 0, 60}));
    Until(g, [] { return !LineWith("wreck: KIND", "+0x3844444").empty(); });
    Run(g, 10);
    const std::string lateBones = LineWith("wreck:     bones: root table 1, descriptor 1", "11 x 3x4");
    Check(Number(lateBones, "not yet in ") + Number(lateBones, "bound elsewhere in ") > 10 && Number(lateBones, "they were there in ") == 0, "a game that writes the bones after it has recorded the draws: said, and they are read all the same");
    g.late = false;
    // ---- out of play ----
    g.body.resize(1);
    g.body[0].handle = 0;
    Run(g, 20);
    Sleep(300);
    const int lines = Logged("wreck:");
    Run(g, 60);
    Check(Logged("wreck:") - lines <= 1, "nobody there any more: quiet");
    const int offs = Logged("wreck: off");
    Write("off\n");
    Check(Until(g, [&] { return Logged("wreck: off") > offs; }), "off again");
}

}  // namespace

int main(int argc, char** argv) {
    g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_file = path;
    g_file.resize(g_file.find_last_of(L"\\/") + 1);
    g_file += wreck::kFile;
    timeBeginPeriod(1);
    SayCrashes();
    WordTests();
    MatrixTests();
    WhoseTests();
    VertexTests();
    RosterTests();
    LiveTests();
    DeleteFileW(g_file.c_str());
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);
}
