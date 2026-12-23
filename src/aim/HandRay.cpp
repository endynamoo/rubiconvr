// The hands' rays (aim/HandRay.h, aim/HandRayStore.h): sequence locks (xr/StereoPose.h SeqBox), one writer.
#include "aim/HandRay.h"

#include <windows.h>

#include <atomic>
#include <cmath>

#include "aim/HandRayStore.h"
#include "xr/StereoPose.h"

namespace rv::aim {
namespace {

constexpr uint64_t kFreshMs = 250;
constexpr int kKept = 8;  // game frames: an image reaches the headset two or three after its solve

stereo::SeqBox<HandRay> g_world[2];
stereo::SeqBox<ViewRay> g_view[2][kKept];
uint32_t g_count[2] = {};          // the writer's
std::atomic<bool> g_any{false};
struct Hit {
    float metres = 0;
    uint64_t tickMs = 0;
};
stereo::SeqBox<Hit> g_hit[2];
std::atomic<int> g_barrel{1};

bool Fresh(uint64_t tickMs) {
    const uint64_t now = GetTickCount64();
    return tickMs && now - tickMs <= kFreshMs;
}

}  // namespace

bool LatestRay(int hand, HandRay* out) {
    if (!out) return false;
    *out = HandRay{};
    if (hand < 0 || hand > 1) return false;
    HandRay r{};
    if (!g_world[hand].Read(&r) || !r.valid || !Fresh(r.tickMs)) return false;
    *out = r;
    return true;
}

void SetBarrelAxis(int rightAxis) {
    if (rightAxis && rightAxis >= -3 && rightAxis <= 3) g_barrel.store(rightAxis, std::memory_order_relaxed);
}

int BarrelAxisOf(int hand) {
    const int a = g_barrel.load(std::memory_order_relaxed);
    return hand == 0 && (a == 2 || a == -2) ? -a : a;
}

void Publish(int hand, const HandRay& world, const ViewRay& view) {
    if (hand < 0 || hand > 1) return;
    g_world[hand].Write(world);
    g_view[hand][g_count[hand]++ % kKept].Write(view);
    if (world.valid) g_any.store(true, std::memory_order_relaxed);
}

void Unpublish() {
    if (!g_any.exchange(false, std::memory_order_relaxed)) return;
    for (int hand = 0; hand < 2; ++hand) {
        g_world[hand].Write(HandRay{});
        for (auto& box : g_view[hand]) box.Write(ViewRay{});
    }
}

bool ViewRayFor(int hand, uint64_t headFrame, uint64_t gameFrame, ViewRay* out, int late) {
    if (hand < 0 || hand > 1) return false;
    ViewRay newest, best, own;
    for (const auto& box : g_view[hand]) {
        ViewRay r;
        if (!box.Read(&r) || !r.tickMs) continue;
        if (!newest.tickMs || r.frame > newest.frame) newest = r;
        if (r.headFrame <= headFrame && (!best.tickMs || r.frame > best.frame)) best = r;
        if (r.frame + (late < 0 ? r.late : static_cast<uint32_t>(late)) <= gameFrame && (!own.tickMs || r.frame > own.frame)) own = r;
    }
    // A hand that was just lost hides at once; its last frames are not shown again.
    if (!newest.valid || !Fresh(newest.tickMs)) return false;
    *out = gameFrame && own.tickMs ? own : headFrame && best.tickMs ? best : newest;
    return out->valid != 0;
}

void SetHitDistance(int hand, float metres) {
    if (hand < 0 || hand > 1 || !std::isfinite(metres) || !(metres > 0)) return;
    g_hit[hand].Write({metres, GetTickCount64()});
}

bool HitDistance(int hand, float* metres) {
    Hit h;
    if (hand < 0 || hand > 1 || !g_hit[hand].Read(&h) || !Fresh(h.tickMs)) return false;
    *metres = h.metres;
    return true;
}

}  // namespace rv::aim
