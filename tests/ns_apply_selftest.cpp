// Native stereo, the right eye's values written into the game's constants and put back (src/nstereo/PatchApply.h):
// eight places at a time with streaming reads must do exactly what one place after the other did, and never write
// over a value the game has changed. And what both cost in write-combined memory, the kind the game's constants lie
// in, with a frame's places as run61 had them.
// Run: build\bin\ns_apply_selftest.exe          (the times are printed, not judged: a virtual machine has no such memory)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "nstereo/PatchApply.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t Next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 16);
    }
    uint32_t Below(uint32_t n) { return Next() % n; }
};

struct Memory {
    uint8_t* p = nullptr;
    size_t bytes;
    explicit Memory(size_t n, bool writeCombined) : bytes(n) {
        p = static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT,
                                               PAGE_READWRITE | (writeCombined ? PAGE_WRITECOMBINE : 0)));
    }
    ~Memory() { VirtualFree(p, 0, MEM_RELEASE); }
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
};

void Fill(uint8_t* p, size_t n, uint32_t seed) {
    Rng r(seed);
    for (size_t i = 0; i + 4 <= n; i += 4) {
        const uint32_t v = r.Next();
        std::memcpy(p + i, &v, 4);
    }
}

// A record for `size` bytes at `at`, planned against `now` (what the place holds when its turn comes).
PatchRec Rec(uint8_t* at, const uint8_t* now, uint32_t size, uint8_t kind, Rng* r) {
    PatchRec rec;
    rec.at = reinterpret_cast<uint64_t>(at);
    rec.size = size;
    rec.kind = kind;
    std::memcpy(rec.original, now, size);
    std::memcpy(rec.patched, now, size);
    for (int i = 0; i < 3; ++i) rec.patched[r->Below(size)] ^= static_cast<uint8_t>(1 + r->Below(255));
    return rec;
}

// A plan over `m` as the scan makes one: first the matrices and positions, none over another, then the inverses,
// some of them over a place already patched (planned against what that patch leaves).
std::vector<PatchRec> Plan(const Memory& m, uint32_t seed, size_t places, bool odd, bool inverses = true) {
    Rng r(seed);
    std::vector<uint8_t> shadow(m.p, m.p + m.bytes);  // the memory with the plan's own writes in it
    std::vector<PatchRec> recs;
    auto add = [&](size_t off, uint32_t size, uint8_t kind) {
        recs.push_back(Rec(m.p + off, shadow.data() + off, size, kind, &r));
        std::memcpy(shadow.data() + off, recs.back().patched, size);
    };
    size_t off = 0;
    while (recs.size() < places && off + 256 <= m.bytes) {
        off += 16 * r.Below(24);
        const uint32_t size = r.Below(3) ? 64 : 16;
        if (off + 64 > m.bytes) break;
        add(odd && r.Below(16) == 0 ? off + 4 : off, size, size == 64 ? static_cast<uint8_t>(kView) : static_cast<uint8_t>(kPosition));
        off += 80;
    }
    const size_t first = recs.size();
    for (size_t i = 0; inverses && i < first; i += 1 + r.Below(12)) {
        const size_t at = static_cast<size_t>(recs[i].at - reinterpret_cast<uint64_t>(m.p)) & ~size_t{15};
        if (at + 128 <= m.bytes) add(r.Below(2) ? at : at + 16, 64, kInvViewProj);
    }
    return recs;
}

double Us(std::chrono::steady_clock::duration d) { return std::chrono::duration<double, std::micro>(d).count(); }

double Median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0.0 : v[v.size() / 2];
}
}  // namespace

int main() {
    // ---- The same as one place after the other ------------------------------------------------------------
    {
        bool same = true, back = true, lostSame = true;
        size_t written = 0, skipped = 0, lost = 0;
        for (uint32_t seed = 1; seed <= 200; ++seed) {
            Rng r(seed + 1000);
            Memory a(64 << 10, seed % 2 == 0), b(64 << 10, seed % 2 == 0);
            Fill(a.p, a.bytes, seed);
            Fill(b.p, b.bytes, seed);
            const std::vector<PatchRec> pa = Plan(a, seed, 20 + r.Below(300), seed % 3 == 0);
            std::vector<PatchRec> pb = pa;
            for (PatchRec& rec : pb) rec.at = rec.at - reinterpret_cast<uint64_t>(a.p) + reinterpret_cast<uint64_t>(b.p);
            // The game writes some places after the plan was made, before the writes...
            auto game = [&](uint32_t s) {
                Rng g(s);
                for (int i = 0; i < 12; ++i) {
                    const size_t off = 16 * g.Below((64 << 10) / 16);
                    const uint32_t v = g.Next();
                    std::memcpy(a.p + off, &v, 4);
                    std::memcpy(b.p + off, &v, 4);
                }
            };
            if (seed % 4) game(seed * 7);
            const std::vector<uint8_t> before(a.p, a.p + a.bytes);
            Applied fast, slow;
            ApplyPlan(pa, true, &fast);
            ApplyPlan(pb, false, &slow);
            same = same && fast.written == slow.written && fast.skipped == slow.skipped && std::memcmp(a.p, b.p, a.bytes) == 0;
            written += fast.written.size();
            skipped += fast.skipped.size();
            // ... and some while the right eye is drawn.
            const bool during = seed % 5 == 0;
            if (during) game(seed * 11);
            const uint64_t la = RestorePlan(pa, fast.written, true), lb = RestorePlan(pb, slow.written, false);
            lostSame = lostSame && la == lb && std::memcmp(a.p, b.p, a.bytes) == 0;
            lost += la;
            if (!during) back = back && la == 0 && std::memcmp(a.p, before.data(), a.bytes) == 0;
        }
        std::printf("      %zu places written, %zu skipped, %zu not put back\n", written, skipped, lost);
        Check(same && written > 10000 && skipped > 0, "eight at a time: the same places written and skipped, the same memory after");
        Check(lostSame && lost > 0, "put back: the same places left to the game, the same memory after");
        Check(back, "nothing written by the game meanwhile: every byte is back as it was");
    }
    // ---- A place that is gone -----------------------------------------------------------------------------
    {
        Memory m(64 << 10, true);
        Fill(m.p, m.bytes, 5);
        const std::vector<PatchRec> plan = Plan(m, 5, 300, false, false);
        VirtualFree(m.p + 0x4000, 0x1000, MEM_DECOMMIT);
        size_t gone = 0;
        for (const PatchRec& r : plan) {
            const size_t off = static_cast<size_t>(r.at - reinterpret_cast<uint64_t>(m.p));
            gone += off + r.size > 0x4000 && off < 0x5000 ? 1 : 0;
        }
        Applied done;
        ApplyPlan(plan, true, &done);
        const uint64_t lost = RestorePlan(plan, done.written, true);
        Check(gone > 0 && done.skipped.size() == gone && lost == 0,
              "a page the game has freed: its places are skipped, all the others are written and put back");
    }
    // ---- The game writing all the time ----------------------------------------------------------------------
    {
        // Positions (16 bytes, one store): each ends as the game's own old value or a newer one of its own, never ours.
        Memory m(256 << 10, true);
        std::memset(m.p, 0, m.bytes);
        std::vector<PatchRec> plan;
        for (size_t off = 0; off + 256 <= m.bytes && plan.size() < 400; off += 512) {
            PatchRec rec;
            rec.at = reinterpret_cast<uint64_t>(m.p + off);
            rec.size = 16;
            rec.kind = kPosition;
            std::memset(rec.patched, 0xEE, 16);
            plan.push_back(rec);
        }
        std::atomic<bool> stop{false};
        std::thread game([&] {
            Rng r(9);
            while (!stop.load(std::memory_order_relaxed)) {
                const PatchRec& rec = plan[r.Below(static_cast<uint32_t>(plan.size()))];
                _mm_store_si128(reinterpret_cast<__m128i*>(rec.at), _mm_set1_epi8(static_cast<char>(1 + r.Below(100))));
                _mm_sfence();
                for (int i = 0; i < 40; ++i) _mm_pause();
            }
        });
        bool never = true;
        uint64_t lost = 0, skipped = 0;
        for (int round = 0; round < 300; ++round) {
            for (PatchRec& rec : plan) std::memcpy(rec.original, reinterpret_cast<void*>(rec.at), 16);
            Applied done;
            ApplyPlan(plan, true, &done);
            lost += RestorePlan(plan, done.written, true);
            skipped += done.skipped.size();
            for (const PatchRec& rec : plan) never = never && *reinterpret_cast<const uint8_t*>(rec.at) != 0xEE;
        }
        stop.store(true);
        game.join();
        std::printf("      %llu skipped, %llu left to the game\n", static_cast<unsigned long long>(skipped),
                    static_cast<unsigned long long>(lost));
        Check(never, "a thread writing the same places all the time: none of ours is ever left behind");
    }
    // ---- What it costs ------------------------------------------------------------------------------------
    for (const bool combined : {true, false}) {
        // Run61, 11:37:50: 410 places a frame in 1 MB, 150 of them bare positions; a few in each constant buffer.
        Memory m(1 << 20, combined);
        Fill(m.p, m.bytes, 77);
        Rng r(77);
        std::vector<PatchRec> plan;
        for (size_t buffer = 0; plan.size() < 410; buffer += 256 * (1 + r.Below(36))) {
            if (buffer + 1024 > m.bytes) buffer = 0;
            size_t off = buffer + 16 * r.Below(4);
            for (uint32_t i = 0, n = 2 + r.Below(6); i < n && plan.size() < 410; ++i) {
                const uint32_t size = r.Below(41) < 15 ? 16 : 64;
                bool taken = false;
                for (const PatchRec& p : plan) taken |= p.at < reinterpret_cast<uint64_t>(m.p + off + 64) && reinterpret_cast<uint64_t>(m.p + off) < p.at + 64;
                if (!taken) plan.push_back(Rec(m.p + off, m.p + off, size, size == 64 ? static_cast<uint8_t>(kView) : static_cast<uint8_t>(kPosition), &r));
                off += size;
            }
        }
        std::vector<uint8_t> other(4 << 20, 1);
        double med[2][2] = {};
        for (int way = 0; way < 2; ++way) {
            std::vector<double> write, undo;
            for (int round = 0; round < 200; ++round) {
                for (size_t i = 0; i < other.size(); i += 64) ++other[i];  // the scan's work: its own memory in the cache
                Applied done;
                const auto t0 = std::chrono::steady_clock::now();
                ApplyPlan(plan, way == 1, &done);
                const auto t1 = std::chrono::steady_clock::now();
                for (size_t i = 0; i < other.size(); i += 64) ++other[i];
                const auto t2 = std::chrono::steady_clock::now();
                const uint64_t lost = RestorePlan(plan, done.written, way == 1);
                const auto t3 = std::chrono::steady_clock::now();
                if (lost || done.written.size() != plan.size()) Check(false, "a place was not written or not put back");
                write.push_back(Us(t1 - t0));
                undo.push_back(Us(t3 - t2));
            }
            med[way][0] = Median(write);
            med[way][1] = Median(undo);
        }
        std::printf("time: %zu places in %s memory: one by one %.1f us written, %.1f us put back; eight at a time %.1f and %.1f us "
                    "(%.0f us of GPU idle time less a frame); read to write, at most: %.2f us a place before, %.2f us now\n",
                    plan.size(), combined ? "write-combined" : "ordinary", med[0][0], med[0][1], med[1][0], med[1][1],
                    med[0][0] + med[0][1] - med[1][0] - med[1][1], med[0][0] / static_cast<double>(plan.size()),
                    med[1][0] / static_cast<double>(plan.size()) * kPlacesAtOnce);
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
