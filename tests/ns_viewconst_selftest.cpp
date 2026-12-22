// Native stereo step 1: the view-constant scan (src/probe/ViewConstScan.h). A camera like run6's garage
// camera; its view, world and view-projection written into a made "upload buffer" in both storage orders;
// the scan must find each, and nothing in noise. Run: build\bin\ns_viewconst_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "probe/ViewConstScan.h"

using namespace rv::probe::viewconst;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Run6's garage camera (rows R, U, F, P), re-orthonormalised.
void Camera(float w[16]) {
    const float r[3] = {-0.490f, 0.0f, -0.872f};
    const float rl = std::sqrt(r[0] * r[0] + r[2] * r[2]);
    const float R[3] = {r[0] / rl, 0.0f, r[2] / rl};
    const float F0[3] = {0.867f, 0.108f, -0.487f};
    // F orthogonal to R, then U = F x R (right x up = forward).
    const float d = F0[0] * R[0] + F0[1] * R[1] + F0[2] * R[2];
    float F[3] = {F0[0] - d * R[0], F0[1] - d * R[1], F0[2] - d * R[2]};
    const float fl = std::sqrt(F[0] * F[0] + F[1] * F[1] + F[2] * F[2]);
    for (float& x : F) x /= fl;
    const float U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
    const float P[3] = {-17.48f, 3.31f, 12.52f};
    const float m[16] = {R[0], R[1], R[2], 0, U[0], U[1], U[2], 0, F[0], F[1], F[2], 0, P[0], P[1], P[2], 1};
    std::memcpy(w, m, sizeof(m));
}

void Mul(const float a[16], const float b[16], float out[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j];
            out[i * 4 + j] = s;
        }
}
void Transpose(const float a[16], float out[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[j * 4 + i] = a[i * 4 + j];
}
// V = W^-1 for a rigid row-vector W.
void View(const float w[16], float v[16]) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) v[i * 4 + j] = w[j * 4 + i];
    v[3] = v[7] = v[11] = 0;
    for (int j = 0; j < 3; ++j) v[12 + j] = -(w[12] * w[j * 4] + w[13] * w[j * 4 + 1] + w[14] * w[j * 4 + 2]);
    v[15] = 1;
}
// A reversed-Z, jittered LH perspective (row vectors).
void Proj(float p[16]) {
    const float ys = 1.0f / std::tan(0.785f * 0.5f), xs = ys / 1.7778f, n = 0.1f, f = 10000.0f;
    const float m[16] = {xs, 0, 0, 0, 0, ys, 0, 0, 0.0003f, -0.0002f, n / (n - f), 1, 0, 0, -f * n / (n - f), 0};
    std::memcpy(p, m, sizeof(m));
}

struct Blob {
    std::vector<float> f;
    size_t Put(const float* v, size_t n) {
        const size_t at = f.size();
        f.insert(f.end(), v, v + n);
        return at * sizeof(float);
    }
    void Noise(size_t n, unsigned seed) {
        for (size_t i = 0; i < n; ++i) {
            seed = seed * 1664525u + 1013904223u;
            f.push_back(static_cast<float>(static_cast<int>(seed >> 8) % 20001 - 10000) * 0.01f);
        }
    }
};

bool HasHit(const std::vector<Hit>& hits, size_t offset, uint8_t kind, uint8_t stride) {
    for (const Hit& h : hits)
        if (h.offset == offset && h.kind == kind && h.stride == stride) return true;
    return false;
}
}  // namespace

int main() {
    float w[16], v[16], p[16], vp[16], vT[16], vpT[16], wT[16];
    Camera(w);
    View(w, v);
    Proj(p);
    Mul(v, p, vp);
    Transpose(v, vT);
    Transpose(vp, vpT);
    Transpose(w, wT);

    std::vector<Signature> sigs;
    AddSignatures(w, 0, &sigs);
    Check(sigs.size() == 8, "four triples (position, translation, right, forward), each as a row and a column");
    const Matcher m(sigs);

    Blob b;
    b.Noise(1000, 7);
    const size_t atV = b.Put(v, 16);
    b.Noise(333, 8);
    const size_t atVT = b.Put(vT, 16);
    b.Noise(100, 9);
    const size_t atVP = b.Put(vp, 16);
    b.Noise(57, 10);
    const size_t atVPT = b.Put(vpT, 16);
    b.Noise(40, 11);
    const size_t atW = b.Put(w, 16);
    b.Noise(40, 12);
    const size_t atWT = b.Put(wT, 16);
    b.Noise(200, 13);
    std::vector<Hit> hits;
    m.Scan(b.f.data(), b.f.size(), 0x1000, &hits, 1000);

    Check(HasHit(hits, 0x1000 + atV + 12 * 4, kTranslation, 1), "V as rows: the translation row");
    Check(HasHit(hits, 0x1000 + atVT + 3 * 4, kTranslation, 4), "V transposed: the translation column (stride 4)");
    Check(HasHit(hits, 0x1000 + atVT + 0, kRight, 1), "V transposed: the right axis as a row");
    Check(HasHit(hits, 0x1000 + atV + 0, kRight, 4), "V as rows: the right axis as a column");
    Check(HasHit(hits, 0x1000 + atVP + 3 * 4, kForward, 4), "VP as rows: its w column is the forward axis (stride 4)");
    Check(HasHit(hits, 0x1000 + atVPT + 12 * 4, kForward, 1), "VP transposed: its w row is the forward axis");
    Check(HasHit(hits, 0x1000 + atW + 12 * 4, kPosition, 1), "W as rows: the position");
    Check(HasHit(hits, 0x1000 + atWT + 3 * 4, kPosition, 4), "W transposed: the position column");

    // Nothing in noise alone.
    Blob noise;
    noise.Noise(200000, 99);
    std::vector<Hit> none;
    m.Scan(noise.f.data(), noise.f.size(), 0, &none, 1000);
    Check(none.empty(), "200 000 floats of noise: no hit");

    // A frame later, the camera moved 5 cm: the old camera's signatures do not match the new place, the
    // newest's do (the history holds several frames).
    float w2[16];
    std::memcpy(w2, w, sizeof(w2));
    w2[12] += 0.05f;
    std::vector<Signature> two;
    AddSignatures(w, 1, &two);
    AddSignatures(w2, 0, &two);
    const Matcher m2(two);
    Blob moved;
    moved.Put(w2, 16);
    std::vector<Hit> h2;
    m2.Scan(moved.f.data(), moved.f.size(), 0, &h2, 100);
    bool newest = false;
    for (const Hit& h : h2)
        if (h.kind == kPosition && h.age == 0) newest = true;
    Check(newest, "the moved camera found as the newest of the history");

    // Zero-ish triples are not signatures (camera-relative constants would match everywhere).
    float origin[16];
    std::memcpy(origin, w, sizeof(origin));
    origin[12] = origin[13] = origin[14] = 0;
    std::vector<Signature> rel;
    AddSignatures(origin, 0, &rel);
    bool posSig = false;
    for (const Signature& s : rel) posSig |= s.kind == kPosition;
    Check(!posSig, "a camera at the origin gives no position signature");

    // NaN and huge values are skipped; a triple at the blob's very end is not read past it.
    std::vector<float> edge = {NAN, INFINITY, 1e30f, w[12], w[13]};
    std::vector<Hit> h3;
    m.Scan(edge.data(), edge.size(), 0, &h3, 10);
    Check(h3.empty(), "NaN, infinity, huge, and a cut-off triple: no hit, no read past the end");

    // Ranking and the CBVs over an address.
    BufferHits a, c;
    a.va = 1;
    a.Add({0x40, kPosition, 1, 3});
    c.va = 2;
    c.Add({0x80, kTranslation, 1, 0});
    c.Add({0x10, kForward, 4, 0});
    std::vector<BufferHits> list = {a, c};
    RankBuffers(&list);
    Check(list[0].va == 2 && list[0].Kinds() == 2 && list[0].firstOffset == 0x10, "more kinds rank first");
    const std::vector<Cbv> cbvs = {{0x1000, 256}, {0x1100, 256}, {0x1000, 512}};
    const CbvCover cov = CoverOf(cbvs, 0x1140);
    Check(cov.count == 2 && cov.loc == 0x1000 && cov.size == 512, "CBVs over an address: two, the last at +0x1000");
    Check(CoverOf(cbvs, 0x2000).count == 0, "no CBV over an address outside them");

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
