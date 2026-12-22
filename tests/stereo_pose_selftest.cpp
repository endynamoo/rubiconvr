// The head and eye poses published for the game's camera (src/xr/StereoPose.h): the snapshot's
// contents, and the lock-free box never handing out a torn snapshot while one thread writes and
// others read. Run: build\bin\stereo_pose_selftest.exe
#include <atomic>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>

#include "xr/StereoPose.h"

using namespace rv::stereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// Every number of the snapshot from one counter, so a torn read shows as a mismatch.
HeadSnapshot Filled(uint64_t k) {
    HeadSnapshot s;
    const float f = static_cast<float>(k % 100000);
    s.frameId = k;
    s.displayTime = static_cast<int64_t>(k) * 11;
    s.displayPeriod = static_cast<int64_t>(k) * 3;
    s.head = {{f, f, f, f}, {f, f, f}};
    for (auto& e : s.eye) e = {{{f, f, f, f}, {f, f, f}}, {f, f, f, f}};
    for (auto& o : s.eyeOffset) o = {f, f, f};
    s.ipdM = f;
    s.eyeWidth = s.eyeHeight = static_cast<uint32_t>(k);
    s.valid = 1;
    return s;
}
bool Consistent(const HeadSnapshot& s) {
    const uint64_t k = s.frameId;
    const float f = static_cast<float>(k % 100000);
    bool ok = s.displayTime == static_cast<int64_t>(k) * 11 && s.displayPeriod == static_cast<int64_t>(k) * 3 &&
              s.eyeWidth == static_cast<uint32_t>(k) && s.ipdM == f && s.head.p.z == f && s.head.q.w == f;
    for (const auto& e : s.eye) ok &= e.pose.p.x == f && e.pose.q.y == f && e.fov.angleDown == f;
    for (const auto& o : s.eyeOffset) ok &= o.y == f;
    return ok;
}
}  // namespace

int main() {
    {
        const Fov fl{-0.942f, 0.698f, 0.768f, -0.960f}, fr{-0.698f, 0.942f, 0.768f, -0.960f};
        const EyeView l{{{}, {-0.0315f, 1.6f, 0}}, fl}, r{{{}, {0.0315f, 1.6f, 0}}, fr};
        const HeadSnapshot a = MakeSnapshot(5, 1000, 11111111, l, r, {}, false, true, {2688, 2880});
        Check(a.frameId == 5 && a.displayTime == 1000 && a.displayPeriod == 11111111 && a.valid == 1, "ids and times");
        Check(Near(a.head.p.y, 1.6f, 1e-6f) && Near(a.head.p.x, 0, 1e-6f), "no VIEW pose: the head between the eyes");
        Check(Near(a.ipdM, 0.063f, 1e-6f), "IPD 63 mm from the located views");
        Check(Near(a.eyeOffset[0].x, -0.0315f, 1e-6f) && Near(a.eyeOffset[1].x, 0.0315f, 1e-6f), "eye offsets +-IPD/2");
        Check(a.eye[0].fov.angleLeft == fl.angleLeft && a.eye[1].fov.angleRight == fr.angleRight, "each eye's own FOV");
        Check(a.eyeWidth == 2688 && a.eyeHeight == 2880, "the per-eye size");
        const Pose head{{0, 0, 0, 1}, {0, 1.62f, 0.01f}};
        const HeadSnapshot b = MakeSnapshot(6, 0, 0, l, r, head, true, false, {});
        Check(Near(b.eyeOffset[0].y, -0.02f, 1e-5f) && Near(b.eyeOffset[0].z, -0.01f, 1e-5f) && b.valid == 0,
              "VIEW given: offsets from it (eyes 2 cm below, 1 cm ahead); untracked flagged");
    }
    {
        SeqBox<HeadSnapshot> box;
        HeadSnapshot s;
        Check(!box.Read(&s), "nothing written: no snapshot");
        box.Write(Filled(42));
        Check(box.Read(&s) && s.frameId == 42 && Consistent(s), "written, read back whole");
    }
    {
        // Three readers against one writer. Every reader is in its loop before the first write, and the
        // writer goes on past kMinWrites until the readers have read kMinReads snapshots: the check is about
        // reads that overlap writes, so it must not depend on when the OS first runs a new thread. Before
        // (2026-12-22, the self-tests looped on 2 cores): the 300000 writes, about 10 ms, sometimes ended
        // before any reader had run: 0 reads, a FAIL, and the torn/order checks had tested nothing.
        constexpr int kReaders = 3;
        constexpr uint64_t kMinWrites = 300000, kMinReads = 10000, kMaxWrites = 50000000;
        SeqBox<HeadSnapshot> box;
        std::atomic<bool> stop{false};
        std::atomic<int> running{0};
        std::atomic<uint64_t> reads{0}, torn{0}, backwards{0};
        std::vector<std::thread> readers;
        for (int t = 0; t < kReaders; ++t) {
            readers.emplace_back([&] {
                uint64_t last = 0;
                HeadSnapshot s;
                running.fetch_add(1);
                while (!stop.load(std::memory_order_relaxed)) {
                    if (!box.Read(&s)) continue;
                    reads.fetch_add(1, std::memory_order_relaxed);
                    if (!Consistent(s)) torn.fetch_add(1, std::memory_order_relaxed);
                    if (s.frameId < last) backwards.fetch_add(1, std::memory_order_relaxed);
                    last = s.frameId;
                }
            });
        }
        while (running.load() < kReaders) std::this_thread::yield();
        uint64_t writes = 0;
        while (writes < kMinWrites || (reads.load(std::memory_order_relaxed) < kMinReads && writes < kMaxWrites)) {
            box.Write(Filled(++writes));
        }
        const uint64_t overlapped = reads.load();
        stop.store(true);
        for (auto& t : readers) t.join();
        std::printf("      %llu writes, %llu reads while writing (%llu in all), %llu torn, %llu backwards\n",
                    static_cast<unsigned long long>(writes), static_cast<unsigned long long>(overlapped),
                    static_cast<unsigned long long>(reads.load()), static_cast<unsigned long long>(torn.load()),
                    static_cast<unsigned long long>(backwards.load()));
        Check(overlapped >= kMinReads, "the readers got 10000+ snapshots while the writer wrote");
        Check(torn.load() == 0, "no torn snapshot");
        Check(backwards.load() == 0, "each reader sees the frames in order");
        Check(box.Writes() == writes, "every write counted");
        HeadSnapshot s;
        Check(box.Read(&s) && s.frameId == writes, "the last write is what remains");
    }
    std::printf("stereo_pose_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
