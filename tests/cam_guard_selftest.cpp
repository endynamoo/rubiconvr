// The camera guard (src/nstereo/CamGuard.h, docs/CAMERA-GUARD.md): given our camera, the game's camera and what
// a frame's constants hold, was the frame drawn with ours, with the game's, or is it unknown; the tolerances; the
// lens check; the cap on frames kept back in a row; and the same through the scan itself (src/nstereo/EyeScan.h)
// on constants built like a frame's.
// Run: build\bin\cam_guard_selftest.exe
//      build\bin\cam_guard_selftest.exe --log <rubiconvr.log>     the per-frame lines of a run with `guard log` (run81) through the verdict
//                                                                  as it was and as it is, with counts (reads only)
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "nstereo/CamGuard.h"
#include "nstereo/EyePatch.h"
#include "nstereo/EyeScan.h"

using namespace rv::nstereo;
using namespace rv::nstereo::guard;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A camera's world (rows R, U, F, P) from a yaw, a pitch and a position.
void World(float w[16], float yaw, float pitch, float px, float py, float pz) {
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const float R[3] = {cy, 0, -sy};
    const float F[3] = {sy * cp, sp, cy * cp};
    const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
    const float m[16] = {R[0], R[1], R[2], 0, U[0], U[1], U[2], 0, F[0], F[1], F[2], 0, px, py, pz, 1};
    std::memcpy(w, m, sizeof(m));
}
void ViewOf(const EyeCamera& c, float v[16]) {
    const float m[16] = {c.r[0], c.r[1], c.r[2], c.t[0], c.u[0], c.u[1], c.u[2], c.t[1],
                         c.f[0], c.f[1], c.f[2], c.t[2], 0,      0,      0,      1};
    std::memcpy(v, m, sizeof(m));
}
void Proj(float p[16], float p00, float p11) {
    const float m[16] = {p00, 0, 0.0002f, 0, 0, p11, -0.0002f, 0, 0, 0, -0.0001f, 1.0001f, 0, 0, 1, 0};
    std::memcpy(p, m, sizeof(m));
}
void Mul(const float a[16], const float b[16], float o[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j];
            o[i * 4 + j] = s;
        }
}

// A frame's constants: `views` blocks of [filler, view, view-projection, projection, position] for `cam` with the
// lens `p11`, between rows of other data. 16-aligned.
struct Frame {
    std::vector<float> f;
    void Row(float a, float b, float c, float d) {
        f.push_back(a);
        f.push_back(b);
        f.push_back(c);
        f.push_back(d);
    }
    void Put(const float* m, int floats) { f.insert(f.end(), m, m + floats); }
    void Filler(int rows) {
        for (int i = 0; i < rows; ++i) Row(0.25f + 0.01f * static_cast<float>(i), -3.5f, 17.0f, 0.5f);
    }
    void Views(const EyeCamera& cam, float p11, int views) {
        for (int i = 0; i < views; ++i) {
            float v[16], p[16], vp[16];
            ViewOf(cam, v);
            Proj(p, p11 / 1.7778f, p11);
            Mul(p, v, vp);
            Filler(3);
            Put(v, 16);
            Filler(1);
            Put(vp, 16);
            Filler(1);
            Put(p, 16);
            Row(cam.p[0], cam.p[1], cam.p[2], 1.0f);
            Filler(4);  // (the scan looks at four rows at a time: a value needs three rows after it)
        }
    }
};

struct Scanned {
    ScanPlan plan;
    Evidence evidence;
    Result result;
};

// What a frame's constants hold besides whole views (run58: 145 values a frame): a three-row view, the camera's
// world and a bare position, `n` times.
void Others(Frame* f, const EyeCamera& c, int n) {
    for (int i = 0; i < n; ++i) {
        const float view3[12] = {c.r[0], c.r[1], c.r[2], c.t[0], c.u[0], c.u[1], c.u[2], c.t[1], c.f[0], c.f[1], c.f[2], c.t[2]};
        const float world[16] = {c.r[0], c.r[1], c.r[2], 0, c.u[0], c.u[1], c.u[2], 0,
                                 c.f[0], c.f[1], c.f[2], 0, c.p[0], c.p[1], c.p[2], 1};
        f->Put(view3, 12);
        f->Filler(3);
        f->Put(world, 16);
        f->Filler(3);
        f->Row(c.p[0], c.p[1], c.p[2], 1.0f);
        f->Filler(4);
    }
}
void WholeViews(Frame* f, const EyeCamera& c, int n) {
    for (int i = 0; i < n; ++i) {
        float v[16];
        ViewOf(c, v);
        f->Put(v, 16);
        f->Filler(4);
    }
}

// The frame scanned as native stereo does (ours as the cameras to patch, the game's values only compared), with
// and without the prefilter; false when the two plans differ.
bool Scan(const Frame& frame, const std::vector<EyeCamera>& ours, const std::vector<Cam>& game, float oursP11,
          float gameP11, Scanned* out) {
    const std::vector<uint8_t> sources(ours.size(), 0), slots(ours.size(), 1);
    ScanParams p;
    p.cams = ours.data();
    p.sources = sources.data();
    p.camCount = ours.size();
    p.current = 0;
    p.shift = 0.06f;
    p.gameCams = game.data();
    p.gameCamCount = game.size();
    p.slotMasks = slots.data();
    ScanPlan plans[2];
    for (int fast = 0; fast < 2; ++fast) {
        std::vector<__m128> mem(frame.f.size() / 4 + 4);
        std::memcpy(mem.data(), frame.f.data(), frame.f.size() * 4);
        ScanRegion r;
        r.data = reinterpret_cast<uint8_t*>(mem.data());
        r.len = frame.f.size() * 4;
        r.cpu = 0x200000000ull;
        r.va = 0x7000000000ull;
        r.kinds = kFromCbv;
        PlanFrame(p, &r, 1, fast != 0, &plans[fast]);
    }
    const bool same = PlanDiff(plans[0], plans[1]) < 0;
    out->plan = std::move(plans[1]);
    out->evidence = GuardEvidence(out->plan, oursP11, gameP11);
    out->result = Judge(out->evidence);
    return same;
}

// ---- Run81's own frames (its `guard log` lines) --------------------------------------------------------------
// Each frame's values: this frame's camera (`views` of them whole views), older ones of ours, newer ones, the game's; the main projections with our lens
// and the game's; and what the log called it: 0 ours, 1 the game's, 2 an older one of ours, 3 a newer one, 4 unknown.
struct LogFrame {
    uint32_t frame, ours, views, older, newer, game, lens, gameLens;
    int said;
};
// Every frame that was not called ours (84), and 121 of the 10826 good ones it lists (those whose whole views alone said another camera): the
// 40 with the most older values for their own, the 20 with the most of the game's lens, and every 270th.
const LogFrame kRun81[] = {
    {34724,60,0,69,0,0,0,0,2}, {34725,144,23,312,0,0,0,0,2}, {37523,517,0,114,0,27,238,80,0}, {37525,516,0,112,0,0,272,57,0},
    {38510,0,0,115,0,774,162,0,1}, {38512,745,0,114,0,108,372,68,0}, {38809,885,0,242,0,0,565,0,0}, {39558,0,0,240,0,1446,363,502,1},
    {39679,0,0,3,0,0,1,0,2}, {39680,0,0,2,0,0,0,0,2}, {39681,0,0,3,0,0,1,0,2}, {39682,0,0,2,0,0,0,0,2}, {39684,0,0,3,0,0,1,0,2}, {39686,0,0,3,0,0,1,0,2},
    {39688,0,0,3,0,0,1,0,2}, {39691,0,0,3,0,0,1,0,2}, {39693,0,0,3,0,0,1,0,2}, {40037,0,0,76,0,0,102,610,2}, {40349,1819,0,312,0,0,1024,0,0},
    {41279,0,0,90,0,0,324,431,2}, {41325,0,0,295,0,0,451,679,2}, {41410,1963,0,282,0,0,1059,0,0}, {41452,0,0,293,0,1784,388,551,1},
    {41865,0,0,257,0,2188,408,724,1}, {46594,309,0,153,0,0,179,0,0}, {46894,0,0,1,0,0,0,0,2}, {46896,0,0,1,0,0,0,0,2}, {46902,0,0,176,0,0,47,0,2},
    {46904,0,0,176,0,0,47,0,2}, {46906,0,0,176,0,0,47,0,2}, {46912,0,0,176,0,0,47,0,2}, {46914,0,0,176,0,0,47,0,2}, {47253,0,0,195,0,0,252,323,2},
    {47649,2059,0,273,0,0,1135,0,0}, {48736,0,0,233,0,1281,363,442,1}, {48907,1156,0,243,0,0,746,0,0}, {49904,951,0,218,0,0,561,0,0},
    {50666,0,0,81,0,1028,174,298,1}, {50668,1036,0,119,0,77,491,45,0}, {50902,938,0,201,0,0,584,0,0}, {51919,0,0,76,0,1158,175,0,1},
    {52032,887,0,203,0,0,683,0,0}, {52090,0,0,77,0,1112,180,16,1}, {53065,562,0,98,0,0,280,0,0}, {53466,2,0,200,0,557,172,0,1},
    {53510,38,0,141,0,0,146,127,2}, {53511,450,0,152,0,0,265,32,0}, {53529,84,0,159,291,0,259,0,3}, {53634,285,0,196,0,0,208,0,0},
    {53671,285,0,262,0,0,218,0,0}, {53678,283,0,189,0,0,223,0,0}, {53687,286,0,210,0,0,227,0,0}, {53743,284,0,193,0,0,214,0,0},
    {53769,278,0,221,0,0,219,0,0}, {53780,285,0,211,0,0,222,0,0}, {53802,282,0,199,0,0,218,0,0}, {53811,279,0,189,0,0,220,0,0},
    {53813,278,0,187,0,0,230,0,0}, {53824,297,0,201,0,0,205,0,0}, {54026,215,0,161,0,0,151,0,0}, {54028,219,0,180,0,0,168,0,0},
    {54037,215,0,154,0,0,159,0,0}, {54068,232,0,202,0,0,177,0,0}, {54098,278,0,204,0,0,186,0,0}, {54201,261,0,185,1,0,162,0,0},
    {54267,253,0,204,1,0,184,0,0}, {54276,252,0,191,0,0,178,0,0}, {54285,251,0,179,0,0,183,0,0}, {54286,250,0,182,0,0,185,0,0},
    {54292,245,0,175,0,0,177,0,0}, {54298,248,0,186,0,0,196,0,0}, {54302,251,0,167,0,0,159,0,0}, {54305,240,0,180,0,0,164,0,0},
    {54312,249,0,174,0,0,167,0,0}, {54313,251,0,192,0,0,169,0,0}, {54320,253,0,200,0,0,180,0,0}, {54325,244,0,165,0,0,162,0,0},
    {54329,250,0,179,0,0,171,0,0}, {54339,242,0,172,0,0,173,0,0}, {54340,256,0,200,0,0,181,0,0}, {54346,246,0,173,0,0,170,0,0},
    {54375,245,0,191,0,0,178,0,0}, {54382,224,0,181,0,0,173,0,0}, {54386,225,0,167,0,0,155,0,0}, {54390,220,0,151,0,0,162,0,0},
    {54412,229,0,178,0,0,167,0,0}, {54413,230,0,191,0,0,178,0,0}, {54414,230,0,195,0,0,182,0,0}, {58154,1453,0,286,0,4,749,110,0},
    {58214,1453,0,206,0,0,851,0,0}, {58651,0,0,444,0,2493,504,809,1}, {58652,0,0,14,0,2521,356,864,1}, {58654,2701,0,152,0,207,1231,172,0},
    {59001,0,0,94,0,2395,268,792,1}, {59220,1660,0,192,0,0,811,0,0}, {59274,0,0,6,0,0,2,0,2}, {59278,0,0,170,0,0,69,0,4}, {59280,0,0,170,0,0,69,0,2},
    {59281,0,0,170,0,0,69,0,2}, {59283,0,0,170,0,0,69,0,2}, {59285,0,0,170,0,0,69,0,2}, {59286,0,0,170,0,0,69,0,2}, {59288,0,0,170,0,0,69,0,2},
    {59290,0,0,170,0,0,69,0,2}, {59292,0,0,170,0,0,69,0,2}, {59478,0,0,210,0,0,220,284,2}, {59978,0,0,296,0,0,394,0,2}, {60442,614,0,166,0,0,368,0,0},
    {60739,0,0,264,0,0,329,0,2}, {61507,813,0,166,0,0,401,0,0}, {62663,0,0,238,0,2022,452,679,1}, {62688,2586,0,284,0,0,1448,0,0},
    {63179,0,0,282,0,0,284,614,2}, {63683,1973,0,340,0,0,1347,0,0}, {64415,0,0,229,0,1773,354,545,1}, {64424,0,0,264,0,1514,369,512,1},
    {64617,0,0,264,1,2265,434,774,1}, {64666,2531,0,274,0,0,1303,0,0}, {65178,0,0,142,0,4538,529,1367,1}, {65667,0,0,207,0,1579,266,474,1},
    {65688,1885,0,96,0,0,990,0,0}, {65792,0,0,172,0,812,203,257,1}, {65800,0,0,184,0,992,228,318,1}, {65802,1211,0,122,0,62,602,64,0},
    {65803,0,0,188,0,1121,232,347,1}, {66238,0,0,209,0,0,256,532,2}, {66247,0,0,227,0,1826,335,530,1}, {66629,847,0,227,0,0,526,0,0},
    {67847,412,0,206,0,0,245,0,0}, {68691,0,0,190,0,0,130,0,2}, {68694,668,0,86,0,0,324,62,0}, {68895,0,0,176,0,1411,192,3,1},
    {68908,0,0,186,0,0,190,354,2}, {68911,1062,0,108,0,0,470,55,0}, {68917,0,0,147,0,0,166,355,2}, {68919,997,0,180,0,0,549,76,0},
    {68976,953,0,184,0,0,481,0,0}, {69534,0,0,88,0,0,151,234,2}, {70130,1725,0,272,0,0,879,0,0}, {70848,0,0,217,0,1074,226,324,1},
    {70851,1218,0,230,0,89,628,61,0}, {71064,0,0,221,0,1059,197,271,1}, {71258,699,0,123,0,0,350,0,0}, {71629,0,0,167,0,1617,325,544,1},
    {71631,1974,0,106,0,119,986,91,0}, {72279,0,0,166,0,1131,198,328,1}, {72287,0,0,106,0,0,168,342,2}, {72288,804,0,85,0,0,424,45,0},
    {72362,1386,0,107,0,0,753,0,0}, {73353,1938,0,205,0,0,876,0,0}, {73371,0,0,218,7,1705,339,590,1}, {73374,2116,0,82,0,129,1042,102,0},
    {73827,0,0,89,0,1311,131,434,1}, {74255,0,0,164,0,1601,177,553,1}, {74258,590,0,60,0,85,332,65,0}, {74264,0,0,260,0,0,282,615,2},
    {74272,0,0,158,0,0,164,537,2}, {74281,0,0,165,0,1920,177,594,1}, {74292,0,0,131,0,2034,178,626,1}, {74296,439,0,152,0,24,278,35,0},
    {74335,524,0,160,0,0,316,0,0}, {75325,843,0,223,0,0,517,0,0}, {75818,0,0,159,0,1761,429,581,1}, {76486,1626,0,102,0,0,727,0,0},
    {77183,0,0,199,0,0,273,298,2}, {77521,1165,0,187,0,0,588,0,0}, {78579,1672,0,223,0,54,932,0,0}, {79784,1522,0,254,0,0,839,0,0},
    {80925,630,0,192,0,0,416,0,0}, {81714,0,0,84,0,1464,159,506,1}, {81716,1660,0,123,0,87,714,66,0}, {81827,1399,0,184,0,0,707,0,0},
    {82327,0,0,8,0,0,3,0,2}, {82329,0,0,126,0,0,52,0,4}, {82330,0,0,8,0,0,3,0,2}, {82331,0,0,81,0,0,52,0,4}, {82332,0,0,8,0,0,3,0,2},
    {82333,0,0,81,0,0,52,0,2}, {82334,0,0,81,0,0,52,0,2}, {82335,0,0,8,0,0,3,0,2}, {82336,0,0,81,0,0,52,0,2}, {82337,0,0,8,0,0,3,0,2},
    {82338,0,0,81,0,0,52,0,2}, {82339,0,0,8,0,0,3,0,2}, {82340,0,0,81,0,0,52,0,2}, {82341,0,0,81,0,0,52,0,2}, {82342,0,0,8,0,0,3,0,2},
    {82343,0,0,81,0,0,52,0,2}, {82584,0,0,206,0,1317,287,462,1}, {82824,909,0,201,0,0,473,0,0}, {82936,3,0,78,0,0,124,252,2},
    {83805,834,0,169,0,0,478,0,0}, {84902,760,0,235,0,0,473,0,0}, {85881,2234,0,291,0,0,1113,0,0}, {86961,1911,0,141,0,0,873,0,0},
    {88004,0,0,435,0,3475,527,0,1}, {88064,2630,0,305,0,0,1379,2,0}, {88596,0,0,194,0,0,198,0,2}, {88599,703,0,83,0,0,375,66,0},
    {88834,0,0,64,0,0,268,0,2}, {88842,8,0,264,0,0,313,432,2}, {88843,846,0,134,0,0,422,43,0}, {88979,1872,0,555,0,0,1264,0,0}, {89689,0,0,50,0,0,0,0,2},
    {89690,144,24,273,0,0,155,14,2},
};
Evidence EvidenceOf(const LogFrame& f) {
    Evidence e;
    e.oursViews = f.views;
    e.oursOther = f.ours - f.views;
    e.gameViews = f.game;
    e.newer = f.newer;
    e.older = f.older;
    e.oursLens = f.lens;
    e.gameLens = f.gameLens;
    return e;
}
struct Tally {
    int n[2][5] = {};         // by rule (0: the larger count, as it was), by verdict
    int goodLost = 0;         // called ours by the log and foreign by the new rule
    int foreignShown = 0;     // the game's lens or no value of ours, a scene's worth of older ones: shown by the new rule
    int foreignCalledOlder = 0;  // ... that the old rule calls "an older one of ours" (since run81: shown with that one's pose)
    int unseen = 0;
};
Tally Replay(const std::vector<LogFrame>& frames) {
    Tally t;
    Usual usual;
    for (const LogFrame& f : frames) {
        const Evidence e = EvidenceOf(f);
        const Result was = JudgeByCount(e), is = Judge(e, usual);
        if (is.verdict == Verdict::Ours) usual.Add(e);
        ++t.n[0][static_cast<int>(was.verdict)];
        ++t.n[1][static_cast<int>(is.verdict)];
        if (f.said == 0 && is.verdict != Verdict::Ours) ++t.goodLost;
        // Drawn with the game's lens, or half without ours, and at most a handful of values of this frame's.
        const bool foreign = f.ours <= 8 && (f.game > 100 || (f.older >= 50 && f.gameLens > 100));
        if (foreign && !Elsewhere(is.verdict)) ++t.foreignShown;
        if (foreign && was.verdict == Verdict::Older) ++t.foreignCalledOlder;
        if (is.why == Why::Unseen) ++t.unseen;
    }
    return t;
}
void Print(const char* what, const Tally& t) {
    for (int r = 0; r < 2; ++r)
        std::printf("      %s, %s: ours %d, the game's %d, older %d, newer %d, unknown %d\n", what, r ? "now" : "as it was", t.n[r][static_cast<int>(Verdict::Ours)],
                    t.n[r][static_cast<int>(Verdict::Games)], t.n[r][static_cast<int>(Verdict::Older)], t.n[r][static_cast<int>(Verdict::Newer)],
                    t.n[r][static_cast<int>(Verdict::Unknown)]);
    std::printf("      %s: good frames lost now %d; the game's camera shown now %d, called \"older\" as it was %d; a camera nobody saw %d\n", what, t.goodLost,
                t.foreignShown, t.foreignCalledOlder, t.unseen);
}
int ReplayLog(const char* path) {
    std::ifstream in(path);
    if (!in) {
        std::printf("cannot read %s\n", path);
        return 2;
    }
    std::vector<LogFrame> frames;
    std::string line;
    while (std::getline(in, line)) {
        const size_t at = line.find("native: guard: frame ");
        const size_t values = line.find(": values at this frame's camera ");
        if (at == std::string::npos || values == std::string::npos) continue;
        LogFrame f{};
        const size_t lens = line.find("main projections with our lens ");
        if (lens == std::string::npos || sscanf_s(line.c_str() + at, "native: guard: frame %u", &f.frame) != 1 ||
            sscanf_s(line.c_str() + values,
                        ": values at this frame's camera %u (%u of them whole views), at an older one of ours %u, at a newer one %u, at the game's own %u", &f.ours,
                        &f.views, &f.older, &f.newer, &f.game) != 5 ||
            sscanf_s(line.c_str() + lens, "main projections with our lens %u, with the game's %u", &f.lens, &f.gameLens) != 2)
            continue;
        const std::string who = line.substr(at, values - at);
        f.said = who.find("with ours") != std::string::npos          ? 0
                 : who.find("the game's") != std::string::npos       ? 1
                 : who.find("an older one of") != std::string::npos  ? 2
                 : who.find("a newer one of") != std::string::npos   ? 3
                                                                     : 4;
        frames.push_back(f);
    }
    std::printf("%zu frames\n", frames.size());
    Print("the log", Replay(frames));
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--log") == 0) return ReplayLog(argv[2]);
    {   // The pause menu (run54): half the lists and no camera in the constants.
        StillScene s;
        bool held = true;
        Check(!s.Frame(false, 27, &held) && !held, "still: nothing drawn yet (loading): never held");
        for (int i = 0; i < 50; ++i) Check(!s.Frame(true, 54, &held) && !held, "still: a drawn frame goes through");
        bool all = true;
        for (int i = 0; i < 5000; ++i) all &= s.Frame(false, 27, &held) && held;
        Check(all, "still: the pause is held for as long as it lasts");
        Check(!s.Frame(true, 52, &held) && !held, "still: the first drawn frame shows at once");
        int kept = 0;
        for (int i = 0; i < 500; ++i) kept += s.Frame(false, 53, &held) ? 1 : 0;
        Check(kept == StillScene::kUnsure && !held, "still: as many lists as before and no match: shown after 3 frames, never frozen");
    }
    // The log's own cameras (run49, 09:55:35): ours at the AC's head, the game's 2 m behind and above.
    float oursW[16], gameW[16];
    World(oursW, 3.14f, 0.064f, 81.062f, 13.425f, -198.727f);
    World(gameW, 3.07f, 0.031f, 81.082f, 15.420f, -198.815f);
    const Cam ours = CamOfWorld(oursW), game = CamOfWorld(gameW);
    const float oursP11 = P11OfFovY(1.46352f), gameP11 = P11OfFovY(0.78540f);

    // ---- One view against the two cameras: the tolerances ------------------------------------------------
    {
        Check(std::fabs(Distance(ours.pos, game.pos) - 1.997f) < 0.01f, "the two cameras are 2 m apart");
        Check(WhoseView(ours.pos, ours.fwd, ours, game) == Whose::Ours, "a view at our camera: ours");
        Check(WhoseView(game.pos, game.fwd, ours, game) == Whose::Games, "a view at the game's camera: the game's");
        float pos[3] = {ours.pos[0] + 0.003f, ours.pos[1], ours.pos[2] - 0.002f};
        Check(SameView(pos, ours.fwd, ours), "3.6 mm from ours: still ours");
        pos[0] = ours.pos[0] + 0.02f;
        Check(!SameView(pos, ours.fwd, ours), "2 cm from ours: not ours");
        Check(WhoseView(pos, ours.fwd, ours, game) == Whose::Neither, "2 cm from ours, 2 m from the game's: neither");
        float turnedW[16];
        World(turnedW, 3.14f + 0.0008f, 0.064f, 81.062f, 13.425f, -198.727f);  // 0.046 degrees
        Check(SameView(ours.pos, CamOfWorld(turnedW).fwd, ours), "0.05 degrees off ours: still ours");
        World(turnedW, 3.14f + 0.006f, 0.064f, 81.062f, 13.425f, -198.727f);  // 0.34 degrees
        Check(!SameView(ours.pos, CamOfWorld(turnedW).fwd, ours), "0.34 degrees off ours: not ours");
        Check(std::fabs(AngleDeg(ours.fwd, CamOfWorld(turnedW).fwd) - 0.343f) < 0.01f, "the angle is measured (0.34 degrees)");
        const float back[3] = {-ours.fwd[0], -ours.fwd[1], -ours.fwd[2]};
        Check(!SameView(ours.pos, back, ours) && AngleDeg(ours.fwd, back) > 179.9f, "the same place, facing back: not ours");
        // Far from the origin a float holds less: the tolerance grows with the position's size, by millimetres.
        Cam far = ours;
        far.pos[0] = 4000.0f;
        float farPos[3] = {4000.05f, far.pos[1], far.pos[2]};
        Check(SameView(farPos, far.fwd, far), "4 km out, 5 cm off: within what a float loses there");
        farPos[0] = 4000.2f;
        Check(!SameView(farPos, far.fwd, far), "4 km out, 20 cm off: not the same");
        const float nan[3] = {std::nanf(""), 0, 0};
        Check(!SameView(nan, ours.fwd, ours) && !SameView(ours.pos, nan, ours), "not a number: never a match");
        const Cam same = ours;
        Check(WhoseView(ours.pos, ours.fwd, ours, same) == Whose::Ours, "the two cameras in one place: ours first");
    }

    // ---- The lens ----------------------------------------------------------------------------------------
    {
        Check(std::fabs(gameP11 - 2.4142f) < 1e-3f && std::fabs(oursP11 - 1.1135f) < 1e-3f,
              "the lenses as the log shows them: the game's 45 degrees 2.4142, ours 83.9 degrees 1.1135");
        Check(WhoseLens(1.1135f, oursP11, gameP11) == Whose::Ours && WhoseLens(2.4142f, oursP11, gameP11) == Whose::Games,
              "a projection with our lens is ours, with the game's the game's");
        Check(WhoseLens(1.9210f, oursP11, gameP11) == Whose::Neither, "another lens (a third camera's): neither");
        Check(WhoseLens(1.1135f * 1.008f, oursP11, gameP11) == Whose::Ours && WhoseLens(1.1135f * 1.02f, oursP11, gameP11) == Whose::Neither,
              "within 1% is the lens, 2% off is not");
        Check(WhoseLens(2.4142f, oursP11, 0.0f) == Whose::Neither && WhoseLens(1.1135f, 0.0f, gameP11) == Whose::Neither,
              "a lens not known: nothing is said");
        Check(!LensesDiffer(2.4142f, 2.43f) && WhoseLens(2.4142f, 2.4142f, 2.43f) == Whose::Neither,
              "our lens and the game's nearly the same: they cannot be told apart, nothing is said");
        Check(P11OfFovY(0.0f) == 0.0f && P11OfFovY(3.2f) == 0.0f && P11OfFovY(-1.0f) == 0.0f, "no FOV: no lens");
    }

    // ---- The verdict from the counts ---------------------------------------------------------------------
    {
        Evidence e;
        Result r = Judge(e);
        Check(r.verdict == Verdict::Unknown && r.why == Why::NoCamera && !r.gameLensOnly, "nothing found (a menu): unknown");
        e = {};
        e.oursViews = 38;
        e.oursOther = 200;
        e.oursLens = 150;
        e.gameLens = 29;  // run49's good frames hold some of the game's lens too
        r = Judge(e);
        Check(r.verdict == Verdict::Ours && !r.mixed, "our views, our lens (and some of the game's lens): ours");
        e = {};
        e.gameViews = 38;
        e.gameLens = 150;
        r = Judge(e);
        Check(r.verdict == Verdict::Games && r.why == Why::GameView, "only views at the game's camera: the game's");
        e.oursLens = 150;
        e.gameLens = 0;
        Check(Judge(e).verdict == Verdict::Games, "the game's views with our lens still: the game's (the place decides)");
        e = {};
        e.gameViews = 38;
        e.oursViews = 2;
        Check(Judge(e).verdict == Verdict::Games, "38 views at the game's camera, 2 at ours: the game's");
        e.oursOther = 9;
        e.oursLens = 60;
        Check(Judge(e).verdict == Verdict::Ours && JudgeByCount(e).verdict == Verdict::Games,
              "38 values of the game's, 11 of this frame's and our lens: ours (a frame of another camera holds nothing of this one's)");
        e.gameLens = 40;
        Check(Judge(e).verdict == Verdict::Games && Judge(e).why == Why::GameLens, "... with the game's lens more than half as often as ours: the game's");
        e = {};
        e.oursViews = 38;
        e.gameViews = 3;
        e.oursLens = 100;
        r = Judge(e);
        Check(r.verdict == Verdict::Ours && r.mixed, "38 views at ours, 3 at the game's: ours, counted as mixed");
        e = {};
        e.oursViews = 38;
        e.gameLens = 150;
        r = Judge(e);
        Check(r.verdict == Verdict::Games && r.why == Why::GameLens, "our place, only the game's lens: the game's (by its lens)");
        e = {};
        e.oursViews = 38;  // no main projection in the constants read
        Check(Judge(e).verdict == Verdict::Ours, "our place and no lens found at all: ours");
        e = {};
        e.oursOther = 12;
        e.oursLens = 4;
        Check(Judge(e).verdict == Verdict::Ours, "no whole view, but view-projections and positions of ours: ours");
        e = {};
        e.gameLens = 29;
        r = Judge(e);
        Check(r.verdict == Verdict::Unknown && r.gameLensOnly, "no camera found and only the game's lens: unknown (counted), never kept back");
        e = {};
        e.oursLens = 116;  // run49's paused scene: our lens, no view of ours matched
        Check(Judge(e).verdict == Verdict::Unknown, "our lens and no camera found: unknown");
    }

    // ---- Never more than a few in a row ------------------------------------------------------------------
    {
        Run run;
        Check(!run.Withhold(Verdict::Ours) && !run.Withhold(Verdict::Unknown), "ours and unknown frames go through");
        bool first = run.Withhold(Verdict::Games);
        Check(first && !run.Withhold(Verdict::Ours) && run.inARow == 0, "one frame of the game's camera is kept back; the next of ours ends the run");
        int kept = 0;
        for (int i = 0; i < 20; ++i) kept += run.Withhold(Verdict::Games) ? 1 : 0;
        Check(kept == kMostInARow && run.inARow == 20, "twenty in a row (a scene's own camera): only the first three are kept back");
        Check(!run.Withhold(Verdict::Unknown) && run.Withhold(Verdict::Games), "after any other frame, the next lost race is kept back again");
        // A verdict wrong every other frame: the allowance (30 at once, one more every 3 frames) bounds it.
        Run flap;
        int flapKept = 0;
        for (int i = 0; i < 600; ++i) flapKept += flap.Withhold(i % 2 ? Verdict::Games : Verdict::Ours) ? 1 : 0;
        Check(flapKept == kBudget + 600 / kRefillFrames, "every other frame the game's for 600 frames: bounded by the allowance");
        // Real lost races (one in 500 frames) never meet the allowance.
        Run rare;
        int rareKept = 0;
        for (int i = 0; i < 20000; ++i) rareKept += rare.Withhold(i % 500 == 499 ? Verdict::Games : Verdict::Ours) ? 1 : 0;
        Check(rareKept == 40 && rare.budget == kBudget - 1,
              "one lost race in 500 frames: every one is kept back (the allowance is full again before the next)");
        WithheldSet set;
        Check(!set.Has(0) && !set.Has(7), "nothing kept back yet");
        set.Add(7);
        set.Add(0);
        Check(set.Has(7) && !set.Has(0) && !set.Has(8), "frame 7 is kept back; frame 0 is no frame");
        for (uint64_t f = 100; f < 100 + WithheldSet::kSize; ++f) set.Add(f);
        Check(!set.Has(7) && set.Has(100) && set.Has(115), "the set keeps the last sixteen");
    }

    // ---- Through the scan: a frame's constants -----------------------------------------------------------
    {
        const std::vector<EyeCamera> oursCams = {MakeEyeCamera(oursW)};
        const EyeCamera gameCam = MakeEyeCamera(gameW);
        float prevW[16];
        World(prevW, 3.07f, 0.031f, 80.9f, 15.42f, -197.9f);  // the game's camera a frame earlier
        const std::vector<Cam> gameCams = {game, CamOfWorld(prevW)};

        Frame good;
        good.Views(oursCams[0], oursP11, 12);
        Scanned s;
        bool same = Scan(good, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Ours && s.evidence.oursViews == 12 && s.evidence.gameViews == 0 &&
                  s.evidence.oursLens == 12 && s.evidence.gameLens == 0,
              "a frame drawn with our camera: ours (12 views, 12 projections with our lens), both scans the same");
        Check(s.plan.diag.posBySlots[1] == 12, "its bare positions are counted for the slot that held that value");
        std::printf("      %llu view, %llu view-proj, %llu position patches\n",
                    static_cast<unsigned long long>(s.plan.counts[kView]), static_cast<unsigned long long>(s.plan.counts[kViewProj]),
                    static_cast<unsigned long long>(s.plan.counts[kPosition]));
        const size_t goodRecs = s.plan.recs.size();

        Frame bad;
        bad.Views(gameCam, gameP11, 12);
        same = Scan(bad, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Games && s.result.why == Why::GameView && s.evidence.gameViews == 12 &&
                  s.evidence.oursViews == 0 && s.evidence.gameLens == 12,
              "the same frame drawn with the game's camera: the game's (12 views at its place, its lens)");
        Check(s.plan.recs.empty(), "nothing of the game's camera is patched (it is only compared)");
        Check(std::fabs(Distance(s.plan.diag.gameViewPos, oursW + 12) - 1.997f) < 0.01f && s.plan.diag.gameViewCam == 0,
              "the game's view found is 2 m from our camera (the log's distance), matched to this frame's value");

        Frame earlier;
        earlier.Views(MakeEyeCamera(prevW), gameP11, 5);
        same = Scan(earlier, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Games && s.plan.diag.gameViewCam == 1,
              "drawn with the game's camera of the frame before: the game's too");

        Frame lens;
        lens.Views(oursCams[0], gameP11, 12);
        same = Scan(lens, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Games && s.result.why == Why::GameLens,
              "our camera's place with the game's lens: the game's (by its lens)");

        float otherW[16];
        World(otherW, 1.0f, -0.2f, 40.0f, 9.0f, -120.0f);
        Frame other;
        other.Views(MakeEyeCamera(otherW), 1.9210f, 12);
        same = Scan(other, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Unknown && s.plan.diag.haveView,
              "a frame of a camera that is neither (a cutscene's): unknown, it goes through");

        Frame menu;
        menu.Filler(400);
        same = Scan(menu, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Unknown, "no camera in the constants (a menu): unknown");

        Frame mixed;
        mixed.Views(oursCams[0], oursP11, 12);
        mixed.Views(gameCam, gameP11, 2);
        same = Scan(mixed, oursCams, gameCams, oursP11, gameP11, &s);
        Check(same && s.result.verdict == Verdict::Ours && s.result.mixed, "12 views of ours and 2 of the game's: ours (mixed)");

        // A view of ours the exact matcher does not take (its translation 2 mm off): ours by the guard's tolerance.
        Frame loose;
        {
            float v[16];
            ViewOf(oursCams[0], v);
            v[3] += 0.03f;  // 3 cm along the right axis: outside the matcher's 1e-4, far outside the guard's 5 mm
            loose.Filler(4);
            loose.Put(v, 16);
            loose.Filler(4);
            same = Scan(loose, oursCams, gameCams, oursP11, gameP11, &s);
            Check(same && s.result.verdict == Verdict::Unknown && s.evidence.oursViews == 0, "a view 3 cm from ours: not ours");
            Frame near;
            ViewOf(oursCams[0], v);
            float w2[16];
            World(w2, 3.14f + 0.0005f, 0.064f, 81.064f, 13.425f, -198.727f);  // 2 mm and 0.03 degrees from ours
            ViewOf(MakeEyeCamera(w2), v);
            near.Filler(4);
            near.Put(v, 16);
            near.Filler(4);
            same = Scan(near, oursCams, gameCams, oursP11, gameP11, &s);
            Check(same && s.result.verdict == Verdict::Ours && s.evidence.oursViews == 1 && s.plan.recs.empty(),
                  "a view 2 mm and 0.03 degrees from ours that the exact matcher leaves: ours for the guard, not patched");
        }

        // The guard's cameras change nothing in the plan: the same records with and without them.
        {
            Scanned with, without;
            Scan(good, oursCams, gameCams, oursP11, gameP11, &with);
            Scan(good, oursCams, {}, oursP11, gameP11, &without);
            bool equal = with.plan.recs.size() == without.plan.recs.size() && with.plan.recs.size() == goodRecs && goodRecs > 0;
            for (size_t i = 0; equal && i < goodRecs; ++i)
                equal = with.plan.recs[i].at == without.plan.recs[i].at &&
                        std::memcmp(with.plan.recs[i].patched, without.plan.recs[i].patched, 64) == 0;
            Check(equal, "the right eye's patches are the same with and without the guard's cameras");
        }
    }

    // ---- Whose frame: our camera of this frame, of another frame, or the game's own ------------------------
    {
        // Boosting at 85 m/s, 120 frames a second: 0.7 m a frame. This frame's camera, the next one's (written by the
        // time the frame is presented), the one before, the one before that, and the game's own.
        float w[4][16], chase[16];
        World(w[0], 1.20f, 0.05f, 172.320f, 7.426f, -163.667f);
        World(w[1], 1.21f, 0.05f, 172.880f, 7.426f, -164.100f);
        World(w[2], 1.19f, 0.05f, 171.760f, 7.425f, -163.230f);
        World(w[3], 1.18f, 0.05f, 171.200f, 7.425f, -162.790f);
        World(chase, 1.30f, 0.10f, 160.0f, 12.0f, -150.0f);
        const Cam now = CamOfWorld(w[0]);
        Check(WhenOf(now, true, 50, now, 50) == When::This && WhenOf(CamOfWorld(w[1]), true, 51, now, 50) == When::Newer &&
                  WhenOf(CamOfWorld(w[2]), true, 49, now, 50) == When::Older && WhenOf(CamOfWorld(chase), false, 50, now, 50) == When::Games,
              "when: this frame's, the next one's, the one before's, the game's own");
        Cam turned = now;
        turned.fwd[0] += 0.02f;
        Check(WhenOf(turned, true, 50, now, 50) == When::This, "when: another slot of the same frame, with a newer head pose: this frame's");
        Check(WhenOf(now, true, 47, now, 50) == When::This && WhenOf(now, false, 50, now, 50) == When::This,
              "when: standing still every value is in one place: this frame's, whoever wrote it and whenever");

        const EyeCamera cur = MakeEyeCamera(w[0]), next = MakeEyeCamera(w[1]), before = MakeEyeCamera(w[2]),
                        before2 = MakeEyeCamera(w[3]), game = MakeEyeCamera(chase);
        std::vector<EyeCamera> cams = {next, cur};  // newest first, as native stereo has them (up to six; the one before's below)
        std::vector<When> camWhen = {When::Newer, When::This};
        const std::vector<EyeCamera> others = {next, before, before2, game};
        const std::vector<When> otherWhen = {When::Newer, When::Older, When::Older, When::Games};
        std::vector<Cam> otherCams;
        for (const EyeCamera& c : others) otherCams.push_back(GuardCamOf(c));
        const std::vector<uint8_t> sources(8, 0);
        struct Judged {
            ScanPlan plan;
            Evidence e;
            Result r;
            size_t best = 0, at = 0;
            bool counted = false, same = false;
        };
        auto judge = [&](const Frame& f, bool guardOn) {
            Judged j;
            ScanPlan plans[2], work;
            for (int fast = 0; fast < 2; ++fast) {
                std::vector<__m128> mem(f.f.size() / 4 + 4);
                std::memcpy(mem.data(), f.f.data(), f.f.size() * 4);
                ScanRegion r;
                r.data = reinterpret_cast<uint8_t*>(mem.data());
                r.len = f.f.size() * 4;
                r.cpu = 0x200000000ull;
                r.va = 0x7000000000ull;
                r.kinds = kFromCbv;
                ScanParams p;
                p.cams = cams.data();
                p.sources = sources.data();
                p.camCount = cams.size();
                p.current = 1;
                p.shift = 0.06f;
                if (guardOn) {
                    p.gameCams = otherCams.data();
                    p.gameCamCount = otherCams.size();
                    p.gameWhen = otherWhen.data();
                    p.camWhen = camWhen.data();
                }
                PlanFrame(p, &r, 1, fast != 0, &plans[fast]);
                if (!fast) continue;
                j.e = GuardEvidence(plans[1], 1.1135f, 2.4142f, &p);
                uint32_t all = 0;
                j.best = CountOther(p, others.data(), plans[1], &r, 1, &work, &j.e, &j.counted, &all);
                j.r = Judge(j.e);
                const int back[] = {-1, 1, 6, 0};
                if (guardOn && Elsewhere(j.r.verdict))
                    j.at = MostValuesAt(p, back, plans[1].diag, j.r.verdict == Verdict::Older ? When::Older : j.r.verdict == Verdict::Newer ? When::Newer : When::Games,
                                        j.counted ? j.best : p.gameCamCount, all);
            }
            j.same = PlanDiff(plans[0], plans[1]) < 0;
            j.plan = std::move(plans[1]);
            return j;
        };

        // Run58, 11:09:05: 5 whole views a frame and 145 other values of this frame's camera, and 6 left-over views
        // of the frame before in the memory its tables reach. Until then: "the game's", and the frame was withheld.
        Frame run58;
        WholeViews(&run58, cur, 5);
        Others(&run58, cur, 48);
        WholeViews(&run58, before, 6);
        Judged j = judge(run58, true);
        Check(j.same && j.e.oursViews == 5 && j.plan.diag.guardGameViews == 6 && j.best == 1 && j.counted,
              "run58: 5 whole views of this frame's and 6 of the frame before's: that camera is counted in full");
        Check(j.e.oursOther == 144 && j.e.older == 6 && j.r.verdict == Verdict::Ours && j.r.mixed,
              "run58: 149 values against 6: a good frame, shown (the whole views alone called it the game's)");
        {
            const Judged plain = judge(run58, false);
            bool equal = plain.plan.recs.size() == j.plan.recs.size() && !j.plan.recs.empty();
            for (size_t i = 0; equal && i < j.plan.recs.size(); ++i)
                equal = plain.plan.recs[i].at == j.plan.recs[i].at && plain.plan.recs[i].kind == j.plan.recs[i].kind &&
                        std::memcmp(plain.plan.recs[i].original, j.plan.recs[i].original, 64) == 0 &&
                        std::memcmp(plain.plan.recs[i].patched, j.plan.recs[i].patched, 64) == 0;
            Check(equal, "run58: the right eye's plan is the same, bit for bit, with and without the guard");
        }

        // Run56, 10:56:52: a frame really drawn from the camera of the frame before (1 m behind).
        Frame old;
        WholeViews(&old, before, 5);
        Others(&old, before, 48);
        j = judge(old, true);
        Check(j.same && j.r.verdict == Verdict::Older && j.r.why == Why::OtherFrame && j.best == 1 && j.e.older == 149 &&
                  j.e.oursViews + j.e.oursOther == 0,
              "a frame drawn from the camera of the frame before: an older one of ours (149 values), withheld");
        {
            // ... and a left-over view of a camera six frames old: until 2026-12-23 the frame's age was taken from it, and the pair was kept back.
            cams = {next, cur, before};
            camWhen = {When::Newer, When::This, When::Older};
            Frame stray = old;
            WholeViews(&stray, before2, 1);
            const Judged s = judge(stray, true);
            Check(s.same && s.r.verdict == Verdict::Older && s.best == 2 && s.at == 1, "... and one left-over view of a camera six frames old: it is the frame before's all the same");
        }
        cams.resize(2);
        camWhen.resize(2);
        Others(&old, cur, 10);
        j = judge(old, true);
        Check(j.r.verdict == Verdict::Ours && j.e.oursOther == 30 && JudgeByCount(j.e).verdict == Verdict::Older,
              "with 30 values of this frame's beside the 149: this frame's (it called it an older one)");

        // The AC test (runs 86 and 87): a bare picture, a fixed set of last frame's matrices beside it, and left-overs of six frames ago.
        cams = {next, cur, before};
        camWhen = {When::Newer, When::This, When::Older};
        Frame bare;
        WholeViews(&bare, cur, 1);
        Others(&bare, cur, 26);
        Others(&bare, before, 27);
        WholeViews(&bare, before2, 2);
        j = judge(bare, true);
        Check(j.same && j.e.oursViews + j.e.oursOther == 79 && j.e.older == 83 && JudgeByCount(j.e).verdict == Verdict::Older && j.best == 2,
              "a bare picture: 79 values of its own, 81 of the frame before's and 2 left over: it was \"an older one\", six frames old, kept back");
        Check(j.r.verdict == Verdict::Ours && j.r.mixed, "... now a good frame, shown with its own pose");
        cams.resize(2);
        camWhen.resize(2);

        Frame newer;
        WholeViews(&newer, next, 5);
        Others(&newer, next, 48);
        j = judge(newer, true);
        Check(j.same && j.r.verdict == Verdict::Newer && j.e.newer == 149,
              "a frame drawn from the next frame's camera: a newer one (it was \"ours\" before)");

        Frame theirs;
        WholeViews(&theirs, game, 5);
        Others(&theirs, game, 48);
        j = judge(theirs, true);
        Check(j.same && j.r.verdict == Verdict::Games && j.e.gameViews == 149 && j.best == 3 && j.plan.recs.empty(),
              "a frame drawn from the game's own camera: the game's (149 values), nothing of it patched");

        Frame motion;  // the camera of the frame before beside this one's, as motion vectors want it
        WholeViews(&motion, cur, 6);
        Others(&motion, cur, 20);
        WholeViews(&motion, before, 6);
        j = judge(motion, true);
        Check(!j.counted && j.r.verdict == Verdict::Ours && j.r.mixed, "as many views of the frame before as of this one: ours, and nothing more is counted");

        // A slow walk far from the origin: two frames' cameras closer than the matcher's tolerance (3 cm at 400 m).
        float a[16], b[16];
        World(a, 0.4f, 0.0f, 400.000f, 7.0f, -380.000f);
        World(b, 0.4f, 0.0f, 400.025f, 7.0f, -380.000f);
        const std::vector<EyeCamera> slow = {MakeEyeCamera(b), MakeEyeCamera(a)};
        ScanParams p;
        p.cams = slow.data();
        p.camCount = slow.size();
        p.current = 1;
        p.camWhen = camWhen.data();
        float v[16];
        ViewOf(slow[1], v);
        bool tr = false;
        Check(Classify(v, slow[0], &tr) == kView && WhenMatched(p, 0, v, false) == When::This,
              "slow: this frame's view fits the next frame's camera too (tried first): it is still this frame's");
        const float at[4] = {b[12], b[13], b[14], 1.0f};
        Check(WhenMatched(p, 0, at, true) == When::Newer, "slow: a bare position is exact: the next frame's");
        Run run;
        Check(run.Withhold(Verdict::Older) && run.Withhold(Verdict::Newer) && run.Withhold(Verdict::Games) && !run.Withhold(Verdict::Older) &&
                  !run.Withhold(Verdict::Ours),
              "an older, a newer and the game's frame in a row are kept back, a fourth goes through");
    }

    {
        // ---- The verdict on run81's own frames, as it was and as it is ----
        const std::vector<LogFrame> frames(std::begin(kRun81), std::end(kRun81));
        const Tally t = Replay(frames);
        Print("run81's table", t);
        Check(t.n[0][static_cast<int>(Verdict::Games)] >= 36 && t.foreignShown == 0, "run81: every frame of the game's own camera is still kept back");
        Check(t.foreignCalledOlder >= 14 && t.unseen >= 5,
              "run81: the game's camera with a value nobody saw, called \"an older one of ours\" until now (and shown since): kept back");
        Check(t.goodLost == 0, "run81: none of the good frames is lost, also not the 40 nearest to a tie");
        // A bare picture as the AC test's, made up: this frame's values and the older ones near each other, a little noise in both.
        std::mt19937 random(87);
        std::normal_distribution<float> own(88.0f, 9.0f), last(72.0f, 7.0f);
        int was = 0, is = 0;
        Usual usual;
        for (int i = 0; i < 20000; ++i) {
            Evidence e;
            e.oursViews = 1;
            e.oursOther = static_cast<uint32_t>(std::fmax(0.0f, own(random)));
            e.older = static_cast<uint32_t>(std::fmax(0.0f, last(random)));
            e.oursLens = 64;
            was += Elsewhere(JudgeByCount(e).verdict) ? 1 : 0;
            const Result r = Judge(e, usual);
            is += Elsewhere(r.verdict) ? 1 : 0;
            if (r.verdict == Verdict::Ours) usual.Add(e);
        }
        std::printf("      20000 made-up frames of a bare picture (88 values of its own, 72 older): called another camera's %d as it was, %d now\n", was, is);
        Check(was > 1000 && was < 3000 && is == 0, "a bare picture: one good frame in ten or so was called an older camera's, now none");
        // One really drawn from the camera before, in that picture and in a rich one.
        Evidence e;
        e.older = 150;
        e.oursLens = 64;
        Check(Judge(e, usual).verdict == Verdict::Older, "in a bare picture, nothing of this frame's and 150 values of the one before: really the one before's");
        Usual rich;
        Evidence g;
        g.oursOther = 1600;
        g.older = 230;
        for (int i = 0; i < 20; ++i) rich.Add(g);
        e.older = 1700;
        e.oursLens = 900;
        Check(Judge(e, rich).verdict == Verdict::Older, "in a mission, 1700 of the one before: the same");
        e.older = 230;
        e.oursLens = 400;
        Check(Judge(e, rich).verdict == Verdict::Games && Judge(e, rich).why == Why::Unseen, "in a mission, only the usual 230 older ones: a camera nobody saw");
        e.older = 9;
        Check(Judge(e, rich).verdict == Verdict::Unknown && Judge(e, rich).why == Why::LeftOvers, "nine left-overs and nothing else: no scene, nothing is said");
        // The scene not drawn: what the last frame left gets older and older (run81 20:14:45: 11, 13, 15 frames).
        e.older = 176;
        e.oursLens = 47;
        const Result paused = Judge(e, rich);
        Check(!SceneDrawn(e, paused, 11) && SceneDrawn(e, paused, 1), "the pause menu: older values of 11 frames ago are no drawn scene, of one frame ago they are");
        g.oursOther = 60;
        Check(SceneDrawn(g, Judge(g), 0) && !SceneDrawn(Evidence{}, Result{}, 0), "a value of this frame's camera: drawn; nothing at all: not");
    }

    {
        // A frame of another camera of ours is shown with that one's pose, never one of the game's.
        const Cam at{{10.0f, 2.0f, 30.0f}, {0, 0, 1}}, near2cm{{10.01f, 2.0f, 30.0f}, {0, 0, 1}}, far1m{{11.0f, 2.0f, 30.0f}, {0, 0, 1}};
        Check(CanRelabel(Verdict::Older, 1, true, at, at, true) && CanRelabel(Verdict::Older, 3, true, near2cm, at, true) &&
                  CanRelabel(Verdict::Newer, -1, true, at, at, true),
              "relabel: one to three frames older, or newer, with its record there");
        Check(!CanRelabel(Verdict::Games, 1, true, at, at, true) && !CanRelabel(Verdict::Ours, 0, true, at, at, true) &&
                  !CanRelabel(Verdict::Unknown, 0, true, at, at, true),
              "relabel: never the game's camera, nothing to do for our own");
        Check(!CanRelabel(Verdict::Older, 26, true, at, at, true) && !CanRelabel(Verdict::Older, 0, true, at, at, true) &&
                  !CanRelabel(Verdict::Older, -1, true, at, at, true) && !CanRelabel(Verdict::Newer, 1, true, at, at, true),
              "relabel: not one 26 frames old (a load), not one whose age does not fit the verdict");
        Check(!CanRelabel(Verdict::Older, 1, false, at, at, true) && !CanRelabel(Verdict::Older, 1, true, far1m, at, true) &&
                  !CanRelabel(Verdict::Older, 1, true, at, at, false),
              "relabel: not without its record, not with another camera's record, not when the right eye was not made from it");
        Check(CanRelabel(Verdict::Older, 1, true, at, at, true, 0.06f) && !CanRelabel(Verdict::Older, 1, true, at, at, true, 0.4f),
              "relabel: standing still (6 cm: the head's own movement); travelling, the pair before stays up instead (the arms would stand 0.4 m ahead of the eyes)");
    }

    std::printf(g_failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
