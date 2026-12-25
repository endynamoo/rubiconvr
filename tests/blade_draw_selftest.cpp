// The energy blade's picture (src/blade/BladeMesh.h, BladeStory.h, BladeDrawConfig.h, BladeShaders.h, BladePass.h). Pure
// parts first: the words; which blade belongs into which picture, with the AC boosting at 200 m/s, frames missed and two
// blades at once; the trail. Then the drawing on WARP, Windows' software Direct3D 12 device:
// - the core's pixels lie on the line the maths gives for each eye's own camera, root and tip where they project to;
// - along its length, from inside its glow and cut by the eye's plane it is whole;
// - no pixel gets darker, and beyond its reach none changes;
// - what stands before it hides it, with the scene's depth, and roughly by the AC's arms without one;
// - with the GPU behind nothing waits; the debug layer (when the PC has it) reports no error.
// SKIP of the second part (exit 0) without a WARP device. Run: build\bin\blade_draw_selftest.exe [--png <folder>] [--gpu]
//   --png  pictures for looking at     --gpu  the time on this PC's own graphics card, never while a game runs
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "blade/BladeDrawConfig.h"
#include "blade/BladeMesh.h"
#include "blade/BladePass.h"
#include "blade/BladeStory.h"
#include "blade/Sword.h"
#include "nstereo/PngWrite.h"

using Microsoft::WRL::ComPtr;
using namespace rv::blade;
using rv::camwrite::Cross;
using rv::camwrite::Dot;
using rv::camwrite::Len;
namespace stereo = rv::stereo;
namespace reload = rv::reload;
namespace body = rv::body;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
V3 Unit(V3 v) { return v * (1.0f / Len(v)); }

// ---- The words ------------------------------------------------------------------------------------------------------

void Words() {
    const DrawParse none = ParseDraw("");
    Check(none.config.rgb == 0x2F9BFF && none.config.trail && none.config.test == DrawConfig::Test::No && none.errors.empty(), "no words: the defaults");
    const DrawParse p = ParseDraw("\xEF\xBB\xBF" "colour FF4020\r\ncore 1.5\nglow=2\nwidth 0.5 # wide\ntrail off\nTEST swing\nlag -1\nbehind arms\n");
    Check(p.errors.empty() && p.config.rgb == 0xFF4020 && p.config.core == 1.5f && p.config.glow == 2 && p.config.width == 0.5f && !p.config.trail &&
              p.config.test == DrawConfig::Test::Swing && p.config.lag == -1 && p.config.hide == DrawConfig::Hide::Arms,
          "every word");
    Check(ParseDraw("colour #30FF80").config.rgb == 0x30FF80 && ParseDraw("# colour 112233").config.rgb == 0x2F9BFF, "a colour with a # is one, a comment is not");
    const DrawParse others = ParseDraw("on\ndrain 0.06\nlength 9\nswing_from 30\naxis barrel\nroot 0.5\n");
    Check(others.errors.empty() && !others.config.off && ParseDraw("off").config.off && ParseDraw("blade off").config.off, "the hand's words are passed over; off is off");
    const DrawParse bad = ParseDraw("colour red\ncore 9\ntrail maybe\nlag 1.5\nwidth\n");
    Check(bad.errors.size() == 5 && bad.config.rgb == 0x2F9BFF && bad.config.core == 1 && bad.config.trail && bad.config.lag == 0, "bad values are said and keep the default");
    const V3 l = LinearOf(0xFF8000);
    Check(std::fabs(l.x - 1) < 1e-5f && std::fabs(l.y - 0.2159f) < 1e-3f && l.z == 0, "a colour in linear light");
}

// ---- Which blade belongs into which picture --------------------------------------------------------------------------

// An AC that boosts at 200 m/s and turns, its camera at its eyes, a blade in its left hand (and one in its right).
struct Flight {
    double fps = 110, speed = 200;
    double At(uint64_t f) const { return 50.0 + static_cast<double>(f) / fps; }
    Xf Ac(uint64_t f) const {
        const float yaw = 0.4f * static_cast<float>(static_cast<double>(f) / fps);  // 23 degrees a second
        Xf x;
        x.r0 = {std::cos(yaw), 0, -std::sin(yaw)};
        x.r2 = {std::sin(yaw), 0, std::cos(yaw)};
        x.t = V3{1200, 80, -900} + V3{0.6f, 0, 0.8f} * static_cast<float>(speed * static_cast<double>(f) / fps);
        return x;
    }
    V3 Camera(uint64_t f) const { return Ac(f).t + V3{0, 9, 0}; }
    // In the AC's space: the arm's swing, from frame `from` on for 14 frames.
    static void Local(uint64_t f, uint64_t from, int arm, V3* root, V3* tip) {
        const float k = f <= from ? 0.0f : std::min(static_cast<float>(f - from) / 14.0f, 1.0f);
        const float a = -0.9f + 1.8f * k * k * (3 - 2 * k), side = arm ? 1.0f : -1.0f;
        *root = {side * 3.0f + 0.4f * std::sin(a), 6, -4};
        *tip = *root + V3{std::sin(a) * 9 * side, 0.3f * 9 * std::cos(a), -9 * std::cos(a) * 0.95f};
    }
    FrameIn In(uint64_t f, uint64_t from, bool two = false) const {
        FrameIn in;
        in.frame = f;
        in.at = At(f);
        in.placed = true;
        in.ac = Ac(f);
        for (int i = 0; i < (two ? 2 : 1); ++i) {
            V3 r, t;
            Local(f, from, i, &r, &t);
            r = body::Apply(in.ac, r);
            t = body::Apply(in.ac, t);
            Blade& b = in.blade[i];
            b.frame = f;
            b.there = b.on = true;
            b.lit = 1;
            b.root = {r.x, r.y, r.z};
            b.tip = {t.x, t.y, t.z};
            b.swing = f > from && f <= from + 14 ? 1.0f : 0.0f;
        }
        return in;
    }
};

struct Got {
    bool any = false;
    BeamShot shot[kArms];
    Block blocks[kMostBlocks];
    int blockCount = 0;
    Story::Seen seen;
};
Got Ask(const Story& s, uint64_t f, const DrawConfig& c = {}) {
    Got g;
    g.any = s.Shots(f, c, g.shot, g.blocks, &g.blockCount, &g.seen);
    return g;
}
float Off(const Flight& w, const BeamShot& s, uint64_t f, uint64_t from, int arm = 0) {
    V3 r, t;
    Flight::Local(f, from, arm, &r, &t);
    return std::max(Len(s.root - body::Apply(w.Ac(f), r)), Len(s.tip - body::Apply(w.Ac(f), t)));
}

void Frames() {
    const Flight w;
    const uint64_t swing = 130;
    Story s;
    float worst = 0, newest = 0, trailWorst = 0;
    int trailMost = 0;
    for (uint64_t f = 100; f < 160; ++f) {
        s.Step(w.In(f, swing));
        s.Camera(f, w.Camera(f));
        if (f < 103) continue;
        const uint64_t drawn = f - 2;  // the picture at Present is two frames old
        const Got g = Ask(s, drawn);
        if (!g.any || !g.shot[0].on || g.shot[1].on || g.seen.late || g.seen.lateBlade) worst = 1e9f;
        worst = std::max(worst, Off(w, g.shot[0], drawn, swing));
        newest = std::max(newest, Len(g.shot[0].root - body::Apply(w.Ac(f), {-3, 6, -4})));
        trailMost = std::max(trailMost, g.shot[0].points);
        // Each older place, as the arm stood to the body then, on the body as it is in the picture.
        for (int i = 0; i < g.shot[0].points; ++i) {
            V3 r, t;
            Flight::Local(drawn - static_cast<uint64_t>(i), swing, 0, &r, &t);
            trailWorst = std::max(trailWorst, Len(g.shot[0].trail[static_cast<size_t>(i)].tip - body::Apply(w.Ac(drawn), t)));
        }
    }
    std::printf("      at 200 m/s: off the weapon by %.4f m at most (the newest blade instead: %.2f m); the trail by %.4f m, %d places\n", worst, newest, trailWorst, trailMost);
    Check(worst < 0.003f && newest > 3, "boosting at 200 m/s: the blade of the picture's own frame, on the weapon");
    Check(trailWorst < 0.003f && trailMost >= 11 && trailMost <= kTrailFrames, "the trail stands against the AC's body, eleven or twelve frames of it");

    // Frames nobody solved: the newest before, brought along as far as the camera went.
    Story m;
    for (uint64_t f = 200; f < 240; ++f) {
        if (f % 5 != 0 && f != 233) m.Step(w.In(f, 1000));
        m.Camera(f, w.Camera(f));
    }
    const Got missed = Ask(m, 230), two = Ask(m, 233);
    std::printf("      a missed frame: off by %.3f m (without the camera's travel: %.2f m)\n", Off(w, missed.shot[0], 230, 1000), Len(w.Ac(230).t - w.Ac(229).t));
    Check(missed.any && missed.seen.late == 1 && Off(w, missed.shot[0], 230, 1000) < 0.12f && two.any && Off(w, two.shot[0], 233, 1000) < 0.12f, "a frame missed: carried along with the camera, centimetres off, not metres");
    // The AC known, the hand late: the blade as it stood to the body a frame ago.
    Story h;
    for (uint64_t f = 300; f < 320; ++f) {
        FrameIn in = w.In(f, 1000);
        if (f == 319) in.blade[0].frame = 318;
        h.Step(in);
    }
    const Got late = Ask(h, 319);
    Check(late.any && late.seen.lateBlade == 1 && !late.seen.late && Off(w, late.shot[0], 319, 1000) < 0.003f, "the hand a frame late: its last blade, on this frame's AC");
    Check(!Ask(h, 325).any && !Ask(Story{}, 5).any, "nothing known for four frames and more: nothing drawn");

    // Two blades, one going out.
    Story t;
    for (uint64_t f = 400; f < 420; ++f) {
        FrameIn in = w.In(f, 405, true);
        if (f == 419) {
            in.blade[0].on = false;
            in.blade[0].lit = 0;
        }
        t.Step(in);
    }
    const Got both = Ask(t, 418), one = Ask(t, 419);
    Check(both.any && both.shot[0].on && both.shot[1].on && Off(w, both.shot[1], 418, 405, 1) < 0.003f && Off(w, both.shot[0], 418, 405) < 0.003f, "two blades at once, each its own");
    Check(one.any && !one.shot[0].on && one.shot[1].on, "one switched off: gone in its own frame, the other stays");
    // Its first frames: the flash, and no trail from before.
    Story b;
    for (uint64_t f = 500; f < 530; ++f) {
        FrameIn in = w.In(f, 505);
        if (f < 515) in.blade[0].on = false, in.blade[0].lit = 0;
        b.Step(in);
    }
    const Got first = Ask(b, 515), soon = Ask(b, 517), later = Ask(b, 529);
    Check(!Ask(b, 514).any && first.any && first.shot[0].points <= 1 && soon.shot[0].flash > 0.4f && later.shot[0].flash > 0 && later.shot[0].flash < soon.shot[0].flash,
          "switched on: a flash that fades, no trail from the dark");

    DrawConfig quiet;
    quiet.trail = false;
    DrawConfig ahead;
    ahead.lag = 1;
    Check(Ask(s, 150, quiet).shot[0].points == 0 && Off(w, Ask(s, 150, ahead).shot[0], 151, swing) < 0.003f, "`trail off`; `lag 1`: the next frame's");
    // Not placed: no world to stand in.
    Story n;
    FrameIn lost = w.In(600, 1000);
    lost.placed = false;
    n.Step(lost);
    Check(!Ask(n, 600).any, "the AC's place not read, nothing before: nothing drawn");
}

// The arm stands as it was for a third of a second, and the AC flies on (run81, 20:22:00: 26 frames kept the last answer). Told
// of each frame, the light stays; told of none, as until then, it is out from the fourth on.
void KeptArms() {
    const Flight w;
    Story told, silent;
    int lit = 0, dark = 0;
    float worst = 0;
    for (uint64_t f = 100; f < 160; ++f) {
        const bool kept = f >= 120 && f < 146;
        const FrameIn in = w.In(f, 1000);
        told.Step(in);
        if (!kept) silent.Step(in);
        told.Camera(f, w.Camera(f));
        silent.Camera(f, w.Camera(f));
        if (!kept) continue;
        const Got a = Ask(told, f), b = Ask(silent, f);
        lit += a.any;
        dark += !b.any;
        if (a.any) worst = std::max(worst, Off(w, a.shot[0], f, 1000));
    }
    Check(lit == 26 && dark == 23 && worst < 0.003f, "26 frames with the last answer: told of each, the light stays on the weapon (told of none: 23 without it)");
}

void Holes() {
    auto run = [](const std::vector<Missing>& m) {
        Gaps g;
        uint64_t f = 10;
        for (Missing x : m) {
            if (x == Missing::NoPicture) ++f;  // the game's frame passes, and nobody asks
            else g.Picture(f++, x);
        }
        return g;
    };
    const Missing on = Missing::No, dark = Missing::Dark, noAc = Missing::NoAc, none = Missing::NoPicture;
    const Gaps never = run({dark, dark, on, on, on, dark, dark});
    Check(never.All() == 0, "gaps: on once and off once: none");
    const Gaps one = run({dark, on, on, noAc, noAc, on, on});
    Check(one.All() == 1 && one.Times(noAc) == 1 && one.Longest() == 2, "gaps: two pictures without it: one gap, two long, by its first cause");
    const Gaps skipped = run({on, none, on, on, none, none, on});
    Check(skipped.All() == 2 && skipped.Times(none) == 2 && skipped.Longest() == 2, "gaps: frames that never came to us are counted too");
    std::vector<Missing> away{on};
    away.insert(away.end(), Gaps::kMost + 1, dark);
    away.push_back(on);
    Check(run(away).All() == 0, "gaps: put away for longer and out again: none");
    Gaps z = one;
    z.Zero();
    z.Picture(20, on);
    Check(z.All() == 1 && z.Times(none) == 1, "gaps: zeroed, it counts on from where it was");
}

// ---- The trail's light and the numbers for an eye --------------------------------------------------------------------

Eye EyeOf(V3 at, V3 forward, float shift, float p00 = 0.95f, float p11 = 1.0f) {
    const V3 f = Unit(forward), r = Unit(Cross(V3{0, 1, 0}, f)), u = Cross(f, r);
    const float m[16] = {r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, at.x, at.y, at.z, 1};
    return reload::MakeEye(m, shift, p00, p11);
}

void Maths() {
    const Flight w;
    Story s;
    std::vector<float> bright;
    for (uint64_t f = 100; f < 170; ++f) {
        s.Step(w.In(f, 130));
        const Got g = Ask(s, f);
        std::vector<TrailVertex> v(static_cast<size_t>(kTrailVertices));
        const int columns = MakeTrail(g.shot[0], EyeOf(w.Camera(f), body::ApplyDir(w.Ac(f), {0, 0, -1}), 0), v.data());
        float sum = 0;
        bool sane = columns <= kTrailColumns;
        for (int i = 0; i < columns * (kTrailAcross + 1); ++i) {
            const TrailVertex& t = v[static_cast<size_t>(i)];
            sum += t.glow;
            sane = sane && std::isfinite(t.p[0] + t.p[1] + t.p[2] + t.glow) && t.glow >= 0 && t.glow <= 1 && t.age >= 0 && t.age <= 1;
        }
        if (!sane) sum = -1e9f;
        bright.push_back(sum);
    }
    const float before = bright[29], during = *std::max_element(bright.begin(), bright.end()), after = bright[14 + 30 + 14];
    std::printf("      the trail's light: %.2f before the swing, %.1f at its most, %.3f 14 frames after\n", before, during, after);
    Check(before >= 0 && before < 0.01f && during > 40 && after >= 0 && after < 0.01f, "an arm at rest leaves no trail, however fast the AC goes; a swing's is gone soon after");
    std::vector<uint16_t> index(static_cast<size_t>(kTrailIndices));
    TrailIndices(index.data());
    Check(*std::max_element(index.begin(), index.end()) == kTrailVertices - 1, "the ribbon's indices stay inside it");

    double step = 0, low = 2, high = 0;
    for (int i = 0; i < 2000; ++i) {
        const double a = Waver(70 + i / 90.0, 0.05f), b = Waver(70 + (i + 1) / 90.0, 0.05f);
        step = std::max(step, std::fabs(a - b));
        low = std::min(low, a);
        high = std::max(high, a);
    }
    Check(high < 1.051 && low > 0.949 && high - low > 0.05 && step < 0.045, "the light wavers by its 5 percent, never at once");

    const Look look;
    BeamShot b;
    b.on = true;
    b.root = {1, 1, -4};
    b.tip = {2, 3, 4};
    BeamConstants l{}, r{};
    const Eye left = EyeOf({0, 0, 0}, {0, 0, 1}, 0), right = EyeOf({0, 0, 0}, {0, 0, 1}, 0.53f);
    Check(MakeBeam(b, look, left, nullptr, 0, &l) == Seen::All && MakeBeam(b, look, right, nullptr, 0, &r) == Seen::All && std::fabs(l.root[2] - kNear) < 1e-5f && l.reach[2] == r.reach[2] &&
              std::fabs(l.root[0] - r.root[0] - 0.53f) < 1e-5f && std::fabs(l.reach[2] + l.along[3] - l.reach[3]) < 1e-4f,
          "a blade from behind the eye: cut at the same place for both");
    b.tip = {2, 3, -9};
    Check(MakeBeam(b, look, left, nullptr, 0, &l) == Seen::Trail, "all of it behind: no beam, but its trail may still be ahead");
    b.tip = b.root;
    Check(MakeBeam(b, look, left, nullptr, 0, &l) == Seen::Nothing, "no length: none");
    // How far it is from the eyes: the same for both; the glow never comes to them, and far away nothing is held back.
    const Look sword = LookOf(ParseDraw(sword::kPreset).config);
    auto reach = [&](V3 root, V3 tip, float* core) {
        BeamShot s;
        s.on = true;
        s.root = root;
        s.tip = tip;
        FromTheEyes(&s, {0, 0, 0}, {1, 0, 0}, 0.53f);
        MakeBeam(s, sword, left, nullptr, 0, &l);
        MakeBeam(s, sword, right, nullptr, 0, &r);
        *core = l.reach[0] == r.reach[0] && l.root[3] == r.root[3] ? l.root[3] : -1;
        return l.reach[0];
    };
    float farCore = 0, nearCore = 0, throughCore = 0;
    const float farGlow = reach({-4, -2, 7}, {-2, 4, 9}, &farCore), nearGlow = reach({1.5f, 0, -3}, {1.5f, 0, 4}, &nearCore), throughGlow = reach({0.2f, 0, -3}, {0.2f, 0, 4}, &throughCore);
    std::printf("      the sword's glow reaches %.2f m seven metres away, %.2f m beside the ear, %.2f m through the head; its core %.2f, %.2f and %.2f m\n", farGlow, nearGlow, throughGlow, farCore, nearCore, throughCore);
    Check(std::fabs(farGlow - 1.1f * 2.8f) < 1e-4f && std::fabs(farCore - 0.55f) < 1e-4f, "the sword held ahead: as wide as it was");
    Check(nearCore > 0 && nearCore < 0.55f && nearGlow < 0.55f * (1.5f - 0.53f) && throughGlow <= 0.0501f && throughCore > 0 && throughCore < 0.03f, "near the eyes its glow ends before them, the same for both");

    // `test`: the same place in the world from both the pictures' own numbers, whatever the head does.
    DrawConfig c;
    c.test = DrawConfig::Test::Still;
    V3 roots[3];
    for (int i = 0; i < 3; ++i) {
        stereo::aer::Tag t;
        const float a = 0.3f * static_cast<float>(i), pitch = 0.2f * static_cast<float>(i);
        // A head turned `a` to the right and moved, in a seat that looks along the world's +X, 8.19 to one.
        const stereo::Quat yaw{0, -std::sin(a / 2), 0, std::cos(a / 2)}, nod{std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)};
        t.view.pose.q = {yaw.w * nod.x, yaw.y * nod.w, -yaw.y * nod.x, yaw.w * nod.w};  // nods, then turns
        t.view.pose.p = {0.1f * static_cast<float>(i), 0.02f, -0.05f * static_cast<float>(i)};
        const stereo::Vec3 x = stereo::Rotate(t.view.pose.q, {1, 0, 0}), y = stereo::Rotate(t.view.pose.q, {0, 1, 0}), z = stereo::Rotate(t.view.pose.q, {0, 0, -1});
        t.other.pose = t.view.pose;
        t.other.pose.p = stereo::Add(t.view.pose.p, stereo::Scale(x, 0.064f));
        t.shift = 0.064f * 8.19f;
        const V3 seat{500, 20, 300};
        // Seat to world: its right (+x) is the world's -Z, its ahead (-z) the world's +X.
        auto way = [](stereo::Vec3 v) { return V3{-v.z, v.y, -v.x}; };
        const V3 rows[3] = {way(x), way(y), way(z)}, at = seat + way(t.view.pose.p) * 8.19f;
        for (int k = 0; k < 3; ++k) t.world[k * 4] = rows[k].x, t.world[k * 4 + 1] = rows[k].y, t.world[k * 4 + 2] = rows[k].z;
        t.world[12] = at.x, t.world[13] = at.y, t.world[14] = at.z;
        const BeamShot shot = TestShot(61.0, c, SeatOf(t), stereo::Pose{});
        roots[i] = shot.root;
        if (i == 0) Check(shot.on && shot.root.x > 504 && std::fabs(Len(shot.tip - shot.root) - 9.0f) < 2.5f && shot.tip.y > shot.root.y, "`test`: ahead of the seat, about 9 m, upward");
    }
    Check(Len(roots[1] - roots[0]) < 0.01f && Len(roots[2] - roots[0]) < 0.01f, "... and it stays there while the head turns and moves");
}

// ---- The drawing ----------------------------------------------------------------------------------------------------

constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

struct Gpu {
    UINT w = 960, h = 900;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12Resource> image, depth, back, up, upDepth;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT print{}, depthPrint{};
    uint64_t value = 0;
};

bool Debug() {
    ComPtr<ID3D12Debug> d;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) return false;
    d->EnableDebugLayer();
    return true;
}
int Errors(ID3D12Device* device) {
    ComPtr<ID3D12InfoQueue> q;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&q)))) return 0;
    int errors = 0;
    for (UINT64 i = 0; i < q->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        q->GetMessage(i, nullptr, &size);
        std::vector<char> buf(size);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
        if (FAILED(q->GetMessage(i, m, &size))) continue;
        if (m->Severity != D3D12_MESSAGE_SEVERITY_ERROR && m->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) continue;
        if (errors++ < 5) std::printf("      D3D12 debug layer: %s\n", m->pDescription);
    }
    return errors;
}

bool Texture(Gpu& g, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = g.w;
    d.Height = g.h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, clear, IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}
bool Bytes(Gpu& g, D3D12_HEAP_TYPE type, UINT64 bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = bytes;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    return SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bd, type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                       IID_PPV_ARGS(out->ReleaseAndGetAddressOf())));
}

bool Open(Gpu& g, bool warp) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    if (warp && FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) return false;
    if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device)))) return false;
    D3D12_COMMAND_QUEUE_DESC qd{};
    if (FAILED(g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue))) ||
        FAILED(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator))) ||
        FAILED(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator.Get(), nullptr, IID_PPV_ARGS(&g.list))) ||
        FAILED(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence))))
        return false;
    g.list->Close();
    D3D12_CLEAR_VALUE zero{};
    zero.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    // The depth as the game has it: typeless, 32 bits of depth and a stencil.
    if (!Texture(g, kFormat, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT, nullptr, &g.image) ||
        !Texture(g, DXGI_FORMAT_R32G8X24_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &zero, &g.depth))
        return false;
    const D3D12_RESOURCE_DESC id = g.image->GetDesc(), dd = g.depth->GetDesc();
    UINT64 total = 0, depthTotal = 0;
    g.device->GetCopyableFootprints(&id, 0, 1, 0, &g.print, nullptr, nullptr, &total);
    g.device->GetCopyableFootprints(&dd, 0, 1, 0, &g.depthPrint, nullptr, nullptr, &depthTotal);
    return Bytes(g, D3D12_HEAP_TYPE_READBACK, total, &g.back) && Bytes(g, D3D12_HEAP_TYPE_UPLOAD, total, &g.up) && Bytes(g, D3D12_HEAP_TYPE_UPLOAD, depthTotal, &g.upDepth);
}

void Run(Gpu& g) {
    g.list->Close();
    ID3D12CommandList* lists[] = {g.list.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    g.queue->Signal(g.fence.Get(), ++g.value);
    HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g.fence->SetEventOnCompletion(g.value, e);
    WaitForSingleObject(e, 60000);
    CloseHandle(e);
}
void Begin(Gpu& g) {
    g.allocator->Reset();
    g.list->Reset(g.allocator.Get(), nullptr);
}
void Turn(Gpu& g, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to, UINT sub = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, sub, from, to};
    g.list->ResourceBarrier(1, &b);
}
D3D12_TEXTURE_COPY_LOCATION At(ID3D12Resource* r, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* print) {
    D3D12_TEXTURE_COPY_LOCATION l{};
    l.pResource = r;
    l.Type = print ? D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT : D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    if (print) l.PlacedFootprint = *print;
    return l;
}

// A picture, and how far each of its pixels is.
struct Scene {
    std::vector<uint8_t> rgba;
    std::vector<float> metres;  // along the camera's forward axis
};
using Paint = std::function<void(V3 ray, V3 from, float rgb[3], float* metres)>;  // display values; the ray's z is 1 in the eye's axes

Scene Make(const Gpu& g, const Eye& eye, const Paint& paint) {
    Scene s;
    s.rgba.resize(static_cast<size_t>(g.w) * g.h * 4);
    s.metres.resize(static_cast<size_t>(g.w) * g.h);
    for (UINT y = 0; y < g.h; ++y) {
        for (UINT x = 0; x < g.w; ++x) {
            const float nx = ((static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) * 2 - 1) / eye.p00, ny = (1 - (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) * 2) / eye.p11;
            const V3 ray = eye.right * nx + eye.up * ny + eye.forward;
            float rgb[3] = {}, z = 9000;
            paint(ray, eye.pos, rgb, &z);
            const size_t i = static_cast<size_t>(y) * g.w + x;
            for (size_t k = 0; k < 3; ++k) s.rgba[i * 4 + k] = static_cast<uint8_t>(std::clamp(rgb[k], 0.0f, 1.0f) * 255 + 0.5f);
            s.rgba[i * 4 + 3] = 77;
            s.metres[i] = z;
        }
    }
    return s;
}
Scene Flat(const Gpu& g, float r, float gr, float b, float metres = 9000) {
    Scene s;
    s.rgba.resize(static_cast<size_t>(g.w) * g.h * 4);
    s.metres.assign(static_cast<size_t>(g.w) * g.h, metres);
    for (size_t i = 0; i < s.metres.size(); ++i) {
        s.rgba[i * 4] = static_cast<uint8_t>(r * 255 + 0.5f);
        s.rgba[i * 4 + 1] = static_cast<uint8_t>(gr * 255 + 0.5f);
        s.rgba[i * 4 + 2] = static_cast<uint8_t>(b * 255 + 0.5f);
        s.rgba[i * 4 + 3] = 77;
    }
    return s;
}

const DepthLens kLens = reload::LensFrom(-0.00001f, 0.1f);  // near 0.1 m, far 10 km

// Into the textures, which end as at a Present.
void Show(Gpu& g, const Scene& s) {
    uint8_t* p = nullptr;
    const D3D12_RANGE none{0, 0};
    g.up->Map(0, &none, reinterpret_cast<void**>(&p));
    for (UINT y = 0; y < g.h; ++y) std::memcpy(p + g.print.Offset + static_cast<size_t>(y) * g.print.Footprint.RowPitch, s.rgba.data() + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
    g.up->Unmap(0, nullptr);
    g.upDepth->Map(0, &none, reinterpret_cast<void**>(&p));
    std::vector<float> row(g.w);
    for (UINT y = 0; y < g.h; ++y) {
        for (UINT x = 0; x < g.w; ++x) row[x] = reload::DepthOf(kLens, s.metres[static_cast<size_t>(y) * g.w + x]);
        std::memcpy(p + g.depthPrint.Offset + static_cast<size_t>(y) * g.depthPrint.Footprint.RowPitch, row.data(), static_cast<size_t>(g.w) * 4);
    }
    g.upDepth->Unmap(0, nullptr);
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_DEST, 0);
    const D3D12_TEXTURE_COPY_LOCATION a = At(g.image.Get(), nullptr), b = At(g.up.Get(), &g.print), c = At(g.depth.Get(), nullptr), d = At(g.upDepth.Get(), &g.depthPrint);
    g.list->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
    g.list->CopyTextureRegion(&c, 0, 0, 0, &d, nullptr);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    Turn(g, g.depth.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_DEPTH_WRITE, 0);
    Run(g);
}

std::vector<uint8_t> Read(Gpu& g) {
    Begin(g);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    const D3D12_TEXTURE_COPY_LOCATION to = At(g.back.Get(), &g.print), from = At(g.image.Get(), nullptr);
    g.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Turn(g, g.image.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    Run(g);
    std::vector<uint8_t> out(static_cast<size_t>(g.w) * g.h * 4);
    uint8_t* p = nullptr;
    g.back->Map(0, nullptr, reinterpret_cast<void**>(&p));
    for (UINT y = 0; y < g.h; ++y) std::memcpy(out.data() + static_cast<size_t>(y) * g.w * 4, p + g.print.Offset + static_cast<size_t>(y) * g.print.Footprint.RowPitch, static_cast<size_t>(g.w) * 4);
    g.back->Unmap(0, nullptr);
    return out;
}

struct Shot {
    BeamShot arm[kArms];
    Look look;
    std::vector<Block> blocks;
    bool depth = true;
};
Shot One(V3 root, V3 tip) {
    Shot s;
    s.arm[0].on = true;
    s.arm[0].root = root;
    s.arm[0].tip = tip;
    s.arm[0].time = 3.7f;
    s.look.flicker = 0;
    return s;
}

std::vector<uint8_t> Draw(Gpu& g, Pass& pass, const Scene& scene, const Eye& eye, const Shot& s) {
    Show(g, scene);
    EyePicture e;
    e.image = g.image.Get();
    e.eye = eye;
    e.lens = kLens;
    e.depth = s.depth ? g.depth.Get() : nullptr;
    e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    e.timed = true;
    if (!pass.Draw(g.queue.Get(), e, s.arm, s.look, s.blocks.data(), static_cast<int>(s.blocks.size()))) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    return Read(g);
}

struct Px {
    double x = 0, y = 0;
};
// The maths of the test's own: where a point in the world is in an eye's picture.
Px Where(const Gpu& g, const Eye& e, V3 p) {
    const V3 d = p - e.pos;
    const double z = Dot(d, e.forward);
    return {(Dot(d, e.right) * e.p00 / z * 0.5 + 0.5) * g.w, (0.5 - Dot(d, e.up) * e.p11 / z * 0.5) * g.h};
}
int Red(const Gpu& g, const std::vector<uint8_t>& p, double x, double y) {
    const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
    if (xi < 0 || yi < 0 || xi >= static_cast<int>(g.w) || yi >= static_cast<int>(g.h)) return -1;
    return p[(static_cast<size_t>(yi) * g.w + static_cast<size_t>(xi)) * 4];
}

// The core against the maths. Red is the core's alone: the glow is blue. For places along the blade the middle of the
// white across it is found, to parts of a pixel; along it, where the white begins and ends.
struct Fit {
    double worstAcross = 0, root = 0, tip = 0;
    int places = 0;
};
Fit FitLine(const Gpu& g, const std::vector<uint8_t>& p, const Eye& e, V3 root, V3 tip) {
    Fit f;
    const Px a = Where(g, e, root), b = Where(g, e, tip);
    const double dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy), nx = -dy / len, ny = dx / len;
    for (int place = 0; place < 16; ++place) {
        const double t = 0.1 + 0.05 * place;
        const Px c = Where(g, e, root + (tip - root) * static_cast<float>(t));
        double sum = 0, at = 0;
        for (double k = -60; k <= 60; k += 0.25) {
            const int r = Red(g, p, c.x + nx * k, c.y + ny * k);
            if (r < 100) continue;
            sum += r;
            at += r * k;
        }
        if (sum <= 0) {
            f.worstAcross = 1e9;
            continue;
        }
        ++f.places;
        f.worstAcross = std::max(f.worstAcross, std::fabs(at / sum));
    }
    double first = 1e9, last = -1e9;
    for (double k = -80; k <= len + 80; k += 0.25) {
        if (Red(g, p, a.x + dx / len * k, a.y + dy / len * k) < 128) continue;
        first = std::min(first, k);
        last = std::max(last, k);
    }
    f.root = first;
    f.tip = last - len;
    return f;
}

void Write(const std::string& path, UINT w, UINT h, std::vector<uint8_t> rgba) {
    for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    const std::string png = rv::nstereo::EncodePng(w, h, [&](uint32_t y) { return rgba.data() + static_cast<size_t>(y) * w * 4; });
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) {
        std::printf("      could not write %s\n", path.c_str());
        return;
    }
    std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    std::printf("      wrote %s\n", path.c_str());
}
// Pictures beside each other.
void WriteRow(const std::string& path, const Gpu& g, const std::vector<std::vector<uint8_t>>& all) {
    const UINT n = static_cast<UINT>(all.size()), w = g.w * n;
    std::vector<uint8_t> out(static_cast<size_t>(w) * g.h * 4);
    for (UINT i = 0; i < n; ++i)
        for (UINT y = 0; y < g.h; ++y) std::memcpy(out.data() + (static_cast<size_t>(y) * w + i * g.w) * 4, all[i].data() + static_cast<size_t>(y) * g.w * 4, static_cast<size_t>(g.w) * 4);
    Write(path, w, g.h, out);
}

// ---- A made-up place for the pictures: a dusk sky, a plain with a grid, towers, the AC's own arm ----------------------

struct Stick {
    V3 a, b;
    float r;
};
// The ray against a rounded stick; `t` along the ray (its z is 1, so metres ahead), and the side it was hit on.
bool HitStick(V3 from, V3 ray, const Stick& s, float* t, V3* normal) {
    const float n = Len(ray);
    const V3 d = ray * (1 / n);
    float at = 0;
    for (int i = 0; i < 90; ++i) {
        const V3 p = from + d * at, ab = s.b - s.a;
        const float k = std::clamp(Dot(p - s.a, ab) / Dot(ab, ab), 0.0f, 1.0f);
        const V3 q = p - (s.a + ab * k);
        const float dist = Len(q) - s.r;
        if (dist < 0.004f) {
            *t = at / n;
            *normal = Unit(q);
            return true;
        }
        at += dist;
        if (at > 60) return false;
    }
    return false;
}
Paint Place(const std::vector<Stick>& sticks, float bright = 1) {
    return [sticks, bright](V3 ray, V3 from, float rgb[3], float* metres) {
        const V3 d = Unit(ray), sun = Unit({0.5f, 0.35f, 0.8f});
        const float up = std::clamp(d.y * 1.6f + 0.05f, 0.0f, 1.0f), haze = std::pow(std::clamp(Dot(d, sun), 0.0f, 1.0f), 6.0f);
        V3 c = V3{0.30f, 0.25f, 0.24f} * (1 - up) + V3{0.09f, 0.12f, 0.19f} * up + V3{0.30f, 0.17f, 0.08f} * haze;
        float z = 9000;
        if (ray.y < -1e-4f) {
            const float t = -from.y / ray.y;
            const V3 p = from + ray * t;
            auto line = [&](float v) { return std::fabs(v / 8 - std::round(v / 8)) * 8 < 0.06f + 0.0012f * t ? 1.0f : 0.0f; };
            const float grid = std::max(line(p.x), line(p.z)), fade = std::exp(-t / 160.0f);
            const V3 floor = V3{0.12f, 0.115f, 0.11f} + V3{0.08f, 0.08f, 0.08f} * grid;
            c = floor * fade + V3{0.30f, 0.25f, 0.24f} * (1 - fade);
            z = t;
        }
        // Towers.
        for (int i = 0; i < 6; ++i) {
            const float zt = 70.0f + 23.0f * static_cast<float>(i), xt = -60.0f + 27.0f * static_cast<float>((i * 3) % 6), wide = 5.0f + static_cast<float>(i % 3) * 2, high = 24.0f + 9.0f * static_cast<float>((i * 5) % 4);
            if (ray.z <= 0) continue;
            const float t = (zt - from.z) / ray.z;
            const V3 p = from + ray * t;
            if (t < z && std::fabs(p.x - xt) < wide && p.y > 0 && p.y < high) {
                const float fade = std::exp(-t / 160.0f);
                const bool window = std::fmod(p.y + 100, 4.0f) < 0.8f && std::fmod(p.x + 100, 2.5f) < 1.1f && (static_cast<int>(p.y) * 7 + static_cast<int>(p.x + 100)) % 5 == 0;
                c = (window ? V3{0.85f, 0.65f, 0.35f} : V3{0.10f, 0.10f, 0.115f}) * fade + V3{0.30f, 0.25f, 0.24f} * (1 - fade);
                z = t;
            }
        }
        for (const Stick& s : sticks) {
            float t = 0;
            V3 n;
            if (!HitStick(from, ray, s, &t, &n) || t >= z) continue;
            const float lit = std::max(Dot(n, sun), 0.0f), sky = 0.5f + 0.5f * n.y;
            c = V3{0.17f, 0.18f, 0.20f} * (0.35f + 0.5f * sky) + V3{0.42f, 0.30f, 0.20f} * (lit * 0.7f);
            z = t;
        }
        rgb[0] = c.x * bright;
        rgb[1] = c.y * bright;
        rgb[2] = c.z * bright;
        *metres = z;
    };
}

void Pictures(Gpu& g, Pass& pass, const std::string& folder) {
    // The pilot's eyes 9 m up, 0.53 m apart; the AC's left arm ahead of them, the blade out of its weapon.
    const V3 head{0, 9, 0}, fwd{0, -0.12f, 1};
    const Eye eyes[2] = {EyeOf(head, fwd, 0, 1.0f, 1.0667f), EyeOf(head, fwd, 0.53f, 1.0f, 1.0667f)};
    const V3 elbow{-3.6f, 5.2f, 2.0f}, wrist{-1.9f, 5.9f, 6.0f}, hilt = wrist + Unit(wrist - elbow) * 1.3f;
    auto arm = [&](V3 way) { return std::vector<Stick>{{elbow, wrist, 0.62f}, {wrist, hilt, 0.42f}, {hilt - way * 0.5f, hilt + way * 0.25f, 0.26f}}; };
    auto shots = [&](const std::string& name, Shot s, const std::vector<Stick>& sticks, float bright) {
        for (BeamShot& b : s.arm)
            if (b.on) FromTheEyes(&b, eyes[0].pos, eyes[0].right, 0.53f);
        std::vector<std::vector<uint8_t>> both;
        for (const Eye& e : eyes) both.push_back(Draw(g, pass, Make(g, e, Place(sticks, bright)), e, s));
        WriteRow(folder + "/" + name + ".png", g, both);
    };
    const V3 way = Unit({0.34f, 0.62f, 0.72f});
    Shot still = One(hilt + way * 0.2f, hilt + way * 9.2f);
    still.look.flicker = 0.05f;
    shots("blade_1_still", still, arm(way), 1);
    Shot start = One(hilt + way * 0.2f, hilt + way * 3.4f);
    start.arm[0].lit = 0.35f;
    start.arm[0].flash = 0.75f;
    start.look.flicker = 0.05f;
    shots("blade_2_ignition", start, arm(way), 1);
    // The game's sword as its preset has it (docs/GAME-SWORD.md): a green flame that runs on from the forearm, beside the fist.
    const V3 fore = Unit(wrist - elbow), beside = Unit(V3{fore.y, -fore.x, 0});
    Shot flame = One(wrist + fore * 1.2f - beside * 0.75f, wrist + fore * 9.2f - beside * 0.75f);
    flame.look = LookOf(ParseDraw(sword::kPreset).config);
    shots("blade_6_the_sword", flame, arm(fore), 1);
    // A slash from the left to the right, 11 frames of a 90 Hz picture, 130 degrees in 0.16 s.
    auto at = [&](float k) {
        const float a = -1.05f + 2.2f * k;
        return Unit({std::sin(a), 0.30f + 0.25f * std::cos(a), std::cos(a) * 0.95f});
    };
    Shot swing = One(hilt + at(0.8f) * 0.2f, hilt + at(0.8f) * 9.2f);
    swing.look.flicker = 0.05f;
    for (int i = 0; i < kTrailFrames; ++i) {
        const float k = 0.8f - static_cast<float>(i) / 90.0f / 0.16f;
        if (k < 0) break;
        const V3 w = at(k);
        swing.arm[0].trail[static_cast<size_t>(swing.arm[0].points++)] = {hilt + w * 0.2f, hilt + w * 9.2f, static_cast<float>(i) / 90.0f, 3, 110, 1};
    }
    shots("blade_3_swing", swing, arm(at(0.8f)), 1);
    Shot red = swing;
    red.look.colour = LinearOf(0xFF3B1E);
    red.look.flicker = 0.05f;
    shots("blade_4_swing_red_dark", red, arm(at(0.8f)), 0.35f);
    // An enemy's arm and the AC's own forearm before it: with the depth, by the arms alone, and over everything.
    const V3 back = Unit({-0.55f, 0.25f, 0.6f});
    std::vector<Stick> before = arm(back);
    before.push_back({{-4.6f, 1.0f, 7.6f}, {-4.0f, 13.0f, 7.0f}, 0.45f});
    before.push_back({{-2.6f, 4.0f, 4.2f}, {-2.2f, 6.2f, 5.0f}, 0.35f});
    Shot hidden = One(hilt + back * 0.2f, hilt + back * 9.2f);
    std::vector<std::vector<uint8_t>> three;
    const Scene scene = Make(g, eyes[0], Place(before, 1));
    three.push_back(Draw(g, pass, scene, eyes[0], hidden));
    hidden.depth = false;
    hidden.blocks = {{before[0].a, before[0].b, before[0].r}, {before[4].a, before[4].b, before[4].r}};
    three.push_back(Draw(g, pass, scene, eyes[0], hidden));
    hidden.blocks.clear();
    three.push_back(Draw(g, pass, scene, eyes[0], hidden));
    WriteRow(folder + "/blade_5_depth_arms_nothing.png", g, three);
}

// The game's sword drawn back over the shoulder and swung out again, seen by one eye at 72 pictures a second. What a flash
// is, as the rules for flashing light have it: a tenth of the full brightness, up or down, over a quarter of the view.
struct Flashes {
    double veil = 0;     // the most light, 0..1, that half of the picture had at once: a veil over all of it
    double jump = 0;     // the largest share of the picture that changed by a tenth from one picture to the next
    int jumps = 0;       // how many times that was over a quarter of it
    double veilStep = 0; // the most the veil changed from one picture to the next: it was this that flashed
};
Flashes OverTheShoulder(const Gpu& g, const std::vector<std::vector<uint8_t>>& all) {
    static const std::vector<double> linear = [] {
        std::vector<double> t(256);
        for (int i = 0; i < 256; ++i) t[static_cast<size_t>(i)] = i <= 10 ? i / 255.0 / 12.92 : std::pow((i / 255.0 + 0.055) / 1.055, 2.4);
        return t;
    }();
    Flashes f;
    std::vector<float> before;
    double last = 0;
    for (size_t n = 0; n < all.size(); ++n) {
        std::vector<float> now(static_cast<size_t>(g.w) * g.h);
        for (size_t i = 0; i < now.size(); ++i) now[i] = static_cast<float>(0.2126 * linear[all[n][4 * i]] + 0.7152 * linear[all[n][4 * i + 1]] + 0.0722 * linear[all[n][4 * i + 2]]);
        double share = 0;
        if (!before.empty()) {
            size_t c = 0;
            for (size_t i = 0; i < now.size(); ++i) c += std::fabs(now[i] - before[i]) >= 0.1f && std::min(now[i], before[i]) < 0.8f;
            share = static_cast<double>(c) / static_cast<double>(now.size());
            f.jump = std::max(f.jump, share);
            f.jumps += share > 0.25;
        }
        std::vector<float> half = now;
        std::nth_element(half.begin(), half.begin() + static_cast<std::ptrdiff_t>(half.size() / 2), half.end());
        const double middle = half[half.size() / 2];
        f.veil = std::max(f.veil, middle);
        if (n) f.veilStep = std::max(f.veilStep, std::fabs(middle - last));
        last = middle;
        if (std::getenv("BLADE_SWING")) std::printf("        %2zu share %.3f half %.3f\n", n, share, middle);
        before = std::move(now);
    }
    return f;
}
void Swinging(Gpu& g, Pass& pass, const std::string& folder) {
    const V3 at{1403.25f, 81.5f, -912.75f}, fwd = Unit({0.6f, -0.1f, 0.8f});
    const Eye eyes[2] = {EyeOf(at, fwd, 0), EyeOf(at, fwd, 0.53f)};
    auto place = [&](float r, float u, float f) { return at + eyes[0].right * r + eyes[0].up * u + eyes[0].forward * f; };
    const Scene dim = Flat(g, 0.12f, 0.13f, 0.14f);
    const Look look = LookOf(ParseDraw(sword::kPreset).config);
    // The blade's root goes round the shoulder, its tip ahead of it; `side`: how far beside the eye it passes.
    for (const float side : {0.1f, 0.9f, 1.6f, 2.6f}) {
        std::vector<std::vector<uint8_t>> pictures[2];
        std::vector<bool> ahead;
        Shot s = One({}, {});
        s.look = look;
        std::vector<TrailPoint> past;
        for (int n = 0; n < 30; ++n) {
            // From ahead to well behind in seven pictures, held there for some, and out again as fast.
            const float t = static_cast<float>(n), back = n < 5 ? 0.0f : n < 12 ? (t - 5) / 7 : n < 17 ? 1.0f : n < 24 ? 1 - (t - 17) / 7 : 0.0f;
            const float a = -0.35f + 2.6f * back;  // 0: straight ahead, 1.57: level with the eye
            const V3 root = place(side + 0.2f, -0.9f + 0.6f * back, 3.4f * std::cos(a * 0.8f)), way = Unit(eyes[0].forward * std::cos(a) + eyes[0].right * (0.25f * std::sin(a)) + eyes[0].up * (0.2f + 0.7f * std::sin(std::max(a, 0.0f))));
            const V3 tip = root + way * 7.0f;
            past.insert(past.begin(), TrailPoint{root, tip, 0, 20, 100, 1});
            for (size_t i = 0; i < past.size(); ++i) past[i].age = static_cast<float>(i) / 72.0f;
            BeamShot& b = s.arm[0];
            b.root = root;
            b.tip = tip;
            b.points = 0;
            for (size_t i = 0; i < past.size() && i < static_cast<size_t>(kTrailFrames); ++i) b.trail[static_cast<size_t>(b.points++)] = past[i];
            FromTheEyes(&b, at, eyes[0].right, 0.53f);
            for (int e = 0; e < 2; ++e) pictures[e].push_back(Draw(g, pass, dim, eyes[e], s));
            ahead.push_back(Dot(root - at, eyes[0].forward) > kNear || Dot(tip - at, eyes[0].forward) > kNear);
        }
        // The empty picture has 0.015. Before the glow was kept off the eyes the 0.9 m gave a veil of 0.198 that lost 0.127 at once.
        const Flashes l = OverTheShoulder(g, pictures[0]), r = OverTheShoulder(g, pictures[1]);
        std::printf("      %.1f m beside the eye: half of the picture at %.3f and %.3f of full light at most, %.3f and %.3f of it from one picture to the next; the sword itself changes %.0f %% and %.0f %% of the picture at once, %d and %d times over a quarter\n",
                    side, l.veil, r.veil, l.veilStep, r.veilStep, l.jump * 100, r.jump * 100, l.jumps, r.jumps);
        char what[120];
        std::snprintf(what, sizeof(what), "swung back %.1f m beside the eye and out again: no veil over the picture, and none that goes out at once", side);
        Check(std::count(ahead.begin(), ahead.end(), false) >= 3 && std::max(l.veil, r.veil) < 0.03 && std::max(l.veilStep, r.veilStep) < 0.01 && std::max(l.jump, r.jump) < 0.35, what);
        if (!folder.empty()) {
            char name[40];
            std::snprintf(name, sizeof(name), "/swing_%.0f", side * 10);
            for (int e = 0; e < 2; ++e) WriteRow(folder + name + (e ? "_r.png" : "_l.png"), g, {pictures[e].begin() + 4, pictures[e].begin() + 14});
        }
    }
}

void Drawing(const std::string& folder) {
    const bool debug = Debug();
    Gpu g;
    if (!Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    std::printf("the debug layer is %s\n", debug ? "on" : "not on this PC");
    Pass pass;
    const bool made = pass.Make(g.device.Get(), kFormat, g.w, g.h);
    Check(made && pass.Linear() && pass.Fits(kFormat, g.w, g.h) && !pass.Fits(kFormat, g.w, g.h + 1) && pass.Room(Pass::kSlots) && !pass.Lost(), "the shaders compile and everything is made, once");
    if (!made) return;

    // Far from the world's middle and turned, as in a mission: the eyes 0.53 m apart.
    const V3 at{1403.25f, 81.5f, -912.75f}, fwd = Unit({0.6f, -0.1f, 0.8f});
    const Eye eyes[2] = {EyeOf(at, fwd, 0), EyeOf(at, fwd, 0.53f)};
    auto seen = [&](float r, float u, float f) { return at + eyes[0].right * r + eyes[0].up * u + eyes[0].forward * f; };
    const Scene black = Flat(g, 0, 0, 0);
    struct Pose {
        const char* name;
        V3 root, tip;
    };
    const Pose poses[] = {{"across, 8 m away", seen(-3.5f, -1.5f, 8), seen(4.5f, 2.0f, 8.5f)},
                          {"from the hand, ahead and up", seen(-2, -2.5f, 6), seen(0.5f, 2.0f, 13.4f)},
                          {"close, upright", seen(1.5f, -1.2f, 3), seen(1.2f, 2.0f, 4.0f)},
                          {"far away", seen(-10, 0, 60), seen(-2, 4, 62)}};
    for (const Pose& p : poses) {
        std::vector<uint8_t> two[2];
        Fit f[2];
        for (int e = 0; e < 2; ++e) {
            two[e] = Draw(g, pass, black, eyes[e], One(p.root, p.tip));
            f[e] = FitLine(g, two[e], eyes[e], p.root, p.tip);
        }
        // The core is half a width thick, and its light ends within that of each end. Across it a thick beam near the eye may
        // be off by a little of its own thickness: its side that is nearer is drawn larger.
        const double wide = 0.175 * 0.95 / Dot(p.root - at, fwd) * 0.5 * g.w, tipWide = 0.175 * 0.95 / Dot(p.tip - at, fwd) * 0.5 * g.w;
        std::printf("      %s: across it %.2f and %.2f px off the maths at most; begins %+.1f, %+.1f px and ends %+.1f, %+.1f px (the core's radius: %.1f)\n", p.name, f[0].worstAcross, f[1].worstAcross, f[0].root,
                    f[1].root, f[0].tip, f[1].tip, wide);
        Check(f[0].places == 16 && f[1].places == 16 && std::max(f[0].worstAcross, f[1].worstAcross) < 0.5 + 0.03 * wide && std::max(std::fabs(f[0].root), std::fabs(f[1].root)) < 2.2 * wide + 2 &&
                  std::max(std::fabs(f[0].tip), std::fabs(f[1].tip)) < 1.5 * tipWide + 2 && std::fabs(f[0].root - f[1].root) < 2 && std::fabs(f[0].tip - f[1].tip) < 2,
              p.name);
    }
    {
        // The game's sword: a flame, fullest in its first third, a thin tail, as long as it says, right for both eyes.
        Shot s = One(poses[0].root, poses[0].tip);
        s.look = LookOf(ParseDraw(sword::kPreset).config);
        const std::vector<uint8_t> p = Draw(g, pass, black, eyes[0], s);
        const Px a = Where(g, eyes[0], poses[0].root), b = Where(g, eyes[0], poses[0].tip);
        const double dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
        auto wide = [&](double t) {
            double n = 0;
            for (double k = -120; k <= 120; k += 0.5)
                if (Red(g, p, a.x + dx * t - dy / len * k, a.y + dy * t + dx / len * k) >= 128) n += 0.5;
            return n;
        };
        std::printf("      the flame is %.0f px wide at a quarter, %.0f at two thirds, %.0f at nine tenths of it\n", wide(0.25), wide(0.66), wide(0.9));
        Check(wide(0.25) > 2 * wide(0.66) && wide(0.66) > 1.3 * wide(0.9) && wide(0.9) > 0 && wide(1.1) == 0, "the game's sword: a flame with a thin tail");
        const Px mid = Where(g, eyes[0], poses[0].root + (poses[0].tip - poses[0].root) * 0.6f);
        const size_t i = (static_cast<size_t>(mid.y + 14 * dx / len) * g.w + static_cast<size_t>(mid.x - 14 * dy / len)) * 4;
        Check(p[i + 1] > p[i] && p[i + 1] > p[i + 2], "and its light is green");
    }
    {
        // Half out: half as long.
        Shot s = One(poses[0].root, poses[0].root + (poses[0].tip - poses[0].root) * 0.5f);
        s.arm[0].lit = 0.5f;
        const Fit f = FitLine(g, Draw(g, pass, black, eyes[0], s), eyes[0], s.arm[0].root, s.arm[0].tip);
        Check(std::fabs(f.tip) < 12 && f.worstAcross < 0.6, "half out: it ends where its tip is");
        s.arm[0].lit = 0;
        Check(Draw(g, pass, black, eyes[0], s) == black.rgba, "not lit: the picture is as it was");
    }
    {
        // Never darker, on any ground; and beyond its reach not touched.
        const float grounds[][3] = {{0.5f, 0.5f, 0.5f}, {0.95f, 0.9f, 0.85f}, {0.6f, 0.1f, 0.05f}, {0.02f, 0.02f, 0.02f}};
        int darker = 0, touched = 0, changed = 0;
        for (const auto& c : grounds) {
            const Scene s = Flat(g, c[0], c[1], c[2]);
            const std::vector<uint8_t> p = Draw(g, pass, s, eyes[0], One(poses[0].root, poses[0].tip));
            for (UINT y = 0; y < g.h; ++y) {
                for (UINT x = 0; x < g.w; ++x) {
                    const size_t i = (static_cast<size_t>(y) * g.w + x) * 4;
                    bool same = p[i + 3] == 77;
                    if (!same) ++touched;
                    for (size_t k = 0; k < 3; ++k) {
                        if (p[i + k] < s.rgba[i + k]) ++darker;
                        same = same && p[i + k] == s.rgba[i + k];
                    }
                    if (same) continue;
                    ++changed;
                    // How near this pixel's ray comes to the blade, in metres, by trying places along it: the glow ends at 5 widths.
                    const V3 ray = Unit(eyes[0].right * ((static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) * 2 - 1) * (1 / eyes[0].p00) +
                                        eyes[0].up * (1 - (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) * 2) * (1 / eyes[0].p11) + eyes[0].forward);
                    float away = 1e9f;
                    for (int t = 0; t <= 40; ++t) away = std::min(away, Len(Cross(poses[0].root + (poses[0].tip - poses[0].root) * (static_cast<float>(t) / 40) - eyes[0].pos, ray)));
                    if (away > 5 * 0.35f + 0.02f) ++touched;
                }
            }
        }
        std::printf("      on four grounds: %d values darker, %d pixels changed beyond its reach, %d changed\n", darker, touched, changed);
        Check(darker == 0 && touched == 0 && changed > 100000, "no pixel is darker than it was, and beyond the glow none is touched");
    }
    {
        // Along its length, from inside its glow, cut by the eye's plane, and with the eye in its very middle.
        struct Hard {
            const char* name;
            V3 root, tip;
        };
        const Hard hard[] = {{"looked at along its length, from its root", seen(0.05f, -0.03f, 1.5f), seen(0.05f, -0.03f, 10.5f)},
                             {"... from its tip", seen(0, 0, 10.5f), seen(0, 0, 1.5f)},
                             {"from inside its glow", seen(-0.4f, -0.5f, -1), seen(0.5f, 0.6f, 8)},
                             {"through the eye", seen(0, 0, -3), seen(0, 0, 6)},
                             {"beside the ear, straight ahead", seen(0.3f, 0, -4), seen(0.3f, 0, 5)}};
        for (const Hard& h : hard) {
            bool whole = true;
            double most = 0;
            for (const Eye& e : eyes) {
                const std::vector<uint8_t> p = Draw(g, pass, black, e, One(h.root, h.tip));
                // No holes and no torn edges: neighbours are never far apart in blue but at the core's edge.
                int jumps = 0;
                for (UINT y = 1; y < g.h; ++y) {
                    for (UINT x = 1; x < g.w; ++x) {
                        const size_t i = (static_cast<size_t>(y) * g.w + x) * 4 + 2;
                        most = std::max(most, static_cast<double>(p[i]));
                        if (std::abs(p[i] - p[i - 4]) > 60 || std::abs(p[i] - p[i - static_cast<size_t>(g.w) * 4]) > 60) ++jumps;
                    }
                }
                whole = whole && jumps == 0;
                if (jumps) std::printf("      %d torn places\n", jumps);
            }
            Check(whole && most > 250, h.name);
        }
        // The same blade looked at along its length is brighter around it than from the side.
        auto beside = [&](V3 root, V3 tip, V3 where) {
            const std::vector<uint8_t> p = Draw(g, pass, black, eyes[0], One(root, tip));
            const Px c = Where(g, eyes[0], where);
            return static_cast<int>(p[(static_cast<size_t>(c.y) * g.w + static_cast<size_t>(c.x)) * 4 + 2]);
        };
        const int along = beside(seen(0, 0, 8), seen(0, 0, 17), seen(0.9f, 0, 8)), side = beside(seen(0, -4.5f, 8), seen(0, 4.5f, 8), seen(0.9f, 0, 8));
        std::printf("      the glow 0.9 m beside it: %d looking along it, %d from the side\n", along, side);
        Check(along > side + 10, "its light adds up along the way one looks");
    }
    {
        // A wall before its left half, 6 m away; a wall just behind it; the AC's arm without a depth.
        const Eye& e = eyes[0];
        Scene wall = black;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w / 2; ++x) wall.metres[static_cast<size_t>(y) * g.w + x] = 6;
        const V3 root = seen(-4, 0, 8), tip = seen(4, 0, 8);
        const std::vector<uint8_t> half = Draw(g, pass, wall, e, One(root, tip)), open = Draw(g, pass, black, e, One(root, tip));
        const Px l = Where(g, e, seen(-2, 0, 8)), r = Where(g, e, seen(2, 0, 8));
        Check(Red(g, half, l.x, l.y) == 0 && Red(g, half, r.x, r.y) > 250 && Red(g, open, l.x, l.y) > 250, "a wall before it hides it, with the scene's depth");
        const std::vector<uint8_t> behind = Draw(g, pass, Flat(g, 0, 0, 0, 8.3f), e, One(root, tip));
        Check(Red(g, behind, l.x, l.y) > 250, "a wall 0.3 m behind it does not");
        Shot arms = One(root, tip);
        arms.depth = false;
        arms.blocks = {{seen(-1.25f, -3, 5), seen(-1.25f, 3, 5), 0.5f}};  // on the way from the eye to the blade's place
        const std::vector<uint8_t> cut = Draw(g, pass, wall, e, arms);
        arms.blocks = {{seen(-3, -3, 12), seen(-3, 3, 12), 0.5f}};
        const std::vector<uint8_t> beyond = Draw(g, pass, wall, e, arms);
        Check(Red(g, cut, l.x, l.y) == 0 && Red(g, cut, r.x, r.y) > 250 && Red(g, beyond, l.x, l.y) > 250, "without a depth the AC's own arm before it hides it, one behind it does not");
    }
    {
        // Its tip in the ground (seen on 2026-12-25 with the sparks: a hard dark disc where the buried part was): what is above the ground
        // shines all around the place it goes in, without an edge.
        const Eye& e = eyes[0];
        const float down = 3;  // metres, the ground under the eye
        const V3 root = seen(-1.0f, -1.2f, 6.5f), tip = seen(0.8f, -4.8f, 9.5f), in = seen(-0.1f, -3.0f, 8.0f);
        Scene ground = black;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w; ++x) {
                const float up = (1 - 2 * (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h)) / e.p11;
                if (up < -1e-3f) ground.metres[static_cast<size_t>(y) * g.w + x] = std::min(9000.0f, down / -up);
            }
        const std::vector<uint8_t> s = Draw(g, pass, ground, e, One(root, tip)), air = Draw(g, pass, black, e, One(root, tip));
        const Px c = Where(g, e, in), t = Where(g, e, seen(0.45f, -4.1f, 8.92f));
        if (!folder.empty()) WriteRow(folder + "/blade_in_the_ground.png", g, {s, air});
        int step = 0, dark = 255;
        for (int y = static_cast<int>(c.y) - 60; y <= static_cast<int>(c.y) + 60; ++y)
            for (int x = static_cast<int>(c.x) - 60; x <= static_cast<int>(c.x) + 60; ++x) {
                const uint8_t* i = &s[(static_cast<size_t>(y) * g.w + static_cast<size_t>(x)) * 4];
                if (i[0] > 40 || i[4] > 40 || i[g.w * 4] > 40) continue;  // the core has an edge of its own
                step = std::max({step, std::abs(i[2] - i[6]), std::abs(i[2] - i[g.w * 4 + 2])});
                if (std::hypot(static_cast<float>(x) - c.x, static_cast<float>(y) - c.y) < 25) dark = std::min<int>(dark, i[2]);
            }
        const int buried = s[(static_cast<size_t>(t.y) * g.w + static_cast<size_t>(t.x)) * 4], open = air[(static_cast<size_t>(t.y) * g.w + static_cast<size_t>(t.x)) * 4];
        std::printf("      its tip in the ground: from pixel to pixel at most %d of blue, the darkest place around it %d; the buried core %d, without the ground %d\n", step, dark, buried, open);
        Check(step < 32 && dark > 20 && buried < 40 && open > 200, "with its tip in the ground: the core ends there, and its light goes all the way round without an edge");
    }
    {
        // The trail: as wide as the swing, brighter with it; two blades; the flash.
        const Eye& e = eyes[0];
        auto fan = [&](float swing) {
            Shot s = One(seen(0, -3, 7), seen(3, 5, 8));
            for (int i = 0; i < kTrailFrames; ++i) {
                const float a = 0.36f - 0.12f * static_cast<float>(i);
                s.arm[0].trail[static_cast<size_t>(s.arm[0].points++)] = {seen(0, -3, 7), seen(std::sin(a) * 8.5f, -3 + std::cos(a) * 8.5f, 8), static_cast<float>(i) / 100.0f, 0, 100, swing};
            }
            return s;
        };
        const std::vector<uint8_t> strong = Draw(g, pass, black, e, fan(1)), weak = Draw(g, pass, black, e, fan(0)), none = Draw(g, pass, black, e, One(seen(0, -3, 7), seen(3, 5, 8)));
        auto blue = [&](const std::vector<uint8_t>& p, float a) {
            const Px c = Where(g, e, seen(std::sin(a) * 6.5f, -3 + std::cos(a) * 6.5f, 7.8f));
            return static_cast<int>(p[(static_cast<size_t>(c.y) * g.w + static_cast<size_t>(c.x)) * 4 + 2]);
        };
        std::printf("      the trail's blue 0.2, 0.4 and 0.9 rad behind the blade: %d %d %d in a full swing, %d %d %d in none\n", blue(strong, 0.16f), blue(strong, -0.04f), blue(strong, -0.54f), blue(weak, 0.16f),
                    blue(weak, -0.04f), blue(weak, -0.54f));
        Check(blue(strong, -0.04f) > blue(weak, -0.04f) + 20 && blue(strong, 0.16f) > blue(strong, -0.54f) + 20 && blue(none, -0.04f) == 0, "a trail that fades with age, brighter in a swing");
        Shot two = One(seen(-4, -2, 7), seen(-2, 4, 9));
        two.arm[1] = two.arm[0];
        two.arm[1].root = seen(3, -2, 7);
        two.arm[1].tip = seen(2, 4, 9);
        const std::vector<uint8_t> both = Draw(g, pass, black, e, two);
        Check(FitLine(g, both, e, two.arm[0].root, two.arm[0].tip).worstAcross < 0.6 && FitLine(g, both, e, two.arm[1].root, two.arm[1].tip).worstAcross < 0.6, "two blades, each in its place");
        Shot flash = One(seen(0, 0, 8), seen(0, 0.4f, 8));
        flash.arm[0].lit = 0.05f;
        const Px c = Where(g, e, seen(1.1f, 0, 8));
        const int dark = Draw(g, pass, black, e, flash)[(static_cast<size_t>(c.y) * g.w + static_cast<size_t>(c.x)) * 4 + 2];
        flash.arm[0].flash = 1;
        const int light = Draw(g, pass, black, e, flash)[(static_cast<size_t>(c.y) * g.w + static_cast<size_t>(c.x)) * 4 + 2];
        Check(light > dark + 40, "the flash lights up around the root as it comes on");
    }
    {
        // A soft wide glow without rings: on black, along a line away from it, no level is as wide as it would be without the pattern.
        Shot s = One(seen(-6, -2.5f, 4), seen(6, -2.5f, 4));
        const std::vector<uint8_t> p = Draw(g, pass, black, eyes[0], s);
        const Px c = Where(g, eyes[0], seen(0, -2.5f, 4));
        int longest = 0, run = 0, last = -1;
        for (int y = static_cast<int>(c.y) - 25; y > static_cast<int>(c.y) - 190; --y) {
            const int v = p[(static_cast<size_t>(y) * g.w + 480) * 4 + 2];
            run = v == last ? run + 1 : 1;
            last = v;
            if (v > 2) longest = std::max(longest, run);
        }
        std::printf("      the longest run of one level in the glow: %d px\n", longest);
        Check(longest <= 8, "no rings in the wide faint glow");
    }
    Swinging(g, pass, folder);
    Check(pass.GpuMs() > 0, "the timers work");
    {
        // The GPU behind: nobody waits.
        ComPtr<ID3D12Fence> gate;
        g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
        Show(g, black);
        g.queue->Wait(gate.Get(), 1);
        const Shot s = One(poses[0].root, poses[0].tip);
        EyePicture e;
        e.image = g.image.Get();
        e.eye = eyes[0];
        int drawn = 0;
        for (int i = 0; i < Pass::kSlots + 2; ++i) drawn += pass.Draw(g.queue.Get(), e, s.arm, s.look, nullptr, 0);
        const bool room = pass.Room(2), idle = pass.WaitIdle(10);
        gate->Signal(1);
        Check(drawn == Pass::kSlots && !room && !idle && pass.WaitIdle(60000) && pass.Room(2), "the GPU behind: refused, never waited for");
    }
    if (!folder.empty()) {
        Gpu p;
        p.w = 1200;
        p.h = 1125;
        Pass big;
        if (Open(p, true) && big.Make(p.device.Get(), kFormat, p.w, p.h)) Pictures(p, big, folder);
    }
    pass.Release();
    Check(!pass.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()), "let go of cleanly");
    Check(pass.Make(g.device.Get(), kFormat, 640, 480), "... and made again");
    pass.Release();
    Check(Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer: nothing reported");
}

// The time on the PC's own card, at the eyes' sizes: as it is held, and the most it can fill of the view.
void Cost() {
    const UINT sizes[][2] = {{2082, 1440}, {2560, 1440}, {2944, 3216}};
    for (const auto& z : sizes) {
        Gpu g;
        g.w = z[0];
        g.h = z[1];
        Pass pass;
        if (!Open(g, false) || !pass.Make(g.device.Get(), kFormat, g.w, g.h)) {
            std::printf("no graphics card to time it on\n");
            return;
        }
        ComPtr<IDXGIFactory4> factory;
        CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        ComPtr<IDXGIAdapter> a;
        DXGI_ADAPTER_DESC d{};
        if (SUCCEEDED(factory->EnumAdapterByLuid(g.device->GetAdapterLuid(), IID_PPV_ARGS(&a)))) a->GetDesc(&d);
        const Eye e = EyeOf({0, 0, 0}, {0, 0, 1}, 0);
        auto time = [&](const Shot& s) {
            Show(g, Flat(g, 0.2f, 0.2f, 0.2f, 60));
            EyePicture p;
            p.image = g.image.Get();
            p.eye = e;
            p.lens = kLens;
            p.depth = g.depth.Get();
            p.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            p.timed = true;
            pass.Release();
            pass.Make(g.device.Get(), kFormat, g.w, g.h);
            // Without a pause between them, or the card slows its clock down: in a game it never rests.
            for (int i = 0; i < 6000;) {
                if (!pass.Room(1)) {
                    YieldProcessor();
                    continue;
                }
                pass.GpuMs();
                pass.Draw(g.queue.Get(), p, s.arm, s.look, nullptr, 0);
                ++i;
            }
            pass.WaitIdle(5000);
            return pass.GpuMs();
        };
        const Shot still = One({-2, -3, 6}, {0.5f, 2, 13.5f});
        Shot swing = One({-1, -2, 5}, {6, 3, 8});
        for (int i = 0; i < kTrailFrames; ++i) {
            const float k = 0.7f - 0.15f * static_cast<float>(i);
            swing.arm[0].trail[static_cast<size_t>(swing.arm[0].points++)] = {{-1, -2, 5}, {-1 + 9 * std::sin(k), 2 + std::cos(k), 5 + 6 * std::cos(k)}, static_cast<float>(i) / 100, 0, 100, 1};
        }
        const double one = time(still), slash = time(swing);
        swing.arm[1] = swing.arm[0];
        const double two = time(swing), close = time(One({-0.6f, -1.2f, 1}, {1.5f, 1.8f, 9}));
        auto green = [&](Shot s) {  // the same two as the game's sword
            s.look = LookOf(ParseDraw(sword::kPreset).config);
            s.arm[1].on = false;
            return s;
        };
        std::printf("the game's sword: held ahead %.3f, swinging %.3f, across the face %.3f\n", 2 * time(green(still)), 2 * time(green(swing)), 2 * time(green(One({-0.6f, -1.2f, 1}, {1.5f, 1.8f, 9}))));
        std::printf("%ls, %ux%u an eye: GPU ms for both eyes: held ahead %.3f, one swinging with its trail %.3f, two %.3f, across the face %.3f\n", d.Description, g.w, g.h, 2 * one, 2 * slash, 2 * two, 2 * close);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder;
    bool gpu = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--png" && i + 1 < argc) folder = argv[i + 1];
        if (std::string(argv[i]) == "--gpu") gpu = true;
    }
    if (gpu) {
        Cost();
        return 0;
    }
    Words();
    Frames();
    KeptArms();
    Holes();
    Maths();
    Drawing(folder);
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
