#pragma once
// How native stereo noted what the mirror lists bind, and gathered it at the Present, until 2026-12-22 (src/render/NsReplay.cpp
// at 0100f12: OnBind, OnReset, OnBarrier, OnRootCbv and the first half of OnPresent), word for word but for the switches: one
// map of all lists with one lock, a lock in every list's record, counters all threads write. Kept as the reference: what the
// notes of today (src/nstereo/ListNotes.h, FrameGather.h) say must be the same ranges, tables and transitions, and this is
// what they are measured against (tests/ns_record_selftest.cpp).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "nstereo/BoundPlaces.h"
#include "nstereo/ReplayPlan.h"

namespace oldnotes {

using rv::nstereo::Range;
using rv::nstereo::Transition;

enum Kind : int { kRootCbv = 0, kRootSrv, kRootUav, kCopySource, kTable, kRoot32, kImmediate, kRenderTargets, kRenderTarget0, kRootSignature, kIndirect };
constexpr uint64_t kComputeBind = 1ull << 32;
constexpr uint64_t kRootCbvBytes = 2048;

struct TableBind {
    uint64_t gpu = 0;
    const rv::nstereo::TableLayout* layout = nullptr;
};
struct ListInfo {
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<Transition> transitions;
    std::vector<uint64_t> roots;
    std::vector<Range> binds;
    std::vector<TableBind> tables;
    const rv::nstereo::RootLayout* root[2] = {};
    uint32_t shadowPasses = 0, otherPasses = 0;
    uint32_t scenePasses = 0;
};
inline SRWLOCK g_listsLock = SRWLOCK_INIT;
inline std::unordered_map<void*, ListInfo*> g_lists;

inline ListInfo* InfoOf(void* list, bool create) {
    AcquireSRWLockShared(&g_listsLock);
    auto it = g_lists.find(list);
    ListInfo* info = it != g_lists.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_listsLock);
    if (info || !create) return info;
    AcquireSRWLockExclusive(&g_listsLock);
    ListInfo*& slot = g_lists[list];
    if (!slot) slot = new ListInfo;
    info = slot;
    ReleaseSRWLockExclusive(&g_listsLock);
    return info;
}

inline SRWLOCK g_rootLock = SRWLOCK_INIT;
inline std::unordered_map<uint64_t, const rv::nstereo::RootLayout*> g_roots;
inline const rv::nstereo::RootLayout* LayoutOf(uint64_t signature) {
    AcquireSRWLockShared(&g_rootLock);
    const auto it = g_roots.find(signature);
    const rv::nstereo::RootLayout* l = it != g_roots.end() ? it->second : nullptr;
    ReleaseSRWLockShared(&g_rootLock);
    return l;
}

// The probe's view map (render/NsProbe.cpp TargetOf).
struct Target {
    bool known = false;
    int format = 0;
    uint32_t width = 0, height = 0;
    uint64_t id = 0;
};
inline SRWLOCK g_viewLock = SRWLOCK_INIT;
inline std::unordered_map<uint64_t, Target> g_views;
inline Target TargetOf(uint64_t handle) {
    AcquireSRWLockShared(&g_viewLock);
    const auto it = g_views.find(handle);
    Target t = it != g_views.end() ? it->second : Target{};
    ReleaseSRWLockShared(&g_viewLock);
    return t;
}
inline bool TargetSize(uint64_t handle, uint32_t* w, uint32_t* h) {
    const Target t = TargetOf(handle);
    if (!t.known) return false;
    *w = t.width;
    *h = t.height;
    return true;
}

inline std::atomic<uint32_t> g_screenW{2560}, g_screenH{1440};
inline std::atomic<uint32_t> g_sceneColW{0}, g_sceneColH{0}, g_sceneDepW{0}, g_sceneDepH{0};
inline std::atomic<uint64_t> g_binds[7] = {}, g_tablesKnown{0}, g_tablesUnknown{0}, g_indirect{0}, g_longCopies{0}, g_longestCopy{0};

inline void OnBind(void* mirror, int kind, uint64_t va, uint64_t size) {
    if (kind == kRenderTarget0) {
        uint32_t cw = 0, ch = 0, dw = 0, dh = 0;
        if (!size || !TargetSize(va, &cw, &ch) || !TargetSize(size, &dw, &dh)) return;
        if (static_cast<uint64_t>(cw) * ch > static_cast<uint64_t>(g_sceneColW.load()) * g_sceneColH.load()) {
            g_sceneColW.store(cw);
            g_sceneColH.store(ch);
            g_sceneDepW.store(dw);
            g_sceneDepH.store(dh);
        }
        return;
    }
    if (kind == kRenderTargets) {
        bool shadow = false;
        uint32_t w = 0, h = 0;
        bool scene = false;
        if (size && TargetSize(size, &w, &h)) {
            const uint32_t sw = g_screenW.load(std::memory_order_relaxed), sh = g_screenH.load(std::memory_order_relaxed);
            if (va == 0) shadow = rv::nstereo::ShadowTarget(w, h, sw, sh);
            scene = w == sw && h == sh;
        }
        ListInfo* info = InfoOf(mirror, true);
        AcquireSRWLockExclusive(&info->lock);
        ++(shadow ? info->shadowPasses : info->otherPasses);
        if (scene) ++info->scenePasses;
        ReleaseSRWLockExclusive(&info->lock);
        return;
    }
    if (kind == kRootSignature) {
        ListInfo* info = InfoOf(mirror, true);
        const rv::nstereo::RootLayout* layout = LayoutOf(va);
        AcquireSRWLockExclusive(&info->lock);
        info->root[size == kComputeBind ? 1 : 0] = layout;
        ReleaseSRWLockExclusive(&info->lock);
        return;
    }
    if (kind == kIndirect) {
        g_indirect.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (kind >= 0 && kind < 7) g_binds[kind].fetch_add(1, std::memory_order_relaxed);
    if (!va) return;
    uint32_t bit = 0;
    uint64_t bytes = 4096;
    switch (kind) {
        case kRootCbv: bit = rv::nstereo::kFromRootCbv; break;
        case kRootSrv: bit = rv::nstereo::kFromRootSrv; break;
        case kCopySource:
            bit = rv::nstereo::kFromCopySrc;
            bytes = std::min<uint64_t>(size, 64u << 10);
            if (size > bytes) {
                g_longCopies.fetch_add(1, std::memory_order_relaxed);
                if (size > g_longestCopy.load(std::memory_order_relaxed)) g_longestCopy.store(size, std::memory_order_relaxed);
            }
            break;
        case kTable: {
            ListInfo* info = InfoOf(mirror, true);
            const size_t param = static_cast<size_t>(size & 0xFFFFFFFFu);
            const rv::nstereo::TableLayout* layout = nullptr;
            AcquireSRWLockExclusive(&info->lock);
            if (const rv::nstereo::RootLayout* root = info->root[size & kComputeBind ? 1 : 0])
                if (param < root->params.size()) layout = &root->params[param];
            if ((!layout || !layout->cbvs.empty()) && info->tables.size() < 16384 &&
                (info->tables.empty() || info->tables.back().gpu != va || info->tables.back().layout != layout))
                info->tables.push_back({va, layout});
            ReleaseSRWLockExclusive(&info->lock);
            (layout ? g_tablesKnown : g_tablesUnknown).fetch_add(1, std::memory_order_relaxed);
            return;
        }
        default: return;
    }
    ListInfo* info = InfoOf(mirror, true);
    AcquireSRWLockExclusive(&info->lock);
    if (info->binds.size() < 8192) info->binds.push_back({va, bytes, bit});
    ReleaseSRWLockExclusive(&info->lock);
}

// From the probe's hooks, under the mirror's: called for the game's lists and for the mirrors.
inline void OnReset(void* list) {
    ListInfo* info = InfoOf(list, false);
    if (!info) return;
    AcquireSRWLockExclusive(&info->lock);
    info->transitions.clear();
    info->roots.clear();
    info->binds.clear();
    info->tables.clear();
    info->shadowPasses = info->otherPasses = info->scenePasses = 0;
    info->root[0] = info->root[1] = nullptr;
    ReleaseSRWLockExclusive(&info->lock);
}
inline void OnBarrier(void* list, UINT n, const D3D12_RESOURCE_BARRIER* b) {
    ListInfo* info = InfoOf(list, true);
    AcquireSRWLockExclusive(&info->lock);
    for (UINT i = 0; i < n; ++i) {
        if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
        if (b[i].Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) continue;
        info->transitions.push_back({reinterpret_cast<uint64_t>(b[i].Transition.pResource), b[i].Transition.Subresource,
                                     static_cast<uint32_t>(b[i].Transition.StateBefore), static_cast<uint32_t>(b[i].Transition.StateAfter)});
    }
    ReleaseSRWLockExclusive(&info->lock);
}
inline void OnRootCbv(void* list, uint64_t va) {
    if (!va) return;
    ListInfo* info = InfoOf(list, true);
    AcquireSRWLockExclusive(&info->lock);
    if (info->roots.empty() || info->roots.back() != va) info->roots.push_back(va);
    ReleaseSRWLockExclusive(&info->lock);
}

// What a Present gathered from the frame's mirrors, in the order submitted.
struct TableCbvRange {
    uint64_t va = 0;
    uint32_t size = 0, age = 0;
};
struct Frame {
    std::vector<void*> replayed;  // the lists the right eye runs (the shadow-only ones left out)
    std::vector<Transition> all, back;
    std::vector<Range> regions;  // merged
    std::vector<TableCbvRange> tableCbvs;
    size_t tables = 0, uniqueTables = 0, ranges = 0;
    double gatherMs = 0, sortMs = 0, lookMs = 0, mergeMs = 0;
};

inline double Ms(int64_t from, int64_t to) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return 1000.0 * static_cast<double>(to - from) / static_cast<double>(f.QuadPart);
}
inline int64_t Now() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// `look(cpu, out)`: the constant buffer in a descriptor slot (OnPresent's g_slots, another agent's piece).
template <typename Look>
Frame Prepare(const std::vector<void*>& lists, const std::vector<rv::nstereo::Heap>& knownHeaps, uint32_t inc, uint32_t tick, Look&& look) {
    namespace ns = rv::nstereo;
    Frame f;
    const int64_t t0 = Now();
    struct TableUse {
        uint64_t gpu;
        const ns::TableLayout* layout;
        uint32_t scene;
    };
    std::vector<TableUse> tableUses;
    std::vector<Range> regions;
    f.replayed.reserve(lists.size());
    for (void* l : lists) {
        ListInfo* info = InfoOf(l, false);
        bool shadowOnly = false;
        if (info) {
            AcquireSRWLockShared(&info->lock);
            shadowOnly = info->shadowPasses > 0 && info->otherPasses == 0;
            ReleaseSRWLockShared(&info->lock);
        }
        if (!shadowOnly) f.replayed.push_back(l);
    }
    for (void* l : f.replayed) {
        ListInfo* info = InfoOf(l, false);
        if (!info) continue;
        AcquireSRWLockShared(&info->lock);
        f.all.insert(f.all.end(), info->transitions.begin(), info->transitions.end());
        const uint32_t scene = info->scenePasses ? static_cast<uint32_t>(ns::kFromScene) : 0u;
        for (uint64_t va : info->roots) regions.push_back({va, kRootCbvBytes, ns::kFromRootCbv | scene});
        for (Range b : info->binds) {
            b.kinds |= scene;
            regions.push_back(b);
        }
        for (const TableBind& t : info->tables) tableUses.push_back({t.gpu, t.layout, scene});
        ReleaseSRWLockShared(&info->lock);
    }
    f.back = ns::RestoreTransitions(f.all);
    f.tables = tableUses.size();
    const int64_t t1 = Now();
    std::sort(tableUses.begin(), tableUses.end(), [](const TableUse& a, const TableUse& b) {
        return a.gpu != b.gpu ? a.gpu < b.gpu : std::less<const void*>()(a.layout, b.layout);
    });
    std::vector<TableUse> uniq;
    for (const TableUse& t : tableUses) {
        if (!uniq.empty() && uniq.back().gpu == t.gpu && uniq.back().layout == t.layout) uniq.back().scene |= t.scene;
        else uniq.push_back(t);
    }
    tableUses.swap(uniq);
    f.uniqueTables = tableUses.size();
    const int64_t t2 = Now();
    const std::vector<ns::Heap> heaps = knownHeaps;
    for (const TableUse& t : tableUses) {
        const uint64_t cpu = ns::CpuOfGpu(heaps, t.gpu);
        if (!cpu) continue;
        ns::ForEachTableCbv(t.layout, [&](uint32_t k) {
            uint64_t va = 0;
            uint32_t size = 0, slotTick = 0;
            if (!look(cpu + static_cast<uint64_t>(k) * inc, &va, &size, &slotTick)) return;
            const uint32_t age = tick - slotTick;
            regions.push_back({va, size, ns::kFromTable | t.scene | (age == 0 ? static_cast<uint32_t>(ns::kFromCbv) : 0u)});
            f.tableCbvs.push_back({va, size, age});
        });
    }
    const int64_t t3 = Now();
    f.ranges = regions.size();
    f.regions = ns::MergeRanges(std::move(regions), 64u << 10);
    const int64_t t4 = Now();
    f.gatherMs = Ms(t0, t1);
    f.sortMs = Ms(t1, t2);
    f.lookMs = Ms(t2, t3);
    f.mergeMs = Ms(t3, t4);
    return f;
}

}  // namespace oldnotes
