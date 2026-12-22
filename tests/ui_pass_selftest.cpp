// The VR UI's pass classifier and switch words (src/ui/UiPass.h). Run:
//   build\bin\ui_pass_selftest.exe
// The pass lines are verbatim from the native-stereo probe's run6 log
// (D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log): burst 1 frame 0 (the title) and burst 3 frame 0
// (a mission), from the last post-process pass to the back buffer.
#include <cstdio>
#include <string>
#include <vector>

#include "ui/UiPass.h"

using namespace rv;
using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::vector<nsprobe::Pass> Parse(const std::vector<const char*>& lines) {
    std::vector<nsprobe::Pass> out;
    for (const char* l : lines) {
        nsprobe::Pass p;
        if (ParsePassLine(l, &p)) out.push_back(p);
        else std::printf("      (not parsed: %s)\n", l);
    }
    return out;
}

// run6, burst 3 (a mission), frame 0: post's last passes, the UI, the composite and the back buffer.
const std::vector<const char*> kMission = {
    "p58 rt=[R11G11B10F 1280x720] ds=- vp=0,0 1280x720 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=8 tab=4 r32=0 cbv=0/0",
    "p59 rt=[RGB10A2 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=8 tab=5 r32=0 cbv=0/0",
    "p60 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1 draws=1+0i inst=1 disp=0 ind=0 bar=2 tab=1 r32=0 cbv=0/0",
    "p0 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 ind=0 bar=8 tab=0 "
    "r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1]",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=3+37i inst=40 disp=0 ind=0 bar=4 tab=80 "
    "r32=0 cbv=24/82",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+14i inst=15 disp=0 ind=0 bar=0 tab=30 "
    "r32=0 cbv=24/32",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=1+24i inst=25 disp=0 ind=0 bar=0 tab=50 "
    "r32=0 cbv=24/52",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 ind=0 bar=0 tab=2 "
    "r32=0 cbv=2/4",
    "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=10 tab=3 r32=0 cbv=0/0",
    "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=1 tab=5 r32=0 cbv=0/0",
};

// Earlier in the same frame: scene passes that must never be taken for the UI.
const std::vector<const char*> kScene = {
    "p0* rt=[RGB10A2 2560x1440, RGBA8 2560x1440, RGBA8_SRGB 2560x1440, RG8 2560x1440, RGBA16F 2560x1440] "
    "ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+45i inst=45 disp=0 ind=0 bar=22 tab=0 r32=0 cbv=0/0 "
    "clr=[ds D32S8 2560x1440 d=0 s=0 f=3]",
    "p5* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1+ draws=2+0i inst=2 disp=0 ind=0 bar=18 tab=0 "
    "r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 1,1,1,1]",
    "p7 rt=[RGBA16F 1280x720] ds=- vp=0,0 1280x720 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=34 tab=0 r32=0 cbv=0/0",
    "p0* rt=[RGBA16F 1280x720, RGBA16F 1280x720] ds=D32S8 1280x720 vp=0,0 1280x720 z0..1+ draws=1+0i inst=1 disp=0 "
    "ind=0 bar=16 tab=0 r32=0 cbv=0/0 clr=[rt RGBA16F 1280x720 0,0,0,1; rt RGBA16F 1280x720 0,0,0,1]",
};

// run6, burst 1 (the title), frame 0: every pass with work.
const std::vector<const char*> kTitle = {
    "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 ind=0 bar=8 tab=0 r32=0 cbv=0/0 "
    "clr=[rt RGBA8 2560x1440 0,0,0,1; ds D32S8 2560x1440 d=0 s=0 f=1]",
    "p0 rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+0i inst=0 disp=0 ind=0 bar=8 tab=0 "
    "r32=0 cbv=0/0 clr=[rt RGBA8 2560x1440 0,0,0,1]",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 ind=0 bar=0 tab=2 "
    "r32=0 cbv=2/4",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+3i inst=3 disp=0 ind=0 bar=0 tab=6 "
    "r32=0 cbv=6/8",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=2+9i inst=11 disp=0 ind=0 bar=0 tab=22 "
    "r32=0 cbv=22/24",
    "p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=0,0 2560x1440 z0..1 draws=0+1i inst=1 disp=0 ind=0 bar=0 tab=2 "
    "r32=0 cbv=2/4",
    "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=10 tab=3 r32=0 cbv=0/0",
    "p0 rt=[RGBA8 2560x1440] ds=- vp=0,0 2560x1440 z0..1+ draws=1+0i inst=1 disp=0 ind=0 bar=1 tab=5 r32=0 cbv=0/0",
};

}  // namespace

int main() {
    // ---- Reading the probe's lines back ----
    {
        nsprobe::Pass p;
        Check(ParsePassLine(kMission[3], &p), "a pass line parses");
        Check(p.rtCount == 1 && p.rt[0].known && p.rt[0].format == 28 && p.rt[0].width == 2560 && p.rt[0].height == 1440,
              "its render target: RGBA8 2560x1440");
        Check(p.hasDs && p.ds.format == 20 && p.ds.width == 2560, "its depth: D32S8 2560x1440");
        Check(p.clearCount == 1 && !p.clears[0].depth && p.clears[0].color[3] == 1.0f && p.clears[0].color[0] == 0.0f,
              "its clear: the target to 0,0,0,1");
        Check(ParsePassLine(kMission[4], &p) && p.draws == 3 && p.indexedDraws == 37 && p.AllDraws() == 40,
              "draws=3+37i: 3 draws and 37 indexed");
        Check(ParsePassLine(kMission[2], &p) && !p.hasDs, "ds=- : no depth");
        Check(ParsePassLine(kScene[0], &p) && p.rtCount == 5 && p.rt[4].format == 10, "the G-buffer's 5 targets");
        Check(ParsePassLine(kScene[3], &p) && p.clearCount == 2 && p.clears[1].target.width == 1280, "two clears");
        Check(ParsePassLine(kTitle[0], &p) && p.clearCount == 2 && p.clears[1].depth, "an RT and a DS clear");
        Check(!ParsePassLine("  ecl #12 frame 0 q=0000000056997090 DIRECT", &p), "not a pass line");
        // Round trip with the probe's own writer.
        ParsePassLine(kMission[4], &p);
        const std::string again = nsprobe::PassLine(p);
        nsprobe::Pass q;
        Check(ParsePassLine(again, &q) && q.AllDraws() == p.AllDraws() && q.rt[0].format == p.rt[0].format &&
                  q.hasDs == p.hasDs,
              "PassLine -> ParsePassLine keeps the targets and draws");
    }

    // ---- The UI clear ----
    {
        nsprobe::Target rgba8{true, 28, 2560, 1440, 0x1000};
        const float black1[4] = {0, 0, 0, 1};
        const float white[4] = {1, 1, 1, 1};
        const float black0[4] = {0, 0, 0, 0};
        Check(IsUiClear(rgba8, black1, 0, 2560, 1440), "RGBA8 at the output size to 0,0,0,1: the UI clear");
        Check(!IsUiClear(rgba8, white, 0, 2560, 1440), "to 1,1,1,1 (a mask): not");
        Check(!IsUiClear(rgba8, black0, 0, 2560, 1440), "to 0,0,0,0: not");
        Check(!IsUiClear(rgba8, black1, 1, 2560, 1440), "a clear of a rectangle: not");
        Check(!IsUiClear(rgba8, black1, 0, 0, 0), "the output size not known yet: not");
        nsprobe::Target bloom{true, 10, 1280, 720, 0x2000};
        Check(!IsUiClear(bloom, black1, 0, 2560, 1440), "RGBA16F 1280x720 to 0,0,0,1 (the bloom): not");
        nsprobe::Target srgb{true, 29, 2560, 1440, 0x3000};
        nsprobe::Target bgra{true, 87, 2560, 1440, 0x4000};
        Check(IsUiClear(srgb, black1, 0, 2560, 1440) && IsUiClear(bgra, black1, 0, 2560, 1440),
              "the RGBA8 family (an sRGB view, BGRA8) too");
        nsprobe::Target unknown{};
        Check(!IsUiClear(unknown, black1, 0, 2560, 1440), "a target never seen made: not");
        nsprobe::Target hdr{true, 24, 2560, 1440, 0x5000};
        Check(!IsUiClear(hdr, black1, 0, 2560, 1440), "RGB10A2 (the scene's own) : not");
    }

    // ---- Learned targets, live passes and binds by id ----
    {
        UiTargets t;
        Check(!t.Has(0) && !t.Learn(0), "id 0 is never a target");
        Check(t.Learn(0xA) && !t.Learn(0xA) && t.Has(0xA), "learned once, sticky");
        nsprobe::Pass p;
        ParsePassLine(kMission[4], &p);
        p.rt[0].id = 0xA;
        Check(IsUiPass(p, t), "a pass into the learned target: UI");
        p.rt[0].id = 0xB;
        Check(!IsUiPass(p, t), "the same shape into another resource: not UI (by id, never by shape when live)");
        Check(RedirectBind(1, 0xA, t), "one target, the UI's: redirected");
        Check(!RedirectBind(2, 0xA, t), "two targets: never");
        Check(!RedirectBind(1, 0xB, t), "another resource: never");
        for (uint64_t id = 1; id <= 6; ++id) t.Learn(0x100 + id);
        Check(t.count == UiTargets::kMost && t.Has(0x106) && !t.Has(0xA), "at most 4; the oldest goes");
    }

    // ---- The frame's split from recorded passes ----
    {
        std::vector<nsprobe::Pass> frame = Parse(kScene);
        const std::vector<nsprobe::Pass> tail = Parse(kMission);
        frame.insert(frame.end(), tail.begin(), tail.end());
        int clear = -2, composite = -2;
        const std::vector<int> ui = SplitFrame(frame, 2560, 1440, &clear, &composite);
        const int base = static_cast<int>(kScene.size());
        Check(clear == base + 3, "mission: the UI clear is the pass after post's last (p60)");
        Check(ui.size() == 4 && ui[0] == base + 4 && ui[3] == base + 7, "mission: the 4 lists on the UI thread are the UI");
        Check(composite == base + 8, "mission: the composite is the first output-size pass with no depth after them");
        bool scene = false;
        for (int i : ui) scene |= i < base + 3;
        Check(!scene, "mission: no scene pass (G-buffer, the white-cleared mask, the bloom) is UI");
        Check(SplitFrame(frame, 1920, 1080).empty(), "another output size: nothing");
    }
    {
        int clear = -2, composite = -2;
        const std::vector<nsprobe::Pass> title = Parse(kTitle);
        const std::vector<int> ui = SplitFrame(title, 2560, 1440, &clear, &composite);
        Check(clear == 1, "title: the last UI clear (the one with the depth bound) starts it");
        Check(ui.size() == 4 && ui[0] == 2 && ui[3] == 5, "title: the 4 UI passes");
        Check(composite == 6, "title: then the composite");
    }

    // ---- The switch's words ----
    {
        Check(ParseConfig("", false).mode == Mode::Off, "no file: off");
        Check(ParseConfig("", true).mode == Mode::Watch, "an empty file: watch (find and log, change nothing)");
        Check(ParseConfig("ON\r\n", true).mode == Mode::On, "on, any case");
        const Config c = ParseConfig("on coverage size 50 distance 2", true);
        Check(c.mode == Mode::On && c.alpha == AlphaMode::Coverage && c.widthDeg == 50.0f && c.distanceM == 2.0f,
              "on, coverage, size 50, distance 2");
        const Config bad = ParseConfig("on size 500 distance 0.1 wibble", true);
        Check(bad.widthDeg == 0.0f && bad.distanceM == 0.0f && bad.mode == Mode::On, "out-of-range numbers are ignored");
        Check(ParseConfig("watch\non\noff", true).mode == Mode::Off, "the last mode word wins");
        Check(ParseConfig("on", true).alpha == AlphaMode::Transmittance, "the alpha is transmittance by default");
    }

    // ---- Who calls the split (docs/VR-UI.md 5) ----
    {
        const HookPlan native = PlanHooks(/*probeOn=*/true, /*nativeArmed=*/true);
        Check(native.viaMirror && !native.ownLists && !native.ownDevice,
              "native stereo: the list mirror's detours run the split (before they record), the probe's the RTVs; no "
              "hooks of our own");
        const HookPlan probe = PlanHooks(true, false);
        Check(!probe.viaMirror && probe.ownLists && !probe.ownDevice,
              "the probe alone: our own list hooks (outermost, over the probe's), the probe's the RTVs");
        const HookPlan none = PlanHooks(false, false);
        Check(!none.viaMirror && none.ownLists && none.ownDevice, "neither: our own hooks for all three methods");
        const HookPlan odd = PlanHooks(false, true);
        Check(!odd.viaMirror && odd.ownLists && odd.ownDevice,
              "native armed without the probe (no mirror can be hooked): our own hooks, never none");
        bool everyCaseHooked = true;
        for (int p = 0; p < 2; ++p)
            for (int n = 0; n < 2; ++n) {
                const HookPlan h = PlanHooks(p != 0, n != 0);
                everyCaseHooked &= (h.viaMirror != h.ownLists) && (h.ownDevice != (p != 0));
            }
        Check(everyCaseHooked, "every case: exactly one caller for the list methods and one for the RTVs");
    }

    // ---- When the split runs (xr/XrUi.h Frame's `split`) ----
    {
        Check(SplitWanted(false, false), "M1's screen alone: always split (the screen without its HUD, the HUD quad)");
        Check(SplitWanted(true, true), "native stereo, the eyes show the game: split (both eyes UI-free, the HUD quad)");
        Check(!SplitWanted(true, false),
              "native stereo, no eye pairs (a menu, the garage, a load): no split, the theater screen keeps its HUD");
    }

    std::printf("ui_pass_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
