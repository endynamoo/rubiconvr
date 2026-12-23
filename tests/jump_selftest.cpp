// Whole-picture jumps (src/flicker/JumpMath.h) on made-up pictures: a small ray caster draws both eyes of an arena like the AC
// test's (a box 400 m wide, streaked walls, lamps in the ceiling, a floor of lines) with an arm that goes with the camera,
// 80 x 80 cells an eye, at 72 pairs a second. The camera each pair is SHOWN with and the one it was DRAWN from are two
// things here. What must not count: standing, turning, a head thrown about, walking, boosting, an arm that jumps, a plain wall.
// What must: a good pair with the pose of the frame before (runs 86 and 87's flashes), also when a third of all pairs are;
// a pair drawn from an older place; one eye alone; a view that is moved and stays; a pair shown twice; another lens.
// Run: build\bin\jump_selftest.exe
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

#include "flicker/JumpMath.h"

using namespace rv::flicker;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct V3 {
    float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Rad(float deg) { return deg * 3.14159265f / 180.0f; }

struct Camera {
    V3 at{0, 9.9f, 0};
    float yaw = 0, pitch = 0;
    V3 Right() const { return {std::cos(yaw), 0, -std::sin(yaw)}; }
    V3 Forward() const { return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)}; }
    V3 Up() const { return {-std::sin(yaw) * std::sin(pitch), std::cos(pitch), -std::cos(yaw) * std::sin(pitch)}; }
};

constexpr View kViews[2] = {{-1.597f, 1.0f, 0.898f, -0.898f}, {-1.0f, 1.597f, 0.898f, -0.898f}};  // what we show of the game's lens
constexpr View kNarrow[2] = {{-1.02f, 1.0f, 0.575f, -0.575f}, {-1.0f, 1.02f, 0.575f, -0.575f}};   // run85, 23:29:27
constexpr float kShift = 0.06f;

struct Scene {
    float arm = 0;       // the arm this far to the side, metres
    bool plain = false;  // nothing but one grey wall
};

float Hash(int a, int b) {
    uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) & 1023u) / 1023.0f;
}
float Noise(float u, float v) {  // smooth
    const float fu = std::floor(u), fv = std::floor(v), a = u - fu, b = v - fv;
    const int i = static_cast<int>(fu), j = static_cast<int>(fv);
    const float x = a * a * (3 - 2 * a), y = b * b * (3 - 2 * b);
    return (Hash(i, j) * (1 - x) + Hash(i + 1, j) * x) * (1 - y) + (Hash(i, j + 1) * (1 - x) + Hash(i + 1, j + 1) * x) * y;
}

float Trace(const Scene& s, const Camera& cam, int eye, float tx, float ty) {
    if (s.plain) return 0.3f;
    {  // the gun: 0.9 m in front, below and right, with the camera
        const float x = tx * 0.9f + (eye ? kShift : 0.0f) - s.arm, y = ty * 0.9f;
        if (x > 0.15f && x < 0.6f && y > -0.8f && y < -0.35f) return 0.15f + 0.3f * (std::sin(x * 40.0f) > 0);
    }
    const V3 from = cam.at + cam.Right() * (eye ? kShift : 0.0f);
    const V3 d = cam.Right() * tx + cam.Up() * ty + cam.Forward();
    constexpr float kHalf = 200.0f, kHigh = 90.0f;
    float t = 1e9f;
    int side = 0;
    auto wall = [&](float dist, float dir, int which) {
        if (dir > 1e-6f && dist / dir < t) {
            t = dist / dir;
            side = which;
        }
    };
    wall(kHalf - from.x, d.x, 1);
    wall(kHalf + from.x, -d.x, 2);
    wall(kHalf - from.z, d.z, 3);
    wall(kHalf + from.z, -d.z, 4);
    wall(kHigh - from.y, d.y, 5);
    wall(from.y, -d.y, 6);
    const V3 p = from + d * t;
    if (side == 6) {  // the floor: lines 8 m apart, faint patches
        const float u = p.x / 8.0f, v = p.z / 8.0f, far = 1.0f / (1.0f + t * 0.01f);
        const float a = std::fabs(u - std::round(u)), b = std::fabs(v - std::round(v));
        return 0.12f + (a < 0.05f || b < 0.05f ? 0.45f * far : 0.0f) + 0.15f * far * Noise(p.x * 0.4f, p.z * 0.4f);
    }
    if (side == 5) return 0.08f + (std::hypot(p.x / 25.0f - std::round(p.x / 25.0f), p.z / 25.0f - std::round(p.z / 25.0f)) < 0.12f ? 0.9f : 0.0f);
    const float along = side <= 2 ? p.z : p.x;
    return 0.12f + 0.25f * Noise(along * 0.06f + static_cast<float>(side) * 50.0f, p.y * 0.1f) + (std::fabs(p.y - 45.0f) < 4.0f ? 0.2f : 0.0f);
}

uint32_t g_random = 12345;
int Random(int n) {
    g_random = g_random * 1664525u + 1013904223u;
    return static_cast<int>((g_random >> 8) % static_cast<uint32_t>(n));
}

using Image = std::vector<uint8_t>;
Image Draw(const Scene& s, const Camera& cam, int eye, const View& v) {
    Image out(static_cast<size_t>(kCells) * 4);
    constexpr int kSub = 3;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            float sum = 0;
            for (int k = 0; k < kSub * kSub; ++k) {
                const float px = (static_cast<float>(x) + (static_cast<float>(k % kSub) + 0.5f) / kSub) / kW;
                const float py = (static_cast<float>(y) + (static_cast<float>(k / kSub) + 0.5f) / kSub) / kH;
                sum += std::min(Trace(s, cam, eye, v.l + px * (v.r - v.l), v.u - py * (v.u - v.d)), 1.0f);
            }
            const int value = std::clamp(static_cast<int>(sum / (kSub * kSub) * 255.0f + 0.5f) + Random(3) - 1, 0, 255);
            uint8_t* p = out.data() + (static_cast<size_t>(y) * kW + x) * 4;
            p[0] = p[1] = p[2] = static_cast<uint8_t>(value);
        }
    return out;
}

struct Frame {
    Scene scene;
    Camera shown;      // the camera of the pose it goes to the headset with
    Camera drawn[2];   // the one each eye was drawn from
    View view[2] = {kViews[0], kViews[1]};
    uint32_t notes = 0;
    bool dropped = false;  // kept back: the headset shows the pair before once more
};
void All(Frame& f, const Camera& c) { f.shown = f.drawn[0] = f.drawn[1] = c; }

struct Result {
    jump::Second total;
    std::vector<jump::Jump> found;
    double ms = 0;  // a pair
};

Result Play(const char* name, int frames, const std::function<void(int, Frame&)>& make, float least = 0.5f) {
    auto judge = std::make_unique<jump::Judge>();
    auto notes = std::make_unique<NoteBook>();
    Result r;
    int pairs = 0;
    for (int i = 0; i < frames; ++i) {
        Frame f;
        make(i, f);
        PairInfo p;
        p.gameFrame = 1000 + static_cast<uint64_t>(i);
        p.headFrame = 5000 + static_cast<uint64_t>(i);
        p.ms = i * 1000.0 / 72.0;
        p.notes = f.notes | (f.dropped ? kNoteWithheld : 0u);
        notes->Open(p.gameFrame, p.notes, nullptr, kShift);
        if (f.dropped) continue;
        p.seq = static_cast<uint64_t>(++pairs);
        p.view[0] = f.view[0];
        p.view[1] = f.view[1];
        p.haveCamera = true;
        const V3 rows[4] = {f.shown.Right(), f.shown.Up(), f.shown.Forward(), f.shown.at};
        for (int k = 0; k < 4; ++k) {
            p.world[k * 4] = rows[k].x;
            p.world[k * 4 + 1] = rows[k].y;
            p.world[k * 4 + 2] = rows[k].z;
        }
        p.shift = kShift;
        const Image image[2] = {Draw(f.scene, f.drawn[0], 0, f.view[0]), Draw(f.scene, f.drawn[1], 1, f.view[1])};
        const uint8_t* const eyes[2] = {image[0].data(), image[1].data()};
        jump::Jump j;
        const auto t0 = std::chrono::steady_clock::now();
        const bool found = judge->Push(p, eyes, kW * 4, least, notes.get(), &j);
        r.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (found) r.found.push_back(j);
    }
    r.total = judge->Take();
    r.ms /= std::max(pairs, 1);
    std::printf("      [%s, %.2f ms a pair] %s\n", name, r.ms, jump::SecondText(r.total).c_str());
    if (!r.found.empty()) std::printf("      %s\n", jump::JumpText(r.found[0]).c_str());
    return r;
}
int Back(const Result& r) { return static_cast<int>(r.total.back[0] + r.total.back[1] + r.total.back[2]); }

// Walking at 31 m/s (the AC test's), looking a little down, the head turning at `degS`.
Camera Walk(int i, float degS, float metresS = 31.0f, float pitch = -14.0f) {
    const float t = static_cast<float>(i) / 72.0f;
    Camera c;
    c.at = {-80.0f + metresS * t * 0.6f, 9.9f, -120.0f + metresS * t * 0.8f};
    c.yaw = Rad(-20.0f + degS * t);
    c.pitch = Rad(pitch);
    return c;
}

}  // namespace

int main() {
    // ---- What must not count ----
    {
        const Result r = Play("still", 144, [](int, Frame& f) { All(f, Walk(0, 0)); });
        Check(Back(r) == 0 && r.total.stayed == 0 && r.total.judged > 130 && r.total.plain == 0, "standing still: judged, and nothing jumps");
    }
    {
        const Result r = Play("turning", 144, [](int i, Frame& f) { All(f, Walk(i, 60.0f, 0.0f)); });
        Check(Back(r) == 0 && r.total.stayed == 0, "the head turning at 60 deg a second, each pair with its own pose: nothing jumps");
        Check(r.total.usual / static_cast<double>(r.total.judged) < 0.05, "... and what is left of the turning is under 0.05 deg a pair");
    }
    {
        const Result r = Play("head thrown about", 200, [](int i, Frame& f) {
            Camera c = Walk(0, 0);
            c.yaw = Rad(40.0f) * std::sin(static_cast<float>(i) * 0.09f);  // up to 260 deg a second
            c.pitch = Rad(12.0f) * std::sin(static_cast<float>(i) * 0.13f) - Rad(10.0f);
            All(f, c);
        });
        Check(Back(r) == 0 && r.total.stayed == 0, "a head thrown about at up to 260 deg a second: nothing jumps");
    }
    {
        const Result r = Play("walking and turning", 144, [](int i, Frame& f) { All(f, Walk(i, 40.0f)); });
        Check(Back(r) == 0 && r.total.stayed == 0, "walking at 31 m/s and turning: nothing jumps");
    }
    {
        const Result r = Play("boosting", 100, [](int i, Frame& f) { All(f, Walk(i, 20.0f, 200.0f)); });
        Check(Back(r) <= 1, "a boost at 200 m/s: next to nothing jumps");
    }
    {
        const Result r = Play("the arm jumps", 100, [](int i, Frame& f) {
            All(f, Walk(i, 20.0f));
            f.scene.arm = i % 20 == 10 ? -0.5f : 0.0f;
        });
        Check(Back(r) == 0, "an arm elsewhere for one frame is not the whole picture");
    }
    {
        const Result r = Play("a plain wall", 60, [](int i, Frame& f) {
            All(f, Walk(i, 20.0f));
            f.scene.plain = true;
        });
        Check(Back(r) == 0 && r.total.plain == r.total.judged, "a plain wall: said to be too plain to tell");
    }

    // ---- What must ----
    // The camera guard's relabelling as it was in rc1: a good picture, shown with the pose of the frame before.
    auto wrongPose = [](float degS, float metresS, int every, int first) {
        return [=](int i, Frame& f) {
            All(f, Walk(i, degS, metresS));
            if (i < first || (i - first) % every) return;
            f.shown = Walk(i - 1, degS, metresS);
            f.notes = kNoteRelabelled;
        };
    };
    {
        const Result r = Play("the pose of the frame before, once", 60, wrongPose(60.0f, 0.0f, 1000, 30));
        Check(Back(r) == 1 && r.total.back[static_cast<int>(Eye::Both)] == 1 && r.found.size() == 1, "one good pair with the pose of the frame before: found, once, in both eyes");
        Check(!r.found.empty() && std::fabs(r.found[0].deg - 60.0f / 72.0f) < 0.2f, "... as far off as the head turned in one frame (0.83 deg)");
        Check(!r.found.empty() && r.found[0].pair.seq == 31 && r.found[0].seq[0] == 30 && r.found[0].seq[2] == 32, "... that very pair, with the ones round it");
        Check(r.total.relabelled == 1 && r.total.none == 0 && r.total.stayed == 0, "... and its cause is said; the way back is not counted again");
        const Finding f = r.found.empty() ? Finding{} : jump::ToFinding(r.found[0]);
        Check(f.jumped && FindingText(f).find("jump:") == 0 && PictureName(1, 2, 3, 4, f).find("whole-picture-jumped") != std::string::npos,
              "... it can be kept as a picture");
    }
    {
        const Result r = Play("the same, walking", 144, wrongPose(50.0f, 31.0f, 12, 20));
        Check(Back(r) >= 8 && Back(r) <= 11 && r.total.relabelled == static_cast<uint64_t>(Back(r)), "walking at 31 m/s, one pair in twelve: all of them, and only them");
    }
    {
        int put = 0;
        const Result r = Play("a third of all pairs", 300, [&](int i, Frame& f) {
            All(f, Walk(i, 60.0f, 0.0f));
            if (Random(3)) return;
            f.shown = Walk(i - 1, 60.0f, 0.0f);
            f.notes = kNoteRelabelled;
            ++put;
        });
        std::printf("      %d put in\n", put);
        Check(Back(r) * 10 >= put * 3, "a third of all pairs (run86, standing): at least three in ten of them are found (two in a row are no there and back)");
    }
    {
        // Drawn from the camera of six frames before and shown with that one's own pose: the turning is right, the world is not.
        const Result r = Play("an older place, its own pose", 60, [](int i, Frame& f) {
            All(f, Walk(i == 30 ? 24 : i, 40.0f));
            if (i == 30) f.notes = kNoteOtherCamera;
        });
        Check(Back(r) == 1 && r.total.otherCamera == 1, "a pair drawn from six frames back at 31 m/s, with its own pose: the floor jumps back and forth");
    }
    {
        const Result r = Play("one eye alone", 60, [](int i, Frame& f) {
            All(f, Walk(i, 40.0f));
            if (i == 30) f.drawn[1].yaw += Rad(1.5f);
        });
        Check(Back(r) == 1 && r.total.back[static_cast<int>(Eye::Right)] == 1 && r.total.none == 1, "the right eye alone 1.5 deg off: the right eye alone, no known cause");
    }
    {
        const Result r = Play("moved and stayed", 60, [](int i, Frame& f) {
            All(f, Walk(i, 10.0f, 0.0f));
            if (i >= 30)
                for (Camera& c : f.drawn) c.yaw += Rad(4.0f);
        });
        Check(Back(r) == 0 && r.total.stayed == 1 && std::fabs(r.total.mostStayed - 4.0f) < 0.8f, "the picture 4 deg to the side from one pair on: jumped and stayed, once");
    }
    {
        const Result r = Play("kept back", 100, [](int i, Frame& f) {
            All(f, Walk(i, 30.0f));
            f.dropped = i == 40 || i == 70;
        });
        Check(r.total.stood == 2 && Back(r) == 0 && r.total.stoodMost > 0.5f, "two pairs kept back: the pair before shown again twice, no jump there and back, and how far the world then moves");
    }
    {
        const Result r = Play("another lens for one pair", 60, [](int i, Frame& f) {
            All(f, Walk(i, 20.0f, 0.0f));
            if (i == 30) f.view[0] = kNarrow[0], f.view[1] = kNarrow[1];
        });
        Check(r.total.lens == 2 && Back(r) == 0, "another lens for one pair, honestly said: there and back counted as two changes of the view, no jump");
    }
    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
