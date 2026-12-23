#pragma once
// Which constant buffer each descriptor slot holds, noted on the threads that record the game's frame.
//
// Native stereo must know, at the Present, which constant buffers the frame's descriptor tables name (BoundPlaces.h), so
// every CreateConstantBufferView and every descriptor copy of the game is noted. Until 2026-12-22 that was one hash map
// behind one exclusive lock: the game records its frame on many threads, and in our hook they stood in line. A mission
// binds 8,000 to 13,000 tables a frame (the AC test about 2,500), and its frames took 16 to 33 ms, with a right eye or
// without one (docs/PERF-MISSION.md).
//
// Here a heap is a plain array, one entry a descriptor, and nobody waits for anybody. That is enough because of what
// Direct3D asks of the game itself: two threads never write the same descriptor at the same time, and none writes one
// that a submitted list still reads. Each field is an atomic all the same (relaxed: a plain move on x64), so a slot read
// while the game reuses it is at worst an old size with a new address, and every reader of the memory behind is guarded.
//
// SlotTable: the slots. FrameCbvs: the constant buffers made since the last Present, collected in lanes. HookCost: what the
// two hooks take, counted without a shared line. Pure (tests/slot_table_selftest.cpp, with a benchmark of both ways).
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

// A constant buffer in a descriptor slot, and the frame the slot was written in. `va` 0: no constant buffer.
struct SlotCbv {
    uint64_t va = 0;
    uint32_t size = 0;
    uint32_t tick = 0;
};

inline constexpr size_t kLanes = 64;
// This thread's lane, given out in turn: with up to kLanes threads nobody shares one.
inline size_t Lane() {
    static std::atomic<size_t> next{0};
    static thread_local const size_t mine = next.fetch_add(1, std::memory_order_relaxed) % kLanes;
    return mine;
}

class SlotTable {
public:
    SlotTable() : map_(new Map) { Own(map_.load(std::memory_order_relaxed)); }
    SlotTable(const SlotTable&) = delete;
    SlotTable& operator=(const SlotTable&) = delete;

    // A descriptor heap the game made (any thread, rare). One made where another was: that one is gone, and its slots with
    // it. Its array stays allocated (a thread may be reading it; an untouched page of it takes no memory) and is used again
    // for a heap of the same shape at the same place.
    void AddHeap(uint64_t cpu, uint32_t count, uint32_t inc) {
        if (!cpu || !count || !inc) return;
        std::lock_guard lock(write_);
        const Map& was = *map_.load(std::memory_order_relaxed);
        for (HeapSlots* h : was.heaps) {
            if (h->begin != cpu || h->count != count || h->inc != inc) continue;
            for (uint32_t i = 0; i < count; ++i)
                if (Relaxed(h->slots[i].va).load(std::memory_order_relaxed)) Store(h->slots + i, {});
            return;
        }
        auto map = std::make_unique<Map>();
        auto heap = std::make_unique<HeapSlots>(cpu, count, inc);
        if (!heap->slots) return;  // no memory: its slots go the slow way
        for (HeapSlots* h : was.heaps)
            if (h->end <= heap->begin || h->begin >= heap->end) map->heaps.push_back(h);
        map->heaps.push_back(heap.get());
        std::sort(map->heaps.begin(), map->heaps.end(), [](const HeapSlots* a, const HeapSlots* b) { return a->begin < b->begin; });
        owned_.push_back(std::move(heap));
        Map* now = map.get();
        maps_.push_back(std::move(map));
        map_.store(now, std::memory_order_release);
    }

    // A constant buffer made in `slot` (`c.va` 0: a null descriptor, the slot names no buffer any more).
    void Put(uint64_t slot, const SlotCbv& c) {
        if (HeapSlots* h = Find(slot, 0)) return Store(h->At(slot), c);
        PutStray(slot, c);
    }

    // `n` descriptors copied from `src` to `dst`, `inc` bytes apart: what is no constant buffer empties its slot.
    void Copy(uint32_t n, uint64_t dst, uint64_t src, uint32_t inc, uint32_t tick) {
        HeapSlots* to = Find(dst, 0);
        const HeapSlots* from = Find(src, 1);
        if (to && from && to->Holds(dst, n) && from->Holds(src, n)) {
            SlotCbv* d = to->At(dst);
            const SlotCbv* s = from->At(src);
            for (uint32_t i = 0; i < n; ++i) {
                const uint64_t va = Relaxed(s[i].va).load(std::memory_order_relaxed);
                // Most are textures over textures: nothing to write.
                if (!va && !Relaxed(d[i].va).load(std::memory_order_relaxed)) continue;
                Store(d + i, {va, Relaxed(s[i].size).load(std::memory_order_relaxed), tick});
            }
            return;
        }
        for (uint32_t i = 0; i < n; ++i) {  // a heap we did not see being made
            SlotCbv c;
            Get(src + static_cast<uint64_t>(i) * inc, &c);
            c.tick = tick;
            Put(dst + static_cast<uint64_t>(i) * inc, c);
        }
    }

    // False: the slot holds no constant buffer that we know of.
    bool Get(uint64_t slot, SlotCbv* out) const {
        if (const HeapSlots* h = Find(slot, 1)) {
            const SlotCbv c = Load(h->At(slot));
            if (!c.va) return false;
            *out = c;
            return true;
        }
        if (!strayCount_.load(std::memory_order_acquire)) return false;
        std::shared_lock lock(strayLock_);
        const auto it = strays_.find(slot);
        if (it == strays_.end()) return false;
        *out = it->second;
        return true;
    }

    // fn(slot, const SlotCbv&) for every slot that holds a constant buffer (a background thread's: it walks every heap).
    template <typename Fn>
    void Each(Fn&& fn) const {
        for (const HeapSlots* h : map_.load(std::memory_order_acquire)->heaps)
            for (uint32_t i = 0; i < h->count; ++i)
                if (const SlotCbv c = Load(h->slots + i); c.va) fn(h->begin + static_cast<uint64_t>(i) * h->inc, c);
        std::shared_lock lock(strayLock_);
        for (const auto& [slot, c] : strays_) fn(slot, c);
    }

    size_t Heaps() const { return map_.load(std::memory_order_acquire)->heaps.size(); }
    size_t Strays() const { return strayCount_.load(std::memory_order_relaxed); }

private:
    struct HeapSlots {
        HeapSlots(uint64_t cpu, uint32_t n, uint32_t step)
            : begin(cpu), end(cpu + static_cast<uint64_t>(n) * step), count(n), inc(step),
              slots(static_cast<SlotCbv*>(std::calloc(n, sizeof(SlotCbv)))) {
            while (shift < 31 && (1u << shift) < step) ++shift;
            even = (1u << shift) == step;
        }
        ~HeapSlots() { std::free(slots); }
        HeapSlots(const HeapSlots&) = delete;
        HeapSlots& operator=(const HeapSlots&) = delete;
        SlotCbv* At(uint64_t slot) const { return slots + (even ? (slot - begin) >> shift : (slot - begin) / inc); }
        bool Holds(uint64_t slot, uint32_t n) const { return n <= (end - slot) / inc; }
        uint64_t begin, end;
        uint32_t count, inc, shift = 0;
        bool even = false;
        SlotCbv* slots;
    };
    struct Map {
        Map() : generation(NextGeneration()) {}
        static uint64_t NextGeneration() {
            static std::atomic<uint64_t> last{0};
            return last.fetch_add(1, std::memory_order_relaxed) + 1;
        }
        const uint64_t generation;      // no two maps ever have the same, in any table
        std::vector<HeapSlots*> heaps;  // by address, none over another
    };

    template <typename T>
    static std::atomic_ref<T> Relaxed(const T& v) { return std::atomic_ref<T>(const_cast<T&>(v)); }
    static void Store(SlotCbv* to, const SlotCbv& c) {
        Relaxed(to->size).store(c.size, std::memory_order_relaxed);
        Relaxed(to->tick).store(c.tick, std::memory_order_relaxed);
        Relaxed(to->va).store(c.va, std::memory_order_release);
    }
    static SlotCbv Load(const SlotCbv* at) {
        SlotCbv c;
        c.va = Relaxed(at->va).load(std::memory_order_acquire);
        c.size = Relaxed(at->size).load(std::memory_order_relaxed);
        c.tick = Relaxed(at->tick).load(std::memory_order_relaxed);
        return c;
    }

    // The heap `slot` is in, or nullptr. Each thread remembers the last one it wrote to and the last one it read from.
    HeapSlots* Find(uint64_t slot, int which) const {
        struct Last {
            uint64_t generation = 0;
            HeapSlots* heap = nullptr;
        };
        static thread_local Last last[2];
        const Map* map = map_.load(std::memory_order_acquire);
        Last& l = last[which];
        if (l.generation == map->generation && slot >= l.heap->begin && slot < l.heap->end) return l.heap;
        const auto it = std::upper_bound(map->heaps.begin(), map->heaps.end(), slot,
                                         [](uint64_t s, const HeapSlots* h) { return s < h->begin; });
        if (it == map->heaps.begin()) return nullptr;
        HeapSlots* h = *(it - 1);
        if (slot >= h->end) return nullptr;
        l.generation = map->generation;
        l.heap = h;
        return h;
    }

    void PutStray(uint64_t slot, const SlotCbv& c) {
        if (!c.va && !strayCount_.load(std::memory_order_acquire)) return;
        std::unique_lock lock(strayLock_);
        if (!c.va) strays_.erase(slot);
        else if (strays_.size() < kMostStrays || strays_.count(slot)) strays_[slot] = c;
        strayCount_.store(strays_.size(), std::memory_order_release);
    }
    void Own(Map* map) { maps_.emplace_back(map); }

    static constexpr size_t kMostStrays = 2000000;
    std::atomic<Map*> map_;
    std::mutex write_;
    std::vector<std::unique_ptr<Map>> maps_;          // every one ever published: a thread may still look at an old one
    std::vector<std::unique_ptr<HeapSlots>> owned_;
    mutable std::shared_mutex strayLock_;
    std::unordered_map<uint64_t, SlotCbv> strays_;  // slots of no heap we know: none, unless a heap was made before our hooks
    std::atomic<size_t> strayCount_{0};
};

// The constant buffers made since the last Take, by any number of threads: each in its own lane, so its lock is free.
class FrameCbvs {
public:
    explicit FrameCbvs(size_t most) : most_(most) {}
    void Add(const Range& r) {
        One& lane = lanes_[Lane()];
        std::lock_guard lock(lane.lock);
        if (lane.ranges.size() < most_) lane.ranges.push_back(r);
    }
    // All of them, moved to the end of `out`, which grows to `most` at most.
    void Take(std::vector<Range>* out) {
        for (One& lane : lanes_) {
            std::lock_guard lock(lane.lock);
            const size_t n = (std::min)(lane.ranges.size(), most_ - (std::min)(out->size(), most_));
            out->insert(out->end(), lane.ranges.begin(), lane.ranges.begin() + static_cast<std::ptrdiff_t>(n));
            lane.ranges.clear();
        }
    }

private:
    struct alignas(64) One {
        std::mutex lock;
        std::vector<Range> ranges;
    };
    const size_t most_;
    One lanes_[kLanes];
};

// What the hooks take: calls and descriptors counted, every kSampleEvery-th call on a thread timed and standing for the others
// (a prime, so it keeps step with nothing). `Now`: the clock's ticks.
class HookCost {
    struct alignas(64) One {
        std::atomic<uint64_t> made{0}, copies{0}, copied{0}, ticks{0};
    };

public:
    static constexpr uint32_t kSampleEvery = 61;
    struct Sums {
        uint64_t made = 0, copies = 0, copied = 0;  // constant buffers made; copy calls; descriptors copied
        uint64_t ticks = 0;                         // of all threads together
    };
    template <typename Now>
    class Scope {
    public:
        // `copied` 0: a constant buffer made.
        Scope(HookCost* cost, uint32_t copied, Now now) : lane_(cost->lanes_[Lane()]), now_(now) {
            if (copied) {
                Plus(lane_.copies, 1);
                Plus(lane_.copied, copied);
            } else {
                Plus(lane_.made, 1);
            }
            static thread_local uint32_t calls = 0;
            timed_ = ++calls >= kSampleEvery;
            if (!timed_) return;
            calls = 0;
            from_ = now_();
        }
        ~Scope() {
            if (!timed_) return;
            const int64_t took = now_() - from_;
            if (took > 0) Plus(lane_.ticks, static_cast<uint64_t>(took) * kSampleEvery);
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        One& lane_;
        Now now_;
        int64_t from_ = 0;
        bool timed_ = false;
    };
    Sums Total() const {
        Sums s;
        for (const One& lane : lanes_) {
            s.made += lane.made.load(std::memory_order_relaxed);
            s.copies += lane.copies.load(std::memory_order_relaxed);
            s.copied += lane.copied.load(std::memory_order_relaxed);
            s.ticks += lane.ticks.load(std::memory_order_relaxed);
        }
        return s;
    }

private:
    // One writer a lane (over kLanes threads two may share one: a count is then lost now and then).
    static void Plus(std::atomic<uint64_t>& to, uint64_t n) {
        to.store(to.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    }
    One lanes_[kLanes];
};

}  // namespace rv::nstereo
