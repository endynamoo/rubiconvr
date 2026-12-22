// `depth probe` (render/DepthProbe.h). Written new for Rubicon Eyes.
#include "render/DepthProbe.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

#include "common/Log.h"
#include "nstereo/DepthTrace.h"
#include "render/NsProbe.h"

namespace rv::depthprobe {
namespace {

constexpr size_t kMostLists = 4096, kMostBinds = 256;

std::atomic<bool> g_on{false};
std::mutex g_lock;
std::unordered_map<void*, std::vector<nstereo::DepthBind>> g_binds;  // by list, until its frame

// The Present thread's.
uint64_t g_saidAt = 0;
uint64_t g_frames = 0, g_changes = 0;
std::vector<nstereo::DepthUse> g_last;

}  // namespace

void SetOn(bool on) {
    if (g_on.exchange(on) == on) return;
    std::lock_guard lock(g_lock);
    g_binds.clear();
    Log("upscale: depth probe %s", on ? "on: what the game does with the scene's depth target, once a second (read-only)" : "off");
}

void OnTargets(void* list, uint64_t handle, uint32_t colours) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    const uint64_t resource = nsprobe::TargetId(handle);
    if (!resource) return;
    std::lock_guard lock(g_lock);
    if (g_binds.size() >= kMostLists) g_binds.clear();  // lists that never reached a replay
    std::vector<nstereo::DepthBind>& b = g_binds[list];
    if (b.size() < kMostBinds) b.push_back({resource, 0, colours});
}

void OnReset(void* list) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(g_lock);
    g_binds.erase(list);
}

void OnFrame(const std::vector<void*>& lists, const std::vector<nstereo::Transition>& transitions, size_t leftOut) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    std::vector<nstereo::DepthBind> binds;
    {
        std::lock_guard lock(g_lock);
        for (size_t i = 0; i < lists.size(); ++i) {
            const auto it = g_binds.find(lists[i]);
            if (it == g_binds.end()) continue;
            for (nstereo::DepthBind b : it->second) {
                b.list = static_cast<uint32_t>(i);
                binds.push_back(b);
            }
            g_binds.erase(it);
        }
    }
    std::vector<nstereo::DepthUse> uses = nstereo::TraceDepth(binds, transitions);
    ++g_frames;
    if (!nstereo::SameStory(uses, g_last)) ++g_changes;
    g_last = std::move(uses);
    const uint64_t now = GetTickCount64();
    if (now - g_saidAt < 1000) return;
    g_saidAt = now;
    Log("upscale: depth probe: %llu frames, the story changed %llu times; this frame: %zu lists replayed (%zu left "
        "out, not looked at), %zu depth targets of the screen's size",
        static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_changes), lists.size(), leftOut,
        g_last.size());
    for (const nstereo::DepthUse& u : g_last)
        Log("upscale: depth probe:   %llX: bound %u times, lists %u to %u; %u transitions%s, from state 0x%X at the first to 0x%X at the "
            "end",
            static_cast<unsigned long long>(u.resource), u.binds, u.firstList, u.lastList, u.transitions,
            u.transitions ? (u.parts ? " (some of one part alone)" : "") : " (never moved: it stays in the state it was made in)",
            u.firstBefore, u.lastAfter);
    g_frames = g_changes = 0;
}

}  // namespace rv::depthprobe
