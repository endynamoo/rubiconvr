// What the game does with the scene's depth target over a frame (src/nstereo/DepthTrace.h). Run:
//   build\bin\depth_trace_selftest.exe
#include <cstdio>

#include "nstereo/DepthTrace.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    constexpr uint32_t kAll = 0xFFFFFFFFu, kWrite = 0x10, kRead = 0x20, kShader = 0xC0;
    const std::vector<DepthBind> binds = {{0xA, 40, 5}, {0xA, 41, 2}, {0xB, 47, 1}, {0, 48, 1}, {0xA, 44, 1}};
    const std::vector<Transition> moves = {
        {0xA, kAll, kShader, kWrite}, {0xC, kAll, 1, 2}, {0xA, 0, kWrite, kRead}, {0xA, kAll, kRead, kShader}};
    const std::vector<DepthUse> u = TraceDepth(binds, moves);
    Check(u.size() == 2 && u[0].resource == 0xA && u[1].resource == 0xB, "two textures, in the order first bound; none for 0");
    Check(u.size() == 2 && u[0].binds == 3 && u[0].firstList == 40 && u[0].lastList == 44, "the scene's: three binds, its lists");
    Check(u.size() == 2 && u[0].transitions == 3 && u[0].firstBefore == kShader && u[0].lastAfter == kShader && u[0].parts,
          "the scene's states: the first before, the last after, one part alone in between");
    Check(u.size() == 2 && u[1].transitions == 0 && !u[1].parts, "the HUD's never moves");
    Check(SameStory(u, u) && !SameStory(u, TraceDepth(binds, {})), "the same frame twice is the same story; other states are not");
    Check(TraceDepth({}, moves).empty(), "nothing bound: nothing to say");
    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
