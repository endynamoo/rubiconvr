// M2 P3: rubiconvr_stereo.txt, parsed (src/camwrite/StereoConfig.h). Run: build\bin\stereo_config_selftest.exe
#include <cstdio>

#include "camwrite/StereoConfig.h"

using namespace rv::camwrite;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    {
        const StereoParse p = ParseStereoConfig("");
        const StereoConfig& c = p.config;
        Check(p.errors.empty() && c.lag == 2 && !c.check && c.aspect && c.scale == 1 && c.position && c.ipd == 1 &&
                  c.fovScale == 1 && c.marginDeg == 0 && c.windowMs == 0 && c.gameSettings.empty(),
              "an empty file: all defaults (lag 2, aspect on, check off)");
    }
    {
        const StereoParse p = ParseStereoConfig(
            "# the first stereo test\r\nlag 1\r\ncheck\r\naspect off\r\nscale 2.5\r\nposition off\r\nipd 0\r\n"
            "fovscale 1.1\r\nmargin 3\r\nwindow 4\r\ngamesetting Antialiasing OFF   # TAA\r\n"
            "GAMESETTING MotionBlur OFF\r\n");
        const StereoConfig& c = p.config;
        Check(p.errors.empty(), "every setting understood (CRLF, comments, any case for the word)");
        Check(c.lag == 1 && c.check && !c.aspect && c.scale == 2.5f && !c.position && c.ipd == 0 &&
                  c.fovScale == 1.1f && c.marginDeg == 3 && c.windowMs == 4,
              "the values");
        Check(c.gameSettings.size() == 2 && c.gameSettings[0].first == "Antialiasing" &&
                  c.gameSettings[0].second == "OFF" && c.gameSettings[1].first == "MotionBlur",
              "two game settings for the launcher, in order");
        Check(p.notes.size() == 11, "a note for each");
    }
    {
        const StereoParse p = ParseStereoConfig("check off\naspect on\n");
        Check(p.errors.empty() && !p.config.check && p.config.aspect, "on/off words");
    }
    {
        const StereoParse p = ParseStereoConfig(
            "lag 5\nlag 1.5\nlag\ncheck maybe\nfovscale 3\nmargin -1\nipd x\ngamesetting <x> 1\n"
            "gamesetting Antialiasing OFF EXTRA\ngamesetting A a<b\nwhat 1\n");
        Check(p.errors.size() == 11, "11 bad lines, each reported");
        Check(p.config.lag == 2 && !p.config.check && p.config.fovScale == 1 && p.config.gameSettings.empty(),
              "bad lines change nothing");
        Check(!p.errors.empty() && p.errors[0].rfind("line 1:", 0) == 0, "errors name their line");
    }
    Check(std::wstring(kStereoFile) == L"rubiconvr_stereo.txt", "the switch file's name");
    {
        const StereoParse p = ParseStereoConfig("replay\n");
        Check(p.errors.empty() && p.config.replay && !p.config.eyes && p.config.patchPos, "native: replay alone");
        const StereoParse q = ParseStereoConfig("eyes\npatchpos off\n");
        Check(q.errors.empty() && q.config.replay && q.config.eyes && !q.config.patchPos, "native: eyes implies replay");
        Check(std::wstring(kNativeFile) == L"rubiconvr_native.txt", "the native file's name");
        const StereoParse b = ParseStereoConfig("eyes\nnopatch invvp pos\nnoskipshadow\nsnap\n");
        Check(b.errors.empty() && b.config.noPatch == ((1u << 4) | (1u << 5)) && b.config.noSkipShadow && b.config.snap,
              "the bisect words: nopatch kinds, noskipshadow, snap");
        const StereoParse cut = ParseStereoConfig("eyes\ncut on\n"), cutN = ParseStereoConfig("cut 0\n"), cutOff = ParseStereoConfig("cut 64\ncut off\n");
        Check(b.config.cutBorder == -1 && cut.errors.empty() && cut.config.cutBorder == kDefaultCutBorder && cutN.errors.empty() &&
                  cutN.config.cutBorder == 0 && cutOff.errors.empty() && cutOff.config.cutBorder == -1,
              "cut: off by default, on with a border, a border of its own, off again");
        Check(!ParseStereoConfig("cut -1\n").errors.empty() &&
                  !ParseStereoConfig("cut 1.5\n").errors.empty() && !ParseStereoConfig("cut 2000\n").errors.empty() &&
                  ParseStereoConfig("cut\n").config.cutBorder == kDefaultCutBorder &&
                  ParseStereoConfig("cut maybe\n").config.cutBorder == -1,
              "cut alone: on; anything else is an error and leaves it off");
        Check(!b.config.gpuTime && ParseStereoConfig("gputime\n").config.gpuTime && !ParseStereoConfig("gputime off\n").config.gpuTime &&
                  !ParseStereoConfig("gputime 3\n").errors.empty(),
              "gputime: off by default, on, off, nothing else");
        Check(!b.config.hudOnce && ParseStereoConfig("hudonce on\n").config.hudOnce && !ParseStereoConfig("hudonce off\n").config.hudOnce &&
                  !ParseStereoConfig("hudonce maybe\n").errors.empty(),
              "hudonce: off by default, on, off, nothing else");
        Check(ParseStereoConfig("nopatch all\n").config.noPatch == ~0u, "nopatch all");
        const StereoParse g = ParseStereoConfig("vp scene\nfit width\n");
        Check(g.errors.empty() && g.config.vpMode == 1 && g.config.fitWidth, "vp scene, fit width");
        Check(ParseStereoConfig("").config.vpMode == 0 && !ParseStereoConfig("").config.fitWidth, "defaults: vp all, fit cover");
        Check(!ParseStereoConfig("vp some\n").errors.empty(), "vp: an unknown mode is an error");
        const StereoParse f = ParseStereoConfig("noprevvp\nvpfrom table cbv\n");
        Check(f.errors.empty() && f.config.noPrevVp && f.config.vpFrom == ((1u << 6) | 1u), "noprevvp, vpfrom origins");
        Check(!ParseStereoConfig("nopatch lights\n").errors.empty(), "an unknown kind is an error");
        const StereoParse k = ParseStereoConfig("eyes\nzeroshift\nnopause\nlists\nskiplists 12 20\n");
        Check(k.errors.empty() && k.config.zeroShift && k.config.noPause && k.config.listTable && k.config.skipFirst == 12 &&
                  k.config.skipLast == 20,
              "run41's kit: zeroshift, nopause, lists, skiplists A B");
        Check(ParseStereoConfig("eyes\nslotmap old\n").config.slotMapOld && !ParseStereoConfig("eyes\nslotmap new\n").config.slotMapOld &&
                  !ParseStereoConfig("eyes\n").config.slotMapOld && !ParseStereoConfig("slotmap\n").errors.empty() &&
                  !ParseStereoConfig("slotmap maybe\n").errors.empty(),
              "slotmap: how the game's descriptors are noted (new by default)");
        Check(ParseStereoConfig("eyes\nunbound\n").config.unbound && !ParseStereoConfig("eyes\nunbound off\n").config.unbound &&
                  !ParseStereoConfig("eyes\n").config.unbound && !ParseStereoConfig("unbound maybe\n").errors.empty(),
              "unbound: the places nothing of the right eye binds (off by default)");
        const StereoParse scan = ParseStereoConfig("eyes\nverifyfast\nslowscan\n");
        Check(scan.errors.empty() && scan.config.verifyFast && scan.config.slowScan && !k.config.verifyFast &&
                  !k.config.slowScan,
              "the scan's words: verifyfast, slowscan (off by default)");
        Check(ParseStereoConfig("eyes\n").config.rest && !ParseStereoConfig("eyes\nrest off\n").config.rest && ParseStereoConfig("rest on\n").config.rest &&
                  !ParseStereoConfig("rest often\n").errors.empty(),
              "the watcher's rest: on by default, `rest off`");
        const StereoParse sp = ParseStereoConfig("eyes\nfastpatch off\n");
        Check(ParseStereoConfig("eyes\n").config.fastPatch && sp.errors.empty() && !sp.config.fastPatch &&
                  ParseStereoConfig("fastpatch on\n").config.fastPatch && !ParseStereoConfig("fastpatch maybe\n").errors.empty(),
              "our own part of the frame: fastpatch, on by default");
        const StereoParse g0 = ParseStereoConfig("eyes\n"), g1 = ParseStereoConfig("eyes\nguard off\n"),
                          g2 = ParseStereoConfig("eyes\nguard log\n"), g3 = ParseStereoConfig("guard off\nguard on\nguard log\n");
        Check(g0.config.guard && !g0.config.guardLog && g1.errors.empty() && !g1.config.guard && g2.errors.empty() &&
                  g2.config.guard && g2.config.guardLog && g3.config.guard && g3.config.guardLog,
              "the camera guard: on by default, `guard off`, `guard log` (it stays on), `guard on`");
        Check(!g0.config.guardByCount && ParseStereoConfig("guard count\n").config.guardByCount && ParseStereoConfig("guard count\n").config.guard,
              "`guard count`: the verdict as it was, the guard stays on");
        Check(!ParseStereoConfig("guard\n").errors.empty() && !ParseStereoConfig("guard maybe\n").errors.empty(),
              "guard: nothing or an unknown word is an error");
        const StereoParse s0 = ParseStereoConfig("eyes\n"),
                          s1 = ParseStereoConfig("eyes\nloadrule old\nstallwatch off\npairhold off\n"),
                          s2 = ParseStereoConfig("loadrule new\nstallwatch on\npairhold 1500\n");
        Check(!s0.config.loadRuleOld && s0.config.stallWatch && s0.config.pairHoldMs == 2000,
              "slow stretches: the new load rule, the stall watch and a 2 s hold by default");
        Check(s1.errors.empty() && s1.config.loadRuleOld && !s1.config.stallWatch && s1.config.pairHoldMs == 0,
              "loadrule old, stallwatch off, pairhold off: as before");
        Check(s2.errors.empty() && !s2.config.loadRuleOld && s2.config.stallWatch && s2.config.pairHoldMs == 1500,
              "and the words for the new ones");
        Check(!ParseStereoConfig("loadrule\n").errors.empty() && !ParseStereoConfig("pairhold 100\n").errors.empty() &&
                  !ParseStereoConfig("pairhold\n").errors.empty() && !ParseStereoConfig("stallwatch maybe\n").errors.empty(),
              "nothing, a hold under 300 ms or an unknown word is an error");
        const StereoParse one = ParseStereoConfig("skiplists 7\n");
        Check(one.errors.empty() && one.config.skipFirst == 7 && one.config.skipLast == 7, "skiplists N: that one list");
        const StereoConfig none = ParseStereoConfig("eyes\n").config;
        Check(!none.zeroShift && !none.noPause && !none.listTable && none.skipFirst == -1, "the kit is off by default");
        Check(!ParseStereoConfig("skiplists 20 12\n").errors.empty() && !ParseStereoConfig("skiplists 1.5\n").errors.empty() &&
                  !ParseStereoConfig("skiplists\n").errors.empty(),
              "skiplists: a backwards range, a fraction or nothing is an error");
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
