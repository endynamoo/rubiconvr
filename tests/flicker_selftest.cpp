// The flicker meter's judgement on made-up pictures (src/flicker/FlickerMath.h, FrameNotes.h). A small ray caster draws
// both eyes of a made-up arena, 80 x 80 cells an eye as the GPU shrinks the real ones: a patterned sky and floor,
// pillars from 8 to 60 m, and an arm that goes with the camera. Then:
// - what must NOT count: standing still with noise, a pan (also a fast one that speeds up), a flight past the pillars,
//   sparks, a light that goes on and stays on;
// - what must: one bad frame in one eye (standing, in a pan, in a flight), in both eyes, a flash over the whole
//   picture, one frame of another camera, an object missing in one eye;
// - the causes: only a note as odd as the frame is one;
// - the switch file, the notebook with two threads, the picture's layout and names.
// Run: build\bin\flicker_selftest.exe
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "flicker/FlickerMath.h"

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

struct Camera {
    V3 at{0, 9, 0};
    float yaw = 0, pitch = 0;  // radians
    V3 Right() const { return {std::cos(yaw), 0, -std::sin(yaw)}; }
    V3 Forward() const { return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)}; }
    V3 Up() const { return {-std::sin(yaw) * std::sin(pitch), std::cos(pitch), -std::cos(yaw) * std::sin(pitch)}; }
};

// The Quest 3's eyes: 54 deg out, 40 in, 44 up, 55 down.
constexpr View kViews[2] = {{-1.376f, 0.839f, 0.966f, -1.428f}, {-0.839f, 1.376f, 0.966f, -1.428f}};
constexpr float kShift = 0.06f;

struct Scene {
    bool arm = true;
    float armSide = 0;       // the arm this far to the side (a wrong pose), metres
    bool pillar[2] = {true, true};  // the one straight ahead, in each eye
    float light = 1;         // the whole picture's
    bool door = false;       // a light that went on: a bright plate at 12 m
};

struct Colour {
    float r = 0, g = 0, b = 0;
};
float Wave(float a) { return 0.5f + 0.5f * std::sin(a); }

Colour Trace(const Scene& s, const Camera& cam, int eye, float tx, float ty) {
    // The arm first: a plate 0.9 m in front of the eye, below and right, with stripes; it goes with the camera.
    if (s.arm) {
        const float x = tx * 0.9f + (eye ? kShift : 0.0f) - s.armSide, y = ty * 0.9f;
        if (x > 0.05f && x < 0.45f && y > -0.7f && y < -0.25f) {
            const float k = Wave(x * 40.0f) * 0.5f + 0.3f;
            return {k, k * 0.9f, k * 0.5f};
        }
    }
    const V3 from = cam.at + cam.Right() * (eye ? kShift : 0.0f);
    const V3 dir = cam.Right() * tx + cam.Up() * ty + cam.Forward();
    float best = 1e9f;
    Colour c;
    // Pillars: plates that face the player, 3 m wide, at 8 to 60 m.
    for (int i = 0; i < 9; ++i) {
        const float z = 8.0f + 6.5f * static_cast<float>(i), x0 = static_cast<float>((i * 7) % 9 - 4) * 5.0f;
        if (dir.z <= 0.01f) continue;
        const float t = (z - from.z) / dir.z;
        if (t <= 0.1f || t >= best) continue;
        const float x = from.x + dir.x * t, y = from.y + dir.y * t;
        if (x < x0 || x > x0 + 3.0f || y > 16.0f || y < 0.0f) continue;
        best = t;
        const float k = 0.25f + 0.08f * static_cast<float>(i % 5) + 0.15f * Wave(y * 2.0f);
        c = {k, k * 0.8f, k * 0.7f};
    }
    // One more, 6 m wide, straight ahead at 14 m: the object that can be missing in an eye.
    if (s.pillar[eye] && dir.z > 0.01f) {
        const float t = (14.0f - from.z) / dir.z, x = from.x + dir.x * t, y = from.y + dir.y * t;
        if (t > 0.1f && t < best && x > -3.0f && x < 3.0f && y > 5.0f && y < 14.0f) {
            best = t;
            c = {0.85f, 0.35f, 0.2f};
        }
    }
    if (s.door && dir.z > 0.01f) {
        const float t = (12.0f - from.z) / dir.z, x = from.x + dir.x * t, y = from.y + dir.y * t;
        if (t > 0.1f && t < best && x > -9.0f && x < -3.5f && y > 6.0f && y < 12.0f) {
            best = t;
            c = {1.0f, 1.0f, 0.9f};
        }
    }
    if (best < 1e9f) return {c.r * s.light, c.g * s.light, c.b * s.light};
    if (dir.y < 0) {  // the floor, with a pattern 4 m across, fading with distance
        const float t = -from.y / dir.y, x = from.x + dir.x * t, z = from.z + dir.z * t;
        const float fade = 1.0f / (1.0f + t * 0.03f), k = 0.3f + 0.25f * fade * (Wave(x * 1.6f) * Wave(z * 1.6f) - 0.25f);
        return {k * s.light, k * s.light, k * 1.1f * s.light};
    }
    const float a = std::atan2(dir.x, dir.z), e = std::atan2(dir.y, std::sqrt(dir.x * dir.x + dir.z * dir.z));
    const float k = 0.45f + 0.2f * Wave(a * 9.0f) * Wave(e * 7.0f);
    return {k * 0.8f * s.light, k * 0.9f * s.light, k * 1.2f * s.light};
}

using Image = std::vector<uint8_t>;  // kH rows of kW RGBX

uint32_t g_random = 12345;
int Random(int n) {
    g_random = g_random * 1664525u + 1013904223u;
    return static_cast<int>((g_random >> 8) % static_cast<uint32_t>(n));
}

Image Draw(const Scene& s, const Camera& cam, int eye, int noise) {
    Image out(static_cast<size_t>(kCells) * 4);
    constexpr int kSub = 3;
    const View& v = kViews[eye];
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            Colour sum;
            for (int k = 0; k < kSub * kSub; ++k) {
                const float px = (static_cast<float>(x) + (static_cast<float>(k % kSub) + 0.5f) / kSub) / kW;
                const float py = (static_cast<float>(y) + (static_cast<float>(k / kSub) + 0.5f) / kSub) / kH;
                const Colour c = Trace(s, cam, eye, v.l + px * (v.r - v.l), v.u - py * (v.u - v.d));
                sum.r += c.r;
                sum.g += c.g;
                sum.b += c.b;
            }
            uint8_t* p = out.data() + (static_cast<size_t>(y) * kW + x) * 4;
            const float values[3] = {sum.r, sum.g, sum.b};
            for (int c = 0; c < 3; ++c) {
                const float value = values[c] / (kSub * kSub) * 255.0f + static_cast<float>(noise ? Random(noise * 2 + 1) - noise : 0);
                p[c] = static_cast<uint8_t>(value < 0 ? 0 : value > 255 ? 255 : value + 0.5f);
            }
        }
    return out;
}

struct Frame {
    Scene scene[2];
    Camera cam;        // the camera the mod says it was drawn with
    Camera drawn[2];   // the one it really was
    uint32_t notes = 0;
    uint64_t gameSkip = 0, headSkip = 0;
    std::function<void(Image[2])> after;  // what else happens to the picture
};

struct Result {
    Second total;                 // everything summed
    std::vector<Finding> found;
};

Result Play(int frames, const std::function<void(int, Frame&)>& make, const Config& cfg = ParseConfig("on"), int noise = 1) {
    auto meter = std::make_unique<Meter>();
    Result r;
    uint64_t game = 1000, head = 5000;
    for (int i = 0; i < frames; ++i) {
        Frame f;
        make(i, f);
        Image image[2];
        for (int e = 0; e < 2; ++e) image[e] = Draw(f.scene[e], f.drawn[e], e, noise);
        if (f.after) f.after(image);
        PairInfo p;
        p.seq = static_cast<uint64_t>(i) + 1;
        p.gameFrame = game += 1 + f.gameSkip;
        p.headFrame = head += 1 + f.headSkip;
        p.ms = static_cast<double>(p.headFrame) * 1000.0 / 120.0;
        p.notes = f.notes;
        p.view[0] = kViews[0];
        p.view[1] = kViews[1];
        p.haveCamera = true;
        const V3 rows[4] = {f.cam.Right(), f.cam.Up(), f.cam.Forward(), f.cam.at};
        for (int k = 0; k < 4; ++k) {
            p.world[k * 4] = rows[k].x;
            p.world[k * 4 + 1] = rows[k].y;
            p.world[k * 4 + 2] = rows[k].z;
            p.world[k * 4 + 3] = k == 3 ? 1.0f : 0.0f;
        }
        p.shift = kShift;
        const uint8_t* const eyes[2] = {image[0].data(), image[1].data()};
        Finding out;
        if (meter->Push(p, eyes, kW * 4, cfg, nullptr, &out)) r.found.push_back(out);
    }
    r.total = meter->Take();
    return r;
}

void Same(Frame& f, const Camera& c) { f.cam = f.drawn[0] = f.drawn[1] = c; }

int Flickers(const Result& r) { return static_cast<int>(r.total.flicker); }
std::optional<Finding> First(const Result& r) {
    for (const Finding& f : r.found)
        if (f.flicker) return f;
    return std::nullopt;
}
void Print(const char* name, const Result& r) {
    std::printf("      [%s] %s\n      [%s] %s\n", name, SecondText(r.total, 0).c_str(), name, SecondMore(r.total).c_str());
}

float Rad(float deg) { return deg * 3.14159265f / 180.0f; }

}  // namespace

int main() {
    // ---- What must not count ----
    {
        const Result r = Play(200, [](int, Frame& f) { Same(f, Camera{}); }, ParseConfig("on"), 2);
        Print("still", r);
        Check(r.total.judged == 198 && Flickers(r) == 0 && r.total.jumps == 0, "standing still, with noise: nothing flickers");
        Check(r.total.lasting == 0, "... and the two eyes agree (the arm at 0.9 m is within what their distance explains)");
    }
    {
        const Result r = Play(160, [](int i, Frame& f) {
            Camera c;
            c.yaw = Rad(1.0f) * static_cast<float>(i);  // 120 deg a second
            Same(f, c);
        });
        Print("pan", r);
        Check(Flickers(r) == 0, "a steady pan, 120 deg a second: nothing flickers");
        Check(r.total.lasting == 0, "... and the two eyes agree");
    }
    {
        const Result r = Play(160, [](int i, Frame& f) {
            Camera c;
            c.yaw = Rad(70.0f) * std::sin(static_cast<float>(i) * 0.05f);  // up to 420 deg a second, back and forth
            c.pitch = Rad(12.0f) * std::sin(static_cast<float>(i) * 0.09f);
            Same(f, c);
        });
        Print("whip", r);
        Check(Flickers(r) <= 1, "a head thrown about, up to 420 deg a second: next to nothing flickers");
    }
    {
        const Result r = Play(120, [](int i, Frame& f) {
            Camera c;
            c.at = {-14.0f + 0.25f * static_cast<float>(i), 9.0f + 2.0f * std::sin(static_cast<float>(i) * 0.05f), 0.1f * static_cast<float>(i) - 12.0f};
            c.yaw = Rad(0.3f) * static_cast<float>(i) - Rad(18.0f);
            Same(f, c);
        });
        Print("flight", r);
        Check(Flickers(r) <= 1, "a boost past the pillars, 32 m a second, turning: next to nothing flickers");
    }
    {
        const Result r = Play(120, [](int, Frame& f) {
            Same(f, Camera{});
            f.after = [](Image image[2]) {
                for (int s = 0; s < 40; ++s) {  // forty sparks, elsewhere in every frame, in both eyes
                    const int x = Random(kW), y = Random(kH);
                    for (int e = 0; e < 2; ++e) std::memset(image[e].data() + (y * kW + x) * 4, 255, 3);
                }
            };
        });
        Print("sparks", r);
        Check(Flickers(r) == 0, "forty sparks a frame: too small to count");
    }
    {
        const Result r = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            f.scene[0].door = f.scene[1].door = i >= 30;
        });
        Check(Flickers(r) == 0, "a light that goes on and stays on: no flicker");
    }

    // ---- What must ----
    auto badArm = [](int eyes, int at, uint32_t notes, uint32_t notesElse) {
        return [=](int i, Frame& f) {
            Same(f, Camera{});
            f.notes = i == at ? notes : notesElse;
            for (int e = 0; e < 2; ++e)
                if (i == at && (eyes >> e & 1)) f.scene[e].armSide = 0.25f;
        };
    };
    {
        const Result r = Play(60, badArm(2, 30, 0, 0));
        Print("one bad frame, right", r);
        const std::optional<Finding> f = First(r);
        Check(Flickers(r) == 1 && f && f->seq[1] == 31, "the arm elsewhere for one frame in the right eye: that frame, and only that");
        Check(f && f->eye == Eye::Right && f->tiles[0] == 0 && f->tiles[1] >= 2, "... in the right eye only");
        Check(f && f->cause == Cause::None && r.total.cause[static_cast<int>(Cause::None)] == 1, "... with no known cause");
        // The plate: 0.28 to 0.78 below the axis at distance 1, so rows 41 to 58 of 80, columns 32 to 48: the middle ninth.
        Check(f && f->region == 4, "... in the middle ninth, where the arm is");
        if (f) std::printf("      %s\n", FindingText(*f).c_str());
        const std::optional<Finding> l = First(Play(60, badArm(1, 30, 0, 0)));
        Check(l && l->eye == Eye::Left, "the same in the left eye: left only");
        const std::optional<Finding> b = First(Play(60, badArm(3, 30, 0, 0)));
        Check(b && b->eye == Eye::Both, "in both: both");
    }
    {
        const std::optional<Finding> f = First(Play(60, badArm(3, 30, kNoteArmsNoPose, kNoteArms)));
        Check(f && f->cause == Cause::Arms && f->odd == (kNoteArms | kNoteArmsNoPose), "the arms' note missing in that frame alone: the arm write");
        const std::optional<Finding> same = First(Play(60, badArm(3, 30, kNoteArms | kNoteNoCamera, kNoteArms | kNoteNoCamera)));
        Check(same && same->cause == Cause::None, "a note that every frame has is no cause");
        const std::optional<Finding> right = First(Play(60, badArm(2, 30, kNoteArms | kNoteRightPart, kNoteArms)));
        Check(right && right->cause == Cause::Right, "some of the right eye's constants left alone in that frame alone: that");
        const std::optional<Finding> cam = First(Play(60, badArm(3, 30, kNoteOtherCamera | kNoteRightPart, 0)));
        Check(cam && cam->cause == Cause::Camera, "the camera guard's word goes first");
    }
    {
        // The change at 30 stays: A-B-B, no flicker; the note's change stays too.
        const Result r = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            f.scene[0].armSide = f.scene[1].armSide = i >= 30 ? 0.25f : 0.0f;
        });
        Check(Flickers(r) == 0, "the arm moves once and stays: no flicker");
    }
    {
        const Result r = Play(90, [](int i, Frame& f) {
            Camera c;
            c.yaw = Rad(0.5f) * static_cast<float>(i);
            Same(f, c);
            if (i == 45) f.scene[1].armSide = 0.25f;
        });
        const std::optional<Finding> f = First(r);
        Print("bad frame in a pan", r);
        Check(Flickers(r) == 1 && f && f->eye == Eye::Right, "one bad frame in the right eye in the middle of a pan (60 deg a second): found");
    }
    {
        const Result r = Play(120, [](int i, Frame& f) {
            Camera c;
            c.at = {-14.0f + 0.25f * static_cast<float>(i), 9.0f, 0.1f * static_cast<float>(i) - 12.0f};
            c.yaw = Rad(0.3f) * static_cast<float>(i) - Rad(18.0f);
            Same(f, c);
            if (i == 60) f.scene[1].armSide = 0.25f;
        });
        const std::optional<Finding> f = First(r);
        if (f) std::printf("      %s\n", FindingText(*f).c_str());
        Check(Flickers(r) == 1 && f && f->seq[1] == 61 && f->eye == Eye::Right, "the same in the middle of a boost (32 m a second, turning): found");
    }
    {
        // One frame drawn from another place than the mod says, both eyes: the guard's case.
        const Result r = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            if (i == 30)
                for (Camera& c : f.drawn) c.yaw = Rad(4.0f);
            if (i == 30) f.notes = kNoteOtherCamera;
        });
        const std::optional<Finding> f = First(r);
        Print("another camera", r);
        Check(Flickers(r) == 1 && f && f->eye == Eye::Both && f->whole && f->cause == Cause::Camera,
              "one frame drawn from another camera (4 deg off): both eyes, over a quarter of the picture, another camera");
    }
    {
        const Result r = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            f.scene[0].light = f.scene[1].light = i == 30 ? 1.04f : 1.0f;
        });
        Print("brightness", r);
        Check(r.total.jumps == 1 && r.total.jumpMost > 1.5f, "the whole picture 4 % brighter for one frame: one brightness jump");
        const Result stays = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            f.scene[0].light = f.scene[1].light = i >= 30 ? 1.1f : 1.0f;
        });
        Check(stays.total.jumps == 0 && Flickers(stays) == 0, "brighter from then on: none");
    }
    {
        const Result r = Play(60, [](int i, Frame& f) {
            Same(f, Camera{});
            if (i != 30) return;
            f.after = [](Image image[2]) {  // a shot's flash: 16 x 16 cells
                for (int e = 0; e < 2; ++e)
                    for (int y = 20; y < 36; ++y) std::memset(image[e].data() + (y * kW + 30) * 4, 250, 16 * 4);
            };
        });
        const std::optional<Finding> f = First(r);
        Check(f && f->brighter && r.total.brighter == 1, "a flash of light for one frame: said to be only brighter");
    }

    // ---- The two eyes ----
    {
        const Result r = Play(240, [](int, Frame& f) {
            Same(f, Camera{});
            f.scene[1].pillar[1] = false;
        });
        Print("missing in the right eye", r);
        Check(Flickers(r) == 0 && r.total.lasting >= 4, "an object that only the left eye has: left and right differ for good");
        bool said = false;
        for (const Finding& f : r.found) said |= f.sides;
        Check(said, "... said once, and worth a picture");
    }
    {
        const Result r = Play(240, [](int, Frame& f) {
            Same(f, Camera{});
            f.scene[1].light = 0.75f;  // the right eye without some of the light
        });
        Print("darker right eye", r);
        Check(r.total.lasting >= 20 && r.total.right < -10, "the right eye darker all over: said, with the sign");
    }
    {
        const Result r = Play(240, [](int i, Frame& f) {
            Camera c;
            c.at.x = 0.03f * static_cast<float>(i);
            c.yaw = Rad(0.2f) * static_cast<float>(i);
            Same(f, c);
        });
        Check(r.total.lasting == 0, "walking and turning past pillars from 8 m on: the two eyes agree");
    }

    // ---- Repeats and skips ----
    {
        const Result r = Play(60, [&](int i, Frame& f) {
            badArm(3, 30, 0, 0)(i, f);
            if (i == 30) f.headSkip = 1;  // the pair before stayed a second frame
            if (i == 31) f.gameSkip = 2;
        });
        const std::optional<Finding> f = First(r);
        Check(r.total.repeats == 1 && r.total.skips == 2, "a pair shown twice and two game frames never shown are counted");
        Check(f && f->repeated && f->skipped && f->cause == Cause::None && r.total.noneRepeated == 1 && r.total.noneSkipped == 1,
              "... and said beside the flicker, but are not its cause");
    }

    // ---- The switch file ----
    {
        Check(!ParseConfig("").on && !ParseConfig("# on").on && !ParseConfig("level 5").on, "an empty file, or one without `on`: off");
        const Config c = ParseConfig("ON\r\nlevel 9 tiles 4 # a comment snap\nlist");
        Check(c.on && c.level == 9 && c.tiles == 4 && c.list && c.pictures == 0 && c.errors.empty(), "on level 9 tiles 4 list");
        Check(ParseConfig("snap").pictures == kPicturesDefault && ParseConfig("snap").on && ParseConfig("snap 3 level 8").pictures == 3 &&
                  ParseConfig("snap 3 level 8").level == 8,
              "snap, snap 3");
        Check(!ParseConfig("on snap off").on, "`off` anywhere: off");
        const Config bad = ParseConfig("on level 900 tiles wobble");
        Check(bad.on && bad.level == 6 && bad.tiles == 2 && bad.errors.size() == 3, "wrong numbers and words are said and ignored");
    }

    // ---- The notebook ----
    {
        auto book = std::make_unique<NoteBook>();
        float world[16] = {};
        world[0] = 7;
        FrameNote n;
        book->Open(41, kNoteArms, world, 0.06f);
        book->Add(41, kNoteRightPart);
        book->Add(40, kNoteEarly);  // not open
        Check(book->Read(41, &n) && n.bits == (kNoteArms | kNoteRightPart) && n.haveCamera && n.world[0] == 7 && n.shift == 0.06f,
              "a frame's notes come back, also those added later");
        Check(!book->Read(40, &n) && !book->Read(0, &n), "a frame never opened has none");
        book->Open(41 + NoteBook::kSize, 0, nullptr, 0);
        Check(!book->Read(41, &n) && book->Read(41 + NoteBook::kSize, &n) && !n.haveCamera, "the oldest make room");

        std::atomic<bool> stop{false};
        std::atomic<uint64_t> newest{1000};
        std::thread writer([&] {
            for (uint64_t f = 1001; f < 400000; ++f) {
                float w[16];
                for (float& v : w) v = static_cast<float>(f);
                book->Open(f, static_cast<uint32_t>(f & 0xFF), w, static_cast<float>(f));
                newest.store(f, std::memory_order_release);
            }
            stop = true;
        });
        uint64_t reads = 0, torn = 0;
        while (!stop) {
            const uint64_t f = newest.load(std::memory_order_acquire) - reads % (NoteBook::kSize + 20);
            FrameNote got;
            if (!book->Read(f, &got)) {
                ++reads;
                continue;
            }
            ++reads;
            bool same = got.bits == (f & 0xFF) && got.shift == static_cast<float>(f);
            for (const float v : got.world) same &= v == static_cast<float>(f);
            torn += !same;
        }
        writer.join();
        Check(reads > 100 && torn == 0, "read while another thread writes: never a mix of two frames");
    }

    // ---- The picture ----
    {
        Finding f;
        f.pair.gameFrame = 123456;
        f.eye = Eye::Right;
        f.marked[1][0] = true;
        std::vector<uint8_t> image[6];
        for (int i = 0; i < 6; ++i) image[i].assign(160 * 160 * 4, static_cast<uint8_t>(20 + i * 10));
        const Sheet s = MakeSheet(f, image, 160, 160);
        auto at = [&](uint32_t x, uint32_t y) { return s.px.data() + (static_cast<size_t>(y) * s.w + x) * 4; };
        Check(s.w == 160 * 3 + 16 && s.h == 160 * 2 + 8, "the sheet: three pairs side by side, the left eye above the right");
        Check(at(5, 5)[0] == 20 && at(5, 175)[0] == 30 && at(173, 5)[0] == 40 && at(341, 175)[0] == 70, "each image in its place");
        Check(at(168, 168)[0] == 255 && at(168, 168)[1] == 0 && at(172, 172)[0] == 50 && at(168, 0)[0] == 40,
              "a red line round the tile found, in the middle pair of that eye only");
        Check(PictureName(14, 35, 1, 250, f) == "143501-250_f123456_right-eye-only_no-known-cause.png", "the picture's name");
    }

    // ---- What it costs ----
    {
        std::vector<Image> pair;
        for (int i = 0; i < 4; ++i) {
            Camera c;
            c.at.x = 0.3f * static_cast<float>(i);
            c.yaw = Rad(2.0f) * static_cast<float>(i);
            for (int e = 0; e < 2; ++e) pair.push_back(Draw(Scene{}, c, e, 1));
        }
        auto meter = std::make_unique<Meter>();
        const Config cfg = ParseConfig("on");
        const auto t0 = std::chrono::steady_clock::now();
        constexpr int kPushes = 2000;
        for (int i = 0; i < kPushes; ++i) {
            Camera c;
            c.at.x = 0.3f * static_cast<float>(i % 4);
            c.yaw = Rad(2.0f) * static_cast<float>(i % 4);
            PairInfo p;
            p.seq = p.gameFrame = p.headFrame = static_cast<uint64_t>(i) + 1;
            p.ms = i * 8.3;
            p.view[0] = kViews[0];
            p.view[1] = kViews[1];
            p.haveCamera = true;
            const V3 rows[4] = {c.Right(), c.Up(), c.Forward(), c.at};
            for (int k = 0; k < 4; ++k) {
                p.world[k * 4] = rows[k].x;
                p.world[k * 4 + 1] = rows[k].y;
                p.world[k * 4 + 2] = rows[k].z;
            }
            p.shift = kShift;
            const uint8_t* const eyes[2] = {pair[static_cast<size_t>(i % 4) * 2].data(), pair[static_cast<size_t>(i % 4) * 2 + 1].data()};
            Finding out;
            meter->Push(p, eyes, kW * 4, cfg, nullptr, &out);
        }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / kPushes;
        std::printf("      a pair costs the meter's thread %.0f us while turning and moving\n", us);
        Check(us < 3000, "far under a frame's time");
    }

    std::printf("%s (%d failure(s))\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
