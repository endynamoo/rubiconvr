#pragma once

// Native stereo step 2 (docs/NATIVE-STEREO-RESEARCH.md 8g): running a frame's command lists a second time.
// Pure (no Windows or D3D code): tests/nstereo_replay_selftest.cpp.
//
// - States: each list's resource transitions are recorded as the game records the list. After the frame's
//   lists have run, each resource is in the state of its LAST transition; the replay's lists expect the
//   state before the FIRST. RestoreTransitions gives the transitions that put each one back (last after ->
//   first before), to be issued between the two runs.
// - Regions: the constant-buffer ranges the frame's lists can read (the CBVs made this frame, the root
//   CBVs set on its lists, the places learned earlier), sorted and merged for one pass of reads.
// - Fences: the game's own signals on CPU-only fences (no queue ever waits on them on the GPU) are held
//   until the replay is queued, so the game cannot reset the allocators of lists the replay still runs.
//   A fence some queue waits on is never held (a wait on a held signal could deadlock the queue); a frame with
//   such a signal, or a held one released early, is NOT replayed: the game may already have freed what its
//   lists used (run13: the garage's load freed its upload buffers under the replay; the GPU hung).
// - Loads: a frame more than kLoadingFrameMs after the last, and the next kLoadingCooldown frames, are not
//   replayed.



#include <algorithm>
#include <cstdint>
#include <map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rv::nstereo {

struct Transition {
    uint64_t resource = 0;  // the ID3D12Resource*
    uint32_t subresource = 0xFFFFFFFFu;  // D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES
    uint32_t before = 0, after = 0;      // D3D12_RESOURCE_STATES
};

// The frame's transitions in submission order -> the ones that put every (resource, subresource) back from
// its last state to its first. Unchanged ones are left out.
inline std::vector<Transition> RestoreTransitions(const std::vector<Transition>& frame) {
    std::map<std::pair<uint64_t, uint32_t>, std::pair<uint32_t, uint32_t>> firstLast;  // key -> (first before, last after)
    std::vector<std::pair<uint64_t, uint32_t>> order;
    for (const Transition& t : frame) {
        const auto key = std::make_pair(t.resource, t.subresource);
        auto it = firstLast.find(key);
        if (it == firstLast.end()) {
            firstLast[key] = {t.before, t.after};
            order.push_back(key);
        } else {
            it->second.second = t.after;
        }
    }
    std::vector<Transition> out;
    for (const auto& key : order) {
        const auto& fl = firstLast[key];
        if (fl.first == fl.second) continue;
        out.push_back({key.first, key.second, fl.second, fl.first});
    }
    return out;
}

// Which of the frame's lists may be left out of the right eye's replay without leaving a resource in a state the others do
// not expect. `lists`: each list's transitions, in submission order (nullptr: not looked at); `out`: the ones wished out,
// changed: a list that must run after all is put back to 0. A list may go when it puts every resource it moves back as it
// found it, or no list that runs moves that resource at all: after the frame the resource is in its last state, and that is
// what the game's next frame expects. Returns how many had to stay.
inline size_t KeepStates(const std::vector<const std::vector<Transition>*>& lists, std::vector<char>* out) {
    std::vector<std::vector<uint64_t>> open(lists.size());  // what each wished-out list does not put back
    bool look = false;
    for (size_t i = 0; i < lists.size(); ++i) {
        if (!(*out)[i] || !lists[i]) continue;
        for (const Transition& t : RestoreTransitions(*lists[i])) open[i].push_back(t.resource);
        look = look || !open[i].empty();
    }
    size_t stay = 0;
    while (look) {
        look = false;
        std::unordered_set<uint64_t> moved;  // by the lists that run
        for (size_t i = 0; i < lists.size(); ++i) {
            if ((*out)[i] || !lists[i]) continue;
            for (const Transition& t : *lists[i]) moved.insert(t.resource);
        }
        for (size_t i = 0; i < lists.size(); ++i) {
            if (!(*out)[i] || std::none_of(open[i].begin(), open[i].end(), [&](uint64_t r) { return moved.count(r) != 0; })) continue;
            (*out)[i] = 0;  // it runs: what it moves may hold others back too
            ++stay;
            look = true;
        }
    }
    return stay;
}

// Where a range came from (a bit each; merged ranges keep all of them).
enum RangeKind : uint32_t {
    kFromCbv = 1,        // a CBV made this frame (CreateConstantBufferView)
    kFromRootCbv = 2,    // a root CBV bound on the frame's lists
    kFromRootSrv = 4,    // a root SRV (a buffer read by address)
    kFromRootUav = 8,    // a root UAV
    kFromCopySrc = 16,   // the source of a CopyBufferRegion (constants staged, then copied to the GPU's memory)
    kFromLearned = 32,   // a place a camera matrix was found before
    kFromTable = 64,     // a CBV in a descriptor table the frame's lists bound (resolved through the heaps)
    kFromScene = 128,    // bound by a list that draws the scene (a pass with the screen-sized depth target)
    kRangeKinds = 8,
};

inline const char* RangeKindName(int bit) {
    static const char* const kNames[kRangeKinds] = {"CBV", "root CBV", "root SRV", "root UAV", "copy source", "learned",
                                                    "table CBV", "scene list"};
    return bit >= 0 && bit < kRangeKinds ? kNames[bit] : "?";
}

struct Range {
    uint64_t va = 0;
    uint64_t size = 0;
    uint32_t kinds = 0;
};

// ---- Descriptor tables -> constant buffers --------------------------------------------------------------

// A shader-visible descriptor heap: GPU handles in [gpu, gpu + count * inc) are CPU handles from `cpu`.
struct Heap {
    uint64_t cpu = 0, gpu = 0;
    uint32_t count = 0, inc = 0;
};

// The CPU handle of a GPU descriptor handle, or 0 (not in a known heap).
inline uint64_t CpuOfGpu(const std::vector<Heap>& heaps, uint64_t gpu) {
    for (const Heap& h : heaps) {
        if (h.inc && gpu >= h.gpu && gpu < h.gpu + static_cast<uint64_t>(h.count) * h.inc) return h.cpu + (gpu - h.gpu);
    }
    return 0;
}

// Sorted, overlapping and touching ranges merged, each at most `maxSize` (longer ones cut).
inline std::vector<Range> MergeRanges(std::vector<Range> in, uint64_t maxSize = 1u << 20) {
    std::vector<Range> out;
    in.erase(std::remove_if(in.begin(), in.end(), [](const Range& r) { return r.va == 0 || r.size == 0; }), in.end());
    std::sort(in.begin(), in.end(), [](const Range& a, const Range& b) { return a.va < b.va; });
    for (Range r : in) {
        if (r.size > maxSize) r.size = maxSize;
        if (!out.empty() && r.va <= out.back().va + out.back().size) {
            const uint64_t end = std::max(out.back().va + out.back().size, r.va + r.size);
            out.back().size = end - out.back().va;
            out.back().kinds |= r.kinds;
        } else {
            out.push_back(r);
        }
    }
    return out;
}

// A depth-only pass counts as a shadow or light-map pass only when its target is NOT in the screen's proportions
// (cascades and atlases are square or odd sizes; a half-resolution depth or Hi-Z level of the scene keeps the
// screen's aspect and must be drawn again for each eye: run28's streaks).
inline bool ShadowTarget(uint32_t w, uint32_t h, uint32_t screenW, uint32_t screenH) {
    if (!w || !h || !screenW || !screenH) return false;
    if (w == screenW && h == screenH) return false;
    const uint64_t a = static_cast<uint64_t>(w) * screenH, b = static_cast<uint64_t>(h) * screenW;
    const uint64_t diff = a > b ? a - b : b - a;
    return diff > static_cast<uint64_t>(screenW + screenH) * 2;  // not the screen's aspect (to rounding)
}

inline uint64_t TotalBytes(const std::vector<Range>& r) {
    uint64_t n = 0;
    for (const Range& x : r) n += x.size;
    return n;
}

// The fences seen in a queue's Wait; a signal on one of them is never held.
class FenceBook {
public:
    void SawWait(uint64_t fence) {
        if (std::find(waited_.begin(), waited_.end(), fence) == waited_.end()) waited_.push_back(fence);
    }
    bool Holdable(uint64_t fence) const { return std::find(waited_.begin(), waited_.end(), fence) == waited_.end(); }
    size_t Waited() const { return waited_.size(); }

private:
    std::vector<uint64_t> waited_;
};

// What a frame's replay decided, for the log.
enum class ReplaySkip : int {
    None = 0,
    NoLists,       // nothing was submitted on the present queue since the last Present
    NoMirror,      // a list of the frame has no mirror (recorded before mirroring was on, or not mirrorable)
    TooMany,       // more lists than we keep for one frame
    Off,           // the word is off
    Busy,          // the previous frame's patch is still running
    Unsafe,        // a signal the game could see before the replay (a fence a queue waits on, or released early)
    Loading,       // slow frames (a load): the loading threads' uploads are not replayed
    DeviceRemoved, // the GPU device was removed: off for the run
    NoCamera,      // our camera is not in the frame (a menu, a loading screen): there is no right eye to draw
    kCount,
};

inline const char* ReplaySkipName(ReplaySkip s) {
    switch (s) {
        case ReplaySkip::None: return "ran";
        case ReplaySkip::NoLists: return "no lists";
        case ReplaySkip::NoMirror: return "a list without a mirror";
        case ReplaySkip::TooMany: return "too many lists";
        case ReplaySkip::Off: return "off";
        case ReplaySkip::Busy: return "the last patch still running";
        case ReplaySkip::Unsafe: return "a signal the game could see before the replay";
        case ReplaySkip::Loading: return "loading";
        case ReplaySkip::DeviceRemoved: return "the GPU device removed";
        case ReplaySkip::NoCamera: return "without our camera (a menu, a load)";
        case ReplaySkip::kCount: break;
    }
    return "?";
}

// What the game does with a fence (run14: about 990 signals a second on fences another queue waits on, at
// the title, every frame, in one launch and none in another): a queue's GPU-side Wait is synchronisation
// and frees nothing; the CPU watching a fence (GetCompletedValue, SetEventOnCompletion) is how the game
// learns work is done and recycles its memory.
struct FenceUse {
    bool gpuWaited = false;   // some queue waits on it
    bool cpuWatched = false;  // the CPU reads its progress
};

enum class FencePolicy {
    Hold,    // no queue waits on it: held until the replay is queued (the CPU cannot learn early)
    Pass,    // queues wait on it, the CPU never reads it: released at once (GPU sync only, frees nothing)
    Unsafe,  // both: it cannot be held (a queue would deadlock) and the CPU may recycle early: the frame is skipped
};

// A fence's use counts for kFenceRecentMs after it was last seen (run15: a fence waited on once, during the
// load, stayed "waited" for good and made every AC-test frame unsafe; it had 0 waits a second there).
inline constexpr uint64_t kFenceRecentMs = 2000;

// The use from the last time each was seen (ms ticks; 0: never).
inline FenceUse RecentUse(uint64_t nowMs, uint64_t lastWaitMs, uint64_t lastCpuMs) {
    FenceUse u;
    u.gpuWaited = lastWaitMs && nowMs - lastWaitMs < kFenceRecentMs;
    u.cpuWatched = lastCpuMs && nowMs - lastCpuMs < kFenceRecentMs;
    return u;
}

inline FencePolicy PolicyFor(const FenceUse& u) {
    if (!u.gpuWaited) return FencePolicy::Hold;
    return u.cpuWatched ? FencePolicy::Unsafe : FencePolicy::Pass;
}

inline const char* FencePolicyName(FencePolicy p) {
    switch (p) {
        case FencePolicy::Hold: return "held until the replay";
        case FencePolicy::Pass: return "passed (GPU sync only)";
        case FencePolicy::Unsafe: return "UNSAFE (queue-waited and CPU-watched)";
    }
    return "?";
}

// With `eyes`, LoadWatch.h decides instead (`loadrule old`: this one, at 150 ms).
inline constexpr double kLoadingFrameMs = 40.0;
inline constexpr int kLoadingCooldown = 120;

// Whether a frame may be replayed, from what happened since the last Present.
struct FrameSafety {
    int cooldown = 0;  // frames left after a slow one
    // `frameMs`: since the last Present; `unsafe`: a signal the game could see early in this frame.
    // `slowMs`: what counts as a load's frame (higher while the right eye is patched: our own patch makes frames
    // slower, run24: the 40 ms rule kept dropping the right eye).
    ReplaySkip Judge(double frameMs, bool unsafe, double slowMs = kLoadingFrameMs) {
        if (frameMs > slowMs) cooldown = kLoadingCooldown;
        if (cooldown > 0) {
            --cooldown;
            return ReplaySkip::Loading;
        }
        return unsafe ? ReplaySkip::Unsafe : ReplaySkip::None;
    }
};

}  // namespace rv::nstereo
