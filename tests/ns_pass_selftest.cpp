// M2 P1: the probe's pass summaries and main-pass choice (src/probe/PassSummary.h). Run:
//   build\bin\ns_pass_selftest.exe
#include <dxgiformat.h>

#include <cstdio>
#include <string>
#include <vector>

#include "probe/PassSummary.h"

using namespace rv::nsprobe;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
Target T(int format, uint32_t w, uint32_t h, uint64_t id) {
    Target t;
    t.known = true;
    t.format = format;
    t.width = w;
    t.height = h;
    t.id = id;
    return t;
}
}  // namespace

int main() {
    Check(FormatName(DXGI_FORMAT_R16G16B16A16_FLOAT) == "RGBA16F", "RGBA16F");
    Check(FormatName(DXGI_FORMAT_D32_FLOAT_S8X24_UINT) == "D32S8", "the scene depth (D32S8, format 20)");
    Check(FormatName(DXGI_FORMAT_R8G8B8A8_UNORM) == "RGBA8", "the back buffer's RGBA8 (28)");
    Check(FormatName(DXGI_FORMAT_R11G11B10_FLOAT) == "R11G11B10F", "R11G11B10F");
    Check(FormatName(DXGI_FORMAT_D32_FLOAT) == "D32" && FormatName(DXGI_FORMAT_D16_UNORM) == "D16", "D32, D16");
    Check(FormatName(DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) == "BGRA8_SRGB", "BGRA8_SRGB");
    Check(FormatName(999) == "fmt999", "unknown formats by number");

    Pass shadow;
    shadow.hasDs = true;
    shadow.ds = T(DXGI_FORMAT_D32_FLOAT, 4096, 4096, 1);
    shadow.draws = 900;

    Pass gbuffer;
    gbuffer.rtCount = 2;
    gbuffer.rt[0] = T(DXGI_FORMAT_R16G16B16A16_FLOAT, 1280, 720, 2);
    gbuffer.rt[1] = T(DXGI_FORMAT_R8G8B8A8_UNORM, 1280, 720, 3);
    gbuffer.hasDs = true;
    gbuffer.ds = T(DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 1280, 720, 4);
    gbuffer.indexedDraws = 800;
    gbuffer.hasViewport = true;
    gbuffer.vp[2] = 1280;
    gbuffer.vp[3] = 720;
    gbuffer.vp[5] = 1;
    Clear c;
    c.depth = true;
    c.target = gbuffer.ds;
    c.depthValue = 0;
    c.flags = 3;
    gbuffer.AddClear(c);
    gbuffer.AddCbv(1, 0x1000, false);
    gbuffer.AddCbv(1, 0x1000, false);
    gbuffer.AddCbv(2, 0x2000, false);
    std::snprintf(gbuffer.marker, sizeof(gbuffer.marker), "GBuffer");

    Pass gbuffer2 = gbuffer;
    gbuffer2.indexedDraws = 50;

    Pass post;
    post.rtCount = 1;
    post.rt[0] = T(DXGI_FORMAT_R8G8B8A8_UNORM, 1280, 720, 9);
    post.draws = 1;

    Pass small;
    small.rtCount = 1;
    small.rt[0] = T(DXGI_FORMAT_R16G16B16A16_FLOAT, 640, 360, 5);
    small.hasDs = true;
    small.ds = T(DXGI_FORMAT_D32_FLOAT, 640, 360, 6);
    small.draws = 2000;

    Check(gbuffer.cbvCount == 2 && gbuffer.cbvTotal == 3, "CBVs: distinct kept, all counted");
    for (int i = 0; i < 40; ++i) gbuffer2.AddCbv(3, 0x9000 + i * 256, false);
    Check(gbuffer2.cbvCount == Pass::kMaxCbvs && gbuffer2.cbvTotal == 43, "CBVs past the cap are counted only");

    const std::string line = PassLine(gbuffer);
    Check(Has(line, "rt=[RGBA16F 1280x720, RGBA8 1280x720]"), "the line lists the render targets");
    Check(Has(line, "ds=D32S8 1280x720"), "and the depth target");
    Check(Has(line, "vp=0,0 1280x720 z0..1"), "and the viewport");
    Check(Has(line, "draws=0+800i") && Has(line, "cbv=2/3"), "and the counts");
    Check(Has(line, "clr=[ds D32S8 1280x720 d=0 s=0 f=3]"), "and the depth clear (0: reversed-Z)");
    Check(Has(line, "ev=\"GBuffer\""), "and the debug event");
    Check(Has(PassLine(shadow), "rt=[] ds=D32 4096x4096"), "a depth-only (shadow) pass");

    Check(!SceneCandidate(shadow) && !SceneCandidate(post) && SceneCandidate(gbuffer), "scene candidates");
    std::vector<const Pass*> passes = {&shadow, &small, &post, &gbuffer2, &gbuffer};
    Check(PickMainPass(passes) == 4, "the main pass: the largest target drawn with depth, then the most draws");
    Check(PickMainPass({&shadow, &post}) == -1, "none without a target drawn with depth");
    Check(SameScene(gbuffer, gbuffer2) && !SameScene(gbuffer, small) && !SameScene(gbuffer, post),
          "passes of the same scene");
    Pass unknown = gbuffer;
    unknown.rt[0].known = false;
    Check(!SceneCandidate(unknown), "an unknown target is not a candidate");

    std::printf("ns_pass_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
