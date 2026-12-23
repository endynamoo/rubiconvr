// Native stereo steps 2 and 3: the replay's plan (src/nstereo/ReplayPlan.h) and the right eye's view
// constants (src/nstereo/EyePatch.h), checked on matrices made like run10's (column-vector form).
// Run: build\bin\nstereo_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <vector>

#include "nstereo/EyeDiff.h"
#include "nstereo/EyePatch.h"
#include "nstereo/PngWrite.h"
#include "nstereo/ReplayPlan.h"

using namespace rv::nstereo;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Run10's garage camera (CSCamera world rows R, U, F, P), re-orthonormalised.
void World(float w[16], float px = -17.4755f) {
    float R[3] = {-0.48972f, 0.0f, -0.87188f};
    float l = std::sqrt(R[0] * R[0] + R[2] * R[2]);
    R[0] /= l;
    R[2] /= l;
    float F[3] = {0.86681f, 0.10776f, -0.48686f};
    const float d = F[0] * R[0] + F[1] * R[1] + F[2] * R[2];
    for (int i = 0; i < 3; ++i) F[i] -= d * R[i];
    l = std::sqrt(F[0] * F[0] + F[1] * F[1] + F[2] * F[2]);
    for (float& x : F) x /= l;
    const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
    const float m[16] = {R[0], R[1], R[2], 0, U[0], U[1], U[2], 0, F[0], F[1], F[2], 0, px, 3.3075f, 12.5248f, 1};
    std::memcpy(w, m, sizeof(m));
}
// Column-vector V from a world.
void ViewOf(const EyeCamera& c, float v[16]) {
    const float m[16] = {c.r[0], c.r[1], c.r[2], c.t[0], c.u[0], c.u[1], c.u[2], c.t[1],
                         c.f[0], c.f[1], c.f[2], c.t[2], 0, 0, 0, 1};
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
// Run10's projection at +0x4100: 2.256 / 4.011, jitter in column 2, reversed-Z infinite far (near 0.1).
void Proj(float p[16]) {
    const float m[16] = {2.25606f, 0, -0.0002f, 0, 0, 4.01078f, -0.00023f, 0, 0, 0, 0, 0.1f, 0, 0, 1, 0};
    std::memcpy(p, m, sizeof(m));
}
// Where the matrix puts a world point (x, y, z) in clip space.
void Apply(const float m[16], const float x[3], float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = m[i * 4] * x[0] + m[i * 4 + 1] * x[1] + m[i * 4 + 2] * x[2] + m[i * 4 + 3];
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }
bool Same(const float a[16], const float b[16], float eps) {
    for (int i = 0; i < 16; ++i)
        if (!Near(a[i], b[i], eps)) return false;
    return true;
}
}  // namespace

int main() {
    constexpr float s = 0.0598f;  // run8's IPD
    float w[16], wR[16];
    World(w);
    std::memcpy(wR, w, sizeof(wR));
    for (int i = 0; i < 3; ++i) wR[12 + i] += s * w[i];  // the right eye: s along R
    const EyeCamera left = MakeEyeCamera(w), right = MakeEyeCamera(wR);
    float vL[16], vR[16], p[16], vpL[16], vpR[16];
    ViewOf(left, vL);
    ViewOf(right, vR);
    Proj(p);
    Mul(p, vL, vpL);
    Mul(p, vR, vpR);

    bool tr = true;
    {
        float m[16];
        std::memcpy(m, vL, sizeof(m));
        Check(Classify(m, left, &tr) == kView && !tr, "the view (rows: R|tx, U|ty, F|tz, 0001), as in run10");
        Patch(m, kView, tr, left, s);
        Check(Same(m, vR, 1e-5f), "the view patched = the right eye's view");
        std::memcpy(m, vL, sizeof(m));
        Transpose(m);
        Check(Classify(m, left, &tr) == kView && tr, "the view stored transposed");
        Patch(m, kView, tr, left, s);
        Transpose(m);
        Check(Same(m, vR, 1e-5f), "transposed, patched = the right eye's view");
    }
    {
        float m[16];
        std::memcpy(m, vpL, sizeof(m));
        Check(Classify(m, left, &tr) == kViewProj && !tr, "the view-projection (row 3 = F|tz)");
        Patch(m, kViewProj, tr, left, s);
        Check(Same(m, vpR, 2e-5f), "the view-projection patched = the right eye's, jitter and all");
        std::memcpy(m, vpL, sizeof(m));
        Transpose(m);
        Check(Classify(m, left, &tr) == kViewProj && tr, "the view-projection transposed");
        Patch(m, kViewProj, tr, left, s);
        Transpose(m);
        Check(Same(m, vpR, 2e-5f), "transposed, patched = the right eye's");
        // A point 5 m ahead: the right eye sees it shifted left in clip x by about s * P00 / 5.
        const float ahead[3] = {w[12] + 5 * w[8], w[13] + 5 * w[9], w[14] + 5 * w[10]};
        float cl[4], cr[4];
        Apply(vpL, ahead, cl);
        Apply(m, ahead, cr);
        Check(Near(cr[0] / cr[3] - cl[0] / cl[3], -s * 2.25606f / 5.0f, 1e-4f) && Near(cr[1] / cr[3], cl[1] / cl[3], 1e-5f),
              "a point 5 m ahead moves left by s*P00/5 in the right eye, not up or down");
    }
    {
        // A texture-space projection (run10 +0x3040: 1.128, -2.005, 0.5 offsets) times V: the same rule.
        const float pt[16] = {1.12803f, 0, 0.5f, 0, 0, -2.00539f, 0.5f, 0, 0, 0, -0.00001f, 0.1f, 0, 0, 1, 0};
        float m[16], want[16];
        Mul(pt, vL, m);
        Mul(pt, vR, want);
        Check(Classify(m, left, &tr) == kViewProj, "a texture-space projection times the view");
        Patch(m, kViewProj, tr, left, s);
        Check(Same(m, want, 2e-5f), "patched = the right eye's");
    }
    {
        float m[16];
        std::memcpy(m, w, sizeof(m));  // CSCamera's layout: rows R, U, F, P
        Check(Classify(m, left, &tr) == kWorld && tr, "the camera world, rows R U F P");
        Patch(m, kWorld, tr, left, s);
        Check(Same(m, wR, 1e-5f), "patched: P + s R");
        std::memcpy(m, w, sizeof(m));
        Transpose(m);  // column-vector world
        Check(Classify(m, left, &tr) == kWorld && !tr, "the camera world, column-vector form");
        Patch(m, kWorld, tr, left, s);
        Transpose(m);
        Check(Same(m, wR, 1e-5f), "patched: P + s R");
    }
    {
        // The inverse view-projection, matched by its structure (jittered or not), patched = the right eye's.
        float inv[16], invR[16];
        Check(Invert(vpL, inv) && Invert(vpR, invR), "inverses");
        float m[16];
        std::memcpy(m, inv, sizeof(m));
        Check(Classify(m, left, &tr) == kInvViewProj && !tr, "the inverse view-projection, by its structure");
        Patch(m, kInvViewProj, tr, left, s);
        Check(SameMatrix(m, invR, 1e-4f), "patched = the right eye's inverse view-projection");
        float unj[16], unjInv[16];
        std::memcpy(unj, vpL, sizeof(unj));
        for (int j = 0; j < 4; ++j) unj[j] -= (-0.0002f) * unj[12 + j];  // jitter out of row 0
        Check(Invert(unj, unjInv) && Classify(unjInv, left, &tr) == kInvViewProj, "the unjittered inverse too");
        float wrong[16];
        std::memcpy(wrong, inv, sizeof(wrong));
        wrong[3] += 0.5f;  // column 3 no longer the forward axis
        Check(Classify(wrong, left, &tr) != kInvViewProj, "the same shape with another column 3: not ours (run23)");
        const float nan3[3] = {NAN, 1, 2};
        Check(!Sane(nan3, 3) && Sane(inv, 16), "a patched value must be finite and sane");
        Check(kMostPerFrame[kInvViewProj] >= 2048, "the per-frame cap of inverses holds a mission's frame many times over (run77: over 256)");
        std::memcpy(m, inv, sizeof(m));
        Transpose(m);
        Check(Classify(m, left, &tr) == kInvViewProj && tr, "and transposed");
        // Three-row forms with other data after them.
        float v3[16];
        std::memcpy(v3, vL, sizeof(v3));
        v3[12] = 7.0f;
        v3[13] = -3.0f;
        v3[15] = 2.0f;
        Check(Classify(v3, left, &tr) == kView3, "a view as three rows (float3x4) followed by other data");
        Patch(v3, kView3, tr, left, s);
        Check(Near(v3[3], vR[3], 1e-5f) && v3[12] == 7.0f && v3[15] == 2.0f, "patched: tx, the other data untouched");
        float w3[16];
        std::memcpy(w3, w, sizeof(w3));
        Transpose(w3);
        w3[12] = 5.0f;
        w3[15] = 9.0f;
        Check(Classify(w3, left, &tr) == kWorld3, "a camera world as three rows");
        Patch(w3, kWorld3, tr, left, s);
        Check(Near(w3[3], wR[12], 1e-5f) && Near(w3[11], wR[14], 1e-5f) && w3[15] == 9.0f, "patched: P + s R");
    }
    {
        float inv[16], invR[16], back[16], id[16];
        Check(Invert(vpL, inv) && Invert(vpR, invR), "the view-projections invert");
        Mul(inv, vpL, back);
        const float eye[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        Check(Same(back, eye, 1e-4f), "inverse x matrix = identity");
        Check(SameMatrix(inv, inv) && !SameMatrix(invR, inv), "SameMatrix tells the two eyes' inverses apart");
        std::memcpy(id, eye, sizeof(id));
        Check(Classify(id, left, &tr) == kNone, "the identity is no camera matrix");
        float other[16];
        World(other, 5.0f);
        Check(Classify(other, left, &tr) == kNone, "another camera's world is not this one's");
        const float zero[16] = {};
        Check(Classify(zero, left, &tr) == kNone, "zeros: none");
    }

    // Run41 (2026-12-22, the AC test): the main view block holds the view as THREE rows (a float3x4) with other
    // data in the row before it. A 4x4 window one row early is [that row; R|tx; U|ty; F|tz]: its last row is
    // (F, tz) like a view-projection's, and the old test took it for one. The patch then wrote into the row
    // before the view: a texel-size vector (the streaks) or the inverse projection's last row (dark lighting
    // beyond a few metres). The numbers are run41's dumps (09:03:14 and 09:01:53).
    {
        // The camera of the 09:03:14 dump, re-orthonormalised.
        float R[3] = {-0.91768f, -0.00039f, -0.39732f}, F[3] = {0.39301f, 0.14590f, -0.90789f};
        float l = std::sqrt(R[0] * R[0] + R[1] * R[1] + R[2] * R[2]);
        for (float& x : R) x /= l;
        const float d = F[0] * R[0] + F[1] * R[1] + F[2] * R[2];
        for (int i = 0; i < 3; ++i) F[i] -= d * R[i];
        l = std::sqrt(F[0] * F[0] + F[1] * F[1] + F[2] * F[2]);
        for (float& x : F) x /= l;
        const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
        const float w41[16] = {R[0], R[1], R[2], 0, U[0], U[1], U[2], 0, F[0], F[1], F[2], 0,
                               59.20828f, 16.04414f, -214.28137f, 1};
        const EyeCamera cam = MakeEyeCamera(w41);
        float v[16];
        ViewOf(cam, v);
        // The block: [1 1 1/960 1/540] (a quarter-size target's texel), the view's three rows, [3840 2160 1/w 1/h].
        float block[20] = {1.0f, 1.0f, 0.00104f, 0.00185f};
        std::memcpy(block + 4, v, 12 * sizeof(float));
        const float screen[4] = {3840.0f, 2160.0f, 0.00026f, 0.00046f};
        std::memcpy(block + 16, screen, sizeof(screen));
        bool t = false;
        Check(Classify(block, cam, &t) != kViewProj,
              "run41: a row of other data and a three-row view are NOT a view-projection (texel size before the view)");
        Check(Classify(block, cam, &t) == kNone, "that window is nothing: the scan moves on one row");
        Check(Classify(block + 4, cam, &t) == kView3, "the next window is the three-row view");
        float patched[20];
        std::memcpy(patched, block, sizeof(patched));
        Patch(patched + 4, kView3, t, cam, s);
        Check(std::memcmp(patched, block, 4 * sizeof(float)) == 0 && std::memcmp(patched + 16, block + 16, 16) == 0,
              "patched: the rows around the view are untouched (the texel size stays 1/540)");
        Check(Near(patched[7], block[7] - s, 1e-5f) && patched[11] == block[11] && patched[15] == block[15],
              "and the view's x-translation moved by the eye distance only");
        // The other layout (09:01:53): the inverse projection ends in (0, 0, 1/B, -A/B) right before the view.
        float block2[16] = {-0.0f, -0.0f, 1.0f, 0.0001f};
        std::memcpy(block2 + 4, v, 12 * sizeof(float));
        Check(Classify(block2, cam, &t) == kNone,
              "run41: the inverse projection's last row and a three-row view are NOT a view-projection");
        // Transposed the same: a column of other data, then the view's three rows as columns.
        float tb[16];
        std::memcpy(tb, block, sizeof(tb));
        Transpose(tb);
        Check(Classify(tb, cam, &t) != kViewProj, "nor stored the other way round");
        // The real ones still match: run41's lens (near 1, far 10000: a FINITE far plane).
        const float p41[16] = {0.62633f, 0, 0, 0, 0, 1.11348f, 0.00015f, 0, 0, 0, -0.00010001f, 1.00010001f, 0, 0, 1, 0};
        float wr[16], vr[16], vp[16], vpr[16], inv[16], invr[16];
        std::memcpy(wr, w41, sizeof(wr));
        for (int i = 0; i < 3; ++i) wr[12 + i] += s * w41[i];
        ViewOf(MakeEyeCamera(wr), vr);
        Mul(p41, v, vp);
        Mul(p41, vr, vpr);
        Check(Classify(vp, cam, &t) == kViewProj && !t, "run41's real view-projection is still one");
        // The inverse with a finite far plane: row 3 = (0, 0, 1/B, -A/B), column 3 = F + P * (-A/B). Built in
        // doubles (V^-1 P^-1) as the game's own would be exact to a float.
        auto invOf = [&](const float world[16], float out[16]) {
            const double p00 = p41[0], p11 = p41[5], jy = p41[6], A = p41[10], B = p41[11];
            const double pi[16] = {1 / p00, 0, 0, 0, 0, 1 / p11, 0, -jy / p11, 0, 0, 0, 1, 0, 0, 1 / B, -A / B};
            double vi[16];  // column-vector camera world: columns R, U, F, P
            for (int i = 0; i < 3; ++i) {
                vi[i * 4 + 0] = world[i];
                vi[i * 4 + 1] = world[4 + i];
                vi[i * 4 + 2] = world[8 + i];
                vi[i * 4 + 3] = world[12 + i];
            }
            vi[12] = vi[13] = vi[14] = 0;
            vi[15] = 1;
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j) {
                    double a = 0;
                    for (int k = 0; k < 4; ++k) a += vi[i * 4 + k] * pi[k * 4 + j];
                    out[i * 4 + j] = static_cast<float>(a);
                }
        };
        invOf(w41, inv);
        invOf(wr, invr);
        float one[16];
        Mul(vp, inv, one);
        const float eye[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        Check(Same(one, eye, 2e-3f), "the finite-far inverse made here is the view-projection's inverse");
        Check(Classify(inv, cam, &t) == kInvViewProj && !t, "run41: the inverse view-projection with a FINITE far plane");
        Patch(inv, kInvViewProj, t, cam, s);
        Check(SameMatrix(inv, invr, 1e-5f), "patched = the right eye's inverse");
        invOf(w41, inv);
        Transpose(inv);
        Check(Classify(inv, cam, &t) == kInvViewProj && t, "and transposed");
        invOf(w41, inv);
        inv[15] = 0.9f;  // a w far from -A/B's range: not a projection's inverse
        Check(Classify(inv, cam, &t) != kInvViewProj, "a last row that no depth range gives: not ours");
    }

    {
        float p00 = 0, p11 = 0, pos[3], fwd[3];
        Check(MainProjection(p, &p00, &p11) && Near(p00, 2.25606f, 1e-6f) && Near(p11, 4.01078f, 1e-6f),
              "run10's main projection is read: 2.256 x 4.011");
        const float tex[16] = {1.12803f, 0, 0.5f, 0, 0, -2.00539f, 0.5f, 0, 0, 0, -0.00001f, 0.1f, 0, 0, 1, 0};
        Check(!MainProjection(tex, &p00, &p11), "a texture-space projection is not the main one");
        Check(ViewLike(vL, pos, fwd) && Near(pos[0], w[12], 1e-3f) && Near(pos[2], w[14], 1e-3f) &&
                  Near(fwd[0], w[8], 1e-6f),
              "a view's camera position and forward read back");
        Check(!ViewLike(vpL, pos, fwd), "a view-projection is not a view");
    }

    // The replay's plan.
    {
        const std::vector<Transition> frame = {
            {1, 0xFFFFFFFFu, 0x4, 0x80},   // RT -> SRV
            {2, 0, 0x0, 0x4},              // COMMON -> RT
            {1, 0xFFFFFFFFu, 0x80, 0x4},   // back to RT
            {2, 0, 0x4, 0x800},            // RT -> COPY_SOURCE
            {3, 0xFFFFFFFFu, 0x10, 0x20},  // DSV write -> read
        };
        const std::vector<Transition> back = RestoreTransitions(frame);
        Check(back.size() == 2, "two resources end elsewhere than they began");
        Check(back.size() == 2 && back[0].resource == 2 && back[0].before == 0x800 && back[0].after == 0x0,
              "resource 2: COPY_SOURCE back to COMMON");
        Check(back.size() == 2 && back[1].resource == 3 && back[1].before == 0x20 && back[1].after == 0x10,
              "resource 3: depth read back to write");
        Check(RestoreTransitions({}).empty(), "no transitions: nothing to restore");
        // Lists left out of the right eye's replay (`hudonce`): only when the states still fit.
        using Moves = std::vector<Transition>;
        const uint32_t all = 0xFFFFFFFFu;
        const Moves there = {{1, all, 4, 128}}, andBack = {{1, all, 4, 128}, {1, all, 128, 4}}, other = {{2, all, 4, 128}}, second = {{1, all, 128, 4}},
                    both = {{1, all, 4, 128}, {2, all, 4, 128}}, none;
        auto keep = [](std::vector<const Moves*> lists, std::vector<char> out, std::vector<char> want, size_t stay) {
            return KeepStates(lists, &out) == stay && out == want;
        };
        Check(keep({&other, &andBack, &there}, {0, 1, 0}, {0, 1, 0}, 0), "left out: it puts the resource back itself");
        Check(keep({&other, &there, &other}, {0, 1, 0}, {0, 1, 0}, 0), "left out: nobody else moves the resource");
        Check(keep({&there, &second}, {1, 0}, {0, 0}, 1), "stays: the next list expects the state it leaves");
        Check(keep({&there, &second}, {1, 1}, {1, 1}, 0), "both out: nobody is left to expect it");
        Check(keep({&second, &both, &other}, {0, 1, 1}, {0, 0, 0}, 2), "one that stays holds another back");
        Check(keep({&there, nullptr, &none}, {0, 1, 1}, {0, 1, 1}, 0), "no record, or no transitions: out");
        Check(keep({}, {}, {}, 0), "no lists");
    }
    {
        const std::vector<Range> merged = MergeRanges({{0x2000, 0x100}, {0x1000, 0x800}, {0x1800, 0x100}, {0x2080, 0x100},
                                                       {0, 5}, {0x9000, 0}});
        Check(merged.size() == 2 && merged[0].va == 0x1000 && merged[0].size == 0x900 && merged[1].va == 0x2000 &&
                  merged[1].size == 0x180,
              "ranges sorted, touching and overlapping merged, empty ones dropped");
        Check(TotalBytes(merged) == 0xA80, "their bytes");
        const std::vector<Heap> heaps = {{0x1000, 0x80000000ull, 100, 32}, {0x9000, 0x90000000ull, 10, 32}};
        Check(CpuOfGpu(heaps, 0x80000000ull + 5 * 32) == 0x1000 + 5 * 32 && CpuOfGpu(heaps, 0x90000000ull) == 0x9000,
              "a GPU descriptor handle -> its CPU handle, in the right heap");
        Check(CpuOfGpu(heaps, 0x80000000ull + 100 * 32) == 0 && CpuOfGpu(heaps, 1) == 0, "outside every heap: none");
        const std::vector<Range> kinds = MergeRanges({{0x1000, 0x100, kFromRootSrv}, {0x1080, 0x100, kFromCopySrc}});
        Check(kinds.size() == 1 && kinds[0].kinds == (kFromRootSrv | kFromCopySrc), "a merged range keeps every origin");
        Check(MergeRanges({{0x1000, 5u << 20}}, 1u << 20)[0].size == (1u << 20), "a huge range cut");
    }
    {
        FenceBook book;
        Check(book.Holdable(7), "a fence no queue waits on can be held");
        book.SawWait(7);
        book.SawWait(7);
        Check(!book.Holdable(7) && book.Waited() == 1, "once a queue waits on it: never held");
        Check(std::string(ReplaySkipName(ReplaySkip::NoMirror)).find("mirror") != std::string::npos, "skip names");
        Check(PolicyFor({false, false}) == FencePolicy::Hold && PolicyFor({false, true}) == FencePolicy::Hold,
              "a fence no queue waits on is held, watched by the CPU or not");
        Check(PolicyFor({true, false}) == FencePolicy::Pass, "a fence only queues wait on passes (GPU sync frees nothing)");
        Check(PolicyFor({true, true}) == FencePolicy::Unsafe, "waited and CPU-watched: unsafe");
        Check(PolicyFor(RecentUse(10000, 9000, 9990)) == FencePolicy::Unsafe, "waited 1 s ago, read now: unsafe");
        Check(PolicyFor(RecentUse(10000, 5000, 9990)) == FencePolicy::Hold,
              "waited 5 s ago (the load), read now: held again (run15's AC test)");
        Check(PolicyFor(RecentUse(10000, 0, 0)) == FencePolicy::Hold, "never seen: held");
        Check(PolicyFor(RecentUse(10000, 9500, 1000)) == FencePolicy::Pass, "waited now, read long ago: passed");
        Check(ShadowTarget(2048, 2048, 2560, 1440) && ShadowTarget(4096, 2048, 2560, 1440), "cascades and atlases: shadow");
        Check(!ShadowTarget(1280, 720, 2560, 1440) && !ShadowTarget(640, 360, 2560, 1440) &&
                  !ShadowTarget(160, 90, 2560, 1440) && !ShadowTarget(2560, 1440, 2560, 1440),
              "the screen's size and its halves (Hi-Z, half-res depth): not shadow (run28)");
        Check(!ShadowTarget(1280, 721, 2560, 1440), "a half with rounding: not shadow");
        FrameSafety safety;
        Check(safety.Judge(8.3, false) == ReplaySkip::None, "a normal frame is replayed");
        Check(safety.Judge(8.3, true) == ReplaySkip::Unsafe, "a frame with a signal the game could see early is not");
        Check(safety.Judge(120.0, false) == ReplaySkip::Loading, "a slow frame (a load) is not");
        int skipped = 1;
        while (safety.Judge(8.3, false) == ReplaySkip::Loading) ++skipped;
        Check(skipped == kLoadingCooldown, "nor the next frames until the cool-down ends");
        Check(safety.Judge(8.3, false) == ReplaySkip::None, "then replays again");
        Check(safety.Judge(60.0, false, 150.0) == ReplaySkip::None, "while patching, a 60 ms frame is not a load");
        Check(safety.Judge(200.0, false, 150.0) == ReplaySkip::Loading, "a 200 ms one is");
    }
    {
        const uint8_t px[2 * 2 * 4] = {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0, 9, 9, 9, 0};
        const std::string png = EncodePng(2, 2, [&](uint32_t y) { return px + y * 8; });
        const uint8_t crcCheck[] = {'I', 'E', 'N', 'D'};
        Check(png.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0 && png.size() == 8 + 25 + (12 + 2 + 5 + 18 + 4) + 12,
              "a 2x2 PNG: signature, IHDR, one stored IDAT block, IEND");
        Check(Crc32(crcCheck, 4) == 0xAE426082u, "the IEND chunk's CRC is PNG's known value");
    }
    {
        // The snap's numbers: identical, darker, streaked (run41's right eye: columns 4.1x rougher, rows 0.98x).
        constexpr uint32_t W = 64, H = 48;
        std::vector<uint8_t> a(W * H * 4), b, c, d;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                const uint8_t v = static_cast<uint8_t>(40 + 2 * x + y);  // a smooth picture
                uint8_t* px = &a[(y * W + x) * 4];
                px[0] = px[1] = px[2] = v;
                px[3] = 255;
            }
        b = a;
        auto rows = [](const std::vector<uint8_t>& v) { return [&v](uint32_t y) { return v.data() + y * W * 4; }; };
        const EyeDiff same = CompareEyes(W, H, rows(a), rows(b));
        Check(same.Identical() && same.pixels == W * H && !same.Streaked() && Near(static_cast<float>(same.Brightness()), 1, 1e-6f),
              "two equal images: identical, as bright, no streaks");
        b[7 * 4 + 3] = 0;  // alpha is not looked at
        Check(CompareEyes(W, H, rows(a), rows(b)).Identical(), "alpha does not count");
        b[(5 * W + 9) * 4 + 1] = static_cast<uint8_t>(b[(5 * W + 9) * 4 + 1] + 40);
        const EyeDiff one = CompareEyes(W, H, rows(a), rows(b));
        Check(!one.Identical() && one.different == 1 && one.wayOff == 1, "one pixel off: not identical, counted");
        // Parallax: the same picture 3 pixels to the side.
        c = a;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 3; x < W; ++x) std::memcpy(&c[(y * W + x) * 4], &a[(y * W + x - 3) * 4], 4);
        const EyeDiff shifted = CompareEyes(W, H, rows(a), rows(c));
        Check(!shifted.Identical() && !shifted.Streaked(), "a sideways shift (parallax) is different but not streaked");
        // Full-height dark columns and a dimmer picture: run41's right eye.
        d = a;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t* px = &d[(y * W + x) * 4];
                const int v = (x % 7 == 3 || x % 11 == 5) ? px[0] / 4 : px[0] * 3 / 4;
                px[0] = px[1] = px[2] = static_cast<uint8_t>(v);
            }
        const EyeDiff streaks = CompareEyes(W, H, rows(a), rows(d));
        Check(streaks.Streaked() && streaks.StreakRatio() > 4.0, "full-height dark columns: streaked");
        Check(streaks.Brightness() < 0.8 && streaks.Brightness() > 0.5, "and darker: the right eye's share of the left's");
        // Dimmer only, or banded along the rows: not vertical streaks.
        std::vector<uint8_t> e = a;
        for (uint32_t y = 0; y < H; ++y)
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t* px = &e[(y * W + x) * 4];
                px[0] = px[1] = px[2] = static_cast<uint8_t>(y % 5 == 2 ? px[0] / 4 : px[0] / 2);
            }
        Check(!CompareEyes(W, H, rows(a), rows(e)).Streaked(), "dim with horizontal bands: not vertical streaks");
        Check(CompareEyes(0, 0, rows(a), rows(a)).pixels == 0 && !CompareEyes(0, 0, rows(a), rows(a)).Identical(),
              "no image: nothing compared, not 'identical'");
    }
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
