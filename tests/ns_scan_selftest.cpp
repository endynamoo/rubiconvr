// Native stereo, the cheap scan (src/nstereo/EyeScan.h, docs/NATIVE-STEREO-RESEARCH.md 8t): the plan with the
// prefilter must equal the reference's (the scan as it was), bit for bit, on constants made like run44's and on
// data made to trip the prefilter; and a benchmark of both on 1.2 MB, the size run44 read each frame.
// Run: build\bin\ns_scan_selftest.exe          (the benchmark's numbers are printed; `bench N` repeats it N times)
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "nstereo/EyePatch.h"
#include "nstereo/EyeScan.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A small generator (the same numbers on every machine).
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t Next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 16);
    }
    float Unit() { return static_cast<float>(Next() & 0xFFFFFF) / 16777216.0f; }
    float Range(float a, float b) { return a + (b - a) * Unit(); }
    uint32_t Below(uint32_t n) { return Next() % n; }
};

// A camera's world (rows R, U, F, P) from a yaw, a pitch and a position.
void World(float w[16], float yaw, float pitch, float px, float py, float pz) {
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const float R[3] = {cy, 0, -sy};
    const float F[3] = {sy * cp, sp, cy * cp};
    const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
    const float m[16] = {R[0], R[1], R[2], 0, U[0], U[1], U[2], 0, F[0], F[1], F[2], 0, px, py, pz, 1};
    std::memcpy(w, m, sizeof(m));
}
void ViewOf(const EyeCamera& c, float v[16]) {
    const float m[16] = {c.r[0], c.r[1], c.r[2], c.t[0], c.u[0], c.u[1], c.u[2], c.t[1],
                         c.f[0], c.f[1], c.f[2], c.t[2], 0,      0,      0,      1};
    std::memcpy(v, m, sizeof(m));
}
void WorldOf(const EyeCamera& c, float v[16]) {  // column-vector form: columns R, U, F, P
    const float m[16] = {c.r[0], c.u[0], c.f[0], c.p[0], c.r[1], c.u[1], c.f[1], c.p[1],
                         c.r[2], c.u[2], c.f[2], c.p[2], 0,      0,      0,      1};
    std::memcpy(v, m, sizeof(m));
}
void Mul(const float a[16], const float b[16], float o[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j];
            o[i * 4 + j] = s;
        }
}
// Run41's AC test projection: reversed-Z, near 1, far 10000, a little jitter.
void Proj(float p[16], float jx = -0.0002f, float jy = 0.00023f) {
    const float m[16] = {0.39f, 0, jx, 0, 0, 0.69f, jy, 0, 0, 0, -0.0001f, 1.0001f, 0, 0, 1, 0};
    std::memcpy(p, m, sizeof(m));
}

struct Buf {
    std::vector<__m128> mem;  // aligned
    size_t len = 0;
    explicit Buf(size_t bytes) : mem(bytes / 16), len(bytes & ~size_t{15}) { std::memset(mem.data(), 0, len); }
    uint8_t* Data() { return reinterpret_cast<uint8_t*>(mem.data()); }
    float* At(size_t off) { return reinterpret_cast<float*>(Data() + off); }
    void Put(size_t off, const float* v, size_t floats) {
        if (off + floats * 4 <= len) std::memcpy(Data() + off, v, floats * 4);
    }
};

// One of the frame's camera-built blocks at `off` (16-aligned), like the dumps of run41 and run23: a quarter-size
// texel row, the three-row view, the screen's size, the view-projection, its inverse, the camera world both ways,
// the projection, the position, and the previous frame's view-projection. Returns the bytes used.
size_t ViewBlock(Buf* b, size_t off, const EyeCamera& cam, const EyeCamera& prev, Rng* rng, bool transposed) {
    float v[16], p[16], vp[16], inv[16], w[16], pvp[16], pv[16];
    ViewOf(cam, v);
    Proj(p, rng->Range(-3e-4f, 3e-4f), rng->Range(-3e-4f, 3e-4f));
    Mul(p, v, vp);
    Invert(vp, inv);
    if (rng->Below(2)) inv[12] = inv[13] = 0;  // as the game's own (built from the parts): found by its shape
    WorldOf(cam, w);
    ViewOf(prev, pv);
    Mul(p, pv, pvp);
    size_t at = off;
    const float texel[4] = {1.0f, 1.0f, 1.0f / 960, 1.0f / 540};
    b->Put(at, texel, 4), at += 16;
    b->Put(at, v, 12), at += 48;  // the view as three rows
    const float screen[4] = {3840, 2160, 1.0f / 3840, 1.0f / 2160};
    b->Put(at, screen, 4), at += 16;
    if (transposed) Transpose(vp), Transpose(inv), Transpose(pvp);
    b->Put(at, vp, 16), at += 64;
    b->Put(at, inv, 16), at += 64;
    b->Put(at, v, 16), at += 64;  // the whole view
    b->Put(at, w, 16), at += 64;  // the camera world, column form
    float cs[16];
    std::memcpy(cs, w, sizeof(cs));
    Transpose(cs);  // CSCamera's own layout
    b->Put(at, cs, 16), at += 64;
    b->Put(at, p, 16), at += 64;
    const float pos[4] = {cam.p[0], cam.p[1], cam.p[2], rng->Range(0.0f, 4.0f)};
    b->Put(at, pos, 4), at += 16;
    b->Put(at, pvp, 16), at += 64;
    b->Put(at, w, 12), at += 48;  // the camera world as three rows, other data after it
    const float other[4] = {rng->Range(0, 1), rng->Range(0, 1), rng->Range(0, 1), rng->Range(0, 1)};
    b->Put(at, other, 4), at += 16;
    return at - off;
}

// A per-draw block: the object's world (rows, last row 0 0 0 1, or as three rows), sometimes the camera's
// view-projection beside it (run23's dump), a few parameters, zeros.
size_t DrawBlock(Buf* b, size_t off, const EyeCamera& cam, Rng* rng) {
    float w[16];
    World(w, rng->Range(-3.1f, 3.1f), rng->Below(4) ? 0.0f : rng->Range(-0.5f, 0.5f), rng->Range(-400, 400),
          rng->Range(-20, 60), rng->Range(-400, 400));
    float obj[16];
    EyeCamera oc = MakeEyeCamera(w);
    WorldOf(oc, obj);
    if (rng->Below(3) == 0) {  // an unrotated object
        const float id[16] = {1, 0, 0, w[12], 0, 1, 0, w[13], 0, 0, 1, w[14], 0, 0, 0, 1};
        std::memcpy(obj, id, sizeof(id));
    }
    size_t at = off;
    if (rng->Below(2)) Transpose(obj);  // column-major: rows X|0, Y|0, Z|0, T|1
    b->Put(at, obj, 16), at += 64;
    b->Put(at, obj, 16), at += 64;  // the previous frame's
    if (rng->Below(12) == 0) {
        float v[16], p[16], vp[16];
        ViewOf(cam, v);
        Proj(p);
        Mul(p, v, vp);
        b->Put(at, vp, 16);
    }
    at += 64;
    for (int i = 0; i < 2; ++i) {
        const float par[4] = {rng->Range(0, 1), rng->Range(0, 1), rng->Range(0, 1), rng->Below(2) ? 1.0f : 0.0f};
        b->Put(at, par, 4), at += 16;
    }
    at += 32;  // zeros
    return at - off;
}

// 1.2 MB like a frame's constants: about 60 view blocks among per-draw blocks, light lists (float4 arrays with the
// camera's position in a few), and zero padding.
void Realistic(Buf* b, const std::vector<EyeCamera>& cams, uint64_t seed) {
    Rng rng(seed);
    size_t off = 0, viewBlocks = 0;
    while (off + 1024 <= b->len) {
        const uint32_t pick = rng.Below(100);
        if (pick < 3) {
            off += ViewBlock(b, off, cams[0], cams[cams.size() > 1 ? 1 : 0], &rng, viewBlocks++ % 4 == 3);
        } else if (pick < 80) {
            off += DrawBlock(b, off, cams[0], &rng);
        } else if (pick < 90) {  // a light list
            for (int i = 0; i < 24; ++i) {
                float l[4] = {rng.Range(-400, 400), rng.Range(-20, 60), rng.Range(-400, 400), rng.Range(1, 40)};
                if (rng.Below(40) == 0) std::memcpy(l, cams[0].p, 12);
                b->Put(off, l, 4), off += 16;
            }
        } else {
            off += 256 * (1 + rng.Below(8));  // zeros
        }
        off = (off + 255) & ~size_t{255};
    }
}

struct Run {
    ScanPlan plan;
    double ms = 0;
};

// One plan over a copy of `src` (PlanFrame writes pass 1's patches into its copy). The copy is not timed.
// With `p.read` the regions' bytes are fetched by the plan itself, from `src`.
void PlanOver(const Buf& src, const ScanParams& p, bool fast, Run* run, size_t regionBytes = 0, int repeat = 1) {
    Buf copy(src.len);
    double best = 1e9;
    for (int i = 0; i < repeat; ++i) {
        if (p.read) std::memset(copy.Data(), 0xCD, src.len);
        else std::memcpy(copy.Data(), const_cast<Buf&>(src).Data(), src.len);
        std::vector<ScanRegion> regions;
        const size_t step = regionBytes ? regionBytes : src.len;
        for (size_t o = 0; o < src.len; o += step) {
            ScanRegion r;
            r.data = copy.Data() + o;
            r.len = std::min(step, src.len - o);
            r.cpu = p.read ? reinterpret_cast<uint64_t>(const_cast<Buf&>(src).Data() + o) : 0x200000000ull + o;
            r.va = 0x7000000000ull + o;
            r.kinds = kFromCbv | (o / step % 2 ? kFromScene : 0u);
            regions.push_back(r);
        }
        const auto t0 = std::chrono::steady_clock::now();
        PlanFrame(p, regions.data(), regions.size(), fast, &run->plan);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        best = std::min(best, ms);
    }
    run->ms = best;
}

bool Same(const Buf& b, const ScanParams& p, size_t regionBytes, Run* fastOut = nullptr) {
    Run ref, fast;
    PlanOver(b, p, false, &ref, regionBytes);
    PlanOver(b, p, true, &fast, regionBytes);
    const int d = PlanDiff(ref.plan, fast.plan);
    if (d >= 0)
        std::printf("      differs at record %d of %zu (reference) / %zu (fast)\n", d, ref.plan.recs.size(),
                    fast.plan.recs.size());
    if (fastOut) *fastOut = std::move(fast);
    return d < 0;
}

std::vector<EyeCamera> Cameras(float yaw, float pitch, float px, float py, float pz, int n) {
    std::vector<EyeCamera> cams;
    for (int i = 0; i < n; ++i) {
        float w[16];
        World(w, yaw - 0.004f * static_cast<float>(i), pitch + 0.002f * static_cast<float>(i),
              px - 0.01f * static_cast<float>(i), py, pz + 0.02f * static_cast<float>(i));
        cams.push_back(MakeEyeCamera(w));
    }
    return cams;
}

ScanParams Params(const std::vector<EyeCamera>& cams, const std::vector<uint8_t>& sources) {
    ScanParams p;
    p.cams = cams.data();
    p.sources = sources.data();
    p.camCount = cams.size();
    p.current = 0;
    p.shift = 0.0603f;
    return p;
}

}  // namespace

int main(int argc, char** argv) {
    const int benchRepeat = argc >= 3 && std::string(argv[1]) == "bench" ? std::atoi(argv[2]) : 5;
    const std::vector<uint8_t> sources(16, 0);

    // ---- The plan is the same with and without the prefilter ----------------------------------------------
    {
        const std::vector<EyeCamera> cams = Cameras(1.977f, -0.146f, -212.4f, 18.6f, 77.3f, 4);
        Buf b(1200 * 1024);
        Realistic(&b, cams, 44);
        ScanParams p = Params(cams, sources);
        Run fast;
        Check(Same(b, p, 64 * 1024, &fast), "run44-like constants (1.2 MB in 64 KB ranges): the fast plan equals the reference");
        const uint64_t* c = fast.plan.counts;
        std::printf("      %llu view, %llu view-proj, %llu camera world, %llu inverse view-proj, %llu position, %llu view "
                    "(3 rows), %llu camera world (3 rows); %llu of %llu steps got the exact tests\n",
                    static_cast<unsigned long long>(c[kView]), static_cast<unsigned long long>(c[kViewProj]),
                    static_cast<unsigned long long>(c[kWorld]), static_cast<unsigned long long>(c[kInvViewProj]),
                    static_cast<unsigned long long>(c[kPosition]), static_cast<unsigned long long>(c[kView3]),
                    static_cast<unsigned long long>(c[kWorld3]), static_cast<unsigned long long>(fast.plan.candidates),
                    static_cast<unsigned long long>(fast.plan.steps));
        Check(c[kView] && c[kViewProj] && c[kWorld] && c[kInvViewProj] && c[kPosition] && c[kView3] && c[kWorld3],
              "every kind is in that plan (views, view-projections, worlds, inverses, positions, three-row forms)");
        Check(fast.plan.diag.lensCount > 0 && fast.plan.diag.haveView, "the log's looks still see the lens and another camera's view");
        Check(fast.plan.candidates * 10 < fast.plan.steps, "under 10% of the steps get the exact tests");
        Check(Same(b, p, 0), "the same as ONE 1.2 MB range");
        Check(Same(b, p, 4096), "the same in 4 KB ranges (matrices cut by a range's end are in neither plan)");
        // The words.
        p.noPatch = (1u << kViewProj) | (1u << kPosition);
        Check(Same(b, p, 64 * 1024), "nopatch viewproj pos: the same");
        p.noPatch = 0;
        p.noPrevVp = true;
        Check(Same(b, p, 64 * 1024), "noprevvp: the same");
        p.noPrevVp = false;
        p.vpMode = 1;
        Check(Same(b, p, 64 * 1024), "vp scene: the same");
        p.vpMode = 0;
        p.vpFrom = kFromRootCbv;
        Check(Same(b, p, 64 * 1024), "vpfrom: the same");
        p.vpFrom = 0;
        p.patchPos = false;
        Check(Same(b, p, 64 * 1024), "patchpos off: the same");
        p.patchPos = true;
        p.shift = 0;
        Check(Same(b, p, 64 * 1024), "zeroshift: the same");
        p.shift = 0.0603f;
        p.dumpWanted = true;
        Run withDump;
        Check(Same(b, p, 64 * 1024, &withDump) && withDump.plan.diag.haveDump, "the 10 s dump is taken at the same place");
        // The dump shows the constants as the game wrote them (the plan's patches are not in it).
        {
            const ScanDiag& d = withDump.plan.diag;
            const size_t o = static_cast<size_t>(d.dumpVa - 0x200000000ull);
            Check(d.dumpLen == 512 && o + 512 <= b.len && std::memcmp(d.dump, b.Data() + o, 512) == 0,
                  "the dump holds the constants as the game wrote them (the plan's patches are not in it)");
        }
    }
    {
        // Four cameras that differ (a turning head): previous frames' view-projections are found too.
        const std::vector<EyeCamera> cams = Cameras(-0.6f, 0.3f, 31.0f, -4.2f, -220.5f, 6);
        Buf b(600 * 1024);
        Realistic(&b, cams, 7);
        const ScanParams p = Params(cams, sources);
        Run fast;
        Check(Same(b, p, 64 * 1024, &fast) && fast.plan.diag.vpPrev > 0 && fast.plan.diag.vpCurrent > 0,
              "six cameras: the same, with the current and the previous cameras' view-projections");
    }
    {
        // A camera along the axes at the origin: R = (1, 0, 0), F = (0, 0, 1), P = 0. Zero rows and identity
        // matrices now look like camera rows; the prefilter lets them through and the result is still the same.
        float w[16];
        World(w, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        const std::vector<EyeCamera> cams = {MakeEyeCamera(w)};
        Buf b(256 * 1024);
        Realistic(&b, cams, 3);
        const ScanParams p = Params(cams, sources);
        Check(Same(b, p, 64 * 1024), "a camera along the axes at the origin (zeros and identities match): the same");
    }
    {
        // Far too many: both refuse the frame.
        const std::vector<EyeCamera> cams = Cameras(0.7f, 0.1f, 5, 6, 7, 2);
        Buf b((kMostPerFrame[kView] + 1) * 64);
        float v[16];
        ViewOf(cams[0], v);
        for (size_t o = 0; o + 64 <= b.len; o += 64) b.Put(o, v, 16);
        const ScanParams p = Params(cams, sources);
        Run fast;
        Check(Same(b, p, 0, &fast) && fast.plan.recs.empty() && fast.plan.diag.overCap == kView,
              "8193 views in one frame: both plans refuse it (no record, the kind named)");
    }
    {
        // The first mission: 700 views, 600 view-projections of one camera and their inverses in a frame. All of it is patched.
        const std::vector<EyeCamera> cams = Cameras(0.7f, 0.1f, 5, 6, 7, 2);
        const float k[16] = {0.6263f, 0, 0, 0, 0, 1.1135f, 0, 0, 0, 0, 0, 0.05f, 0, 0, 1, 0};
        float v[16], vp[16], inv[16];
        ViewOf(cams[0], v);
        Mul(k, v, vp);
        Check(Invert(vp, inv), "(the inverse is there)");
        Buf b(1900 * 64);
        size_t o = 0;
        for (int i = 0; i < 700; ++i, o += 64) b.Put(o, v, 16);
        for (int i = 0; i < 600; ++i, o += 64) b.Put(o, vp, 16);
        for (int i = 0; i < 600; ++i, o += 64) b.Put(o, inv, 16);
        Run fast;
        Check(Same(b, Params(cams, sources), 0, &fast) && !fast.plan.diag.overCap && fast.plan.counts[kView] == 700 && fast.plan.counts[kViewProj] == 600 &&
                  fast.plan.counts[kInvViewProj] == 600,
              "a mission frame, 700 views, 600 view-projections, 600 inverses: every one patched, none refused");
    }
    {
        // Helpers and fetching change nothing of the plan, whatever the ranges and however often.
        const std::vector<EyeCamera> cams = Cameras(1.977f, -0.146f, -212.4f, 18.6f, 77.3f, 6);
        Buf b(1200 * 1024);
        Realistic(&b, cams, 45);
        ScanParams p = Params(cams, sources), q = p;
        Run ref;
        p.read = q.read = [](void* dst, const uint8_t* src, size_t n) { std::memcpy(dst, src, n); return true; };
        PlanOver(b, p, false, &ref, 100 * 1024);
        Crew crew(3);
        q.crew = &crew;
        bool same = true;
        for (int i = 0; i < 300 && same; ++i) {
            Run run;
            PlanOver(b, q, true, &run, 100 * 1024);
            same = PlanDiff(ref.plan, run.plan) < 0 && run.plan.recs.size() > 100;
        }
        Check(same, "three helpers, the bytes fetched in pieces, 300 times: the reference's plan every time");
        // A range that cannot be read is left out, the others are not.
        static const uint8_t* bad = nullptr;
        bad = b.Data() + 300 * 1024 + 40 * 1024;
        q.read = [](void* dst, const uint8_t* src, size_t n) {
            if (bad >= src && bad < src + n) return false;
            std::memcpy(dst, src, n);
            return true;
        };
        Run holed;
        PlanOver(b, q, true, &holed, 100 * 1024);
        bool none = true;
        for (const PatchRec& r : holed.plan.recs) none &= r.va < 0x7000000000ull + 300 * 1024 || r.va >= 0x7000000000ull + 400 * 1024;
        Check(none && holed.plan.recs.size() > 100 && holed.plan.recs.size() < ref.plan.recs.size() && holed.plan.bytes == b.len - 100 * 1024,
              "a range that cannot be read: nothing of it, everything of the others");
        // The crew itself: each thing once, and never one after Each has returned.
        bool right = true;
        for (int i = 0; i < 20000 && right; ++i) {
            std::atomic<int> hits[7]{};
            const size_t n = static_cast<size_t>(i % 8);
            crew.Each(n, [&](size_t k) { hits[k].fetch_add(1); });
            for (size_t k = 0; k < 7; ++k) right &= hits[k].load() == (k < n ? 1 : 0);
        }
        Check(right, "20,000 small jobs: each part done once, before the caller goes on");
    }
    {
        // Short ranges and matrices at a range's very end (the tail of fewer than four rows).
        const std::vector<EyeCamera> cams = Cameras(2.2f, -0.4f, -50, 12, 90, 3);
        const ScanParams p = Params(cams, sources);
        bool all = true;
        size_t found = 0;
        for (size_t bytes = 64; bytes <= 64 + 16 * 13; bytes += 16) {
            Buf b(bytes);
            float v[16], pr[16], vp[16], inv[16];
            ViewOf(cams[0], v);
            Proj(pr);
            Mul(pr, v, vp);
            Invert(vp, inv);
            const uint32_t pick = static_cast<uint32_t>(bytes / 16) % 3;
            b.Put(bytes - 64, pick == 0 ? v : (pick == 1 ? vp : inv), 16);
            if (bytes >= 144) b.Put(0, vp, 16);  // so the inverse has its view-projection in the frame
            Run fast;
            all = all && Same(b, p, 0, &fast);
            found += fast.plan.recs.size();
        }
        Check(all && found >= 14, "ranges of 4 to 17 rows with a matrix in their last four rows: the same, and found");
    }
    {
        // Made to trip the prefilter: every row is drawn from the cameras' own numbers, zeros, ones and noise, in
        // any place, with whole matrices of each kind dropped in at any 16-byte step (overlapping too).
        bool all = true;
        uint64_t recs = 0, steps = 0, cands = 0;
        for (uint32_t seed = 1; seed <= 300 && all; ++seed) {
            Rng rng(seed);
            const std::vector<EyeCamera> cams =
                Cameras(rng.Range(-3.1f, 3.1f), rng.Range(-1.2f, 1.2f), rng.Range(-300, 300), rng.Range(-30, 30),
                        rng.Range(-300, 300), 1 + static_cast<int>(rng.Below(5)));
            Buf b(16 * (64 + rng.Below(512)));
            std::vector<float> pool = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, -0.0f, 0.5f, 1e-4f, 2e-4f};
            for (const EyeCamera& c : cams)
                for (int i = 0; i < 3; ++i) {
                    pool.push_back(c.r[i]);
                    pool.push_back(c.u[i]);
                    pool.push_back(c.f[i]);
                    pool.push_back(c.p[i]);
                    pool.push_back(c.t[i]);
                    pool.push_back(c.p[i] * 2.0f);
                    pool.push_back(c.r[i] + 1.05e-4f);  // just inside the prefilter's tolerance, outside the exact one
                    pool.push_back(c.f[i] - 1.5e-4f);
                }
            for (size_t o = 0; o < b.len; o += 4) {
                float x = pool[rng.Below(static_cast<uint32_t>(pool.size()))];
                if (rng.Below(8) == 0) x = rng.Range(-2, 2);
                b.Put(o, &x, 1);
            }
            const int drops = static_cast<int>(rng.Below(24));
            for (int d = 0; d < drops; ++d) {
                const EyeCamera& c = cams[rng.Below(static_cast<uint32_t>(cams.size()))];
                float v[16], pr[16], m[16];
                ViewOf(c, v);
                Proj(pr, rng.Range(-3e-4f, 3e-4f), rng.Range(-3e-4f, 3e-4f));
                if (rng.Below(2)) pr[10] = 0.0f, pr[11] = 0.1f;  // infinite far (the garage's)
                const uint32_t kind = rng.Below(7);
                size_t floats = 16;
                if (kind == 0) std::memcpy(m, v, 64);
                else if (kind == 1) Mul(pr, v, m);
                else if (kind == 2) WorldOf(c, m);
                else if (kind == 3) {
                    float vp[16];
                    Mul(pr, v, vp);
                    Invert(vp, m);
                    if (rng.Below(2)) m[12] = m[13] = 0;
                } else if (kind == 4) {
                    std::memcpy(m, c.p, 12);
                    floats = 3;
                } else if (kind == 5) {
                    std::memcpy(m, v, 64);
                    floats = 12;
                } else {
                    WorldOf(c, m);
                    floats = 12;
                }
                if (floats == 16 && rng.Below(2)) Transpose(m);
                b.Put(16 * rng.Below(static_cast<uint32_t>(b.len / 16)), m, floats);
            }
            ScanParams p = Params(cams, sources);
            p.current = static_cast<int>(rng.Below(static_cast<uint32_t>(cams.size())));
            Run fast;
            all = Same(b, p, rng.Below(3) ? 0 : 1024, &fast);
            if (!all) std::printf("      seed %u\n", seed);
            recs += fast.plan.recs.size();
            steps += fast.plan.steps;
            cands += fast.plan.candidates;
        }
        std::printf("      300 buffers: %llu records, %llu of %llu steps got the exact tests\n",
                    static_cast<unsigned long long>(recs), static_cast<unsigned long long>(cands),
                    static_cast<unsigned long long>(steps));
        Check(all && recs > 1000, "300 buffers of camera numbers, zeros, ones and dropped-in matrices: the same every time");
    }
    {
        // The row flags are what the exact tests need: a view's first row sets kRowR, a view-projection's last
        // kRowF, a position kRowP, an inverse's last row kZ7; an unrelated row sets none of them.
        const std::vector<EyeCamera> cams = Cameras(1.1f, 0.2f, 40, 5, -60, 1);
        float v[16], pr[16], vp[16], inv[16];
        ViewOf(cams[0], v);
        Proj(pr);
        Mul(pr, v, vp);
        Invert(vp, inv);
        inv[12] = inv[13] = 0;
        float rows[4 * 5] = {};
        std::memcpy(rows, v, 16);
        std::memcpy(rows + 4, vp + 12, 16);
        std::memcpy(rows + 8, cams[0].p, 12);
        std::memcpy(rows + 12, inv + 12, 16);
        const float other[4] = {0.3f, 7.0f, -2.0f, 0.25f};
        std::memcpy(rows + 16, other, 16);
        uint16_t f[5] = {};
        BuildRowFlags(reinterpret_cast<const uint8_t*>(rows), 5, cams.data(), 1, f);
        std::printf("      flags 0x%X 0x%X 0x%X 0x%X 0x%X\n", f[0], f[1], f[2], f[3], f[4]);
        Check((f[0] & kRowR) && (f[0] & kColR0) && (f[1] & kRowF) && (f[2] & kRowP) && (f[3] & kZ7) && f[4] == 0,
              "row flags: R|tx, F|tz, the position, an inverse's last row; none for other data");
    }

    // ---- The benchmark: 1.2 MB, four cameras (run44: 29 ms a frame for 1.1 MB in the game) ----------------
    {
        const std::vector<EyeCamera> cams = Cameras(1.977f, -0.146f, -212.4f, 18.6f, 77.3f, 4);
        Buf b(1200 * 1024);
        Realistic(&b, cams, 44);
        const ScanParams p = Params(cams, sources);
        Run ref, fast;
        PlanOver(b, p, false, &ref, 64 * 1024, std::max(1, benchRepeat / 2));
        PlanOver(b, p, true, &fast, 64 * 1024, std::max(1, benchRepeat * 4));
        std::printf("bench: 1.2 MB, 4 cameras, %zu records: the reference %.2f ms, with the prefilter %.3f ms (%.0f times "
                    "faster; best of several)\n",
                    fast.plan.recs.size(), ref.ms, fast.ms, fast.ms > 0 ? ref.ms / fast.ms : 0.0);
        {
            // The prefilter's own parts over the whole buffer.
            std::vector<uint16_t> flags(b.len / 16);
            std::vector<uint8_t> win(b.len / 16 + 8);
            double flagMs = 1e9, maskMs = 1e9;
            for (int i = 0; i < std::max(1, benchRepeat * 4); ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                BuildRowFlags(b.Data(), b.len / 16, cams.data(), cams.size(), flags.data());
                const auto t1 = std::chrono::steady_clock::now();
                BuildWindowMask(flags.data(), b.len / 16, win.data());
                const auto t2 = std::chrono::steady_clock::now();
                flagMs = std::min(flagMs, std::chrono::duration<double, std::milli>(t1 - t0).count());
                maskMs = std::min(maskMs, std::chrono::duration<double, std::milli>(t2 - t1).count());
            }
            std::printf("bench: of that, the row flags %.3f ms and the step masks %.3f ms; the rest is the exact tests on "
                        "%llu steps and the records\n",
                        flagMs, maskMs, static_cast<unsigned long long>(fast.plan.candidates));
        }
        const std::vector<EyeCamera> six = Cameras(1.977f, -0.146f, -212.4f, 18.6f, 77.3f, 6);
        const ScanParams p6 = Params(six, sources);
        Run ref6, fast6;
        PlanOver(b, p6, false, &ref6, 64 * 1024, std::max(1, benchRepeat / 2));
        PlanOver(b, p6, true, &fast6, 64 * 1024, std::max(1, benchRepeat * 4));
        std::printf("bench: 1.2 MB, 6 cameras: the reference %.2f ms, with the prefilter %.3f ms\n", ref6.ms, fast6.ms);
        Check(PlanDiff(ref.plan, fast.plan) < 0 && PlanDiff(ref6.plan, fast6.plan) < 0, "bench: the two plans are the same");
        {
            Buf big(2400 * 1024);  // the mission's
            Realistic(&big, six, 46);
            Run alone, helped;
            ScanParams h = p6;
            Crew crew(3);
            h.crew = &crew;
            PlanOver(big, p6, true, &alone, 64 * 1024, std::max(1, benchRepeat * 4));
            PlanOver(big, h, true, &helped, 64 * 1024, std::max(1, benchRepeat * 4));
            std::printf("bench: 2.4 MB, 6 cameras, %zu records, %llu candidates: alone %.3f ms (the prefilter %.3f), with 3 helpers %.3f ms (%.3f)\n",
                        helped.plan.recs.size(), static_cast<unsigned long long>(helped.plan.candidates), alone.ms, alone.plan.siftMs, helped.ms, helped.plan.siftMs);
            for (const Run* r : {&alone, &helped})
                std::printf("bench:   its last plan: fetch, prefilter and exact matches %.3f, ordered pass %.3f, where %zu inverses could be %.3f, their pass %.3f ms\n",
                            r->plan.siftMs, r->plan.pass1Ms, r->plan.inverses, r->plan.invBitsMs, r->plan.pass2Ms);
            Check(PlanDiff(alone.plan, helped.plan) < 0, "bench: the same plan with helpers");
        }
        Check(fast.ms * 4 < ref.ms, "bench: the prefilter makes the scan at least 4 times faster");
    }

    std::printf(g_failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
