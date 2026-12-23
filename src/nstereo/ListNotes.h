#pragma once

// Native stereo: what one list of the right eye does, noted while its mirror is recorded (render/ListMirror.cpp) and read at the
// Present (nstereo/FrameGather.h). Pure (no Windows or D3D code): tests/ns_record_selftest.cpp.
//
// Every mirror owns its notes. D3D12 lets one thread record a list at a time, so nothing here is locked or atomic: the notes
// are written by whoever records, and read only while the mirror is closed and pinned for its frame. (Until 2026-12-22 every
// call went through one map of all lists and six counters that all recording threads wrote: run77's mission spent 4 to 6.5 ms
// a frame on 17,000 to 29,000 calls.)

#include <algorithm>
#include <cstdint>
#include <vector>

#include "nstereo/BoundPlaces.h"
#include "nstereo/ReplayPlan.h"
#include "reload/MagMotion.h"

namespace rv::nstereo {

// A descriptor table a list binds: its GPU handle, and which of its descriptors are constant buffers (nullptr: its
// root signature is not known; the first kUnknownTableSlots descriptors are looked at).
struct TableBind {
    uint64_t gpu = 0;
    const TableLayout* layout = nullptr;
};

// What a list binds by address, counted for the log.
enum BindCount : int { kCountRootCbv = 0, kCountRootSrv, kCountRootUav, kCountCopySource, kCountTable, kCountRoot32, kCountImmediate,
                       kBindCounts };

inline constexpr uint64_t kBoundBytes = 4096;        // a buffer bound by address: its size is not known (the camera block is 2 KB)
inline constexpr uint64_t kMostCopyBytes = 64u << 10;  // of a copy's source, so many are looked at
inline constexpr size_t kMostBinds = 1u << 16;       // of one list, by address and tables each

struct ListNotes {
    std::vector<Transition> transitions;
    std::vector<Range> binds;       // the buffers it binds by address, kinds set
    std::vector<TableBind> tables;  // the tables with constant buffers (or a layout not known), resolved at the Present
    // Its passes: depth-only at a size other than the screen's (shadow and light maps), or anything else. A list
    // with shadow passes only is NOT replayed for the right eye: both eyes use one shadow map (Genko B10).
    uint32_t shadowPasses = 0, otherPasses = 0;
    uint32_t scenePasses = 0;  // passes with the screen-sized depth target (the scene's own drawing)
    reload::DepthVote depths;  // the depth targets of the picture's shape, only while magazines are drawn

    // For the log: what was bound (every bind, noted or not), and how.
    struct Counts {
        uint32_t bound[kBindCounts] = {};
        uint32_t tablesKnown = 0, tablesUnknown = 0;  // binds whose root signature is known, and not
        uint32_t indirect = 0;                        // ExecuteIndirect and bundles: what those bind is not seen
        uint32_t longCopies = 0;                      // copy sources of which only the first kMostCopyBytes are read
        uint64_t longestCopy = 0;
    } counts;

    bool ShadowOnly() const { return shadowPasses > 0 && otherPasses == 0; }

    // The list starts again.
    void Begin() {
        transitions.clear();
        binds.clear();
        tables.clear();
        shadowPasses = otherPasses = scenePasses = 0;
        depths.Clear();
        counts = Counts{};
        for (Side& s : side_) s = Side{};
        lastVa_ = 0;
    }

    // `compute`: the compute root signature's side; else the graphics one's. `find(signature)`: its layout, or nullptr.
    template <typename Find>
    void RootSignature(bool compute, uint64_t signature, Find&& find) {
        Side& s = side_[compute];
        if (signature && s.signature == signature) return;  // the same one again, alive as long as the list needs it
        s.signature = signature;
        s.layout = find(signature);
    }

    void Table(bool compute, uint32_t param, uint64_t gpu) {
        ++counts.bound[kCountTable];
        if (!gpu) return;
        Side& s = side_[compute];
        const TableLayout* layout = nullptr;
        if (s.layout && param < s.layout->params.size()) {
            layout = &s.layout->params[param];
            ++counts.tablesKnown;
            if (layout->cbvs.empty()) return;  // textures, samplers: nothing to look at
        } else {
            ++counts.tablesUnknown;
        }
        // The table this parameter was given last is noted already, whatever was bound in between.
        if (param < kSlots) {
            TableBind& last = s.last[param];
            if (last.gpu == gpu && last.layout == layout) return;
            last = {gpu, layout};
        }
        if (tables.size() < kMostBinds) tables.push_back({gpu, layout});
    }

    // A buffer bound by its address: `count` kCountRootCbv, kCountRootSrv or kCountRootUav.
    void Address(BindCount count, uint64_t va) {
        ++counts.bound[count];
        if (!va || count == kCountRootUav) return;  // UAVs are the GPU's own writes
        const uint32_t kind = count == kCountRootCbv ? kFromRootCbv : kFromRootSrv;
        if (va == lastVa_ && kind == lastKind_) return;
        lastVa_ = va;
        lastKind_ = kind;
        if (binds.size() < kMostBinds) binds.push_back({va, kBoundBytes, kind});
    }

    void CopySource(uint64_t va, uint64_t bytes) {
        ++counts.bound[kCountCopySource];
        if (!va) return;
        if (bytes > kMostCopyBytes) {
            ++counts.longCopies;
            counts.longestCopy = std::max(counts.longestCopy, bytes);
            bytes = kMostCopyBytes;
        }
        if (binds.size() < kMostBinds) binds.push_back({va, bytes, kFromCopySrc});
    }

private:
    static constexpr uint32_t kSlots = 16;  // root parameters whose last table is remembered (a signature has a few)
    struct Side {
        uint64_t signature = 0;
        const RootLayout* layout = nullptr;
        TableBind last[kSlots] = {};
    };
    Side side_[2];
    uint64_t lastVa_ = 0;
    uint32_t lastKind_ = 0;
};

}  // namespace rv::nstereo
