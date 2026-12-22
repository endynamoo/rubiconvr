// Which render target is the game's UI target (src/ui/UiJudge.h). Run:
//   build\bin\ui_judge_selftest.exe
// The pass lines are verbatim from the native-stereo probe's run6 log
// (D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log), with the thread that recorded each. The log has no resource
// ids: the letters say which target each pass has, as read in docs/VR-UI.md 1b. What the probe folds away (binds with
// no draws after them) is added as runs 53 to 55 counted it: the scene's lists rest on the scene's final image, some
// 75 binds a frame from every recording thread. The failure of those runs is the first test.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "ui/UiJudge.h"
#include "ui/UiPass.h"

using namespace rv;
using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// G: the G-buffer (its second target is X); M: the white-cleared mask; D: a full-screen pass over the light; S: the
// scene's final image, bound with a depth (at rest); s: the tone map writing it; U: the UI target; C: the composite;
// B: the back buffer; T: the title's clear of S (while B is bound).
struct Row {
    char who;
    uint32_t thread;
    const char* line;
};

// Burst 1 (the title), frame 1. (Its one more full-screen draw is 3840x2160: not the output's size.)
const std::vector<Row> kTitle = {
    {'T', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 ind=0 bar=8 "
     "tab=0 r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1; ds D32S8 2560x1440 d=0 s=0 f=1]"},
    {'U', 4780, "p0 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 "
     "ind=0 bar=8 tab=0 r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1]"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 "
     "ind=0 bar=0 tab=2 r32=0 cbv=2/4"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+3i inst=3 disp=0 "
     "ind=0 bar=0 tab=6 r32=0 cbv=6/8"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=2+9i inst=11 "
     "disp=0 ind=0 bar=0 tab=22 r32=0 cbv=22/24"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 "
     "ind=0 bar=0 tab=2 r32=0 cbv=2/4"},
    {'C', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=10 "
     "tab=3 r32=0 cbv=0/0"},
    {'B', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=1 "
     "tab=5 r32=0 cbv=0/0"},
};

// Burst 2 (a menu), frame 1.
const std::vector<Row> kMenu = {
    {'U', 4780, "p0 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 "
     "ind=0 bar=8 tab=0 r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1]"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=3+37i inst=40 "
     "disp=0 ind=0 bar=4 tab=80 r32=0 cbv=24/82"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+24i inst=25 "
     "disp=0 ind=0 bar=0 tab=50 r32=0 cbv=24/52"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+4i inst=4 disp=0 "
     "ind=0 bar=0 tab=8 r32=0 cbv=8/10"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=3+19i inst=29 "
     "disp=0 ind=0 bar=0 tab=44 r32=0 cbv=24/46"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=10+21i inst=31 "
     "disp=0 ind=0 bar=0 tab=62 r32=0 cbv=24/64"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 "
     "ind=0 bar=0 tab=2 r32=0 cbv=2/4"},
    {'C', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=10 "
     "tab=3 r32=0 cbv=0/0"},
    {'B', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=1 "
     "tab=5 r32=0 cbv=0/0"},
};

// Burst 4 (a mission, in play), frame 1: every pass with a full-size RGBA8 target, in queue order.
const std::vector<Row> kPlay = {
    {'G', 29116, "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F "
     "2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+17i inst=17 disp=0 ind=0 bar=22 tab=70 "
     "r32=0 cbv=0/0 clr=[ds D32S8 2560x1440 d=0 s=0 f=3; rt RGB10A2 2560x1440 0,0,0,0; rt RGBA8 2560x1440 "
     "0,0,0,1; rt RGBA8_SRGB 2560x1440 0,0,0,0; ...]"},
    {'G', 63464, "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F "
     "2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+30i inst=30 disp=0 ind=0 bar=14 tab=118 "
     "r32=0 cbv=0/0"},
    {'G', 4780, "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F "
     "2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+31i inst=31 disp=0 ind=0 bar=14 tab=188 "
     "r32=0 cbv=0/0"},
    {'G', 59780, "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F "
     "2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+16i inst=16 disp=0 ind=0 bar=14 tab=107 "
     "r32=0 cbv=0/0"},
    {'G', 62904, "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F "
     "2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+5i inst=5 disp=0 ind=0 bar=18 tab=37 r32=0 "
     "cbv=0/0"},
    {'S', 66476, "p2 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=1 "
     "ind=0 bar=10 tab=0 r32=0 cbv=0/0"},
    {'M', 66476, "p7* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1+ draws=2+0i inst=2 "
     "disp=0 ind=0 bar=18 tab=6 r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 1,1,1,1]"},
    {'M', 66476, "p8* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 "
     "disp=0 ind=0 bar=12 tab=4 r32=0 cbv=0/0"},
    {'D', 59780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=14 "
     "tab=11 r32=0 cbv=0/0"},
    {'S', 59904, "p15 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 "
     "ind=0 bar=8 tab=0 r32=0 cbv=0/0 clr=[rt R11G11B10F 1280x720 0,0,0,0]"},
    {'S', 59904, "p23 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=1 "
     "ind=0 bar=8 tab=0 r32=0 cbv=0/0"},
    {'s', 59904, "p54 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1 draws=1+0i inst=1 disp=0 ind=0 bar=2 "
     "tab=1 r32=0 cbv=0/0"},
    {'U', 4780, "p0 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 "
     "ind=0 bar=8 tab=0 r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1]"},
    {'U', 67192, "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=18+29i inst=47 "
     "disp=0 ind=0 bar=1 tab=94 r32=0 cbv=24/96"},
    {'U', 67192, "p2* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+0i inst=1 disp=0 "
     "ind=0 bar=2 tab=2 r32=0 cbv=2/4"},
    {'U', 67192, "p4* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=6+13i inst=19 "
     "disp=0 ind=0 bar=2 tab=38 r32=0 cbv=24/40"},
    {'U', 67192, "p6* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+0i inst=1 disp=0 "
     "ind=0 bar=2 tab=2 r32=0 cbv=2/4"},
    {'U', 67192, "p8* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=4+8i inst=12 "
     "disp=0 ind=0 bar=2 tab=24 r32=0 cbv=24/26"},
    {'U', 67192, "p10* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=4+8i inst=12 "
     "disp=0 ind=0 bar=2 tab=24 r32=0 cbv=24/26"},
    {'U', 67192, "p12* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=15+28i inst=46 "
     "disp=0 ind=0 bar=6 tab=86 r32=0 cbv=24/88"},
    {'U', 67192, "p14* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+2i inst=3 "
     "disp=0 ind=0 bar=2 tab=6 r32=0 cbv=6/8"},
    {'U', 67192, "p17* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+0i inst=1 "
     "disp=0 ind=0 bar=1 tab=2 r32=0 cbv=2/4"},
    {'C', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=10 "
     "tab=3 r32=0 cbv=0/0"},
    {'B', 4780, "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=1 "
     "tab=5 r32=0 cbv=0/0"},
};

constexpr uint32_t kUiThread = 67192;
constexpr uint32_t kWorkers[] = {29116, 63464, 4780, 59780, 62904, 66476, 59904, 35424, 52924, 59788, 62112, 12172, 57200};

// Which resource each letter is (S and X may be one, as any two of the scene's: the log cannot say).
struct Ids {
    uint64_t x = 0x1000, s = 0x2000, m = 0x3000, d = 0x4000, c = 0x5000, b = 0x6000, u = 0x7000;
    uint64_t Of(char who) const {
        switch (who) {
            case 'M': return m;
            case 'D': return d;
            case 'S': case 's': return s;
            case 'U': return u;
            case 'C': return c;
            default: return b;
        }
    }
};

struct Tally {
    int ui = 0;     // binds of the UI target that would go to our texture
    int uiAll = 0;  // of so many
    int scene = 0;  // binds of any other target that would: must stay 0
};

struct Parsed {
    Row row;
    nsprobe::Pass pass;
};
std::vector<Parsed> Parse(const std::vector<Row>& rows) {
    std::vector<Parsed> out;
    for (const Row& r : rows) {
        Parsed p{r, {}};
        if (ParsePassLine(r.line, &p.pass)) out.push_back(p);
        else Check(false, r.line);
    }
    return out;
}

void Bind(UiJudge& j, uint64_t id, bool depth, uint32_t thread, uint64_t ui, Tally* t, uint32_t draws = 0) {
    int slot = -1;
    const bool redirect = j.Bind(&id, 1, depth, thread, &slot);
    for (uint32_t i = 0; i < draws; ++i) j.Draw(slot);
    if (id == ui) ++t->uiAll;
    if (redirect) ++(id == ui ? t->ui : t->scene);
}

// One pass's calls, as the game made them.
void Play(UiJudge& j, const Parsed& p, const Ids& ids, Tally* t) {
    const uint32_t thread = p.row.thread;
    if (p.row.who == 'G') {
        const uint64_t five[5] = {0x9000, ids.x, 0x9001, 0x9002, 0x9003};
        if (j.Bind(five, 5, p.pass.hasDs, thread)) ++t->scene;
    } else {
        Bind(j, ids.Of(p.row.who), p.pass.hasDs, thread, ids.u, t, p.pass.AllDraws());
    }
    for (int i = 0; i < p.pass.clearCount; ++i) {
        const nsprobe::Clear& c = p.pass.clears[i];
        if (c.depth || c.target.format != 28 || c.target.width != 2560) continue;
        const uint64_t id = p.row.who == 'G' ? ids.x : p.row.who == 'T' ? ids.s : ids.Of(p.row.who);
        j.Clear(id, IsUiClear(c.target, c.color, 0, 2560, 1440));
    }
}

// A frame: the recorded passes, the scene's resting binds (`rest`, on the workers' threads) before the UI's part,
// and the UI's lists that only bind it (`lists`).
void Frame(UiJudge& j, const std::vector<Parsed>& rows, const Ids& ids, Tally* t, int rest, int lists) {
    bool rested = false;
    for (const Parsed& p : rows) {
        if (p.row.who == 'U' && !rested) {
            rested = true;
            for (int i = 0; i < lists; ++i) Bind(j, ids.u, true, kUiThread, ids.u, t);
        }
        if (p.row.who == 's')  // the tone map ends the scene: its lists rested on S all along
            for (int i = 0; i < rest; ++i) Bind(j, ids.s, true, kWorkers[i % 13], ids.u, t);
        Play(j, p, ids, t);
    }
}

std::string Events(UiJudge& j) {
    std::string s;
    UiJudge::Event e;
    char text[64];
    while (j.Take(&e)) {
        static constexpr const char* kKind[] = {"learned", "lost", "refused", "two"};
        std::snprintf(text, sizeof(text), "%s %llx (%u); ", kKind[e.kind], static_cast<unsigned long long>(e.id), e.why);
        s += text;
    }
    return s;
}

}  // namespace

int main() {
    const std::vector<Parsed> title = Parse(kTitle), menu = Parse(kMenu), play = Parse(kPlay);
    const Ids ids;

    // ---- What the old rule took: the clear says nothing on its own ----
    {
        int x = 0, s = 0, u = 0;
        for (const auto* rows : {&title, &play})
            for (const Parsed& p : *rows)
                for (int i = 0; i < p.pass.clearCount; ++i)
                    if (!p.pass.clears[i].depth && IsUiClear(p.pass.clears[i].target, p.pass.clears[i].color, 0, 2560, 1440))
                        ++(p.row.who == 'G' ? x : p.row.who == 'T' ? s : u);
        Check(x == 1 && s == 1 && u == 2,
              "the recorded UI clear (RGBA8, the output's size, 0,0,0,1) is also the G-buffer's second target's in play and "
              "the scene image's at the title: the rule of runs 53 to 55 learned both");
    }

    // ---- Runs 53 to 55: the title, a menu, then a mission ----
    {
        UiJudge j;
        Tally t;
        for (int f = 0; f < 20; ++f) {
            Frame(j, title, ids, &t, 0, 8);
            j.EndFrame();
        }
        Check(j.Ui() == 0 && t.ui == 0, "title: nothing is taken in the first 20 frames");
        for (int f = 0; f < 40; ++f) {
            Frame(j, title, ids, &t, 0, 8);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u, "title: the UI target is learned (one of the two targets with the UI's clear)");
        Check(t.scene == 0 && t.ui > 0, "title: its binds are redirected; the scene image, cleared the same way, never");
        Check(Events(j).find("learned 7000") != std::string::npos, "title: said so");

        t = Tally{};
        for (int f = 0; f < 60; ++f) {
            Frame(j, menu, ids, &t, 0, 14);
            j.EndFrame();
        }
        Check(t.ui == t.uiAll && t.scene == 0 && j.Ui() == ids.u, "menu: every UI bind, and only those");

        t = Tally{};
        for (int f = 0; f < 600; ++f) {
            Frame(j, play, ids, &t, 75, 11);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u, "in play: still the UI target");
        Check(t.scene == 0,
              "in play, THE FAILURE: the scene's final image (the UI's format, size and clear, learned at the title before) "
              "is never redirected: not its 75 resting binds, not the tone map's write");
        Check(t.ui == t.uiAll && t.uiAll == 600 * 21, "in play: every one of the UI's 21 binds a frame is");
        const std::string said = Events(j);
        Check(said.find("refused 2000") != std::string::npos && said.find("refused 1000") != std::string::npos,
              "in play: both scene targets are named in the log, with why");
        UiJudge::Count c[UiJudge::kMost];
        uint64_t frames = 0;
        const int n = j.Counts(c, UiJudge::kMost, &frames);
        bool uiLine = false, sLine = false, xLine = false;
        for (int i = 0; i < n; ++i) {
            const double f = static_cast<double>(frames);
            std::printf("      %llx: clears %.2f binds %.2f noDepth %.2f many %.2f draws %.1f threads %u: %s\n",
                        static_cast<unsigned long long>(c[i].id), c[i].clears / f, c[i].binds / f, c[i].noDepth / f,
                        c[i].many / f, c[i].draws / f, c[i].threads, c[i].ui ? "the UI" : FaultText(c[i].against).c_str());
            if (c[i].id == ids.u) uiLine = c[i].ui && !c[i].against && !c[i].noDepth && !c[i].many && c[i].threads == 2;
            if (c[i].id == ids.s) sLine = !c[i].ui && (c[i].against & kFaultNoDepth) && (c[i].against & kFaultManyThreads);
            if (c[i].id == ids.x) xLine = !c[i].ui && (c[i].against & kFaultManyTargets);
        }
        Check(uiLine, "the counts of the UI target: nothing against, 2 threads");
        Check(sLine, "of the scene's image: written with no depth, bound by many threads");
        Check(xLine, "of the G-buffer's target: one of several");

        // The pause menu: no scene; U as before.
        t = Tally{};
        std::vector<Parsed> pause;
        for (const Parsed& p : play)
            if (p.row.who == 'U' || p.row.who == 'C' || p.row.who == 'B') pause.push_back(p);
        for (int f = 0; f < 300; ++f) {
            Frame(j, pause, ids, &t, 0, 11);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u && t.scene == 0 && t.ui == t.uiAll, "the pause menu: the same UI target, all of it");
        for (int f = 0; f < 60; ++f) {
            Frame(j, play, ids, &t, 75, 11);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u && t.scene == 0, "and back in play");
    }

    // ---- Whichever of the scene's targets are one resource ----
    {
        // X, S, M, D and C each one of five resources: every way of sharing them (3125), from the title into play.
        int wrong = 0, learned = 0, all = 0;
        for (int k = 0; k < 3125; ++k) {
            Ids a;
            uint64_t* part[5] = {&a.x, &a.s, &a.m, &a.d, &a.c};
            for (int i = 0, v = k; i < 5; ++i, v /= 5) *part[i] = 0x1000ull * static_cast<uint64_t>(v % 5 + 1);
            UiJudge j;
            Tally t;
            for (int f = 0; f < 40; ++f) {
                Frame(j, title, a, &t, 0, 4);
                j.EndFrame();
            }
            for (int f = 0; f < 40; ++f) {
                Frame(j, play, a, &t, 20, 4);
                j.EndFrame();
            }
            ++all;
            wrong += t.scene != 0;
            learned += j.Ui() == a.u;
        }
        std::printf("      %d ways: %d redirected a scene bind, %d know the UI target\n", all, wrong, learned);
        Check(wrong == 0, "however the scene's targets share their resources, none of their binds is redirected");
        Check(learned == all, "and the UI target is known in every case");
    }

    // ---- Learned by mistake: the first scene pass ends it, and is not redirected itself ----
    {
        // A scene image that looked exactly like the UI's for a while (no scene drawn, one thread drawing into it).
        UiJudge j;
        const uint64_t s = 0x2000;
        Tally t;
        auto quiet = [&] {
            j.Clear(s, true);
            for (int i = 0; i < 8; ++i) Bind(j, s, true, kUiThread, s, &t, 3);
            j.EndFrame();
        };
        for (int f = 0; f < 40; ++f) quiet();
        Check(j.Ui() == s, "a scene image with all of the UI's habits is taken (it must be, to test the way out)");
        Events(j);
        const uint64_t five[5] = {0x9000, s, 0x9001, 0x9002, 0x9003};
        Check(!j.Bind(five, 5, true, 1) && j.Ui() == 0, "one bind among several targets: let go inside that call");
        for (int f = 0; f < 590; ++f) quiet();
        Check(j.Ui() == 0, "and not taken again for the next 590 clean frames");
        for (int f = 0; f < 40; ++f) quiet();
        Check(j.Ui() == s, "after 600 clean ones it may be");
        Check(!j.Bind(&s, 1, false, kUiThread) && j.Ui() == 0, "a bind with no depth: not redirected, let go at once");
        Check(!j.Bind(&s, 1, true, kUiThread), "nor is any bind after it, in the same frame");
        j.EndFrame();
        Check(Events(j).find("lost 2000 (2)") != std::string::npos, "the log says why (no depth-stencil)");
        for (int f = 0; f < 700; ++f) quiet();
        for (uint32_t th = 1; th <= 4; ++th) j.Bind(&s, 1, true, th);
        Check(j.Ui() == s, "5 recording threads in a window: still");
        Check(!j.Bind(&s, 1, true, 5) && j.Ui() == 0, "the 6th: let go");
        for (int f = 0; f < 700; ++f) quiet();
        Check(j.Ui() == s && !j.Clear(s, false) && j.Ui() == 0, "cleared to another colour: let go");
        for (int f = 0; f < 700; ++f) quiet();
        int binds = 0;
        while (j.Ui() == s && binds < 5000) j.Bind(&s, 1, true, kUiThread), ++binds;
        std::printf("      let go after %d binds in a window\n", binds);
        Check(j.Ui() == 0 && binds <= 640, "tens of binds a frame: let go");
        for (int f = 0; f < 700; ++f) quiet();
        for (int f = 0; f < 10; ++f) {
            j.Clear(s, true);
            quiet();
        }
        Check(j.Ui() == 0, "two clears a frame: let go");
    }

    // ---- When unsure: nothing ----
    {
        UiJudge j;
        for (int f = 0; f < 200; ++f) {
            const uint64_t id = f % 2 ? 0xA : 0xB;
            j.Clear(id, true);
            int slot = -1;
            j.Bind(&id, 1, true, 1, &slot);
            for (int d = 0; d < 9; ++d) j.Draw(slot);
            j.EndFrame();
        }
        Check(j.Ui() == 0, "two targets in turn (double-buffered): neither is cleared once a frame: none taken");
    }
    {
        UiJudge j;
        bool never = true;
        for (int f = 0; f < 200; ++f) {
            for (uint64_t id : {0xAull, 0xBull}) {
                j.Clear(id, true);
                int slot = -1;
                j.Bind(&id, 1, true, 1, &slot);
                for (int d = 0; d < 9; ++d) j.Draw(slot);
            }
            j.EndFrame();
            never &= j.Ui() == 0;
        }
        Check(never, "two targets that both look like the UI's: none taken, ever");
        Check(Events(j) == "two 0 (128); ", "said once");
    }
    {
        UiJudge j;
        for (int f = 0; f < 200; ++f) {
            const uint64_t id = 0xA;
            j.Clear(id, true);
            j.Bind(&id, 1, true, 1);
            j.EndFrame();
        }
        Check(j.Ui() == 0, "cleared and bound but never drawn into: not taken");
        const uint64_t zero = 0;
        Check(!j.Bind(&zero, 1, true, 1) && !j.Clear(0, true) && !j.Bind(nullptr, 0, true, 1), "an unknown target: nothing");
    }

    // ---- Frames recorded ahead of the Present ----
    {
        // Half of each frame's passes are recorded before the Present of the frame before it.
        UiJudge j;
        Tally t;
        const size_t half = play.size() / 2;
        std::vector<Parsed> late(play.begin(), play.begin() + static_cast<ptrdiff_t>(half));
        std::vector<Parsed> early(play.begin() + static_cast<ptrdiff_t>(half), play.end());
        for (int f = 0; f < 400; ++f) {
            Frame(j, late, ids, &t, 75, 6);
            if (f % 3) Frame(j, early, ids, &t, 0, 5);
            j.EndFrame();
            if (!(f % 3)) Frame(j, early, ids, &t, 0, 5);  // this frame's rest comes after the Present
        }
        Check(j.Ui() == ids.u && t.scene == 0, "lists recorded ahead of the Present: the same answer");
    }

    // ---- The UI target made again (a load, another size) ----
    {
        UiJudge j;
        Tally t;
        for (int f = 0; f < 60; ++f) {
            Frame(j, title, ids, &t, 0, 8);
            j.EndFrame();
        }
        Ids other = ids;
        other.u = 0x7100;
        Events(j);
        int until = 0;
        while (j.Ui() != other.u && until < 200) {
            Frame(j, title, other, &t, 0, 8);
            j.EndFrame();
            ++until;
        }
        std::printf("      the new one after %d frames: %s\n", until, Events(j).c_str());
        Check(until <= 50 && t.scene == 0, "a new UI target is learned within 50 frames, the old one let go");
        // The HUD hidden: cleared, nothing drawn.
        for (int f = 0; f < 200; ++f) {
            j.Clear(other.u, true);
            Bind(j, other.u, true, kUiThread, other.u, &t);
            j.EndFrame();
        }
        Check(j.Ui() == other.u, "a HUD that draws nothing for a while: still the UI target");
        j.Reset();
        Check(j.Ui() == 0, "Reset: nothing is known");
        for (int f = 0; f < 60; ++f) {
            Frame(j, title, ids, &t, 0, 8);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u, "and it is learned again");
        // More candidates than places: the ones cleared longest ago go, never the UI target.
        for (uint64_t k = 0; k < 40; ++k) {
            j.Clear(0x8000 + k, true);
            Frame(j, title, ids, &t, 0, 8);
            j.EndFrame();
        }
        Check(j.Ui() == ids.u, "40 passing candidates: the UI target keeps its place");
    }

    // ---- Recorded on many threads at once ----
    {
        UiJudge j;
        std::atomic<bool> stop{false};
        std::atomic<int> scene{0};
        std::vector<std::thread> workers;
        for (uint32_t w = 0; w < 6; ++w) {
            workers.emplace_back([&, w] {
                const uint64_t s = ids.s, five[5] = {0x9000, ids.x, 0x9001, 0x9002, 0x9003};
                while (!stop.load()) {
                    j.Clear(ids.x, true);
                    if (j.Bind(five, 5, true, 100 + w)) ++scene;
                    if (j.Bind(&s, 1, false, 100 + w)) ++scene;
                    j.Clear(ids.s, true);
                    if (j.Bind(&s, 1, true, 100 + w) && j.Ui() == s) ++scene;
                }
            });
        }
        Tally t;
        for (int f = 0; f < 3000; ++f) {
            j.Clear(ids.u, true);
            for (int i = 0; i < 12; ++i) Bind(j, ids.u, true, kUiThread, ids.u, &t, 2);
            j.EndFrame();
        }
        stop = true;
        for (std::thread& w : workers) w.join();
        Check(j.Ui() == ids.u && scene.load() == 0, "6 threads of scene binds against one of the UI's: only the UI's go");
    }

    std::printf("ui_judge_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
