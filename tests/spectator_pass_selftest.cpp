// The spectator view drawn (src/spectator/SpectatorPass.h, docs/VR-UI.md 8) on Windows' software device with Direct3D's debug layer, against the
// slow ray tracer of spectator_reference.h, pixel by pixel: made-up scenes with every layer, bent and flat, a turned and a still head, a menu in
// the room, both kinds of alpha, three formats of the window's picture. Then what must not change: the images the headset is given, byte for byte,
// with the view on and off. Then, if there is a graphics card, the same on it, and what it costs at 2560 x 1440 and 3840 x 2160. Run:
//   build\bin\spectator_pass_selftest.exe [--png <folder>] [--raw <picture.rgba> <display.rgba>]
// --raw: 2560 x 1440 pixels of four bytes each, a raw picture of the game's window and the display's image, for a look with the eyes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "gpu_bench.h"
#include "nstereo/PngWrite.h"
#include "spectator/SpectatorPass.h"
#include "spectator_reference.h"
#include "ui/HudCurve.h"

using namespace rv;
using namespace rv::spectator;
using Microsoft::WRL::ComPtr;

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

std::string g_png;
void Write(const std::string& name, uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba) {
    if (g_png.empty()) return;
    std::vector<uint8_t> o = rgba;
    for (size_t i = 3; i < o.size(); i += 4) o[i] = 255;
    const std::string png = nstereo::EncodePng(w, h, [&](uint32_t y) { return o.data() + size_t(y) * w * 4; });
    std::ofstream(g_png + "/" + name + ".png", std::ios::binary).write(png.data(), std::streamsize(png.size()));
}

// ---- Made-up images ------------------------------------------------------------------------------------------

float Noise(int x, int y) {
    uint32_t n = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return float((n ^ (n >> 16)) & 255) / 255;
}
// A hall: a grid on its floor, lamps, some grain.
void Hall(int x, int y, int w, int h, float c[3]) {
    const float u = float(x) / float(w), v = float(y) / float(h);
    if (v > 0.55f) {
        const float z = 1 / (v - 0.5f), gx = (u - 0.5f) * z * 6, gz = z * 1.5f;
        const bool line = std::fabs(gx - std::round(gx)) < 0.04f || std::fabs(gz - std::round(gz)) < 0.05f;
        c[0] = line ? 0.2f : 0.05f, c[1] = line ? 0.6f : 0.07f, c[2] = line ? 0.8f : 0.12f;
    } else {
        const bool lamp = std::fabs(std::fmod(u * 12, 1.0f) - 0.5f) < 0.08f && std::fabs(v - 0.2f) < 0.015f;
        for (int i = 0; i < 3; ++i) c[i] = lamp ? 1.0f : 0.25f + 0.25f * v + 0.05f * float(i);
    }
    for (int i = 0; i < 3; ++i) c[i] = std::clamp(c[i] + 0.06f * (Noise(x, y) - 0.5f), 0.0f, 1.0f);
}
// The display's image: premultiplied display code, and what shines through (or the coverage).
void Hud(int x, int y, int w, int h, bool coverage, float t[4]) {
    const float u = (float(x) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(h), px = 1440.0f / float(h);
    float cov = 0, col[3] = {0.7f, 0.95f, 1.0f};
    const float dx = (u - 0.5f) * 16 / 9, dy = v - 0.479f, r = std::sqrt(dx * dx + dy * dy);
    if (std::fabs(r - 0.13f) < 0.003f * px) cov = 0.8f;                                                        // the reticle's circle
    if ((std::fabs(dx) < 0.0015f * px && std::fabs(dy) < 0.03f) || (std::fabs(dy) < 0.0015f * px && std::fabs(dx) < 0.03f)) cov = 1;
    if (r > 0.15f && r < 0.16f && dy > 0.05f) cov = 0.9f, col[0] = 1, col[1] = 0.5f, col[2] = 0.1f;             // its gauges
    if (u > 0.06f && u < 0.25f && v > 0.80f && v < 0.92f) cov = 0.55f, col[0] = 0.02f, col[1] = 0.05f, col[2] = 0.08f;  // AP, on a veil
    if (u > 0.08f && u < 0.2f && v > 0.82f && v < 0.86f && (x / std::max(1, w / 200)) % 3) cov = 1, col[0] = col[1] = col[2] = 1;
    if (u > 0.34f && u < 0.66f && std::fabs(v - 0.85f) < 0.004f * px) cov = 1;                                  // the energy bar
    if (u > 0.02f && u < 0.3f && v > 0.56f && v < 0.72f) cov = 0.7f, col[0] = 0.1f, col[1] = 0.2f, col[2] = 0.3f;  // a hint box over the region's edge
    if (u < 0.004f || u > 0.996f || v < 0.007f || v > 0.993f) cov = 1, col[0] = 1, col[1] = 0.2f, col[2] = 0.2f;   // its very border
    for (int i = 0; i < 3; ++i) t[i] = col[i] * cov;
    t[3] = coverage ? cov : 1 - cov;
}

template <class F>
std::vector<uint8_t> Paint4(uint32_t w, uint32_t h, F&& f) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            float c[4] = {0, 0, 0, 1};
            f(int(x), int(y), c);
            for (int i = 0; i < 4; ++i) px[(size_t(y) * w + x) * 4 + size_t(i)] = uint8_t(std::clamp(c[i], 0.0f, 1.0f) * 255 + 0.5f);
        }
    return px;
}
slow::Image Of8(uint32_t w, uint32_t h, const std::vector<uint8_t>& px) {
    slow::Image i{w, h, std::vector<float>(px.size())};
    for (size_t k = 0; k < px.size(); ++k) i.px[k] = float(px[k]) / 255;
    return i;
}
slow::Image OfFormat(DXGI_FORMAT f, uint32_t w, uint32_t h, const std::vector<uint8_t>& px) {
    slow::Image i{w, h, std::vector<float>(size_t(w) * h * 4, 1.0f)};
    for (size_t k = 0; k < size_t(w) * h; ++k) bench::Get(f, &px[k * bench::BytesOf(f)], &i.px[k * 4]);
    return i;
}

// ---- The scenes ----------------------------------------------------------------------------------------------------

Quat Head(float yaw, float pitch, float roll = 0) {
    const auto about = [](Vec3 a, float deg) {
        const float s = std::sin(0.5f * deg * kRad);
        return Quat{a.x * s, a.y * s, a.z * s, std::cos(0.5f * deg * kRad)};
    };
    return Times(Times(about({0, 1, 0}, yaw), about({1, 0, 0}, pitch)), about({0, 0, 1}, roll));
}
const stereo::Fov kEye{-40 * kRad, 54 * kRad, 44 * kRad, -55 * kRad};
const float kAcross = std::tan(57.93f * kRad);
const Tangents kPicture{-kAcross, kAcross, kAcross * 9 / 16, -kAcross * 9 / 16};

camwrite::V3 Unit(camwrite::V3 v) { return v * (1 / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z)); }

// In play: the right eye's picture, the bent display 5 degrees aside, the reticle with the head, the guns' lines and marks.
Scene Play(uint32_t w, uint32_t h) {
    Scene s;
    s.w = s.imgW = w, s.h = s.imgH = h;
    const Pose head{Head(12, -4, 1.5f), {0.1f, 0.05f, -0.02f}};
    s.base = Base::Picture;
    s.pose = s.camera = Times(head, Pose{{}, {0.0301f, 0, 0}});
    s.picture = kPicture;
    s.cover = Seen(kEye, kPicture);
    s.view = WideView(s.cover, w, h);
    ui::HudPlace at;
    at.shown = at.curved = 1;
    at.pose = ui::CylinderPose(0.1f, 0.05f, 0, 17 * kRad, 0);
    at.radiusM = 1.4f, at.angleDeg = 60, at.heightM = 1.4f * 60 * kRad * 9 / 16;
    s.panel = s.cut = true;
    s.hud = ShapeOf(at);
    s.reticle = ReticleShape(head, {kPicture, 1}, 60);
    s.mask = ui::MakeMask(ui::ReticleConfig{}, w, h, {true, 0.62f, 0.3f});
    aim::ViewRay ray;
    ray.valid = 1;
    ray.origin = {-2.2f, -1.6f, 3.6f}, ray.dir = Unit({0.05f, 0.09f, 1});
    const aim::LinePlace l = aim::PlaceLine(ray, head, 8, 8.19f);
    s.mark[s.marks++] = {2, 1, l.pose, l.widthM, l.lengthM};
    ray.origin = {2.2f, -1.6f, 3.6f}, ray.dir = Unit({-0.02f, 0.04f, 1});
    const aim::LinePlace r = aim::PlaceLine(ray, head, 8, 8.19f);
    s.mark[s.marks++] = {3, 0, r.pose, r.widthM, r.lengthM};
    const aim::DotPlace d = aim::PlaceDot(ray, head, 130, 8.19f, 2.0f);
    s.mark[s.marks++] = {1, 0, d.pose, d.sizeM, d.sizeM};
    return s;
}
// A menu on its screen in the room, the head turned away from it a little.
Scene Menu(uint32_t w, uint32_t h, bool bent) {
    Scene s;
    s.w = s.imgW = w, s.h = s.imgH = h;
    s.base = Base::Screen;
    s.camera = {Head(-9, 5, -2), {0.03f, 0, 0.1f}};
    s.view = WideView(Seen(kEye, {}), w, h);
    s.screen.pose = {Head(4, 0), {0, 0, 0}};
    s.screen.curved = bent;
    s.screen.radiusM = 2.5f, s.screen.angleRad = 62.8f * kRad, s.screen.heightM = 1.54f;
    if (!bent) s.screen.pose.p = stereo::Rotate(s.screen.pose.q, {0, 0, -2.5f}), s.screen.widthM = 3.05f, s.screen.heightM = 1.72f;
    s.hide = {0.72f, 0.02f, 0.97f, 0.1f};
    return s;
}

struct Rig {
    bench::Gpu gpu;
    Pass pass;
    ComPtr<ID3D12Resource> window, hud;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t w = 0, h = 0;

    bool Make(DXGI_FORMAT f, uint32_t width, uint32_t height) {
        format = f, w = width, h = height;
        const uint32_t colour[2] = {0x7FE3FF, 0xFFC27A};
        window = gpu.Texture(f, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        hud = gpu.Texture(DXGI_FORMAT_R8G8B8A8_TYPELESS, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        return window && hud && pass.WaitIdle(5000) && pass.Make(gpu.device.Get(), gpu.queue.Get(), f, w, h, colour) &&
               pass.MakeHud(DXGI_FORMAT_R8G8B8A8_TYPELESS, w, h);
    }
    std::vector<uint8_t> Draw(const Scene& s, bool edges = false) {
        Shot shot;
        shot.window = window.Get();
        shot.scene = &s;
        shot.picture = 0, shot.hud = 1;
        shot.edges = edges;
        const bool ok = pass.Take(In::Picture, 0, window.Get(), D3D12_RESOURCE_STATE_PRESENT) &&
                        pass.Take(In::Hud, 1, hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET) && pass.Draw(shot) && pass.WaitIdle(60000);
        if (!ok) std::printf("      it did not draw: %s\n", pass.Why());
        return ok ? gpu.Read(window.Get(), D3D12_RESOURCE_STATE_PRESENT) : std::vector<uint8_t>{};
    }
};

struct Compared {
    int worst = 0;       // of 255
    double mean = 0;
    int off = 0;         // pixels more than 3 away
};
Compared Compare(const Scene& s, const slow::Images& in, DXGI_FORMAT f, const std::vector<uint8_t>& got, std::vector<uint8_t>* want8 = nullptr) {
    Compared c;
    if (got.size() != size_t(s.w) * s.h * bench::BytesOf(f)) {
        c.worst = 999, c.off = int(s.w * s.h);
        return c;
    }
    if (want8) want8->assign(size_t(s.w) * s.h * 4, 255);
    double sum = 0;
    for (uint32_t y = 0; y < s.h; ++y)
        for (uint32_t x = 0; x < s.w; ++x) {
            float want[3], is[3];
            slow::Pixel(s, in, x, y, want);
            bench::Get(f, &got[(size_t(y) * s.w + x) * bench::BytesOf(f)], is);
            int most = 0;
            for (int i = 0; i < 3; ++i) {
                const float d = std::fabs(std::clamp(want[i], 0.0f, 1.0f) - std::clamp(is[i], 0.0f, 1.0f)) * 255;
                sum += double(d);
                most = std::max(most, int(d + 0.5f));
                if (want8) (*want8)[(size_t(y) * s.w + x) * 4 + size_t(i)] = uint8_t(std::clamp(want[i], 0.0f, 1.0f) * 255 + 0.5f);
            }
            c.worst = std::max(c.worst, most);
            c.off += most > 3;
        }
    c.mean = sum / (3.0 * s.w * s.h);
    return c;
}

std::vector<uint8_t> AtlasBytes() {
    const uint32_t colour[2] = {0x7FE3FF, 0xFFC27A};
    return Paint4(aim::kAtlasW, aim::kAtlasH, [&](int x, int y, float c[4]) {
        const aim::Texel t = aim::AtlasTexel(x, y, colour);
        c[0] = aim::ToSrgb(t.r), c[1] = aim::ToSrgb(t.g), c[2] = aim::ToSrgb(t.b), c[3] = t.a;
    });
}

void AgainstTheSlowOne(Rig& rig, uint32_t w, uint32_t h) {
    const slow::Image atlas = Of8(aim::kAtlasW, aim::kAtlasH, AtlasBytes());
    struct Case {
        std::string name;
        Scene scene;
        DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    };
    std::vector<Case> cases;
    cases.push_back({"play", Play(w, h)});
    {
        Case c{"play, all the eye sees", Play(w, h)};
        c.scene.view = EyeView(kEye, kPicture);
        cases.push_back(c);
        c.name = "the whole picture, pixel for pixel";
        c.scene.view = WideView(kPicture, w, h, 130), c.scene.cover = kPicture;
        cases.push_back(c);
        c = {"the display flat and whole on it", Play(w, h)};
        c.scene.hud = ShapeOf([] {
            ui::HudPlace p;
            p.pose = ui::QuadPose(0.1f, 0.05f, 0, 17 * kRad, 8, 1.4f);
            p.widthM = 1.616f, p.heightM = 0.909f;
            return p;
        }());
        c.scene.cut = false;
        cases.push_back(c);
        c = {"a pause: the last picture stands, the head has turned 25 degrees", Play(w, h)};
        c.scene.camera.q = Times(c.scene.camera.q, Head(-25, 6, 3));
        c.scene.cut = false, c.scene.marks = 0;
        cases.push_back(c);
        c = {"its alpha is the coverage", Play(w, h)};
        c.scene.coverage = true;
        cases.push_back(c);
        c = {"no display", Play(w, h)};
        c.scene.panel = false, c.scene.marks = 0;
        cases.push_back(c);
        c = {"10 bits", Play(w, h), DXGI_FORMAT_R10G10B10A2_UNORM};
        cases.push_back(c);
        c = {"half floats, linear light", Play(w, h), DXGI_FORMAT_R16G16B16A16_FLOAT};
        c.scene.linear = true;
        cases.push_back(c);
        cases.push_back({"a menu on its bent screen, a corner of it left out", Menu(w, h, true)});
        cases.push_back({"a menu on a flat one", Menu(w, h, false)});
    }
    std::vector<uint8_t> hudT = Paint4(w, h, [&](int x, int y, float c[4]) { Hud(x, y, int(w), int(h), false, c); });
    std::vector<uint8_t> hudC = Paint4(w, h, [&](int x, int y, float c[4]) { Hud(x, y, int(w), int(h), true, c); });
    int n = 0;
    for (const Case& c : cases) {
        if (c.format != rig.format || rig.w != w || rig.h != h || !rig.window)
            if (!rig.Make(c.format, w, h)) return Check(false, "made for " + c.name);
        const std::vector<uint8_t> base = bench::Paint(c.format, w, h, [&](int x, int y, float o[3]) {
            Hall(x, y, int(w), int(h), o);
            if (c.scene.linear) for (int i = 0; i < 3; ++i) o[i] = ui::SrgbToLinear(o[i]);
        });
        const std::vector<uint8_t>& hud = c.scene.coverage ? hudC : hudT;
        rig.gpu.Upload(rig.window.Get(), base.data(), D3D12_RESOURCE_STATE_PRESENT);
        rig.gpu.Upload(rig.hud.Get(), hud.data(), D3D12_RESOURCE_STATE_RENDER_TARGET);
        const std::vector<uint8_t> got = rig.Draw(c.scene);
        const slow::Image b = OfFormat(c.format, w, h, base), d = Of8(w, h, hud);
        std::vector<uint8_t> want;
        const Compared r = Compare(c.scene, {&b, &d, &atlas}, c.format, got, &want);
        char text[160];
        std::snprintf(text, sizeof(text), ": mean %.3f, worst %d of 255, %d of %u pixels more than 3 off", r.mean, r.worst, r.off, w * h);
        Check(r.mean < 0.35 && r.off <= int(w * h / 2000), c.name + text);
        if (c.format == DXGI_FORMAT_R8G8B8A8_UNORM) {
            Write("spectator_" + std::to_string(n) + "_gpu", w, h, got);
            Write("spectator_" + std::to_string(n) + "_slow", w, h, want);
        }
        ++n;
        if (c.name.find("pixel for pixel") != std::string::npos) {
            Scene bare = c.scene;
            bare.panel = false, bare.marks = 0;
            rig.gpu.Upload(rig.window.Get(), base.data(), D3D12_RESOURCE_STATE_PRESENT);
            const std::vector<uint8_t> same = rig.Draw(bare);
            int off = 0;
            for (size_t i = 0; i < base.size() && same.size() == base.size(); ++i) off += i % 4 != 3 && std::abs(int(same[i]) - int(base[i])) > 0;
            Check(same.size() == base.size() && off <= int(base.size() / 1000), "... and without layers it is the game's own, " + std::to_string(off) + " values of " + std::to_string(base.size()) + " differ");
        }
    }
    // The stairs smoothed: another picture, but not another place or brightness.
    if (!rig.Make(DXGI_FORMAT_R8G8B8A8_UNORM, w, h)) return Check(false, "made again");
    Check(rig.pass.SmoothsEdges(), "the edges' pass is there");
    Scene s = Play(w, h);
    s.panel = false, s.marks = 0;
    const std::vector<uint8_t> base = Paint4(w, h, [&](int x, int y, float c[4]) { c[0] = c[1] = c[2] = (float(x) * 0.31f + float(y) > 0.5f * float(w)) ? 0.8f : 0.1f; });
    rig.gpu.Upload(rig.window.Get(), base.data(), D3D12_RESOURCE_STATE_PRESENT);
    const std::vector<uint8_t> hard = rig.Draw(s);
    rig.gpu.Upload(rig.window.Get(), base.data(), D3D12_RESOURCE_STATE_PRESENT);
    const std::vector<uint8_t> soft = rig.Draw(s, true);
    double a = 0, b = 0;
    int changed = 0;
    for (size_t i = 0; i < hard.size() && hard.size() == soft.size(); i += 4) a += hard[i], b += soft[i], changed += std::abs(int(hard[i]) - int(soft[i])) > 8;
    Check(changed > int(h) && changed < int(w * h / 20) && std::fabs(a - b) / (a + 1) < 0.005, "the edges smoothed: " + std::to_string(changed) + " pixels changed, the brightness is the same: " + std::to_string(b / a));
    Write("spectator_edges_off", w, h, hard);
    Write("spectator_edges_on", w, h, soft);
}

// A frame as at a Present with native stereo: the left eye's image is copied out, the right one drawn over it and copied out, then the window goes.
// The copies stand for the headset's.
void TheHeadsetsImages(Rig& rig, uint32_t w, uint32_t h) {
    if (!rig.Make(DXGI_FORMAT_R8G8B8A8_UNORM, w, h)) return Check(false, "made");
    bench::Gpu& g = rig.gpu;
    std::vector<uint8_t> kept[2][3];
    for (int on = 0; on < 2; ++on) {
        ComPtr<ID3D12Resource> eye[2] = {g.Texture(rig.format, w, h, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON),
                                         g.Texture(rig.format, w, h, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON)};
        const std::vector<uint8_t> hud = Paint4(w, h, [&](int x, int y, float c[4]) { Hud(x, y, int(w), int(h), false, c); });
        g.Upload(rig.hud.Get(), hud.data(), D3D12_RESOURCE_STATE_RENDER_TARGET);
        TwoPlaces places;
        for (int frame = 0; frame < 4; ++frame) {
            places.Next(true);
            const int place = places.Free();
            if (on) rig.pass.Take(In::Hud, place, rig.hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            for (int e = 0; e < 2; ++e) {
                const std::vector<uint8_t> px = Paint4(w, h, [&](int x, int y, float c[4]) { Hall(x + 7 * e + 3 * frame, y, int(w), int(h), c); });
                g.Upload(rig.window.Get(), px.data(), D3D12_RESOURCE_STATE_PRESENT);
                if (on && e == 1) rig.pass.Take(In::Picture, place, rig.window.Get(), D3D12_RESOURCE_STATE_PRESENT), places.Took(place);
                g.Begin();
                D3D12_RESOURCE_BARRIER b[2] = {bench::Change(rig.window.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                               bench::Change(eye[e].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
                g.list->ResourceBarrier(2, b);
                g.list->CopyResource(eye[e].Get(), rig.window.Get());
                for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
                g.list->ResourceBarrier(2, b);
                g.Run();
            }
            if (on && places.Shown() >= 0) {
                const Scene s = Play(w, h);
                Shot shot;
                shot.window = rig.window.Get(), shot.scene = &s, shot.picture = shot.hud = places.Shown(), shot.edges = true;
                if (!rig.pass.Draw(shot)) Check(false, std::string("drawn: ") + rig.pass.Why());
            }
        }
        rig.pass.WaitIdle(60000);
        for (int e = 0; e < 2; ++e) kept[on][e] = g.Read(eye[e].Get(), D3D12_RESOURCE_STATE_COMMON);
        kept[on][2] = g.Read(rig.hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    Check(!kept[0][0].empty() && kept[0][0] == kept[1][0] && kept[0][1] == kept[1][1], "both eyes' images: the same bytes with the spectator view and without it");
    Check(!kept[0][2].empty() && kept[0][2] == kept[1][2], "the display's image: the same bytes");
}

// Not one Present may wait: with every list on its way it says so and does nothing.
void Busy(Rig& rig) {
    bench::Gpu& g = rig.gpu;
    ComPtr<ID3D12Fence> gate;
    g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
    g.queue->Wait(gate.Get(), 1);  // the GPU stands still
    int took = 0;
    const ULONGLONG t0 = GetTickCount64();
    while (took < 100 && rig.pass.Take(In::Hud, 0, rig.hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET)) ++took;
    const ULONGLONG ms = GetTickCount64() - t0;
    Check(took == Pass::kSlots && ms < 2000 && std::string(rig.pass.Why()).find("busy") != std::string::npos, "the GPU stands still: " + std::to_string(took) + " lists, then none, and nobody waits");
    gate->Signal(1);
    Check(rig.pass.WaitIdle(20000) && rig.pass.Take(In::Hud, 0, rig.hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET), "it goes on: so do they");
    rig.pass.WaitIdle(20000);
}

void Cost(Rig& rig, uint32_t w, uint32_t h) {
    if (!rig.Make(DXGI_FORMAT_R8G8B8A8_UNORM, w, h)) return Check(false, "made for the cost");
    const std::vector<uint8_t> base = Paint4(w, h, [&](int x, int y, float c[4]) { Hall(x, y, int(w), int(h), c); });
    const std::vector<uint8_t> hud = Paint4(w, h, [&](int x, int y, float c[4]) { Hud(x, y, int(w), int(h), false, c); });
    rig.gpu.Upload(rig.window.Get(), base.data(), D3D12_RESOURCE_STATE_PRESENT);
    rig.gpu.Upload(rig.hud.Get(), hud.data(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    const Scene play = Play(w, h), menu = Menu(w, h, true);
    struct Kind {
        const char* name;
        const Scene* scene;
        bool edges;
    };
    for (const Kind& k : {Kind{"play, edges smoothed", &play, true}, Kind{"play, edges as they are", &play, false}, Kind{"a menu", &menu, false}}) {
        Pass::Times t{};
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        double cpu = 0;
        for (int i = 0; i < 160; ++i) {
            QueryPerformanceCounter(&a);
            rig.pass.Take(In::Hud, i & 1, rig.hud.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
            rig.pass.Take(In::Picture, i & 1, rig.window.Get(), D3D12_RESOURCE_STATE_PRESENT);
            Shot s;
            s.window = rig.window.Get(), s.scene = k.scene, s.picture = s.hud = i & 1, s.edges = k.edges;
            rig.pass.Draw(s);
            QueryPerformanceCounter(&b);
            if (i >= 40) cpu += double(b.QuadPart - a.QuadPart) * 1e6 / double(f.QuadPart) / 120;
            rig.pass.WaitIdle(5000);
            t = rig.pass.GpuMs();
            Sleep(1);
        }
        std::printf("      %ux%u, %s: GPU %.3f ms a frame (the picture taken %.3f, the display's %.3f, drawn %.3f); %.0f us of the Present thread\n", w, h, k.name,
                    t.picture + t.hud + t.draw, t.picture, t.hud, t.draw, cpu);
    }
}

std::vector<uint8_t> File(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void ALook(Rig& rig, const char* picture, const char* display) {
    const uint32_t w = 2560, h = 1440;
    const std::vector<uint8_t> a = File(picture), b = File(display);
    if (a.size() != size_t(w) * h * 4 || b.size() != a.size() || !rig.Make(DXGI_FORMAT_R8G8B8A8_UNORM, w, h)) return Check(false, "--raw takes two files of 2560 x 1440 x 4 bytes");
    Scene s = Play(w, h);
    s.hud.pose.q = Times(Head(0, 0), s.camera.q);
    s.mask = ui::MakeMask(ui::ReticleConfig{}, w, h, {});
    s.marks = 0;
    const auto one = [&](const char* name, const Scene& scene) {
        rig.gpu.Upload(rig.window.Get(), a.data(), D3D12_RESOURCE_STATE_PRESENT);
        rig.gpu.Upload(rig.hud.Get(), b.data(), D3D12_RESOURCE_STATE_RENDER_TARGET);
        Write(name, w, h, rig.Draw(scene, true));
    };
    one("look_wide", s);
    s.view = EyeView(kEye, kPicture);
    one("look_eye", s);
    s.view = WideView(kPicture, w, h, 116), s.cover = kPicture;
    one("look_fov116", s);
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a run that is cut off still says how far it came
    const char *rawPicture = nullptr, *rawDisplay = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--png") && i + 1 < argc) g_png = argv[++i];
        else if (!std::strcmp(argv[i], "--raw") && i + 2 < argc) rawPicture = argv[i + 1], rawDisplay = argv[i + 2], i += 2;
    }
    {
        Rig rig;
        if (!rig.gpu.Open(true, true)) {
            std::printf("SKIP: no software device\n");
            return 0;
        }
        std::printf("on %ls%s\n", rig.gpu.name, rig.gpu.debug ? ", with the debug layer" : "");
        AgainstTheSlowOne(rig, 480, 270);
        TheHeadsetsImages(rig, 480, 270);
        Busy(rig);
        Check(rig.gpu.Errors() == 0, "Direct3D's debug layer has nothing to say");
        rig.pass.WaitIdle(5000);
        rig.pass.Release();
    }
    {
        Rig rig;
        if (!rig.gpu.Open(false, false)) {
            std::printf("SKIP: no graphics card\n");
        } else {
            std::printf("on %ls\n", rig.gpu.name);
            AgainstTheSlowOne(rig, 640, 360);
            Cost(rig, 2560, 1440);
            Cost(rig, 3840, 2160);
            if (rawPicture) ALook(rig, rawPicture, rawDisplay);
            rig.pass.WaitIdle(5000);
            rig.pass.Release();
        }
    }
    std::printf("spectator_pass_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
