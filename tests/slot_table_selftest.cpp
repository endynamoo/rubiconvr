// Which constant buffer each descriptor slot holds (src/nstereo/SlotTable.h), against the map it replaced: the same
// answers after every way the game writes a descriptor; many threads at once; and what both cost the game's recording
// threads at a mission's size (printed; docs/PERF-MISSION.md). Run:
//   build\bin\slot_table_selftest.exe [bench: threads tables descriptors cbvs]
#include "nstereo/SlotTable.h"

#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

namespace {
using namespace rv::nstereo;
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr uint32_t kInc = 32;

// As NsReplay.cpp did it until 2026-12-22 (`slotmap old`).
struct OldMap {
    std::shared_mutex lock, frameLock, allLock;
    std::unordered_map<uint64_t, SlotCbv> slots;
    std::vector<Range> frame;
    std::unordered_map<uint64_t, uint32_t> all;
    void Put(uint64_t slot, const SlotCbv& c) {
        {
            std::unique_lock l(lock);
            if (c.va) slots[slot] = c;
            else slots.erase(slot);
        }
        if (!c.va) return;
        {
            std::unique_lock l(frameLock);
            if (frame.size() < 50000) frame.push_back({c.va, c.size});
        }
        std::unique_lock l(allLock);
        if (all.size() < 200000) all[c.va] = c.size;
    }
    void Copy(uint32_t n, uint64_t dst, uint64_t src, uint32_t inc, uint32_t tick) {
        std::unique_lock l(lock);
        for (uint32_t i = 0; i < n; ++i) {
            const auto it = slots.find(src + static_cast<uint64_t>(i) * inc);
            if (it != slots.end()) {
                SlotCbv c = it->second;
                c.tick = tick;
                slots[dst + static_cast<uint64_t>(i) * inc] = c;
            } else {
                slots.erase(dst + static_cast<uint64_t>(i) * inc);
            }
        }
    }
};

struct TestHeap {
    uint64_t cpu;
    uint32_t count;
    bool known;
};

bool Same(const SlotTable& table, const OldMap& map, const std::vector<TestHeap>& heaps, uint32_t inc) {
    size_t held = 0;
    for (const TestHeap& h : heaps)
        for (uint32_t i = 0; i < h.count; ++i) {
            const uint64_t slot = h.cpu + static_cast<uint64_t>(i) * inc;
            SlotCbv c;
            const bool there = table.Get(slot, &c);
            const auto it = map.slots.find(slot);
            if (there != (it != map.slots.end())) return false;
            if (!there) continue;
            ++held;
            if (c.va != it->second.va || c.size != it->second.size || c.tick != it->second.tick) return false;
        }
    size_t each = 0;
    bool good = true;
    table.Each([&](uint64_t slot, const SlotCbv& c) {
        ++each;
        const auto it = map.slots.find(slot);
        good = good && it != map.slots.end() && it->second.va == c.va;
    });
    return good && held == map.slots.size() && each == held;
}

// Random creations, null ones and copies, ranges at the heaps' ends too, over several heaps, one of them never reported.
void Random(uint32_t inc, const char* what) {
    SlotTable table;
    OldMap map;
    const std::vector<TestHeap> heaps = {{0x62900000, 5000, true}, {0xF0FC8000, 2048, true}, {0x1CEF30000, 8, true}, {0x500000000, 300, false}};
    for (const TestHeap& h : heaps)
        if (h.known) table.AddHeap(h.cpu, h.count, inc);
    std::mt19937 rnd(7);
    bool good = true;
    for (int step = 0; step < 60000 && good; ++step) {
        const uint32_t tick = 1 + step / 500;
        const TestHeap& to = heaps[rnd() % heaps.size()];
        const uint32_t at = rnd() % to.count;
        if (rnd() % 3) {
            const SlotCbv c = rnd() % 5 ? SlotCbv{0x201310000ull + (rnd() % 4096) * 256, 256 * (1 + rnd() % 8), tick} : SlotCbv{};
            table.Put(to.cpu + static_cast<uint64_t>(at) * inc, c);
            map.Put(to.cpu + static_cast<uint64_t>(at) * inc, c);
        } else {
            const TestHeap& from = heaps[rnd() % heaps.size()];
            const uint32_t s = rnd() % from.count;
            const uint32_t n = 1 + rnd() % 42;
            if (&from == &to || n > to.count - at || n > from.count - s) continue;
            table.Copy(n, to.cpu + static_cast<uint64_t>(at) * inc, from.cpu + static_cast<uint64_t>(s) * inc, inc, tick);
            map.Copy(n, to.cpu + static_cast<uint64_t>(at) * inc, from.cpu + static_cast<uint64_t>(s) * inc, inc, tick);
        }
        if (step % 10000 == 0) good = Same(table, map, heaps, inc);
    }
    Check(good && Same(table, map, heaps, inc) && map.slots.size() > 1000 && table.Strays() > 0, what);
}

struct Bench {
    double wallMs = 0, hookMs = 0;  // a frame; all threads together in our hooks
};
enum class Way { Nothing, Old, New };

// One frame after another: `tables` descriptor tables recorded by `threads` threads, each table `workNs` of the game's own
// work, `cbvs` constant buffers made and the rest of its `descs` descriptors copied.
Bench RunFrames(Way way, int threads, int tables, int descs, int cbvs, int workNs) {
    using Clock = std::chrono::steady_clock;
    constexpr uint32_t kSlots = 1000000;
    constexpr uint64_t kShown = 0x62900000, kStaging = 0x162900000;
    auto table = std::make_unique<SlotTable>();
    auto made = std::make_unique<FrameCbvs>(50000);
    auto cost = std::make_unique<HookCost>();
    OldMap map;
    table->AddHeap(kShown, kSlots, kInc);
    table->AddHeap(kStaging, kSlots, kInc);
    std::atomic<uint32_t> ring{0};
    std::atomic<int> go{0}, done{0};
    std::atomic<bool> quit{false};
    const auto now = [] { return static_cast<int64_t>(Clock::now().time_since_epoch().count()); };
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            uint32_t rnd = 12345 + static_cast<uint32_t>(t) * 777;
            for (int seen = 0;; ++seen) {
                while (go.load(std::memory_order_acquire) == seen) {
                    if (quit.load(std::memory_order_relaxed)) return;
                    std::this_thread::yield();
                }
                for (int k = 0; k < tables / threads; ++k) {
                    const auto until = Clock::now() + std::chrono::nanoseconds(workNs);
                    while (Clock::now() < until) {}
                    if (way == Way::Nothing) continue;
                    const uint64_t at = kShown + static_cast<uint64_t>(ring.fetch_add(static_cast<uint32_t>(descs)) % (kSlots - 64)) * kInc;
                    for (int c = 0; c < cbvs; ++c) {
                        rnd = rnd * 1664525 + 1013904223;
                        const SlotCbv v{0x201310000ull + static_cast<uint64_t>(rnd >> 12) * 256 % (64u << 20), 256, 1};
                        const uint64_t slot = at + static_cast<uint64_t>(c) * kInc;
                        const HookCost::Scope scope(cost.get(), 0, now);
                        if (way == Way::Old) {
                            map.Put(slot, v);
                        } else {
                            table->Put(slot, v);
                            made->Add({v.va, v.size});
                        }
                    }
                    if (descs <= cbvs) continue;
                    const uint32_t n = static_cast<uint32_t>(descs - cbvs);
                    const uint64_t src = kStaging + static_cast<uint64_t>((rnd >> 8) % (kSlots - 64)) * kInc;
                    const HookCost::Scope scope(cost.get(), n, now);
                    if (way == Way::Old) map.Copy(n, at + static_cast<uint64_t>(cbvs) * kInc, src, kInc, 1);
                    else table->Copy(n, at + static_cast<uint64_t>(cbvs) * kInc, src, kInc, 1);
                }
                done.fetch_add(1);
            }
        });
    std::vector<double> ms;
    std::vector<Range> frame;
    HookCost::Sums before;
    constexpr int kFrames = 40, kWarm = 15;
    for (int f = 0; f < kFrames; ++f) {
        if (f == kWarm) before = cost->Total();
        map.frame.clear();
        frame.clear();
        made->Take(&frame);
        done.store(0);
        const auto t0 = Clock::now();
        go.fetch_add(1, std::memory_order_release);
        while (done.load() < threads) std::this_thread::yield();
        if (f >= kWarm) ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    }
    quit = true;
    for (std::thread& t : pool) t.join();
    std::sort(ms.begin(), ms.end());
    return {ms[ms.size() / 2], static_cast<double>(cost->Total().ticks - before.ticks) / 1e6 / (kFrames - kWarm)};
}

void Compare(int threads, int tables, int descs, int cbvs) {
    constexpr int kWorkNs = 500;
    const Bench none = RunFrames(Way::Nothing, threads, tables, descs, cbvs, kWorkNs);
    const Bench was = RunFrames(Way::Old, threads, tables, descs, cbvs, kWorkNs);
    const Bench is = RunFrames(Way::New, threads, tables, descs, cbvs, kWorkNs);
    std::printf("      %d threads, %d tables of %d descriptors, %d of them made: a frame's recording %.2f ms without us, %.2f with "
                "the map (%.1f ms in our hooks, all threads together), %.2f with the table (%.2f ms)\n",
                threads, tables, descs, cbvs, none.wallMs, was.wallMs, was.hookMs, is.wallMs, is.hookMs);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 5) {
        Compare(std::atoi(argv[1]), std::atoi(argv[2]), std::atoi(argv[3]), std::atoi(argv[4]));
        return 0;
    }
    Random(32, "60,000 random creations and copies over four heaps, one never reported: the map's answers (32 bytes a descriptor)");
    Random(64, "the same with 64 bytes a descriptor");
    Random(40, "the same with 40 (no power of two)");
    {
        SlotTable t;
        SlotCbv c;
        Check(!t.Get(0x1000, &c) && t.Heaps() == 0, "no heap: nothing known");
        t.AddHeap(0x10000, 100, 32);
        t.Put(0x10000, {0xAA00, 256, 3});
        t.Put(0x10000 + 99 * 32, {0xBB00, 512, 3});
        Check(t.Get(0x10000, &c) && c.va == 0xAA00 && c.size == 256 && c.tick == 3 && t.Get(0x10000 + 99 * 32, &c) && c.va == 0xBB00 &&
                  !t.Get(0x10000 + 100 * 32, &c) && !t.Get(0x10000 - 32, &c),
              "the first and the last slot; none beside the heap");
        t.Copy(2, 0x10000 + 98 * 32, 0x10000, 32, 9);
        Check(t.Get(0x10000 + 98 * 32, &c) && c.va == 0xAA00 && c.tick == 9 && !t.Get(0x10000 + 99 * 32, &c),
              "a copy takes the frame it was made in, and empties a slot when its source holds no buffer");
        t.Copy(4, 0x10000 + 98 * 32, 0x10000, 32, 10);
        Check(t.Get(0x10000 + 98 * 32, &c) && c.tick == 10 && t.Strays() == 0, "a copy over a heap's end writes only what is there");
        t.AddHeap(0x10000, 100, 32);
        Check(!t.Get(0x10000, &c) && t.Heaps() == 1, "a new heap of the same shape at the same place starts empty");
        t.Put(0x10000, {0xCC00, 256, 11});
        t.AddHeap(0x10000 + 50 * 32, 200, 32);
        Check(!t.Get(0x10000, &c) && t.Heaps() == 1, "a new heap over an old one: the old one is gone");
        t.Put(0x10000 + 60 * 32, {0xDD00, 256, 12});
        SlotTable other;
        other.AddHeap(0x10000, 1000, 32);
        Check(!other.Get(0x10000 + 60 * 32, &c) && t.Get(0x10000 + 60 * 32, &c) && !other.Get(0x10000 + 60 * 32, &c),
              "two tables: a thread's last heap in one is never taken for the other's");
    }
    {
        // Eight threads write their own slots, as Direct3D demands, while heaps are made and another thread reads all: every
        // slot read holds what one writer put there, and at the end everything is there.
        SlotTable t;
        FrameCbvs made(1000000);
        constexpr uint32_t kThreads = 8, kEach = 4000;
        t.AddHeap(0x1000000, kThreads * kEach, kInc);
        t.AddHeap(0x9000000, kThreads * kEach, kInc);
        std::atomic<bool> stop{false}, bad{false};
        std::vector<Range> taken;
        std::thread reader([&] {
            uint64_t n = 0;
            while (!stop) {
                t.Each([&](uint64_t slot, const SlotCbv& c) {
                    const uint64_t i = (slot >= 0x9000000 ? slot - 0x9000000 : slot - 0x1000000) / kInc;
                    if (c.va != 0x100000 + i * 256 || c.size != 256 * (1 + i % 16)) bad = true;
                });
                made.Take(&taken);
                t.AddHeap(0x20000000 + (n++ % 50) * 0x100000, 64, kInc);
            }
        });
        std::vector<std::thread> pool;
        for (uint32_t w = 0; w < kThreads; ++w)
            pool.emplace_back([&, w] {
                for (int round = 0; round < 20; ++round)
                    for (uint32_t k = 0; k < kEach; ++k) {
                        const uint64_t i = w * kEach + k;
                        t.Put(0x1000000 + i * kInc, {0x100000 + i * 256, static_cast<uint32_t>(256 * (1 + i % 16)), 1});
                        t.Copy(1, 0x9000000 + i * kInc, 0x1000000 + i * kInc, kInc, 2);
                        if (round == 0) made.Add({0x100000 + i * 256, 256});
                    }
            });
        for (std::thread& p : pool) p.join();
        stop = true;
        reader.join();
        made.Take(&taken);
        size_t held = 0;
        t.Each([&](uint64_t, const SlotCbv&) { ++held; });
        std::sort(taken.begin(), taken.end(), [](const Range& a, const Range& b) { return a.va < b.va; });
        bool all = taken.size() == kThreads * kEach;
        for (size_t i = 0; all && i < taken.size(); ++i) all = taken[i].va == 0x100000 + i * 256;
        Check(!bad && held == 2 * kThreads * kEach, "eight threads writing, one reading and making heaps: no slot is mixed up or lost");
        Check(all, "and each buffer made is handed over once");
    }
    {
        FrameCbvs made(3);
        for (uint64_t i = 1; i <= 5; ++i) made.Add({i, 1});
        std::vector<Range> out = {{100, 1}};
        made.Take(&out);
        Check(out.size() == 3 && out[0].va == 100 && out[1].va == 1 && out[2].va == 2, "the frame's list has its most, and keeps what it had");
        made.Take(&out);
        Check(out.size() == 3, "and what did not fit is dropped, not kept for the next frame");
    }
    {
        HookCost cost;
        int64_t clock = 0;
        const auto now = [&] { return clock; };
        for (uint32_t i = 0; i < HookCost::kSampleEvery * 10; ++i) {
            const HookCost::Scope scope(&cost, i % 2 ? 4 : 0, now);
            clock += 5;
        }
        const HookCost::Sums s = cost.Total();
        Check(s.made == HookCost::kSampleEvery * 5 && s.copies == HookCost::kSampleEvery * 5 && s.copied == HookCost::kSampleEvery * 20 &&
                  s.ticks == static_cast<uint64_t>(HookCost::kSampleEvery) * 10 * 5,
              "the hooks' cost: every call counted, one in 61 timed and standing for the others");
    }
    // Small, so that a test run costs nothing; the numbers in the document: run it with arguments.
    Compare(4, 2000, 8, 2);
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
