// What one frame does, told from its lists' notes (src/nstereo/FrameStory.h): a made-up frame in the order run 10's probe saw
// (docs/NATIVE-STEREO-RESEARCH.md): the scene, the motion vectors, the TAA's four passes, the exposure, the tone map, the HUD;
// the states; and which textures take turns. Run: build\bin\frame_story_selftest.exe
#include <cstdio>
#include <string>
#include <vector>

#include "nstereo/FrameStory.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
constexpr uint32_t kW = 2560, kH = 1440;
enum Id : uint64_t { kScene = 1, kDepth, kVelocity, kHist0, kHist1, kMv0, kMv1, kSten0, kSten1, kLum, kLdr, kHud, kHudDepth, kFog0, kFog1, kShadow };

PassNote Pass(std::vector<std::pair<uint64_t, int>> colours, uint32_t w = kW, uint32_t h = kH, uint64_t depth = 0, bool ui = false) {
    PassNote p;
    for (const auto& [id, f] : colours) {
        p.colour[p.count] = id;
        p.format[p.count++] = f;
    }
    p.w = w;
    p.h = h;
    p.depth = depth;
    p.ui = ui;
    return p;
}
std::vector<ListNotes> Frame(int n) {
    const bool odd = n & 1;
    std::vector<ListNotes> l(4);
    l[0].passes = {Pass({}, 4096, 4096, kShadow), Pass({{kScene, kFmtR11g11b10f}}, kW, kH, kDepth), Pass({{kScene, kFmtR11g11b10f}}, kW, kH, kDepth)};
    l[0].transitions = {{kDepth, 0xFFFFFFFFu, 0x20 | 0x80, 0x10}, {kFog0 + (odd ? 1u : 0u), 0xFFFFFFFFu, 0x40, 0x8}};
    l[1].passes = {Pass({{kVelocity, kFmtRg16f}}), Pass({{kVelocity, kFmtRg16f}}, kW, kH, kDepth)};
    l[1].transitions = {{kDepth, 0xFFFFFFFFu, 0x10, 0x20 | 0x80}};
    const uint64_t hist = odd ? kHist1 : kHist0;
    l[2].passes = {Pass({{odd ? kSten1 : kSten0, kFmtR8Uint}, {odd ? kMv1 : kMv0, kFmtRg16f}}), Pass({{hist, kFmtR11g11b10f}}),
                   Pass({{kScene, kFmtR11g11b10f}}), Pass({{kLum, kFmtRg32f}}, 64, 64), Pass({{kLum, kFmtRg32f}}, 1, 1), Pass({{kLdr, kFmtRgb10a2}})};
    l[2].transitions = {{hist, 0xFFFFFFFFu, 0x80, 0x4}, {hist, 0xFFFFFFFFu, 0x4, 0x80}};
    l[3].passes = {Pass({{kHud, kFmtRgba8}}, kW, kH, kHudDepth, true), Pass({{kHud, kFmtRgba8}}, kW, kH, kHudDepth, true)};
    return l;
}
std::vector<const ListNotes*> Pointers(const std::vector<ListNotes>& l) {
    std::vector<const ListNotes*> p;
    for (const ListNotes& n : l) p.push_back(&n);
    return p;
}
}  // namespace

int main() {
    const std::vector<ListNotes> f = Frame(0);
    const FrameStory s = TellFrame(Pointers(f), kW, kH);
    Check(s.passes.size() == 13 && s.passes[s.lastScene].list == 2 && s.passes[s.lastScene].pass.colour[0] == kLdr, "the last pass into the scene");
    Check(s.firstUi == 11 && s.passes[s.firstUi].list == 3, "the first of the HUD");
    Check(s.depth == kDepth, "the scene's depth: the one the scene's passes bind, not the shadow map's or the HUD's");
    Check(s.velocity == 3 && s.velocityPasses == 2, "the motion vectors: found, two passes");
    Check(s.passes[s.taaPrepare].pass.count == 2 && s.taaResolve == s.taaPrepare + 1 && s.taaBack == s.taaPrepare + 2 && s.history == kHist0,
          "the game's TAA: its three passes and the history it wrote");
    Check(s.exposure == 9 && s.toneMap == 10, "the exposure's one pixel and the tone map after it");
    bool states = false;
    for (const StoryTarget& t : s.targets)
        if (t.id == kHist0) states = t.stateKnown && t.begin == 0x80 && t.end == 0x80 && t.passes == 1;
    Check(states, "a target's states at the frame's start and end");
    uint32_t begin = 0, end = 0;
    Check(LastBefore(Pointers(f), kDepth, &begin, &end) && begin == (0x20 | 0x80) && end == (0x20 | 0x80) && !LastBefore(Pointers(f), kHud, &begin, &end),
          "the depth's; one without transitions: not known");
    Check(TellFrame({}, kW, kH).lastScene == -1 && TellFrame(Pointers(f), 1920, 1080).depth == 0, "no lists; another screen: nothing told");

    TurnTaking t;
    for (int n = 0; n < TurnTaking::kWindow - 1; ++n) t.Frame(Pointers(Frame(n)));
    Check(t.Turns().empty(), "too few frames to say who takes turns");
    for (int n = TurnTaking::kWindow - 1; n < 40; ++n) t.Frame(Pointers(Frame(n)));
    const auto turns = t.Turns();
    std::vector<uint64_t> ids;
    int compute = 0;
    for (const auto& x : turns) {
        ids.push_back(x.id);
        compute += (x.kinds & TurnTaking::kUav) != 0;
    }
    Check(ids == std::vector<uint64_t>{kHist0, kHist1, kMv0, kMv1, kSten0, kSten1, kFog0, kFog1} && compute == 2, "those that take turns: the TAA's three pairs and the fog's");
    t.Clear();
    Check(t.Turns().empty(), "cleared");
    Check(StateName(0) == "COMMON" && StateName(0xA0) == "DEPTH_READ+PIXEL" && StateName(0x1001) == "0x1001" && FormatName(34) == "RG16F" && FormatName(99) == "format 99", "names");
    std::printf(g_failures ? "FAILED (%d failure(s))\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
