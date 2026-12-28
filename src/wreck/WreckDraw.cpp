// The pieces in both finished eyes: see wreck/WreckDraw.h. Written for this mod, built like sparks/Sparks.cpp.
#include "wreck/WreckDraw.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <utility>

#include "common/Exiting.h"
#include "common/Log.h"
#include "platform/RealDevice.h"
#include "reload/MagDraw.h"
#include "reload/MagazineView.h"
#include "render/ListMirror.h"
#include "wreck/EnemyMesh.h"
#include "wreck/WreckPass.h"

namespace rv::wreck::draw {
namespace {

SRWLOCK g_passLock = SRWLOCK_INIT;  // Present only tries it
WreckPass& ThePass() {
    static WreckPass& p = *new WreckPass;
    return p;
}
struct Wanted {
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint32_t w = 0, h = 0;
};
Wanted& TheWanted() {
    static Wanted& w = *new Wanted;
    return w;
}
std::atomic<bool> g_asked{false}, g_on{false};
std::atomic<uint32_t> g_eyes{0}, g_missed{0};
std::atomic<double> g_gpuMs{0};

// The Present thread's: what both eyes of this frame get.
struct Frame {
    bool ok = false;
    int count = 0;
    WreckShot shot[WreckPass::kMostShots];
};
Frame& TheFrame() {
    static Frame& f = *new Frame;
    return f;
}

bool DrawOne(const reload::view::EyeShot& e, WreckPass& pass, const Frame& f) {
    const float h = std::tan(e.tag->view.fov.angleRight), v = std::tan(e.tag->view.fov.angleUp);
    if (!(h > 0.05f && h < 20.0f && v > 0.05f && v < 20.0f)) return false;
    blade::EyePicture to;
    to.image = e.image;
    to.eye = reload::MakeEye(e.tag->world, e.shift, 1.0f / h, 1.0f / v);
    to.lens = reload::LensFrom(e.depthA, e.depthB);
    to.timed = true;
    const char* why = "";
    if (e.depth && reload::Painter::DepthUsable(e.depth->GetDesc(), &why)) to.depth = e.depth, to.depthState = e.depthState;
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    return pass.Draw(e.queue, to, f.shot, f.count, !e.right);
}

}  // namespace

bool Wants() { return g_on.load(std::memory_order_relaxed); }

void DrawEye(const reload::view::EyeShot& e) {
    Frame& f = TheFrame();
    const bool pair = e.right && f.ok;  // the left eye has it
    if (!e.right) f.ok = false;
    if (!g_on.load(std::memory_order_acquire) && !pair) return;
    if (!e.image || !e.queue || !e.tag || (e.right ? !pair : exiting::Quiet())) return;
    if (!TryAcquireSRWLockExclusive(&g_passLock)) return void(g_missed.fetch_add(1, std::memory_order_relaxed));
    WreckPass& pass = ThePass();
    if (!e.right) {
        // Made before the first enemy breaks, not at it: compiling takes some tenths of a second.
        const D3D12_RESOURCE_DESC d = e.image->GetDesc();
        if (!pass.Fits(d.Format, static_cast<uint32_t>(d.Width), d.Height)) {
            if (!g_asked.load(std::memory_order_acquire)) {
                Wanted& w = TheWanted();
                w.format = d.Format, w.w = static_cast<uint32_t>(d.Width), w.h = d.Height;
                if (SUCCEEDED(realdevice::Of(e.image, w.device.ReleaseAndGetAddressOf()))) g_asked.store(true, std::memory_order_release);
            }
        } else {
            Measured m;
            while (pass.Take(&m)) Colour(m);
            g_gpuMs.store(pass.GpuMs(), std::memory_order_relaxed);
            f.count = FrameShots(f.shot, WreckPass::kMostShots);
            if (f.count && !pass.Room(2)) f.count = 0, g_missed.fetch_add(1, std::memory_order_relaxed);  // both eyes or neither
            f.ok = f.count && DrawOne(e, pass, f);
        }
    } else {
        DrawOne(e, pass, f);
        f.ok = false;
        g_eyes.fetch_add(1, std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

void Keep(bool on) {
    static bool gaveUp = false;
    static uint64_t offAt = 0, toldAt = 0;
    const uint64_t now = GetTickCount64();
    if (g_on.exchange(on, std::memory_order_acq_rel) != on) offAt = now;
    WreckPass& pass = ThePass();
    if (now - toldAt >= 10000) {
        toldAt = now;
        if (const uint32_t n = g_eyes.exchange(0)) Log("wreck: painted into %u pairs of eyes, %.2f ms of the card an eye, %u missed", n, g_gpuMs.load(std::memory_order_relaxed), g_missed.exchange(0));
    }
    const bool asked = g_asked.load(std::memory_order_acquire), lost = pass.Made() && pass.Lost(), unused = pass.Made() && !on && now - offAt > 5000;
    if (!lost && !unused && !(asked && (!on || !gaveUp))) return;
    if (asked && on && !gaveUp) WreckPass::Compile();  // without the lock: it takes the longest
    AcquireSRWLockExclusive(&g_passLock);
    const listmirror::OwnLists own;
    if (lost || (unused && pass.WaitIdle(2000))) pass.Release();
    if (asked && on && !gaveUp && pass.WaitIdle(2000)) {
        Wanted w;
        std::swap(w, TheWanted());
        if (pass.Make(w.device.Get(), w.format, w.w, w.h)) {
            Log("wreck: the pieces can be painted: %ux%u, format %d", w.w, w.h, static_cast<int>(w.format));
            g_asked.store(false, std::memory_order_release);
        } else {
            gaveUp = true;  // WreckPass said why; g_asked stays set: nobody asks again
        }
    } else if (asked && !on) {
        TheWanted() = Wanted{};
        g_asked.store(false, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

}  // namespace rv::wreck::draw
