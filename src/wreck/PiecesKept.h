#pragma once

// What is kept ready of the enemies near (docs/WRECK.md): their meshes, their poses, the pieces shown, and what goes when the card is done with it.
// Threads of ours only. A part of wreck/EnemyMesh.cpp, and included there alone.

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "wreck/PieceBuffers.h"
#include "wreck/PieceSwap.h"

namespace rv::wreck {
namespace {

// ---- What is kept ready for Take: the meshes, and the poses of the enemies near -----------------------------------------------------

struct CachedMesh {
    uint64_t key = 0;
    Bound b;                             // as it was drawn: its buffers
    VertexForm form;
    std::vector<InputElement> layout;    // (their names are not kept)
    std::vector<uint8_t> raw[kSlots];    // the vertices `least`..`most` of the game's buffers
    std::vector<uint32_t> number;        // the part's vertex -> its place in `raw`
    Part part;                           // without a palette
    bool culled = false;                 // the game leaves out what is seen from behind
    MeshFacts facts;
};
constexpr uint64_t kNoAddress = 1ull << 63;
struct PoseItem {
    uint64_t key = 0, va = 0;
    uint32_t triangles = 0;
    uint32_t room = 0;                   // rows of the game's buffer
    std::vector<M34> rows;               // world
};
struct Pose {
    uint64_t ms = 0;
    uint32_t frame = 0;
    V3 feet;
    int filled = 0;                      // parts that were not drawn in this frame: from the pose before
    std::vector<PoseItem> item;
};
struct Taken {
    std::shared_ptr<const Pose> pose;
    V3 origin;
    std::vector<int> item;               // of the pose, by Body::parts
    std::vector<std::shared_ptr<const CachedMesh>> mesh;
    std::vector<uint64_t> missing;       // keys left out
};
struct Kept {
    std::mutex mutex;  // our own threads only
    std::unordered_map<uint64_t, std::shared_ptr<const CachedMesh>> mesh;
    std::unordered_map<uint64_t, std::shared_ptr<const Pose>> pose;  // by handle
    std::unordered_map<uint64_t, uint64_t> failed;                   // meshes that cannot be read: their triangles
    std::unordered_map<uint64_t, std::shared_ptr<const Taken>> taken;
    std::vector<std::shared_ptr<Live>> live;
    struct Old {
        std::unique_ptr<const Scene> scene;
        uint32_t frame = 0;
        uint64_t fence = 0;  // 0: not asked for yet
    };
    std::vector<Old> old;                // scenes that lists may still name
    std::unique_ptr<const Scene> scene;  // the one that is there
    PieceBuffers buffers;
    size_t bytes = 0;                    // of the meshes
};
constexpr size_t kMostKept = 192u << 20;
Kept& Keep() {
    static Kept* const k = new Kept;  // never freed: threads of ours may still use it at the end
    return *k;
}
std::atomic<bool> g_keeping{false};  // the word `pieces`
std::atomic<SubmitFn> g_submit{nullptr};
std::atomic<SignalFn> g_signal{nullptr};

// Everything a list may still name goes when the card is done with it: our fence, signalled by the submitting thread on the game's queue.
ID3D12Fence* g_doneFence = nullptr;             // made once
std::atomic<uint64_t> g_doneAsked{0}, g_doneSignalled{0};

// The mutex is held.
void Publish(Kept& k) {
    std::unique_ptr<Scene> next;
    if (!k.live.empty()) {
        next = std::make_unique<Scene>();
        next->live = k.live;
        for (const auto& l : k.live)
            for (const SwapMesh& m : l->mesh) next->mesh.push_back(m);
        next->Index();
    }
    g_scene.store(next.get(), std::memory_order_release);
    if (k.scene) k.old.push_back({std::move(k.scene), g_frame.load(std::memory_order_relaxed), 0});
    k.scene = std::move(next);
}
// Once a frame or so, on our own thread.
void ThrowAway(Kept& k) {
    const uint32_t frame = g_frame.load(std::memory_order_relaxed);
    for (Kept::Old& o : k.old)
        if (!o.fence && frame - o.frame > 12) o.fence = g_doneAsked.fetch_add(1, std::memory_order_acq_rel) + 1;  // no list recorded with it is still to come
    std::erase_if(k.old, [&](const Kept::Old& o) { return o.fence && frame - o.frame > 60 && g_doneFence && g_doneFence->GetCompletedValue() >= o.fence; });
}
void ForgetKept() {
    Kept& k = Keep();
    std::lock_guard lock(k.mutex);
    k.mesh.clear();
    k.bytes = 0;
    k.pose.clear();
    k.failed.clear();
    k.taken.clear();
    if (k.live.empty()) return;
    k.live.clear();
    Publish(k);
}

}  // namespace
}  // namespace rv::wreck
