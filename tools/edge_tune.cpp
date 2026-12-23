// Which settings of rubiconvr_upscale.txt smooth the edges best, and what they cost (docs/UPSCALE.md "Smooth edges"): the mod's own passes
// (src/upscale) on the PC's own GPU, away from the game.
//
//   edge_tune scene [<setting> ...]
//       A made-up scene (a floor and a ceiling of thin lines, pillars and beams, railings, a panel of small letters, an arm that moves with
//       the camera), drawn with one sample a pixel as the game does without anti-aliasing, and once more through a stand-in for the game's own
//       (two jitter positions, a history that follows the camera's turning and the arm, nine tenths of it: a guess at its look, not the
//       game's shader, and nothing of what the two eyes' shared history does).
//       Each setting's picture for the headset against the same view with 36 samples a pixel.
//   edge_tune draw <prefix>
//       One image of that scene, both ways, and the true picture, for `picture`.
//   edge_tune picture <in.rgba> <w> <h> <keptX> <keptW> <out prefix> [<setting> ...]
//       An eye image (tightly packed 8-bit RGBA) as the headset gets it, drawn 1.5135 times larger, one <prefix><n>.rgba for each setting.
//   edge_tune time <in.rgba> <w> <h> <keptX> <keptW> [<setting> ...]
//       GPU ms for each pass, from timestamps.
//
// A setting is `edges,sharpness,calm,soften,steady`: 0.05,0.8,0,0,0. Pictures of the game stay out of the repository.
#include "gpu_bench.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "upscale/CalmPass.h"
#include "upscale/EdgesPass.h"
#include "upscale/SpatialPass.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv::upscale;
using namespace bench;

namespace {

constexpr DXGI_FORMAT kRgba8 = DXGI_FORMAT_R8G8B8A8_UNORM, kMid = DXGI_FORMAT_R10G10B10A2_UNORM;
constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr double kLarger = 3151.0 / 2082.0;  // the headset's picture against the kept part, as every log since run61 has it
constexpr int kThreads = 6;

struct Setting {
    float edges = 0, sharpness = 1, calm = 0, soften = 0, steady = 0;
};
bool Parse(const char* s, Setting* o) {
    return sscanf_s(s, "%f,%f,%f,%f,%f", &o->edges, &o->sharpness, &o->calm, &o->soften, &o->steady) == 5;
}
std::string Name(const Setting& s) {
    char t[120];
    std::snprintf(t, sizeof(t), "edges %-4s sharpness %.1f calm %.1f soften %.1f steady %.2f", s.edges > 0 ? std::to_string(s.edges).substr(0, 4).c_str() : "off",
                  s.sharpness, s.calm, s.soften, s.steady);
    return t;
}

template <class F>
void Rows(int rows, F&& f) {
    std::atomic<int> next{0};
    std::vector<std::thread> all;
    for (int i = 0; i < kThreads; ++i)
        all.emplace_back([&] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
            for (int y; (y = next++) < rows;) f(y);
        });
    for (std::thread& t : all) t.join();
}

// --- The passes, as StereoUpscale.cpp chains them for one eye ----------------------------------------------------------------------------

struct Chain {
    Gpu& gpu;
    Heap srvs, rtvs;
    EdgesPass edges;
    CalmPass calmPass;
    SpatialPass spatial;
    ComPtr<ID3D12Resource> image, history[2], mid, out;
    ComPtr<ID3D12QueryHeap> queries;
    ComPtr<ID3D12Resource> stamps;
    EyePlan plan;
    int newest = 0;
    bool haveLast = false;
    calm::Shot last;
    double ms[4] = {};  // edges, calm, EASU, RCAS

    explicit Chain(Gpu& g) : gpu(g) {}

    bool Init(uint32_t imgW, uint32_t imgH, uint32_t keptX, uint32_t keptW) {
        ID3D12Device* d = gpu.device.Get();
        plan.ok = true;
        plan.imgW = imgW;
        plan.imgH = imgH;
        plan.srcX = keptX;
        plan.srcW = keptW;
        plan.srcH = imgH;
        plan.outW = static_cast<uint32_t>(keptW * kLarger + 0.5);
        plan.outH = static_cast<uint32_t>(imgH * kLarger + 0.5);
        const EdgeArea a = EdgeAreaOf(plan);
        const D3D12_RESOURCE_FLAGS rt = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_QUERY_HEAP_DESC q{};
        q.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        q.Count = 5;
        if (!EdgesPass::Compile() || !CalmPass::Compile() || !SpatialPass::Compile() || !edges.Init(d) || !edges.Make(a.w, a.h, kMid) ||
            !calmPass.Init(d) || !spatial.Init(d) || !spatial.Ready(SpatialKind::Easu, kMid) || !spatial.Ready(SpatialKind::Easu, kRgba8) ||
            !spatial.Ready(SpatialKind::Rcas, kRgba8) || !srvs.Make(d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, true) ||
            !rtvs.Make(d, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4, false) || FAILED(d->CreateQueryHeap(&q, IID_PPV_ARGS(&queries))))
            return false;
        image = gpu.Texture(kRgba8, imgW, imgH, D3D12_RESOURCE_FLAG_NONE, kRead);
        for (auto& h : history) h = gpu.Texture(kCalmFormat, keptW, imgH, rt, kRead);
        mid = gpu.Texture(kMid, plan.outW, plan.outH, rt, kRead);
        out = gpu.Texture(kRgba8, plan.outW, plan.outH, rt, kWrite);
        stamps = gpu.Buffer(D3D12_HEAP_TYPE_READBACK, 64, D3D12_RESOURCE_STATE_COPY_DEST);
        if (!image || !history[1] || !mid || !out || !stamps) return false;
        ID3D12Resource* const targets[4] = {history[0].Get(), history[1].Get(), mid.Get(), out.Get()};
        for (int i = 0; i < 4; ++i) d->CreateRenderTargetView(targets[i], nullptr, rtvs.Cpu(i));
        return true;
    }

    // `camera`: for `steady`. The picture is in `out`.
    bool Run(const Setting& s, const float* camera, const rv::stereo::Fov& fov, uint64_t now) {
        ID3D12Device* d = gpu.device.Get();
        ID3D12GraphicsCommandList* l = gpu.list.Get();
        gpu.Begin();
        auto stamp = [&](UINT i) { l->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, i); };
        auto turn = [&](ID3D12Resource* r, bool write) {
            const D3D12_RESOURCE_BARRIER b = Change(r, write ? kRead : kWrite, write ? kWrite : kRead);
            l->ResourceBarrier(1, &b);
        };
        ID3D12DescriptorHeap* heaps[] = {srvs.heap.Get()};
        l->SetDescriptorHeaps(1, heaps);
        ID3D12Resource* from = image.Get();
        EyePlan on = plan;
        stamp(0);
        if (s.edges > 0) {
            if (!edges.Record(l, from, plan, s.edges, false, srvs.Cpu(0), srvs.At(0), srvs.step)) return false;
            from = edges.Result();
            on = OnArea(plan, EdgeAreaOf(plan));
        }
        stamp(1);
        if (s.soften > 0 || s.steady > 0) {
            const calm::Shot shot = calm::ShotOf(camera, fov, plan, kFmtRgba8Unorm, now);
            const bool use = s.steady > 0 && calm::Judge(haveLast ? &last : nullptr, shot) == calm::Reset::None;
            const int next = 1 - newest;
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.Format = kCalmFormat;
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Texture2D.MipLevels = 1;
            d->CreateShaderResourceView(from, nullptr, srvs.Cpu(8));
            d->CreateShaderResourceView(use ? history[newest].Get() : nullptr, use ? nullptr : &none, srvs.Cpu(9));
            turn(history[next].Get(), true);
            calm::CalmConstants k = calm::MakeCalm(shot, use ? &last : nullptr, s.steady, s.soften, 100.0f, plan.srcW, plan.srcH);
            calm::ReadFrom(&k, on);
            calmPass.Draw(l, srvs.At(8), rtvs.Cpu(next), plan.srcW, plan.srcH, k);
            turn(history[next].Get(), false);
            newest = next;
            last = shot;
            haveLast = true;
            from = history[next].Get();
            on = KeptAsImage(on);
        }
        stamp(2);
        const bool rcas = s.sharpness > 0;
        d->CreateShaderResourceView(from, nullptr, srvs.Cpu(10));
        if (rcas) {
            turn(mid.Get(), true);
            spatial.Draw(l, SpatialKind::Easu, kMid, srvs.At(10), rtvs.Cpu(2), plan.outW, plan.outH, MakeConstants(on, s.sharpness, false));
            turn(mid.Get(), false);
            stamp(3);
            d->CreateShaderResourceView(mid.Get(), nullptr, srvs.Cpu(11));
            spatial.Draw(l, SpatialKind::Rcas, kRgba8, srvs.At(11), rtvs.Cpu(3), plan.outW, plan.outH, MakeConstants(on, s.sharpness, false, s.calm));
        } else {
            spatial.Draw(l, SpatialKind::Easu, kRgba8, srvs.At(10), rtvs.Cpu(3), plan.outW, plan.outH, MakeConstants(on, 0, false));
            stamp(3);
        }
        stamp(4);
        l->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 5, stamps.Get(), 0);
        if (!gpu.Run()) return false;
        UINT64 freq = 0;
        const uint64_t* t = nullptr;
        gpu.queue->GetTimestampFrequency(&freq);
        if (SUCCEEDED(stamps->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint64_t**>(&t))))) {
            for (int i = 0; i < 4; ++i) ms[i] = static_cast<double>(t[i + 1] - t[i]) * 1000.0 / static_cast<double>(freq);
            stamps->Unmap(0, nullptr);
        }
        return true;
    }
};

// --- The scene ----------------------------------------------------------------------------------------------------------------------------

constexpr int kW = 800, kH = 450, kKeptX = 60, kKeptW = 660;
constexpr double kPerPixel = 0.001075;  // tangent: the game's 2560 pixels over 108 degrees
constexpr int kFine = 6;                // samples a side in a pixel of the true picture

enum Thing : uint8_t { Floor, FloorLine, Ceiling, CeilingLine, Wall, Pillar, Beam, Railing, Panel, Letter, Arm, ArmStrip };
bool Thin(uint8_t t) { return t == FloorLine || t == CeilingLine || t == Railing; }
constexpr float kColour[][3] = {{0.05f, 0.05f, 0.07f}, {0.10f, 0.45f, 0.95f}, {0.13f, 0.13f, 0.125f}, {0.40f, 0.40f, 0.38f},
                                {0.12f, 0.12f, 0.13f}, {0.36f, 0.38f, 0.38f}, {0.30f, 0.31f, 0.30f},  {0.55f, 0.50f, 0.40f},
                                {0.05f, 0.07f, 0.08f}, {0.80f, 0.85f, 0.80f}, {0.03f, 0.03f, 0.035f}, {0.55f, 0.54f, 0.50f}};

// Five columns of seven, for the panel: A C 6 R V E 3 K
constexpr uint8_t kFont[8][7] = {{14, 17, 17, 31, 17, 17, 17}, {14, 17, 16, 16, 16, 17, 14}, {14, 16, 16, 30, 17, 17, 14}, {30, 17, 17, 30, 20, 18, 17},
                                 {17, 17, 17, 17, 17, 10, 4},  {31, 16, 16, 30, 16, 16, 31}, {30, 1, 1, 14, 1, 1, 30},     {17, 18, 20, 24, 20, 18, 17}};

struct View {
    float world[16] = {};
    double r[3], u[3], f[3], p[3];
};
View At(double yaw, double pitch, double roll, double x, double y, double z) {
    constexpr double kDeg = 3.14159265358979 / 180.0;
    const double cy = std::cos(yaw * kDeg), sy = std::sin(yaw * kDeg), cp = std::cos(pitch * kDeg), sp = std::sin(pitch * kDeg);
    const double cr = std::cos(roll * kDeg), sr = std::sin(roll * kDeg);
    const double f[3] = {sy * cp, sp, cy * cp}, r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
    View v;
    const double p[3] = {x, y, z};
    for (int i = 0; i < 3; ++i) {
        v.r[i] = r0[i] * cr + u0[i] * sr;
        v.u[i] = u0[i] * cr - r0[i] * sr;
        v.f[i] = f[i];
        v.p[i] = p[i];
        v.world[i] = static_cast<float>(v.r[i]);
        v.world[4 + i] = static_cast<float>(v.u[i]);
        v.world[8 + i] = static_cast<float>(v.f[i]);
        v.world[12 + i] = static_cast<float>(p[i]);
    }
    v.world[15] = 1;
    return v;
}

// What is seen at (px, py), in the image's pixels.
Thing Look(const View& v, double px, double py) {
    // The arm: at a place in the picture, not in the world.
    if (const double ax = px - (430 + 0.42 * (py - 450)), ay = py - (300 + 0.23 * (px - 430)); ax > 0 && ay > 0) return ax < 22 ? ArmStrip : Arm;
    const double a = (px - kW * 0.5) * kPerPixel, b = (kH * 0.5 - py) * kPerPixel;
    double d[3];
    for (int k = 0; k < 3; ++k) d[k] = a * v.r[k] + b * v.u[k] + v.f[k];
    auto mod = [](double x, double m) { return x - std::floor(x / m) * m; };
    double nearest = 1e9;
    Thing seen = Wall;
    auto plane = [&](double z, double* x, double* y) {  // the ray where the world's z is this far away
        const double t = (z - v.p[2]) / d[2];
        *x = v.p[0] + t * d[0];
        *y = v.p[1] + t * d[1];
        return d[2] > 1e-6 && t > 0 && t < nearest ? t : 0.0;
    };
    double x, y;
    if (const double t = plane(74, &x, &y); t > 0 && x > -7 && x < -1.4 && y > 7.0 && y < 10.6) {
        nearest = t;
        seen = Panel;
        const double cell = 0.030, gx = (x + 6.8) / cell, gy = (10.4 - y) / cell;  // about 2 pixels a point at 14 m
        const int col = static_cast<int>(gx), row = static_cast<int>(gy);
        if (gx > 0 && gy > 0 && col % 6 < 5 && row % 9 < 7 && kFont[(col / 6 * 5 + row / 9 * 3) % 8][row % 9] >> (4 - col % 6) & 1) seen = Letter;
    }
    if (const double t = plane(110, &x, &y); t > 0 && y < 5.5 && y > 0 && (y > 5.2 || mod(x, 1.3) < 0.10 || (y > 2.6 && y < 2.75))) {
        nearest = t;
        seen = Railing;
    }
    if (const double t = plane(210, &x, &y); t > 0) {
        nearest = t;
        seen = mod(x, 14) < 3 ? Pillar : mod(y - 3, 13) < 1.6 ? Beam : Wall;
    }
    if (d[1] < -1e-6) {
        if (const double t = v.p[1] / -d[1]; t < nearest) {
            const double gx = v.p[0] + t * d[0], gz = v.p[2] + t * d[2];
            nearest = t;
            seen = mod(gx, 5) < 0.12 || mod(gz, 5) < 0.12 ? FloorLine : Floor;
        }
    } else if (d[1] > 1e-6) {
        if (const double t = (44 - v.p[1]) / d[1]; t < nearest) {
            const double gx = v.p[0] + t * d[0], gz = v.p[2] + t * d[2];
            seen = mod(gx, 6) < 0.16 || mod(gz, 6) < 0.16 ? CeilingLine : Ceiling;
        }
    }
    return seen;
}

float ToLight(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float FromLight(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f; }

struct Pic {
    int w = 0, h = 0;
    std::vector<calm::Rgb> px;
    std::vector<float> count;
    Pic(int a, int b) : w(a), h(b), px(static_cast<size_t>(a) * b), count(static_cast<size_t>(a) * b, 1.0f) {}
    calm::Rgb& P(int x, int y) { return px[static_cast<size_t>(y) * w + x]; }
    const calm::Rgb& C(int x, int y) const { return px[static_cast<size_t>(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)]; }
    calm::Rgb Linear(float x, float y) const {
        const float fx = std::floor(x - 0.5f), fy = std::floor(y - 0.5f), a = x - 0.5f - fx, b = y - 0.5f - fy;
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        calm::Rgb o;
        for (int k = 0; k < 3; ++k)
            o.v[k] = (C(ix, iy).v[k] * (1 - a) + C(ix + 1, iy).v[k] * a) * (1 - b) + (C(ix, iy + 1).v[k] * (1 - a) + C(ix + 1, iy + 1).v[k] * a) * b;
        return o;
    }
};

// One sample a pixel, at (ox, oy) in it.
Pic Raw(const View& v, double ox, double oy) {
    Pic p(kW, kH);
    Rows(kH, [&](int y) {
        for (int x = 0; x < kW; ++x) std::memcpy(p.P(x, y).v, kColour[Look(v, x + ox, y + oy)], sizeof(float) * 3);
    });
    return p;
}

enum Class : uint8_t { Plain, ThickEdge, ThinLine, Text };
struct Truth {
    int w, h;
    std::vector<calm::Rgb> px;
    std::vector<uint8_t> what;
};
// The headset's picture of the kept part as it should be, and what each of its pixels shows.
Truth True(const View& v, int w, int h) {
    Truth t{w, h, std::vector<calm::Rgb>(static_cast<size_t>(w) * h), std::vector<uint8_t>(static_cast<size_t>(w) * h)};
    static const auto light = [] {
        std::vector<std::array<float, 3>> l;
        for (const auto& c : kColour) l.push_back({ToLight(c[0]), ToLight(c[1]), ToLight(c[2])});
        return l;
    }();
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float sum[3] = {};
            uint32_t things = 0;
            for (int j = 0; j < kFine; ++j)
                for (int i = 0; i < kFine; ++i) {
                    const Thing s = Look(v, kKeptX + (x + (i + 0.5) / kFine) * kKeptW / w, (y + (j + 0.5) / kFine) * kH / h);
                    things |= 1u << s;
                    for (int k = 0; k < 3; ++k) sum[k] += light[s][k];
                }
            const size_t at = static_cast<size_t>(y) * w + x;
            for (int k = 0; k < 3; ++k) t.px[at].v[k] = FromLight(sum[k] / (kFine * kFine));
            bool thin = false;
            for (uint8_t s = 0; s <= ArmStrip; ++s) thin |= (things >> s & 1) && Thin(s);
            t.what[at] = things >> Letter & 1 ? Text : thin ? ThinLine : (things & (things - 1)) ? ThickEdge : Plain;
        }
    });
    // An edge counts with the pixel on either side of it.
    std::vector<uint8_t> wide = t.what;
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            uint8_t most = 0;
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) most = std::max(most, t.what[static_cast<size_t>(y + j) * w + x + i]);
            wide[static_cast<size_t>(y) * w + x] = most;
        }
    t.what = std::move(wide);
    return t;
}

struct Score {
    double err[4] = {}, blink[4] = {}, over[4] = {};
    double grad = 0, gradTrue = 0;
    uint64_t n[4] = {}, m[4] = {};
    void Add(const std::vector<uint8_t>& out, const Truth& t, std::vector<float>* was, bool measure) {
        const bool have = !was->empty();
        was->resize(static_cast<size_t>(t.w) * t.h);
        auto got = [&](int x, int y) {
            const uint8_t* p = &out[(static_cast<size_t>(y) * t.w + x) * 4];
            return (p[0] * 0.25f + p[1] * 0.5f + p[2] * 0.25f) / 255.0f;
        };
        auto want = [&](int x, int y) { return calm::Luma(t.px[static_cast<size_t>(y) * t.w + x]); };
        for (int y = 2; y + 2 < t.h; ++y)
            for (int x = 2; x + 2 < t.w; ++x) {
                const size_t at = static_cast<size_t>(y) * t.w + x;
                const float o = got(x, y), r = want(x, y), e = o - r;
                if (measure) {
                    const int c = t.what[at];
                    err[c] += static_cast<double>(e) * e;
                    ++n[c];
                    if (have) blink[c] += std::fabs(e - (*was)[at]), ++m[c];
                    float lo = r, hi = r;
                    for (int j = -2; j <= 2; ++j)
                        for (int i = -2; i <= 2; ++i) lo = std::min(lo, want(x + i, y + j)), hi = std::max(hi, want(x + i, y + j));
                    over[c] += std::max(0.0f, std::max(o - hi, lo - o));
                    if (c == Text) grad += std::fabs(got(x + 1, y) - got(x - 1, y)), gradTrue += std::fabs(want(x + 1, y) - want(x - 1, y));
                }
                (*was)[at] = e;
            }
    }
    double Err(int c) const { return n[c] ? std::sqrt(err[c] / static_cast<double>(n[c])) * 255 : 0; }
    double Blink(int c) const { return m[c] ? blink[c] / static_cast<double>(m[c]) * 255 : 0; }
    double Over(int c) const { return n[c] ? over[c] / static_cast<double>(n[c]) * 255 : 0; }
};

rv::stereo::Fov SceneFov() {
    const float across = static_cast<float>(std::atan(kW * 0.5 * kPerPixel)), up = static_cast<float>(std::atan(kH * 0.5 * kPerPixel));
    return {-across, across, up, -up};
}

// The game's own anti-aliasing, as it might be: one image after the other.
struct StandIn {
    Pic hist{kW, kH};
    calm::Shot before;
    Pic Next(const View& v, int t) {
        const double off = t & 1 ? 0.25 : -0.25;
        const Pic src = Raw(v, 0.5 + off, 0.5 - off);
        EyePlan all;
        all.imgW = all.srcW = kW;
        all.imgH = all.srcH = kH;
        const calm::Shot now = calm::ShotOf(v.world, SceneFov(), all, 28, 1000 + t * 14);
        const calm::CalmConstants k = calm::MakeCalm(now, t ? &before : nullptr, 0.9f, 0, 100, kW, kH);
        // The arm goes with the camera: it was where it is (the game has motion vectors for such things).
        const calm::CalmConstants stays = calm::MakeCalm(now, t ? &now : nullptr, 0.9f, 0, 100, kW, kH);
        Pic next(kW, kH);
        Rows(kH, [&](int y) {
            for (int x = 0; x < kW; ++x) {
                bool arm = false;
                for (int n = 0; n < 9; ++n) arm |= Look(v, x + n % 3 - 0.5, y + n / 3 - 0.5) >= Arm;
                const calm::Pixel p = calm::CalmPixel(
                    arm ? stays : k, x, y, [&](int a, int b) { return src.C(a, b); }, [&](float a, float b) { return hist.Linear(a, b); },
                    [&](int a, int b) { return hist.count[static_cast<size_t>(b) * kW + a]; });
                next.P(x, y) = p.c;
                next.count[static_cast<size_t>(y) * kW + x] = p.count;
            }
        });
        hist = next;
        before = now;
        return next;
    }
};

View Turning(int t) { return At(3 + 0.09 * t, -1 + 0.03 * std::sin(t * 0.9), 2.5, 2, 9, 60); }

bool Save(const std::string& path, const std::vector<uint8_t>& px) {
    std::ofstream f(path, std::ios::binary);
    return static_cast<bool>(f.write(reinterpret_cast<const char*>(px.data()), static_cast<std::streamsize>(px.size())));
}

// The scene while it turns, as pictures: <prefix>raw.rgba and <prefix>taa.rgba, 800x450 for `picture ... 800 450 60 660`, and <prefix>true.rgba
// as large as what `picture` makes of them.
int Drawn(const std::string& prefix) {
    constexpr int kImage = 12;
    StandIn smoothed;
    Pic taa(kW, kH);
    for (int t = 0; t <= kImage; ++t) taa = smoothed.Next(Turning(t), t);
    const Pic raw = Raw(Turning(kImage), 0.5, 0.5);
    const Truth truth = True(Turning(kImage), static_cast<int>(kKeptW * kLarger + 0.5), static_cast<int>(kH * kLarger + 0.5));
    auto bytes = [](int w, int h, auto&& at) { return Paint(kRgba8, w, h, [&](int x, int y, float c[3]) { std::memcpy(c, at(x, y).v, 12); }); };
    return Save(prefix + "raw.rgba", bytes(kW, kH, [&](int x, int y) { return raw.C(x, y); })) &&
                   Save(prefix + "taa.rgba", bytes(kW, kH, [&](int x, int y) { return taa.C(x, y); })) &&
                   Save(prefix + "true.rgba", bytes(truth.w, truth.h, [&](int x, int y) { return truth.px[static_cast<size_t>(y) * truth.w + x]; }))
               ? 0
               : 1;
}

int Scene(Gpu& gpu, const std::vector<Setting>& settings) {
    struct Way {
        const char* name;
        bool taa;  // the stand-in needs a motion it can follow: turning only
        View (*at)(int);
    };
    const Way ways[] = {
        {"the head nearly still", true, [](int t) { return At(3 + 0.012 * std::sin(t * 0.9), -1 + 0.010 * std::sin(t * 0.7), 2.5 + 0.01 * std::sin(t * 0.5), 2, 9, 60); }},
        {"turning, 1.5 pixels an image", true, Turning},
        {"turning fast, 16 pixels an image", true, [](int t) { return At(-6 + 1.0 * t, -1, 2.5, 2, 9, 60); }},
        {"boosting ahead, a metre an image", false, [](int t) { return At(3 + 0.04 * std::sin(t * 1.3), -1, 2.5, 2, 9, 40 + t); }},
        {"boosting sideways, a metre an image", false, [](int t) { return At(3 + 0.04 * std::sin(t * 1.3), -1, 2.5, -8 + t, 9, 60); }},
    };
    const rv::stereo::Fov fov = SceneFov();
    constexpr int kFrom = 8, kImages = 20;
    for (const bool taa : {false, true}) {
        std::printf("\n%s\n", taa ? "=== The game's Antialiasing HIGH (a stand-in for it) ===" : "=== The game's Antialiasing DISABLE ===");
        for (const Way& way : ways) {
            if (taa && !way.taa) continue;
            std::vector<std::unique_ptr<Chain>> chains;
            for (size_t i = 0; i < settings.size(); ++i) {
                chains.push_back(std::make_unique<Chain>(gpu));
                if (!chains.back()->Init(kW, kH, kKeptX, kKeptW)) return 1;
            }
            std::vector<Score> scores(settings.size());
            std::vector<std::vector<float>> was(settings.size());
            StandIn smoothed;
            for (int t = 0; t < kImages; ++t) {
                const View v = way.at(t);
                const Pic src = taa ? smoothed.Next(v, t) : Raw(v, 0.5, 0.5);
                const std::vector<uint8_t> px = Paint(kRgba8, kW, kH, [&](int x, int y, float c[3]) { std::memcpy(c, src.C(x, y).v, 12); });
                const Truth truth = True(v, static_cast<int>(chains[0]->plan.outW), static_cast<int>(chains[0]->plan.outH));
                for (size_t i = 0; i < settings.size(); ++i) {
                    Chain& c = *chains[i];
                    if (!c.gpu.Upload(c.image.Get(), px.data(), kRead) || !c.Run(settings[i], v.world, fov, 1000 + t * 14)) return 1;
                    scores[i].Add(gpu.Read(c.out.Get(), kWrite), truth, &was[i], t >= kFrom);
                }
            }
            std::printf("\n%s\n%-58s  stairs  flicker  halo |  lines  flicker |  text  crisp  halo\n", way.name, "");
            for (size_t i = 0; i < settings.size(); ++i) {
                const Score& s = scores[i];
                std::printf("%-58s  %6.2f  %7.2f  %4.2f | %6.2f  %7.2f | %5.2f   %.2f  %4.2f\n", Name(settings[i]).c_str(), s.Err(ThickEdge), s.Blink(ThickEdge),
                            s.Over(ThickEdge), s.Err(ThinLine), s.Blink(ThinLine), s.Err(Text), s.gradTrue > 0 ? s.grad / s.gradTrue : 0, s.Over(Text));
            }
        }
    }
    std::printf("\nstairs, lines, text: the error against the true picture (of 255); flicker: how much it changes from image to image; halo: how far past\n"
                "the true colours round a pixel; crisp: the letters' contrast against the true picture's (1: as crisp).\n");
    return 0;
}

std::vector<uint8_t> Load(const char* path, size_t bytes) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> v(bytes);
    if (!f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(bytes))) v.clear();
    return v;
}
}  // namespace

int main(int argc, char** argv) {
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const std::string what = argc > 1 ? argv[1] : "";
    const bool picture = what == "picture" && argc >= 8, time = what == "time" && argc >= 7;
    if (what == "draw" && argc == 3) return Drawn(argv[2]);
    if (what != "scene" && !picture && !time) {
        std::printf("edge_tune scene [settings] | draw <prefix> | picture <in.rgba> <w> <h> <keptX> <keptW> <prefix> [settings] | time <in.rgba> <w> <h> <keptX> <keptW> [settings]\n");
        return 2;
    }
    std::vector<Setting> settings;
    for (int i = what == "scene" ? 2 : picture ? 8 : 7; i < argc; ++i) {
        Setting s;
        if (!Parse(argv[i], &s)) {
            std::printf("not a setting: %s\n", argv[i]);
            return 2;
        }
        settings.push_back(s);
    }
    if (settings.empty()) settings = {{0, 1, 0, 0, 0}, {0.05f, 1, 0, 0, 0}};
    Gpu gpu;
    if (!gpu.Open(false, false)) {
        std::printf("no GPU\n");
        return 1;
    }
    std::printf("%ls\n", gpu.name);
    if (what == "scene") return Scene(gpu, settings);

    const uint32_t w = std::strtoul(argv[3], nullptr, 10), h = std::strtoul(argv[4], nullptr, 10), x = std::strtoul(argv[5], nullptr, 10),
                   kept = std::strtoul(argv[6], nullptr, 10);
    const std::vector<uint8_t> px = Load(argv[2], static_cast<size_t>(w) * h * 4);
    Chain c(gpu);
    if (px.empty() || !kept || x + kept > w || !c.Init(w, h, x, kept) || !gpu.Upload(c.image.Get(), px.data(), kRead)) {
        std::printf("the picture could not be read or its passes made\n");
        return 1;
    }
    const View still = At(0, 0, 0, 0, 0, 0);
    const float half = 0.9425f, up = std::atan(std::tan(half) * h / w);
    const rv::stereo::Fov fov{-half, half, up, -up};
    std::printf("%ux%u of %ux%u -> %ux%u\n", c.plan.srcW, c.plan.srcH, w, h, c.plan.outW, c.plan.outH);
    if (time) std::printf("%-58s   edges    calm    EASU    RCAS     all   (median of 300, GPU ms for one eye)\n", "");
    for (size_t i = 0; i < settings.size(); ++i) {
        c.haveLast = false;
        std::vector<double> ms[5];
        for (int n = 0; n < (time ? 330 : 8); ++n) {
            if (!c.Run(settings[i], still.world, fov, 1000 + n * 14)) return 1;
            if (n < 30) continue;
            double all = 0;
            for (int k = 0; k < 4; ++k) ms[k].push_back(c.ms[k]), all += c.ms[k];
            ms[4].push_back(all);
        }
        if (time) {
            std::printf("%-58s", Name(settings[i]).c_str());
            for (auto& m : ms) {
                std::nth_element(m.begin(), m.begin() + m.size() / 2, m.end());
                std::printf("  %6.3f", m[m.size() / 2]);
            }
            std::printf("\n");
        } else {
            const std::vector<uint8_t> out = gpu.Read(c.out.Get(), kWrite);
            const std::string to = std::string(argv[7]) + std::to_string(i) + ".rgba";
            if (!Save(to, out)) return 1;
            std::printf("%s: %s\n", to.c_str(), Name(settings[i]).c_str());
        }
    }
    return 0;
}
