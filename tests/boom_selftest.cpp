// An enemy blows up (docs/BOOM.md): how the fire grows, cools and thins, what flies out of it, the words, the way in from another thread,
// the rule for flashes, and the picture on the software device.
//   boom_selftest                  everything
//   boom_selftest --png <folder>   and pictures: 0.05 to 3 s after, from 20 and 80 m, in a grey hall and under a bright sky
//   boom_selftest --gpu            only its cost on the PC's own card
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "boom/BoomConfig.h"
#include "boom/BoomDeath.h"
#include "boom/BoomNoise.h"
#include "boom/BoomPass.h"
#include "draw_rig.h"

using namespace rv::boom;
namespace blade = rv::blade;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

rig::Eye EyeOf(V3 at, V3 look, float shift, float p00 = 0.8f, float p11 = 0.85f) {
    const V3 f = UnitOr(look, {0, 0, 1}), r = UnitOr(Cross({0, 1, 0}, f), {1, 0, 0}), u = Cross(f, r);
    const float m[16] = {r.x, r.y, r.z, 0, u.x, u.y, u.z, 0, f.x, f.y, f.z, 0, at.x, at.y, at.z, 1};
    return rv::reload::MakeEye(m, shift, p00, p11);
}

// ---- Places to look at it in -----------------------------------------------------------------------------------------------------------

struct Box {
    V3 lo, hi, colour;
};
// A floor, and either a grey hall around it or a bright sky over it. With an AC of boxes in it, or not.
struct World {
    std::vector<Box> boxes;
    bool sky = false;
    float wallZ = 130, side = 60, roof = 48;

    static float Display(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f; }
    void Paint(V3 from, V3 ray, float rgb[3], float* metres) const {
        const V3 sun = UnitOr({-0.4f, 0.8f, -0.45f}, {0, 1, 0});
        float t = 9000;
        V3 n{0, 0, -1}, c = sky ? V3{0.50f, 0.58f, 0.70f} * (0.65f + 0.5f * std::clamp(1.0f - ray.y * 1.4f, 0.0f, 1.0f)) : V3{};
        bool lit = true;
        auto hit = [&](float at, V3 face, V3 colour) {
            if (at <= 0 || at >= t) return false;
            t = at;
            n = face;
            c = colour;
            lit = false;
            return true;
        };
        auto line = [](float v, float each, float wide) { return std::fabs(v / each - std::round(v / each)) * each < wide; };
        const float down = ray.y < -1e-5f ? -from.y / ray.y : -1;
        const V3 floor = from + ray * down;
        hit(down, {0, 1, 0}, sky ? V3{0.17f, 0.155f, 0.135f} * (0.85f + 0.15f * std::sin(floor.x * 0.31f) * std::sin(floor.z * 0.23f))
                                 : line(floor.x, 6, 0.10f) || line(floor.z, 6, 0.10f) ? V3{0.05f, 0.16f, 0.20f} : V3{0.045f, 0.055f, 0.065f});
        if (!sky) {
            const float back = (wallZ - from.z) / ray.z, left = (-side - from.x) / ray.x, right = (side - from.x) / ray.x, up = (roof - from.y) / ray.y;
            if (ray.z > 0) {
                const V3 p = from + ray * back;
                hit(back, {0, 0, -1}, line(p.x, 12, 0.6f) || line(p.y, 11, 0.4f) ? V3{0.03f, 0.03f, 0.035f} : V3{0.09f, 0.092f, 0.10f});
            }
            if (ray.x < 0) hit(left, {1, 0, 0}, {0.08f, 0.08f, 0.085f});
            if (ray.x > 0) hit(right, {-1, 0, 0}, {0.11f, 0.11f, 0.115f});
            if (ray.y > 0) {
                const V3 p = from + ray * up;
                if (hit(up, {0, -1, 0}, {0.06f, 0.06f, 0.065f}) && line(p.x, 7, 0.35f) && line(p.z, 7, 0.35f)) c = {3, 3, 2.9f};
            }
        }
        for (const Box& b : boxes) {
            float in = 0, out = 1e9f;
            V3 face;
            const float o[3] = {from.x, from.y, from.z}, d[3] = {ray.x, ray.y, ray.z}, lo[3] = {b.lo.x, b.lo.y, b.lo.z}, hi[3] = {b.hi.x, b.hi.y, b.hi.z};
            for (int k = 0; k < 3; ++k) {
                if (std::fabs(d[k]) < 1e-6f) {
                    if (o[k] < lo[k] || o[k] > hi[k]) out = -1;
                    continue;
                }
                float a = (lo[k] - o[k]) / d[k], z = (hi[k] - o[k]) / d[k];
                if (a > z) std::swap(a, z);
                if (a > in) {
                    in = a;
                    const float s = d[k] > 0 ? -1.0f : 1.0f;
                    face = {k == 0 ? s : 0, k == 1 ? s : 0, k == 2 ? s : 0};
                }
                out = std::min(out, z);
            }
            if (in < out) hit(in, face, b.colour);
        }
        const float light = lit ? 1.0f : (sky ? 0.45f + 0.75f * std::max(Dot(n, sun), 0.0f) : 0.55f + 0.45f * std::max(Dot(n, sun), 0.0f));
        rgb[0] = Display(std::min(c.x * light, 1.0f));
        rgb[1] = Display(std::min(c.y * light, 1.0f));
        rgb[2] = Display(std::min(c.z * light, 1.0f));
        *metres = t;
    }
    rig::Scene Of(const rig::Gpu& g, const rig::Eye& e) const {
        return rig::Make(g, e, [&](V3 ray, V3 from, float rgb[3], float* metres) { Paint(from, ray, rgb, metres); });
    }
    // An armoured core of boxes, 10 m tall, its middle at x, z.
    void Core(float x, float z, V3 paint = {0.13f, 0.12f, 0.11f}) {
        auto add = [&](float x0, float y0, float z0, float x1, float y1, float z1, float dark = 1) { boxes.push_back({{x + x0, y0, z + z0}, {x + x1, y1, z + z1}, paint * dark}); };
        add(-1.5f, 5.2f, -1.3f, 1.5f, 8.0f, 1.2f);
        add(-0.5f, 8.0f, -0.7f, 0.5f, 9.1f, 0.5f, 0.9f);
        add(-3.4f, 6.4f, -0.9f, -1.6f, 8.2f, 0.9f, 0.9f);
        add(1.6f, 6.4f, -0.9f, 3.4f, 8.2f, 0.9f, 0.9f);
        add(-3.2f, 3.6f, -0.7f, -2.0f, 6.4f, 0.6f, 0.7f);
        add(2.0f, 3.6f, -3.6f, 3.0f, 4.7f, 0.6f, 0.7f);
        add(-1.1f, 4.2f, -0.8f, 1.1f, 5.2f, 0.8f, 0.6f);
        add(-1.8f, 0.0f, -0.9f, -0.5f, 4.6f, 0.9f, 0.85f);
        add(0.5f, 0.0f, -0.9f, 1.8f, 4.6f, 0.9f, 0.85f);
    }
};

Blast BlastAt(V3 at, Kind kind = Kind::Gun) {
    Blast b;
    b.at = at;
    b.kind = kind;
    b.floor = 0;
    b.way = kind == Kind::Cut ? UnitOr({0.9f, -0.35f, 0.1f}, {}) : UnitOr({0.15f, -0.05f, 1}, {});
    return b;
}

// Blasts, and the pictures of them at any frame rate and world speed.
struct Sim {
    Story story;  // big: always on the heap
    Config c;
    StepIn in;
    double hz = 72;
    Shown shown;
    Sim() {
        c.on = true;
        in.now = 50;
        in.eye = {0, 9, 0};
        story.Step(in, c);
    }
    void Step() {
        in.now += 1 / hz;
        story.Step(in, c);
    }
    void Run(double seconds) {
        for (int i = 0, n = static_cast<int>(std::lround(seconds * hz)); i < n; ++i) Step();
    }
    bool Show() { return story.Show(in.eye, c, &shown); }
};

// ---- The words, the way in, the noise -----------------------------------------------------------------------------------------------------

void Words() {
    const ConfigParse none = ParseConfig("");
    Check(none.config.on && none.errors.empty() && none.config.test == Test::No && !none.config.deaths && none.config.size == 1, "an empty file is enough: on, as it should be, and only when it is told to");
    const ConfigParse all = ParseConfig("\xEF\xBB\xBFsize 1.5\r\nBright=0.7\nsmoke 0 # none\nsplinters 2\nring 0.5\nlight 0\nflash off\ndeaths\nafter 2\nlog off\ntest end\n");
    const Config& c = all.config;
    Check(all.errors.empty() && c.size == 1.5f && c.bright == 0.7f && c.smoke == 0 && c.splinters == 2 && c.ring == 0.5f && c.light == 0 && !c.flash && c.deaths && c.after == 2 && !c.log && c.test == Test::End,
          "each word");
    const char* tests[] = {"test", "test gun", "test cut", "test stab", "test end", "test off"};
    const Test want[] = {Test::Gun, Test::Gun, Test::Cut, Test::Stab, Test::End, Test::No};
    bool ok = true;
    for (int i = 0; i < 6; ++i) ok = ok && ParseConfig(tests[i]).config.test == want[i] && ParseConfig(tests[i]).errors.empty();
    Check(ok, "each test");
    const ConfigParse bad = ParseConfig("size 9\nsize\nboom\ntest fish\nflash 3\nbright 1x\n");
    Check(bad.config.on && bad.config.size == 1 && bad.config.bright == 1 && bad.config.flash && bad.config.test == Test::No && std::count(bad.errors.begin(), bad.errors.end(), ';') == 5,
          "nonsense is said, and changes nothing");
    Check(!ParseConfig("size 2\noff\n").config.on && ParseConfig("off\non").config.on, "off, and on again");
}

void WayIn() {
    auto box = std::make_unique<DropBox<uint32_t, 32>>();
    uint32_t v = 0;
    int put = 0;
    while (put < 100 && box->Put(static_cast<uint32_t>(put))) ++put;
    bool inOrder = true;
    int got = 0;
    while (box->Take(&v)) inOrder = inOrder && v == static_cast<uint32_t>(got++);
    Check(put == 32 && got == 32 && inOrder && !box->Take(&v), "32 wait at the most, the next is refused, and they come out in their order");
    // Four threads at once against one that reads: nothing is lost that was taken in, nothing comes twice, and each thread's own stay in order.
    constexpr uint32_t kEach = 20000;
    std::atomic<uint32_t> busy{4};
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);  // a box that jams is a failure, not a test without an end
    auto late = [&] { return std::chrono::steady_clock::now() > until; };
    std::vector<std::thread> threads;
    for (uint32_t t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            for (uint32_t i = 1; i <= kEach; ++i)
                while (!box->Put(t << 24 | i) && !late()) std::this_thread::yield();
            busy.fetch_sub(1);
        });
    uint32_t last[4] = {}, count = 0;
    bool right = true;
    while (true) {
        const bool done = busy.load() == 0;
        while (box->Take(&v)) {
            right = right && (v & 0xFFFFFF) == last[v >> 24] + 1;
            last[v >> 24] = v & 0xFFFFFF;
            ++count;
        }
        if (done) break;
        std::this_thread::yield();
    }
    for (std::thread& t : threads) t.join();
    Check(right && count == 4 * kEach, "from four threads at once: each once, none lost, none before its time");
}

void Rough() {
    const NoiseCube a = MakeNoise(), b = MakeNoise();
    Check(a.mip[0] == b.mip[0] && a.mip[0].size() == 64u * 64 * 64 * 2 && a.mip[4].size() == 4u * 4 * 4 * 2, "the noise is the same each time");
    auto at = [&](int x, int y, int z, int k) { return static_cast<int>(a.mip[0][(static_cast<size_t>(z) * 64 + static_cast<size_t>(y)) * 128 + static_cast<size_t>(x) * 2 + static_cast<size_t>(k)]); };
    // Over the cube's edge it goes on as it does inside.
    double seam = 0, inside = 0;
    int lo[2] = {255, 255}, hi[2] = {};
    double mean[2] = {};
    for (int i = 0; i < 64; ++i)
        for (int j = 0; j < 64; ++j)
            for (int k = 0; k < 2; ++k) {
                seam += std::abs(at(0, i, j, k) - at(63, i, j, k)) + std::abs(at(i, 0, j, k) - at(i, 63, j, k)) + std::abs(at(i, j, 0, k) - at(i, j, 63, k));
                inside += std::abs(at(20, i, j, k) - at(21, i, j, k)) + std::abs(at(i, 40, j, k) - at(i, 41, j, k)) + std::abs(at(i, j, 9, k) - at(i, j, 10, k));
                for (int z = 0; z < 64; z += 7) {
                    lo[k] = std::min(lo[k], at(i, j, z, k));
                    hi[k] = std::max(hi[k], at(i, j, z, k));
                    mean[k] += at(i, j, z, k) / 255.0 / (64 * 64 * 10);
                }
            }
    std::printf("      from one place to the next %.1f of 255 over its edge, %.1f inside; lumps %d to %d, %.2f on the whole; stains %d to %d, %.2f\n", seam / (64 * 64 * 6), inside / (64 * 64 * 6), lo[0], hi[0],
                mean[0], lo[1], hi[1], mean[1]);
    Check(seam < 1.3 * inside && lo[0] == 0 && hi[0] == 255 && lo[1] == 0 && hi[1] == 255 && std::fabs(mean[0] - 0.5) < 0.15 && std::fabs(mean[1] - 0.5) < 0.12, "it fits onto itself, and uses its whole range");
}

// ---- What happens when -----------------------------------------------------------------------------------------------------------------------

// The largest difference between two pictures' fires, metres and heat.
double Apart(const Shown& a, const Shown& b) {
    if (a.balls != b.balls || a.rings != b.rings || a.splinters != b.splinters || a.trails != b.trails) return 1e9;
    double worst = 0;
    for (int i = 0; i < a.balls; ++i) {
        const Ball &p = a.ball[i], &q = b.ball[i];
        for (int n = 0; n < p.lobes; ++n) {
            worst = std::max(worst, static_cast<double>(Len(p.lobe[n] - q.lobe[n])));
            worst = std::max(worst, std::fabs(static_cast<double>(p.radius[n] - q.radius[n])));
            worst = std::max(worst, std::fabs(static_cast<double>(p.heat[n] - q.heat[n])));
        }
        worst = std::max(worst, std::fabs(static_cast<double>(p.dense - q.dense)));
    }
    for (int i = 0; i < a.rings; ++i) worst = std::max(worst, std::fabs(static_cast<double>(a.ring[i].radius - b.ring[i].radius)));
    for (int i = 0; i < a.splinters; ++i)
        worst = std::max(worst, static_cast<double>(Len(rv::sparks::PlaceOf(a.splinter[i], a.clock - a.splinter[i].born) - rv::sparks::PlaceOf(b.splinter[i], b.clock - b.splinter[i].born))));
    return worst;
}
float Hottest(const Ball& b) { return *std::max_element(b.heat, b.heat + b.lobes); }

void Happens() {
    // The same at every frame rate.
    std::unique_ptr<Sim> at[3];
    const double hz[3] = {30, 72, 144};
    double worst = 0;
    for (const double age : {0.1, 0.5, 1.5}) {
        for (int i = 0; i < 3; ++i) {
            at[i] = std::make_unique<Sim>();
            at[i]->hz = hz[i];
            at[i]->story.Go(BlastAt({0, 5.4f, 30}), at[i]->c);
            // 30 and 72 meet every sixth of a second: the last step is made as long as it has to be.
            const double start = at[i]->in.now;
            while (start + age - at[i]->in.now > 1 / hz[i]) at[i]->Step();
            at[i]->in.now = start + age;
            at[i]->story.Step(at[i]->in, at[i]->c);
            at[i]->Show();
        }
        worst = std::max({worst, Apart(at[0]->shown, at[1]->shown), Apart(at[2]->shown, at[1]->shown)});
    }
    std::printf("      30, 72 and 144 frames a second: at most %.5f m apart\n", worst);
    Check(worst < 0.004, "the same explosion at every frame rate");

    // In slow motion it is slow, and its flash is not.
    auto slow = std::make_unique<Sim>(), fast = std::make_unique<Sim>();
    for (Sim* s : {slow.get(), fast.get()}) {
        s->hz = 200;
        s->story.Go(BlastAt({0, 5.4f, 30}), s->c);
    }
    slow->in.speed = 0.3f;
    slow->Run(0.5);
    fast->Run(0.15);
    slow->Show();
    fast->Show();
    const double apart = Apart(slow->shown, fast->shown);
    std::printf("      half a second at 0.3 of the world's speed against 0.15 s: %.5f m apart; its light %.3f and %.3f\n", apart, static_cast<double>(slow->shown.light[0].air), static_cast<double>(fast->shown.light[0].air));
    Check(apart < 0.001 && slow->shown.light[0].air < 0.8f * fast->shown.light[0].air, "slow motion slows the fire down, and the flash goes by the headset's time");

    // How it goes: out at once, then ever slower; hot, then cold; thick, then nothing; up.
    auto s = std::make_unique<Sim>();
    s->hz = 200;
    s->story.Go(BlastAt({0, 5.4f, 30}), s->c);
    float heat = 9, bound = 0, top[4] = {}, dense[4] = {}, hot[4] = {}, wide[4] = {};
    bool cools = true, grows = true, within = true;
    double over = -1;
    for (int i = 0; i < 1400; ++i) {
        s->Step();
        const float t = static_cast<float>(i + 1) / 200;
        if (!s->Show()) {
            if (over < 0) over = static_cast<double>(t);
            continue;
        }
        if (!s->shown.balls) continue;
        const Ball& b = s->shown.ball[0];
        if (t > 0.12f) cools = cools && Hottest(b) <= heat + 1e-4f;
        heat = Hottest(b);
        if (t < 1.5f) grows = grows && b.bound >= bound - 1e-3f;
        bound = b.bound;
        // Never larger than what was thought of when the card's time was measured.
        within = within && b.bound < 2.1f * 10.0f && b.soft > 0 && b.swell > 0;
        for (int k = 0; k < 4; ++k)
            if (std::fabs(t - (k == 0 ? 0.1f : k == 1 ? 0.5f : k == 2 ? 1.5f : 3.0f)) < 0.002f) {
                for (int n = 0; n < b.lobes; ++n) top[k] = std::max(top[k], b.origin.y + b.lobe[n].y + b.radius[n]);
                dense[k] = b.dense;
                hot[k] = heat;
                wide[k] = b.bound;
            }
    }
    std::printf("      a 10 m AC, 0.1, 0.5, 1.5 and 3 s after: round it %.1f %.1f %.1f %.1f m, up to %.1f %.1f %.1f %.1f m; heat %.2f %.2f %.2f %.2f; %.2f %.2f %.2f %.3f of it hidden by a metre; nothing left after %.2f s\n",
                static_cast<double>(wide[0]), static_cast<double>(wide[1]), static_cast<double>(wide[2]), static_cast<double>(wide[3]), static_cast<double>(top[0]), static_cast<double>(top[1]), static_cast<double>(top[2]),
                static_cast<double>(top[3]), static_cast<double>(hot[0]), static_cast<double>(hot[1]), static_cast<double>(hot[2]), static_cast<double>(hot[3]), 1 - std::exp(-static_cast<double>(dense[0])),
                1 - std::exp(-static_cast<double>(dense[1])), 1 - std::exp(-static_cast<double>(dense[2])), 1 - std::exp(-static_cast<double>(dense[3])), over);
    Check(cools && grows && within, "it grows without a jump back, and only cools");
    Check(wide[1] > 1.4f * wide[0] && top[1] > 12 && top[2] > top[1] + 3 && hot[0] > 0.9f && hot[1] < 0.8f && hot[2] < 0.25f && dense[2] < 0.6f * dense[1] && dense[3] < 0.12f * dense[1],
          "out at once, half cooled after half a second, dark smoke that rises, thin after three");
    Check(over > 2.5 && over < 5.0 && !s->story.Busy(), "and then nothing of it is left");

    // The small one of a small machine, and what a sword makes.
    auto big = std::make_unique<Sim>(), little = std::make_unique<Sim>();
    Blast b = BlastAt({0, 2.8f, 30});
    b.width = 3;
    b.height = 5;
    little->story.Go(b, little->c);
    big->story.Go(BlastAt({0, 5.4f, 30}), big->c);
    const Told a = big->story.Last(), z = little->story.Last();
    Check(a.burst && z.burst && a.size > 9.5f && a.size < 11 && std::fabs(z.size / a.size - 0.5f) < 0.02f && a.ring && a.flash, "half the machine, half the fire");
    big->Run(3.6);
    little->Run(3.6 * 0.7071);
    Check(big->Show() == little->Show() || !little->shown.balls, "and it is over sooner: the root of its size");
    for (const Kind kind : {Kind::Cut, Kind::Stab}) {
        auto k = std::make_unique<Sim>();
        k->hz = 200;
        const Blast w = BlastAt({0, 7, 10}, kind);
        k->story.Go(w, k->c);
        const Told t = k->story.Last();
        k->Run(0.4);
        k->Show();
        const Ball& o = k->shown.ball[0];
        float along = 0, across = 0, on = -9, back = 9;
        for (int n = 0; n < o.lobes; ++n) {
            const float x = Dot(o.lobe[n], w.way);
            along += x * x;
            across += Len(o.lobe[n] - w.way * x) * Len(o.lobe[n] - w.way * x);
            on = std::max(on, x);
            back = std::min(back, x);
        }
        std::printf("      %s: %.1f m large, %.1f m on along the blow and %.1f m back, %.1f times as long as wide, %d splinters\n", kind == Kind::Cut ? "a cut" : "a stab", static_cast<double>(t.size),
                    static_cast<double>(on), static_cast<double>(-back), std::sqrt(static_cast<double>(along / across)), t.splinters);
        Check(t.size < 0.55f * a.size && !t.ring && !t.flash && k->shown.rings == 0 && along > 2.5f * across && on > 1.2f * -back && back < -0.5f && t.splinters < a.splinters / 3,
              kind == Kind::Cut ? "a cut's is small, flat along the cut, without a flash of its own" : "a stab's is small, out of the back and out of the wound");
    }
    // From a shot it leans away.
    {
        auto g = std::make_unique<Sim>(), e = std::make_unique<Sim>();
        Blast w = BlastAt({0, 5.4f, 30});
        w.way = {1, 0, 0};
        g->story.Go(w, g->c);
        w.kind = Kind::GivesWay;
        e->story.Go(w, e->c);
        g->Run(0.5);
        e->Run(0.5);
        g->Show();
        e->Show();
        auto mean = [](const Ball& o) {
            float x = 0;
            for (int n = 0; n < o.lobes; ++n) x += o.lobe[n].x / static_cast<float>(o.lobes);
            return x;
        };
        Check(mean(g->shown.ball[0]) > mean(e->shown.ball[0]) + 0.8f, "shot dead it goes away from the shot; a body that gives way goes to all sides");
    }
    // The ground.
    {
        auto g = std::make_unique<Sim>();
        g->hz = 200;
        Blast w = BlastAt({0, 14, 30});
        w.floor = 10;
        g->story.Go(w, g->c);
        bool ring = false, wider = true;
        float lowest = 1e9f;
        float lastRing = 0;
        int landed = 0;
        for (int i = 0; i < 600; ++i) {
            g->Step();
            g->Show();
            for (int n = 0; n < g->shown.balls; ++n)
                for (int l = 0; l < g->shown.ball[n].lobes; ++l) lowest = std::min(lowest, g->shown.ball[n].origin.y + g->shown.ball[n].lobe[l].y);
            for (int n = 0; n < g->shown.rings; ++n) {
                ring = ring || std::fabs(g->shown.ring[n].at.y - 10) < 1e-4f;
                wider = wider && g->shown.ring[n].radius >= lastRing;
                lastRing = g->shown.ring[n].radius;
            }
            for (int n = 0; n < g->shown.splinters; ++n) {
                const V3 p = rv::sparks::PlaceOf(g->shown.splinter[n], std::min(g->shown.clock - g->shown.splinter[n].born, g->shown.splinter[n].life));  // one that is out stays where it went out
                lowest = std::min(lowest, p.y);
                landed += p.y < 10.01f;
            }
        }
        // (An ember drifts a hand's breadth up and down also where it lies.)
        std::printf("      the ring of dust runs out to %.0f m; the lowest smoke or splinter is %.3f m over the ground, %d looks at a splinter on it\n", static_cast<double>(lastRing), static_cast<double>(lowest) - 10, landed);
        Check(lowest > 9.6f && ring && wider && lastRing > 15 && lastRing < 30 && landed > 100, "smoke and splinters stay on the ground, and the dust runs out along it");
        auto air = std::make_unique<Sim>();
        w.floor = kNoFloor;
        air->story.Go(w, air->c);
        air->Run(0.2);
        air->Show();
        Check(air->shown.balls == 1 && air->shown.rings == 0, "no ground known, no ring");
        w.floor = -20;
        air->Run(0.41);  // the next beat
        air->story.Go(w, air->c);
        air->Run(0.2);
        air->Show();
        Check(air->shown.balls == 2 && air->shown.rings == 0, "... nor when it is far below");
    }
    // Several at once.
    {
        auto g = std::make_unique<Sim>();
        for (int i = 0; i < 6; ++i) {
            g->story.Go(BlastAt({static_cast<float>(i) * 12 - 30, 5.4f, 40}), g->c);
            g->Run(i % 2 ? 0.41 : 0.02);
        }
        g->Show();
        const int six = g->shown.balls, many = g->shown.splinters;
        const float first = g->shown.ball[0].origin.x + g->shown.ball[1].origin.x;
        bool sorted = true;
        for (int i = 1; i < six; ++i) sorted = sorted && Len(g->shown.ball[i].origin - g->in.eye) <= Len(g->shown.ball[i - 1].origin - g->in.eye) + 1e-3f;
        g->Run(0.41);
        g->story.Go(BlastAt({50, 5.4f, 40}), g->c);
        g->Show();
        bool oldest = true;
        for (int i = 0; i < g->shown.balls; ++i) oldest = oldest && g->shown.ball[i].origin.x > -29;
        std::printf("      six at once: %d splinters, %d steps\n", many, g->shown.steps);
        Check(six == 6 && sorted && many > 700 && many <= kMostSplinters && g->shown.balls == 6 && oldest && std::isfinite(first), "six at once, the far ones first; at a seventh the oldest gives way");
        for (int i = 0; i < 40; ++i) g->story.Go(BlastAt({static_cast<float>(i), 5.4f, 20}), g->c);
        g->Run(0.4);
        g->Show();
        Check(g->shown.balls == 6 && g->shown.splinters <= kMostSplinters && g->shown.trails <= kMostTrails && g->story.Full() > 0 && g->shown.steps >= 18 && g->shown.steps < 30 && g->shown.halved,
              "forty in one frame: no more than there is room for, and the card gets less to do for each");
    }
    // It does not change to and fro between fine and coarse at one distance.
    {
        auto g = std::make_unique<Sim>();
        g->story.Go(BlastAt({0, 5.4f, 0}), g->c);
        g->Run(0.6);
        int changes = 0;
        bool was = false;
        for (int i = 0; i < 400; ++i) {
            const float away = 40 - 0.08f * static_cast<float>(i) + (i % 2 ? 0.8f : 0.0f);  // nearer, trembling
            g->in.eye = {0, 9, -away};
            g->Show();
            changes += g->shown.halved != was;
            was = g->shown.halved;
        }
        Check(was && changes == 1, "coarse from near, once, whatever the head does");
    }
    // Later, elsewhere, off.
    {
        auto g = std::make_unique<Sim>();
        g->hz = 100;
        Blast w = BlastAt({0, 5.4f, 30}, Kind::GivesWay);
        w.after = 0.5f;
        g->story.Go(w, g->c);
        g->in.speed = 0.5f;
        g->Run(0.9);
        const bool before = g->Show();
        g->Run(0.2);
        const bool now = g->Show();
        Check(!before && now && g->story.Busy(), "a body gives way after the world's seconds, not the headset's");
        // An AC that boosts at 229 m/s stays; another place does not.
        g->in.eye = {0, 9, 0};
        g->Step();
        for (int i = 0; i < 20; ++i) {
            g->in.eye.x += 3.2f;
            g->Step();
        }
        const bool boosting = g->Show();
        g->in.eye.x += 300;
        g->Step();
        Check(boosting && !g->Show(), "it stays as the pilot boosts by, and is gone when they are somewhere else at once");
        g->Run(0.41);
        g->story.Go(BlastAt({400, 5, 30}), g->c);
        g->Step();
        const bool there = g->Show();
        g->in.now += 1.5;
        g->Step();
        Check(there && !g->Show(), "after a pause of more than a second without a picture nothing old is shown");
        g->story.Go(BlastAt({400, 5, 30}), g->c);
        g->c.on = false;
        g->Step();
        Check(!g->Show() && !g->story.Busy(), "off: gone at once");
    }
    // Nonsense.
    {
        auto g = std::make_unique<Sim>();
        Blast w = BlastAt({std::nanf(""), 5, 30});
        g->story.Go(w, g->c);
        w = BlastAt({0, 5, 30});
        w.way = {std::nanf(""), 0, 0};
        g->story.Go(w, g->c);
        w = BlastAt({0, 5, 30});
        w.height = std::nanf("");
        g->story.Go(w, g->c);
        const bool nothing = !g->story.Busy();
        w = BlastAt({0, 5, 30});
        w.way = {};
        w.height = 900;
        w.strength = 50;
        w.speed = {500, 0, 0};
        g->story.Go(w, g->c);
        const float size = g->story.Last().size;
        g->Run(1);
        g->Show();
        bool fine = g->shown.balls == 1;
        for (int n = 0; n < g->shown.ball[0].lobes; ++n) fine = fine && Finite(g->shown.ball[0].lobe[n]) && std::isfinite(g->shown.ball[0].heat[n]) && Len(g->shown.ball[0].lobe[n]) < 80;
        Check(nothing && fine && size <= 24.01f, "nonsense makes nothing, and nothing makes one larger than 24 m");
    }
    // The words at work.
    {
        auto g = std::make_unique<Sim>();
        g->c.ring = g->c.light = g->c.splinters = 0;
        g->c.flash = false;
        g->c.size = 0.5f;
        g->story.Go(BlastAt({0, 5.4f, 30}), g->c);
        const Told t = g->story.Last();
        g->Run(0.1);
        g->Show();
        Check(!t.flash && t.size < 5.6f && t.splinters == 0 && g->shown.rings == 0 && g->shown.lights == 0 && g->shown.balls == 1, "size, splinters, ring, light and flash do what they say");
        auto h = std::make_unique<Sim>(), k = std::make_unique<Sim>();
        h->c.smoke = 0;
        for (Sim* m : {h.get(), k.get()}) {
            m->story.Go(BlastAt({0, 5.4f, 30}), m->c);
            m->Run(1.6);
            m->Show();
        }
        Check(h->shown.ball[0].dense < 0.05f * k->shown.ball[0].dense, "smoke 0: only the fire");
        for (const Test test : {Test::Gun, Test::Cut, Test::Stab, Test::End}) {
            auto m = std::make_unique<Sim>();
            m->c.test = test;
            m->in.floor = 0;
            m->in.ahead = UnitOr({1, -0.4f, 1}, {});
            int bursts = 0;
            float away = 0;
            Kind kind = Kind::Gun;
            for (int i = 0; i < 72 * 11; ++i) {
                m->Step();
                if (!m->story.Last().burst) continue;
                ++bursts;
                away = m->story.Last().away;
                kind = m->story.Last().kind;
            }
            const Kind want = test == Test::Gun ? Kind::Gun : test == Test::Cut ? Kind::Cut : test == Test::Stab ? Kind::Stab : Kind::GivesWay;
            Check(bursts == 3 && away > 29 && away < 32 && kind == want, "`test`: one 30 m ahead every five seconds");
        }
    }
}

// Never more than three flashes in any second, however many die: those between two beats wait for the next, and go off as one.
void Flashes() {
    auto g = std::make_unique<Sim>();
    std::vector<double> at;
    int gone = 0;
    double longest = 0;
    std::vector<double> asked;
    for (int i = 0; i < 72 * 4; ++i) {
        g->Step();
        if (i % 7 == 0 && i < 72 * 3) {
            g->story.Go(BlastAt({static_cast<float>(i % 5) * 10, 5.4f, 40}), g->c);
            asked.push_back(g->in.now);
        }
        for (int k = 0; k < g->story.News(); ++k) {
            longest = std::max(longest, g->in.now - asked[static_cast<size_t>(gone++)]);
            if (at.empty() || g->in.now - at.back() > 0.06) at.push_back(g->in.now);
        }
    }
    int most = 0;
    for (size_t i = 0; i < at.size(); ++i) most = std::max(most, static_cast<int>(std::count_if(at.begin(), at.end(), [&](double t) { return t >= at[i] && t < at[i] + 1.0; })));
    std::printf("      ten blasts a second: %d of %d went off, at %d times, %d in the worst second; one waited %.2f s at the most\n", gone, static_cast<int>(asked.size()), static_cast<int>(at.size()), most, longest);
    Check(most <= 3 && at.size() >= 7 && gone == static_cast<int>(asked.size()) && longest < 0.38, "at most three flashes in a second, none is left out, and none waits long");
    // Three killed in one picture go off in one.
    g = std::make_unique<Sim>();
    for (int i = 0; i < 3; ++i) g->story.Go(BlastAt({static_cast<float>(i) * 10, 5.4f, 40}), g->c);
    Check(g->story.News() == 3 && g->story.New(0).burst && g->story.New(2).burst && !g->story.New(3).burst, "three at once are at once");
}

void Deaths() {
    rv::wreck::Death d;
    d.by = rv::wreck::By::Gun;
    d.place = {10, 2, 30};
    d.radius = 2.5f;
    d.height = 8;
    d.at = {10, 7, 28};
    d.dir = {0, 0, 1};
    d.strength = 0.7f;
    d.speed = {30, 0, 0};
    Blast b[2];
    bool ok = OfDeath(d, 1.1f, 2, b) == 1 && b[0].kind == Kind::Gun && b[0].width == 5 && b[0].height == 8 && b[0].strength == 0.7f && b[0].at.x == 10 && b[0].at.y > 5 && b[0].at.y < 7 && b[0].at.z == 30 && b[0].floor == 2 && b[0].after == 0 &&
              b[0].speed.x == 30;
    Check(ok, "shot dead: the big one at once, about the body's middle");
    d.by = rv::wreck::By::Sword;
    ok = OfDeath(d, 1.1f, 2, b) == 2 && b[0].kind == Kind::Cut && b[0].at.y == 7 && b[0].after == 0 && b[1].kind == Kind::GivesWay && b[1].after == 1.1f && b[1].at.z == 30 && b[1].at.y < 6 && b[1].strength == 1;
    d.stab = true;
    ok = ok && OfDeath(d, -1, 2, b) == 1 && b[0].kind == Kind::Stab;
    d.by = rv::wreck::By::Other;
    Check(ok && OfDeath(d, 1, 2, b) == 0, "by the sword: a small one at the wound, then the body; by others: none");
}

// ---- Pictures ----------------------------------------------------------------------------------------------------------------------------

struct Painter {
    rig::Gpu g;
    BoomPass pass;
    bool Open(UINT w, UINT h, bool warp = true) {
        g.w = w;
        g.h = h;
        return rig::Open(g, warp) && pass.Make(g.device.Get(), rig::kFormat, w, h);
    }
    std::vector<uint8_t> Paint(const rig::Scene& scene, const rig::Eye& eye, const Shown& s, bool depth = true) {
        rig::Show(g, scene);
        blade::EyePicture e;
        e.image = g.image.Get();
        e.eye = eye;
        e.lens = rig::kLens;
        e.depth = depth ? g.depth.Get() : nullptr;
        e.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        e.timed = true;
        if (!pass.Draw(g.queue.Get(), e, s)) std::printf("      not drawn: %s\n", pass.Why());
        pass.WaitIdle(120000);
        return rig::Read(g);
    }
};

// ---- The picture -----------------------------------------------------------------------------------------------------------------------------

double Linear(uint8_t v) {
    const double c = v / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double Luminance(const uint8_t* p) { return 0.2126 * Linear(p[0]) + 0.7152 * Linear(p[1]) + 0.0722 * Linear(p[2]); }
double Mean(const std::vector<uint8_t>& p) {
    double sum = 0;
    for (size_t i = 0; i < p.size(); i += 4) sum += Luminance(&p[i]);
    return sum / static_cast<double>(p.size() / 4);
}
double Differ(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int* most = nullptr) {
    double sum = 0;
    int m = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const int d = std::abs(a[i] - b[i]);
        sum += d;
        m = std::max(m, d);
    }
    if (most) *most = m;
    return sum / static_cast<double>(a.size());
}
// The middle of what is bright.
bool Middle(const rig::Gpu& g, const std::vector<uint8_t>& p, rig::Px* at) {
    double sum = 0, x = 0, y = 0;
    for (UINT j = 0; j < g.h; ++j)
        for (UINT i = 0; i < g.w; ++i) {
            const double r = p[(static_cast<size_t>(j) * g.w + i) * 4];
            if (r < 40) continue;
            sum += r;
            x += r * (i + 0.5);
            y += r * (j + 0.5);
        }
    if (sum <= 0) return false;
    *at = {x / sum, y / sum};
    return true;
}

void Picture() {
    const bool debug = rig::Debug();
    Painter p;
    if (!p.Open(480, 420)) {
        Check(false, "the software device opens, the shaders compile and everything is made");
        return;
    }
    rig::Gpu& g = p.g;
    Check(p.pass.Fits(rig::kFormat, g.w, g.h) && !p.pass.Fits(rig::kFormat, g.w + 1, g.h) && p.pass.Room(BoomPass::kSlots) && !p.pass.Lost(), "the shaders compile and everything is made, once");
    const V3 place{1400, 80, -900};  // far from the world's middle, as in a mission
    const V3 head = place + V3{0, 9, 0};
    const rig::Eye left = EyeOf(head, {0, 0, 1}, 0), right = EyeOf(head, {0, 0, 1}, 0.53f);
    const rig::Scene black = rig::Flat(g, 0, 0, 0), grey = rig::Flat(g, 0.5f, 0.5f, 0.5f);
    auto moment = [&](V3 from, double age, Config c = {}, Kind kind = Kind::Gun, float floor = kNoFloor) {
        auto s = std::make_unique<Sim>();
        c.on = true;
        s->c = c;
        s->in.eye = head;
        s->story.Reset();
        s->Step();
        s->hz = 200;
        Blast b = BlastAt(place + from, kind);
        b.floor = floor;
        s->story.Go(b, c);
        s->Run(age);
        s->Show();
        return s;
    };
    Config bare;
    bare.splinters = bare.light = 0;
    {
        auto s = moment({0, 6, 30}, 0.9);
        const std::vector<uint8_t> a = p.Paint(grey, left, s->shown), again = p.Paint(grey, left, s->shown);
        size_t alpha = 0, bright = 0, dark = 0;
        for (size_t i = 0; i < a.size(); i += 4) {
            alpha += a[i + 3] != 77;
            bright += a[i] > 200 && a[i] > a[i + 2] + 60;
            dark += a[i] < 100;
        }
        std::printf("      0.9 s after, 30 m away, over grey: %zu pixels burn, %zu are darker than the wall\n", bright, dark);
        Check(alpha == 0 && a == again && bright > 2000 && dark > 10, "fire and dark folds over a grey wall, the same each time, the picture's alpha as it was");
        Shown none{};
        Check(p.Paint(grey, left, none) == grey.rgba, "nothing burns: the picture is as it was");
    }
    {
        // Each eye sees the same thing from its own place: as far apart as something 30 m away has to be, not as a card right before the eyes.
        double worst = 0;
        for (const float away : {15.0f, 30.0f, 80.0f})
            for (const double age : {0.1, 0.6}) {
                auto s = moment({0, 6, away}, age, bare);
                rig::Px l, r;
                const bool seen = Middle(g, p.Paint(black, left, s->shown), &l) && Middle(g, p.Paint(black, right, s->shown), &r);
                // Its skin is nearer than its middle.
                const double z = away - 0.6 * static_cast<double>(s->shown.ball[0].bound), nearest = 0.53 * 0.8 / z * 0.5 * g.w, farthest = 0.53 * 0.8 / (away + 2) * 0.5 * g.w, shift = l.x - r.x;
                if (!seen || shift < farthest - 0.25 || shift > nearest + 0.25) std::printf("      %.0f m, %.1f s: %.2f px apart, should be %.2f to %.2f\n", static_cast<double>(away), age, shift, farthest, nearest);
                worst = std::max({worst, farthest - shift, shift - nearest, seen ? 0.0 : 99.0});
            }
        Check(worst < 0.25, "both eyes see it at its own distance");
        // It stands in the world: a head that turns does not turn it. The same fire a little to the side of the look, turned back into the first picture's place.
        auto s = moment({0, 6, 30}, 0.5, bare);
        const float turn = 0.20f;
        const rig::Eye turned = EyeOf(head, {std::sin(turn), 0, std::cos(turn)}, 0);
        const std::vector<uint8_t> a = p.Paint(black, left, s->shown), b = p.Paint(black, turned, s->shown);
        double off = 0, all = 0;
        for (UINT y = 60; y < g.h - 60; ++y)
            for (UINT x = 120; x < g.w - 120; ++x) {
                const V3 ray = left.right * ((static_cast<float>(x) + 0.5f) / static_cast<float>(g.w) * 2 - 1) * (1 / left.p00) + left.up * ((1 - (static_cast<float>(y) + 0.5f) / static_cast<float>(g.h) * 2) / left.p11) + left.forward;
                const rig::Px q = rig::Where(g, turned, head + ray * 30);
                const int va = a[(static_cast<size_t>(y) * g.w + x) * 4 + 1], vb = rig::Red(g, b, q.x, q.y);
                if (vb < 0) continue;
                const size_t i = (static_cast<size_t>(q.y) * g.w + static_cast<size_t>(q.x)) * 4 + 1;
                off += std::abs(va - static_cast<int>(b[i]));
                all += va;
            }
        std::printf("      with the head turned by 11 degrees: %.1f %% of its light is elsewhere\n", off / all * 100);
        Check(off < 0.10 * all, "a head that turns does not turn it");
    }
    {
        auto s = moment({0, 6, 30}, 0.5, bare);
        rig::Scene wall = grey;
        wall.metres.assign(wall.metres.size(), 12.0f);
        const std::vector<uint8_t> open = p.Paint(grey, left, s->shown), hidden = p.Paint(wall, left, s->shown), blind = p.Paint(wall, left, s->shown, false);
        // Half of it behind something.
        rig::Scene half = grey;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w / 2; ++x) half.metres[static_cast<size_t>(y) * g.w + x] = 12;
        const std::vector<uint8_t> part = p.Paint(half, left, s->shown);
        size_t wrong = 0;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w; ++x) {
                const size_t i = (static_cast<size_t>(y) * g.w + x) * 4;
                if (x == g.w / 2 || x + 1 == g.w / 2) continue;
                wrong += std::abs(part[i] - (x < g.w / 2 ? grey : rig::Scene{open, {}}).rgba[i]) > 2;
                if (y > 4) continue;
            }
        Check(hidden == grey.rgba && blind != grey.rgba && wrong == 0, "what stands before it hides it, to the pixel; without a depth it is seen");
        // Coarse: the same picture, but for its finest folds; and no edge of the scene is smeared.
        s->shown.halved = true;
        int most = 0;
        const double coarse = Differ(p.Paint(grey, left, s->shown), open, &most);
        const std::vector<uint8_t> partly = p.Paint(half, left, s->shown);
        size_t smeared = 0;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x + 2 < g.w / 2; ++x) smeared += std::abs(partly[(static_cast<size_t>(y) * g.w + x) * 4] - 128) > 3;
        std::printf("      painted coarsely: %.2f of 255 off on the whole; %zu pixels before the wall's edge touched\n", coarse, smeared);
        Check(coarse < 2.0 && coarse > 0.0 && smeared == 0, "painted for every second pixel it is the same fire, and still behind what stands before it");
    }
    {
        // Its light: on the ground, less further out, and never darker.
        World world;
        world.sky = false;
        const rig::Eye e = EyeOf({0, 9, 0}, {0, -0.15f, 1}, 0);
        const rig::Scene hall = world.Of(g, e);
        auto s = std::make_unique<Sim>();
        s->hz = 200;
        Config c = s->c;
        c.splinters = c.ring = 0;
        s->c = c;
        s->story.Go(BlastAt({0, 5.4f, 30}), c);
        s->Run(0.06);
        s->Show();
        s->shown.balls = 0;
        const std::vector<uint8_t> lit = p.Paint(hall, e, s->shown);
        auto gain = [&](V3 at) {
            const rig::Px q = rig::Where(g, e, at);
            double sum = 0;
            for (int y = -3; y <= 3; ++y)
                for (int x = -3; x <= 3; ++x) {
                    const size_t i = (static_cast<size_t>(q.y + y) * g.w + static_cast<size_t>(q.x + x)) * 4;
                    sum += (Luminance(&lit[i]) - Luminance(&hall.rgba[i])) / 49;
                }
            return sum;
        };
        size_t darker = 0;
        for (size_t i = 0; i < lit.size(); ++i) darker += lit[i] < hall.rgba[i];
        const double under = gain({0, 0, 28}), beside = gain({12, 0, 28});
        std::printf("      0.06 s after, light on the ground under it %.3f, 12 m beside it %.3f\n", under, beside);
        Check(under > 0.03 && under > 1.6 * beside && beside > 0.002 && darker == 0, "it lights the ground, less further out, and darkens nothing");
        s->shown.balls = 0;
        const std::vector<uint8_t> blind = p.Paint(hall, e, s->shown, false);
        Check(blind == hall.rgba, "without the scene's depth there is no light on it");
    }
    {
        // Where the pilot is: in it, behind them. No white-out.
        World world;
        const rig::Eye e = EyeOf({0, 9, 0}, {0, 0, 1}, 0);
        Painter few;
        if (!few.Open(200, 175)) return;
        for (const bool sky : {false, true}) {
            world.sky = sky;
            const rig::Scene scene = world.Of(few.g, e);
            for (const float away : {0.5f, 5.0f, 10.0f, 20.0f}) {
                auto s = std::make_unique<Sim>();
                s->story.Go(BlastAt({0, away < 1 ? 9.0f : 5.4f, away}, Kind::GivesWay), s->c);
                double brightest = 0, white = 0;
                for (int i = 0; i < 24; ++i) {
                    for (int k = 0; k < (i < 8 ? 1 : 4); ++k) s->Step();
                    s->Show();
                    const std::vector<uint8_t> a = few.Paint(scene, e, s->shown);
                    size_t w = 0;
                    for (size_t n = 0; n < a.size(); n += 4) w += Luminance(&a[n]) > 0.8;
                    brightest = std::max(brightest, Mean(a));
                    white = std::max(white, static_cast<double>(w) * 4 / static_cast<double>(a.size()));
                }
                std::printf("      %4.1f m away %s: the view's light goes from %.3f to %.3f at the most; at the worst %.0f %% of it is nearly white\n", static_cast<double>(away), sky ? "under the sky" : "in the hall", Mean(scene.rgba),
                            brightest, white * 100);
                Check(brightest < Mean(scene.rgba) + 0.27 && brightest < 0.47 && white < 0.15, "it does not blind");
            }
        }
        auto s = std::make_unique<Sim>();
        s->c.splinters = 0;
        s->story.Go(BlastAt({0, 9, -60}), s->c);
        s->Run(0.3);
        s->Show();
        Check(Mean(p.Paint(black, e, s->shown)) < 0.0005, "nothing of one far behind");
        Shown bad{};
        bad.balls = bad.rings = bad.lights = 1;
        bad.splinters = bad.trails = 1;
        bad.steps = 30;
        bad.ball[0].origin.x = bad.ring[0].at.y = bad.light[0].at.z = std::nanf("");
        bad.ball[0].bound = bad.ball[0].dense = 1;
        bad.splinter[0].at[0] = std::nanf("");
        bad.splinter[0].life = 1;
        bad.splinter[0].gold = 1;
        Check(Mean(p.Paint(black, left, bad)) < 0.0005, "no numbers");
    }
    Check(p.pass.GpuMs() > 0, "the timers work");
    {
        // The GPU behind: nobody waits.
        rig::ComPtr<ID3D12Fence> gate;
        g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
        rig::Show(g, black);
        g.queue->Wait(gate.Get(), 1);
        auto s = moment({0, 6, 30}, 0.1);
        blade::EyePicture e;
        e.image = g.image.Get();
        e.eye = left;
        int drawn = 0;
        for (int i = 0; i < BoomPass::kSlots + 2; ++i) drawn += p.pass.Draw(g.queue.Get(), e, s->shown);
        const bool room = p.pass.Room(2), idle = p.pass.WaitIdle(10);
        gate->Signal(1);
        Check(drawn == BoomPass::kSlots && !room && !idle && p.pass.WaitIdle(120000) && p.pass.Room(2), "the GPU behind: refused, never waited for");
    }
    p.pass.Release();
    Check(!p.pass.Made() && SUCCEEDED(g.device->GetDeviceRemovedReason()) && p.pass.Make(g.device.Get(), rig::kFormat, 641, 479), "let go of cleanly, and made again, for an odd size too");
    p.pass.Release();
    Check(rig::Errors(g.device.Get()) == 0, debug ? "the debug layer reports no error" : "no debug layer on this PC: nothing reported");
}

// The rule for flashes, on the pictures themselves (WCAG 2.3.1, https://www.w3.org/TR/WCAG22/#three-flashes-or-below-threshold): a flash is a pair of opposite
// changes of a tenth of white, from or to something darker than 0.8, and there are not more than three in any second where a quarter of any ten degrees of
// the view has them together. So: each pixel (a degree) says when it has gone up or down by a tenth since its last turn; a square of ten degrees goes up
// when a quarter of it did within a tenth of a second and less than half as much went down meanwhile (folds that wander through it are no flash), and the
// other way round.
void FlashRule() {
    Painter p;
    if (!p.Open(120, 100)) return;
    const rig::Eye e = EyeOf({0, 9, 0}, {0, 0, 1}, 0, 0.84f, 0.84f * 1.2f);
    struct Case {
        const char* name;
        int many;
        double apart;
        float away;
        bool sky;
        Kind kind;
    };
    for (const Case& c : {Case{"one, 15 m away", 1, 1, 15, false, Kind::Gun}, Case{"six at one place, 0.15 s apart", 6, 0.15, 25, false, Kind::Gun}, Case{"six at one place, 0.25 s apart", 6, 0.25, 15, false, Kind::GivesWay},
                          Case{"six at one place, 0.35 s apart, under the sky", 6, 0.35, 20, true, Kind::GivesWay}, Case{"twelve cuts, 0.12 s apart", 12, 0.12, 9, false, Kind::Cut},
                          Case{"twelve at one place, 0.3 s apart", 12, 0.3, 18, false, Kind::Gun}, Case{"six at one place, 0.4 s apart", 6, 0.4, 12, false, Kind::Gun},
                          Case{"six at one place, 0.2 s apart", 6, 0.2, 30, true, Kind::Gun}}) {
        World world;
        world.sky = c.sky;
        const rig::Scene scene = world.Of(p.g, e);
        // Ten degrees are some 12 of these pixels.
        constexpr UINT kSide = 12, kStep = 4;
        const UINT across = (p.g.w - kSide) / kStep + 1, down = (p.g.h - kSide) / kStep + 1;
        struct Square {
            int way = 0;
            std::vector<double> turns;
        };
        struct Pixel {
            float low = 9, high = -9;
            int way = 0, up = -99, down = -99;  // in which picture it went up last, and down
        };
        std::vector<Pixel> pixels(static_cast<size_t>(p.g.w) * p.g.h);
        std::vector<Square> squares(static_cast<size_t>(across) * down);
        auto s = std::make_unique<Sim>();
        const double begin = s->in.now;
        int gone = 0;
        const int frames = static_cast<int>((c.many * c.apart + 1.6) * 72);
        for (int f = 0; f <= frames; ++f) {
            const double t = s->in.now - begin;
            if (f && gone < c.many && t >= gone * c.apart) {
                s->story.Go(BlastAt({static_cast<float>(gone % 3) * 1.5f - 1.5f, c.kind == Kind::Cut ? 7.0f : 5.4f, c.away}, c.kind), s->c);
                ++gone;
            }
            s->Step();
            s->Show();
            const std::vector<uint8_t> a = p.Paint(scene, e, s->shown);
            for (size_t n = 0; n < pixels.size(); ++n) {
                const float l = static_cast<float>(Luminance(&a[n * 4]));
                Pixel& q = pixels[n];
                q.low = std::min(q.low, l);
                q.high = std::max(q.high, l);
                const bool falls = q.way >= 0 && q.high - l >= 0.1f && l < 0.8f, climbs = q.way <= 0 && l - q.low >= 0.1f && q.low < 0.8f;
                if (!falls && !climbs) continue;
                (falls ? q.down : q.up) = f;
                q.way = falls ? -1 : 1;
                q.low = q.high = l;
            }
            for (UINT j = 0; j < down; ++j)
                for (UINT i = 0; i < across; ++i) {
                    int up = 0, fell = 0;
                    for (UINT y = 0; y < kSide; ++y)
                        for (UINT x = 0; x < kSide; ++x) {
                            const Pixel& q = pixels[static_cast<size_t>(j * kStep + y) * p.g.w + i * kStep + x];
                            up += f - q.up < 7;
                            fell += f - q.down < 7;
                        }
                    Square& q = squares[static_cast<size_t>(j) * across + i];
                    constexpr int kQuarter = kSide * kSide / 4;
                    const bool falls = q.way >= 0 && fell >= kQuarter && up * 2 < fell, climbs = q.way <= 0 && up >= kQuarter && fell * 2 < up;
                    if (!falls && !climbs) continue;
                    q.turns.push_back(t);
                    q.way = falls ? -1 : 1;
                }
        }
        int most = 0;
        size_t any = 0;
        for (const Square& q : squares) {
            any += q.turns.size() > 1;
            for (size_t a = 0; a < q.turns.size(); ++a) {
                int in = 0;
                for (size_t b = a; b < q.turns.size() && q.turns[b] < q.turns[a] + 1.0; ++b) ++in;
                most = std::max(most, in / 2);
            }
        }
        std::printf("      %s: %d in the worst second of the worst ten degrees; %zu of %zu squares have any\n", c.name, most, any, squares.size());
        Check(most <= 3 && any > 5, "the rule for flashes holds");
    }
}

void Pictures(const std::string& folder, const std::string& only, bool large) {
    Painter p;
    const UINT W = large ? 1100 : 760, H = large ? 960 : 640;
    if (!p.Open(W, H)) {
        std::printf("no pictures: the software device does not open\n");
        return;
    }
    struct What {
        const char* name;
        Kind kind;
    };
    for (const What& w : {What{"gun", Kind::Gun}, What{"end", Kind::GivesWay}, What{"cut", Kind::Cut}, What{"stab", Kind::Stab}})
        for (const bool sky : {false, true})
            for (const float away : {10.0f, 20.0f, 80.0f}) {
                const std::string name = std::string(w.name) + (sky ? "_sky_" : "_hall_") + std::to_string(static_cast<int>(away));
                if (!only.empty() && name.find(only) == std::string::npos) continue;
                World world;
                world.sky = sky;
                world.Core(0, away, sky ? V3{0.10f, 0.09f, 0.08f} : V3{0.07f, 0.07f, 0.075f});
                // As the headset has it: 2048 pixels for some 100 degrees; from far off a piece of that.
                const float zoom = away > 50 ? 2.6f : 1.0f;
                const rig::Eye e = EyeOf({0, 9, 0}, {0.0f, away > 50 ? 0.02f : 0.0f, 1}, 0, 0.84f * zoom, 0.84f * zoom * static_cast<float>(W) / static_cast<float>(H));
                const rig::Scene scene = world.Of(p.g, e);
                std::vector<std::vector<uint8_t>> row;
                int part = 0;
                auto sim = std::make_unique<Sim>();
                sim->hz = 200;
                Blast b = BlastAt({0, w.kind == Kind::Cut || w.kind == Kind::Stab ? 6.6f : 5.4f, away - (w.kind == Kind::Cut || w.kind == Kind::Stab ? 1.0f : 0.0f)}, w.kind);
                sim->story.Go(b, sim->c);
                double at = 0;
                for (const double age : {0.05, 0.2, 0.5, 1.0, 2.0, 3.0}) {
                    sim->Run(age - at);
                    at = age;
                    sim->Show();
                    row.push_back(p.Paint(scene, e, sim->shown));
                    if (row.size() == (large ? 2u : 3u)) {
                        rig::WriteRow(folder + "/" + name + "_" + std::to_string(++part) + ".png", p.g, row);
                        row.clear();
                    }
                }
            }
}

// What it costs on the PC's own card, in an eye's picture of 2048 x 1152.
void Cost() {
    {
        // The Present thread's part before anything is drawn: six that go off at once, and a picture of them.
        auto sim = std::make_unique<Sim>();
        LARGE_INTEGER f, a, b, c;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        for (int i = 0; i < 6; ++i) sim->story.Go(BlastAt({static_cast<float>(i) * 7, 5.4f, 30}), sim->c);
        QueryPerformanceCounter(&b);
        for (int i = 0; i < 100; ++i) sim->Step(), sim->Show();
        QueryPerformanceCounter(&c);
        const double us = 1e6 / static_cast<double>(f.QuadPart);
        std::printf("the story: %.0f us for each that goes off, %.0f us a picture with six\n", static_cast<double>(b.QuadPart - a.QuadPart) * us / 6, static_cast<double>(c.QuadPart - b.QuadPart) * us / 100);
    }
    rig::Gpu g;
    g.w = 2048;
    g.h = 1152;
    BoomPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) {
        std::printf("no graphics card to time it on\n");
        return;
    }
    const rig::Eye e = EyeOf({0, 9, 0}, {0, 0, 1}, 0, 0.84f, 0.84f * 2048 / 1152);
    auto time = [&](const Shown& s, double* us) {
        blade::EyePicture to;
        to.image = g.image.Get();
        to.eye = e;
        to.lens = rig::kLens;
        to.depth = g.depth.Get();
        to.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        to.timed = true;
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        double spent = 0;
        int n = 0;
        for (int i = 0; i < 260;) {  // without a pause, or the card slows its clock down
            if (!pass.Room(1)) {
                YieldProcessor();
                continue;
            }
            pass.GpuMs();
            QueryPerformanceCounter(&a);
            pass.Draw(g.queue.Get(), to, s);
            QueryPerformanceCounter(&b);
            if (i >= 60) spent += static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(f.QuadPart), ++n;
            ++i;
        }
        pass.WaitIdle(5000);
        *us = spent / n * 1e6;
        return 2 * pass.GpuMs();
    };
    for (const float away : {30.0f, 12.0f}) {
        World world;
        world.Core(0, away);
        rig::Show(g, world.Of(g, e));
        for (const int many : {1, 6}) {
            auto sim = std::make_unique<Sim>();
            sim->hz = 200;
            for (int i = 0; i < many; ++i) sim->story.Go(BlastAt({many > 1 ? static_cast<float>(i) * 7.0f - 17.5f : 0.0f, 5.4f, away + static_cast<float>(i % 2) * 6.0f}), sim->c);
            double at = 0;
            for (const double age : {0.05, 0.2, 0.5, 1.0, 1.5, 2.0, 2.5}) {
                sim->Run(age - at);
                at = age;
                sim->Show();
                double us = 0, dummy = 0;
                const double all = time(sim->shown, &us);
                Shown part = sim->shown;
                part.lights = part.rings = part.trails = part.splinters = 0;
                const double fire = time(part, &dummy);
                part = sim->shown;
                part.balls = part.rings = part.trails = part.splinters = 0;
                const double light = time(part, &dummy);
                part = sim->shown;
                part.balls = part.lights = part.trails = part.splinters = 0;
                const double ring = time(part, &dummy);
                std::printf("%d at %.0f m, %.2f s old: both eyes %.3f ms (fire %.3f, light %.3f, ring %.3f), %d steps, %d splinters; Present's thread %.0f us an eye\n", many, static_cast<double>(away), age, all, fire, light,
                            ring, sim->shown.steps, sim->shown.splinters, us);
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder, only;  // --flash: that part alone
    bool large = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--png" && i + 1 < argc) folder = argv[i + 1];
        if (std::string(argv[i]) == "--large") large = true;
        if (std::string(argv[i]) == "--flash") {
            FlashRule();
            return g_failures ? 1 : 0;
        }
        if (std::string(argv[i]) == "--gpu") {
            Cost();
            return 0;
        }
        if (std::string(argv[i]) == "--only" && i + 1 < argc) only = argv[i + 1];
    }
    if (!folder.empty()) {
        Pictures(folder, only, large);
        return 0;
    }
    Words();
    WayIn();
    Rough();
    Happens();
    Flashes();
    Deaths();
    Picture();
    FlashRule();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
