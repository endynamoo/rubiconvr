// The reticle's own layer (src/ui/ReticleSplit.h, docs/VR-UI.md 3c): every pixel of the HUD is on one of the two layers and
// adds up to itself over the soft edge, the measured places of the HUD's elements go to the right one, the quad stands where
// the game drew it, and the gate. Run:
//   build\bin\reticle_split_selftest.exe
#include <cmath>
#include <cstdio>

#include "ui/ReticleSplit.h"
#include "ui/UiPass.h"

using namespace rv;
using namespace rv::ui;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

constexpr uint32_t kW = 2560, kH = 1440;
const Tangents kView{-1.597f, 1.597f, 0.898f, -0.898f};  // the log's `frustum` line

float At(const Mask& m, uint32_t x, uint32_t y) {
    return HeadShare(m, (static_cast<float>(x) + 0.5f) / kW, (static_cast<float>(y) + 0.5f) / kH);
}

// All of a rectangle's pixels are on one layer (`head`), whole.
bool All(const Mask& m, const Rect& r, bool head) {
    for (float v = r.t; v <= r.b; v += 0.002f)
        for (float u = r.l; u <= r.r; u += 0.002f)
            if (HeadShare(m, u, v) != (head ? 1.0f : 0.0f)) return false;
    return true;
}

// Every pixel: a share in 0..1, the panel's is the rest, nothing of the head's outside the bounds that are drawn, and the edge is
// soft (neighbours differ by little).
void Partition(const char* what, const Mask& m) {
    const PxRect p = HeadBounds(m, kW, kH);
    bool range = true, inside = true, soft = true;
    double head = 0, panel = 0;
    for (uint32_t y = 0; y < kH; ++y) {
        float before = -1;
        for (uint32_t x = 0; x < kW; ++x) {
            const float w = At(m, x, y);
            range &= w >= 0.0f && w <= 1.0f && w + (1.0f - w) == 1.0f;
            const int32_t sx = static_cast<int32_t>(x), sy = static_cast<int32_t>(y);
            if (w > 0) inside &= sx >= p.x && sx < p.x + p.w && sy >= p.y && sy < p.y + p.h;
            if (before >= 0) soft &= std::fabs(w - before) < 0.1f;
            before = w;
            head += w;
            panel += 1.0f - w;
        }
    }
    std::printf("      %s: head %.1f %%, panel %.1f %% of the image; drawn %d %d, %d x %d\n", what, 100 * head / (kW * kH), 100 * panel / (kW * kH),
                p.x, p.y, p.w, p.h);
    Check(range && std::fabs(head + panel - static_cast<double>(kW) * kH) < 1, "every pixel is on the two layers once, all told");
    Check(inside, "nothing of the head's part is outside the pixels drawn");
    Check(soft, "the edge is soft");
}

void ShareTests() {
    const ReticleConfig c;
    const Mask rest = MakeMask(c, kW, kH, {});
    Partition("at rest", rest);
    Partition("under lock, over the energy bar", MakeMask(c, kW, kH, {true, 0.42f, 0.79f}));
    Partition("under lock, at the image's corner", MakeMask(c, kW, kH, {true, 0.0f, 0.0f}));
    ReticleConfig none;
    none.messages = {};
    Partition("no message band", MakeMask(none, kW, kH, {}));
    none.hints = {};
    Check(HeadShare(MakeMask(none, kW, kH, {}), 0.2f, 0.6f) == 1.0f, "no hint box: the region there is the head's");

    // Measured on run68's and run69's HUD (docs/VR-UI.md 3c).
    const float a = 16.0f / 9.0f;
    Check(All(rest, {0.5f - 0.165f / a, 0.479f - 0.2f, 0.5f + 0.165f / a, 0.479f + 0.165f}, true), "head: the reticle with its arcs and notice");
    Check(All(rest, {0.014f, 0.278f, 0.050f, 0.666f}, false) && All(rest, {0.949f, 0.278f, 0.992f, 0.666f}, false), "panel: the speed and height scales");
    Check(All(rest, {0.064f, 0.787f, 0.250f, 0.920f}, false), "panel: AP, expansion, repair");
    Check(All(rest, {0.343f, 0.826f, 0.657f, 0.858f}, false) && All(rest, {0.675f, 0.845f, 0.760f, 0.862f}, false), "panel: energy, BOOST ON");
    Check(All(rest, {0.784f, 0.840f, 0.936f, 0.937f}, false), "panel: the ammunition");
    Check(All(rest, {0.26f, 0.926f, 0.755f, 0.967f}, false), "panel: the compass");
    Check(All(rest, {0.406f, 0.107f, 0.594f, 0.160f}, false), "panel: the radio's line");
    // Measured on run81's (the first mission).
    Check(All(rest, {0.0f, 0.545f, 0.31f, 0.733f}, false), "panel: the hint box, whole");
    Check(All(rest, {0.032f, 0.150f, 0.23f, 0.182f}, false), "panel: the task at the left, whole");
    bool whole = true;
    for (float v : {0.0f, 0.1f, 0.3f, 0.6f, 0.79f, 1.0f})
        for (float u : {0.0f, 0.04f, 0.3f, 0.5f, 0.97f, 1.0f}) {
            const Mask m = MakeMask(c, kW, kH, {true, u, v});
            for (int k = 0; k < 360; k += 5) {
                const float s = std::sin(static_cast<float>(k) * 0.01745f), co = std::cos(static_cast<float>(k) * 0.01745f);
                whole &= HeadShare(m, u + 0.19f / a * s, v + 0.19f * co) == 1.0f;
            }
        }
    Check(whole, "head: under lock the reticle is whole wherever the enemy is");
    ReticleConfig still;
    still.follow = false;
    Check(MakeMask(still, kW, kH, {true, 0.5f, 0.8f}).radius == 0, "reticle_follow off: the region only");
}

void PlaceTests() {
    const HeadView one{kView, 1.0f};
    Check(Near(one.X(0), -1.597f) && Near(one.X(1), 1.597f) && Near(one.Y(0), 0.898f) && Near(one.Y(1), -0.898f), "at scale 1 the image covers the eyes' picture");
    const PxRect p = HeadBounds(MakeMask({}, kW, kH, {}), kW, kH);
    const HeadQuad q = PlaceHead(one, p, kW, kH, 60);
    // Any pixel of the quad is seen where the eye's own picture has it.
    bool same = true;
    for (float fx : {0.0f, 0.3f, 1.0f})
        for (float fy : {0.0f, 0.7f, 1.0f}) {
            const float tx = (q.x + (fx - 0.5f) * q.widthM) / -q.z, ty = (q.y - (fy - 0.5f) * q.heightM) / -q.z;
            const float u = (static_cast<float>(p.x) + fx * static_cast<float>(p.w)) / kW, v = (static_cast<float>(p.y) + fy * static_cast<float>(p.h)) / kH;
            same &= Near(tx, kView.l + u * (kView.r - kView.l), 1e-3f) && Near(ty, kView.t - v * (kView.t - kView.b), 1e-3f);
        }
    Check(same && q.z == -60, "the quad's pixels are where the eyes' picture has them");
    std::printf("      quad %.1f x %.1f m at %.1f %.1f %.1f\n", static_cast<double>(q.widthM), static_cast<double>(q.heightM), static_cast<double>(q.x),
                static_cast<double>(q.y), static_cast<double>(q.z));
    const HeadView half{kView, 0.5f};
    Check(Near(half.X(kReticleRestU), one.X(kReticleRestU)) && Near(half.Y(kReticleRestV), one.Y(kReticleRestV)) && Near(half.X(1) - half.X(0), 1.597f),
          "reticle_scale 0.5: half as large, the reticle's direction stays");
    Check(HeadPixels(one, kW, 1213) == 2560 && HeadPixels(half, kW, 1213) == 1936, "its image: never more than the game drew, less when it is smaller");
}

void GateTests() {
    HeadGate g;
    Check(!g.Image(true, true) && !g.Image(true, true) && g.Image(true, true), "gate: the third image of the scene");
    Check(g.Image(true, false) && !g.Image(true, false), "gate: a menu over the game: the second image without the scene");
    Check(!g.Image(true, true) && !g.Image(true, true) && g.Image(true, true), "gate: back");
    Check(!g.Image(false, true), "gate: not in play: at once");
    bool on = false;
    HeadGate menu;
    for (int k = 0; k < 20; ++k) on |= menu.Image(true, k % 2 == 0);
    Check(!on, "gate: a scene now and then does not switch it on");
}

void MarkTests() {
    // At (10, 5, 20), looking along +x: right = up x forward = (0,1,0) x (1,0,0) = (0,0,-1).
    const float w[16] = {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 10, 5, 20, 1};
    LockMark m;
    const float ahead[3] = {110, 5, 20}, right[3] = {110, 5, 20 - 79.85f}, up[3] = {110, 5 + 44.9f, 20}, far[3] = {110, 500, 20}, behind[3] = {-90, 5, 20},
                onTop[3] = {11, 5, 20};
    Check(ProjectMark(w, kView, ahead, &m) && Near(m.u, 0.5f) && Near(m.v, 0.5f), "mark: ahead is the middle");
    Check(ProjectMark(w, kView, right, &m) && Near(m.u, 0.75f) && Near(m.v, 0.5f), "mark: right is right");
    Check(ProjectMark(w, kView, up, &m) && Near(m.u, 0.5f) && Near(m.v, 0.25f), "mark: up is up");
    Check(ProjectMark(w, kView, far, &m) && m.v == 0.0f, "mark: beyond the picture: its edge");
    Check(!ProjectMark(w, kView, behind, &m) && !ProjectMark(w, kView, onTop, &m) && !ProjectMark(w, {}, ahead, &m), "mark: behind, on top or no camera: none");
}

void WordTests() {
    const ReticleConfig d = ParseConfig("on", true).reticle;
    Check(d.head && d.scale == 1 && d.distanceM == 60 && d.follow && d == ReticleConfig{}, "words: the reticle is on the head's layer unless said otherwise");
    const Config c = ParseConfig("on\nreticle panel\nreticle_scale 0.7\nreticle_distance 12\nreticle_region 0.1 0.2 0.9 0.7\nreticle_messages off\nreticle_follow off\n", true);
    Check(c.mode == Mode::On && !c.reticle.head && Near(c.reticle.scale, 0.7f) && c.reticle.distanceM == 12 && c.reticle.region == Rect{0.1f, 0.2f, 0.9f, 0.7f} &&
              c.reticle.messages == Rect{} && !c.reticle.follow,
          "words: all of them, and their off does not switch the HUD off");
    const Config bad = ParseConfig("on reticle_scale 9 reticle_region 0.5 0.2 0.4 0.7 size 50", true);
    Check(bad.mode == Mode::On && bad.reticle == ReticleConfig{} && bad.widthDeg == 50, "words: nonsense is ignored, the rest read");
    Check(ParseConfig("on reticle_hints off", true).reticle.hints == Rect{} && ParseConfig("on reticle_hints 0 0.4 0.3 0.6", true).reticle.hints == Rect{0.0f, 0.4f, 0.3f, 0.6f},
          "words: the hint box");
    Check(ParseConfig("on reticle_messages 0.1 0 0.9 0.3", true).reticle.messages == Rect{0.1f, 0.0f, 0.9f, 0.3f}, "words: the message band");
}

}  // namespace

int main() {
    ShareTests();
    PlaceTests();
    GateTests();
    MarkTests();
    WordTests();
    std::printf("reticle_split_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
