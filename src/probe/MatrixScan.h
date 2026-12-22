#pragma once

// M2 step P1 (docs/NATIVE-STEREO-RESEARCH.md, "What the first probe build should log"): finds 4x4
// float matrices in a constant buffer's bytes and says what they look like: a perspective projection
// (reversed-Z or not, left- or right-handed, its FOV, aspect, near, far and the sub-pixel offsets TAA
// jitters), a rigid transform (a view matrix or a camera's world matrix: orthonormal 3x3 plus a
// translation), or a view-projection product. Each matrix is tried as stored (row-vector convention,
// translation in row 3) and transposed (HLSL column-major packing). Pure (no Windows or game code):
// ns_matrix_selftest.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace rv::nsprobe {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }
inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

struct Mat4 {
    float m[4][4]{};
};

inline Mat4 LoadMat4(const void* bytes) {
    Mat4 out;
    std::memcpy(out.m, bytes, sizeof(out.m));
    return out;
}

inline Mat4 Identity() {
    Mat4 out;
    for (int i = 0; i < 4; ++i) out.m[i][i] = 1.0f;
    return out;
}

inline Mat4 Transpose(const Mat4& a) {
    Mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out.m[r][c] = a.m[c][r];
    return out;
}

// a * b (row vectors: v * a * b applies a first).
inline Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[r][k] * b.m[k][c];
            out.m[r][c] = s;
        }
    return out;
}

inline bool Finite(const Mat4& a) {
    for (const auto& row : a.m)
        for (float v : row)
            if (!std::isfinite(v)) return false;
    return true;
}

inline float MaxAbsDiff(const Mat4& a, const Mat4& b) {
    float worst = 0;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            const float d = std::fabs(a.m[r][c] - b.m[r][c]);
            if (!(d <= worst)) worst = d;  // NaN counts as the worst
        }
    return worst;
}

// The upper 3x3 only (rotation), for engines that render camera-relative (no translation).
inline float MaxAbsDiff3(const Mat4& a, const Mat4& b) {
    float worst = 0;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            const float d = std::fabs(a.m[r][c] - b.m[r][c]);
            if (!(d <= worst)) worst = d;
        }
    return worst;
}

inline bool IsIdentity(const Mat4& a, float eps = 1e-5f) { return MaxAbsDiff(a, Identity()) <= eps; }

inline bool IsZero(const Mat4& a) {
    for (const auto& row : a.m)
        for (float v : row)
            if (v != 0.0f) return false;
    return true;
}

inline Vec3 Row3(const Mat4& a, int r) { return {a.m[r][0], a.m[r][1], a.m[r][2]}; }

// ---- Rigid transforms (view matrices and camera world matrices) ---------------------------------

struct Rigid {
    bool ok = false;
    bool transposed = false;  // the stored matrix is the transpose of the row-vector form
    float det = 0;            // +1 (a rotation) or -1 (a mirrored basis)
    Mat4 rows;                // the row-vector form: rows 0-2 the axes, row 3 the translation
};

// Rows 0-2 orthonormal, column 3 = (0,0,0,1), a finite translation under 1e7.
inline bool IsRigidRows(const Mat4& a, float eps = 2e-3f) {
    if (!Finite(a)) return false;
    if (std::fabs(a.m[0][3]) > eps || std::fabs(a.m[1][3]) > eps || std::fabs(a.m[2][3]) > eps) return false;
    if (std::fabs(a.m[3][3] - 1.0f) > eps) return false;
    const Vec3 r0 = Row3(a, 0), r1 = Row3(a, 1), r2 = Row3(a, 2);
    if (std::fabs(Length(r0) - 1) > eps || std::fabs(Length(r1) - 1) > eps || std::fabs(Length(r2) - 1) > eps)
        return false;
    if (std::fabs(Dot(r0, r1)) > eps || std::fabs(Dot(r0, r2)) > eps || std::fabs(Dot(r1, r2)) > eps) return false;
    return Length(Row3(a, 3)) < 1e7f;
}

inline Rigid ClassifyRigid(const Mat4& stored) {
    Rigid out;
    if (IsIdentity(stored)) return out;
    if (IsRigidRows(stored)) {
        out.rows = stored;
    } else if (IsRigidRows(Transpose(stored))) {
        out.rows = Transpose(stored);
        out.transposed = true;
    } else {
        return out;
    }
    out.det = Dot(Cross(Row3(out.rows, 0), Row3(out.rows, 1)), Row3(out.rows, 2));
    out.ok = true;
    return out;
}

// The inverse of a rigid row-vector transform: the transposed 3x3 and -t * R^T.
inline Mat4 RigidInverse(const Mat4& a) {
    Mat4 out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.m[r][c] = a.m[c][r];
    for (int c = 0; c < 3; ++c) {
        out.m[3][c] = -(a.m[3][0] * a.m[c][0] + a.m[3][1] * a.m[c][1] + a.m[3][2] * a.m[c][2]);
    }
    out.m[3][3] = 1.0f;
    return out;
}

// ---- Perspective projections ------------------------------------------------------------------

struct Projection {
    bool ok = false;
    bool transposed = false;
    bool reversedZ = false;    // near maps to depth 1, far to 0
    bool rightHanded = false;  // w = -z_view
    bool infiniteFar = false;
    float xs = 0, ys = 0;      // the x and y scales (1/tan of the half-angles)
    float jx = 0, jy = 0;      // the z row's x and y terms: off-centre and TAA jitter, in NDC units
    float a = 0, b = 0;        // depth = a + b / distance
    float nearZ = 0, farZ = 0;
    float fovY = 0;            // radians
    float aspect = 0;          // width / height
};

// The row-vector form: row 0 (xs,0,0,0), row 1 (0,ys,0,0), row 2 (jx,jy,A,s), row 3 (0,0,B,0), s = +-1.
inline bool ProjectionRows(const Mat4& m, Projection* out) {
    if (!Finite(m)) return false;
    const float s = m.m[2][3];
    if (std::fabs(std::fabs(s) - 1.0f) > 1e-4f) return false;
    const float eps = 1e-4f;
    if (std::fabs(m.m[0][1]) > eps || std::fabs(m.m[0][2]) > eps || std::fabs(m.m[0][3]) > eps) return false;
    if (std::fabs(m.m[1][0]) > eps || std::fabs(m.m[1][2]) > eps || std::fabs(m.m[1][3]) > eps) return false;
    if (std::fabs(m.m[3][0]) > eps || std::fabs(m.m[3][1]) > eps || std::fabs(m.m[3][3]) > eps) return false;
    const float xs = m.m[0][0], ys = m.m[1][1];
    if (!(xs > 0.05f && xs < 50.0f) || !(std::fabs(ys) > 0.05f && std::fabs(ys) < 50.0f)) return false;
    const float jx = m.m[2][0] * s, jy = m.m[2][1] * s;
    if (std::fabs(jx) > 0.5f || std::fabs(jy) > 0.5f) return false;
    const float a = m.m[2][2] * s;  // depth at infinity
    const float b = m.m[3][2];
    if (b == 0.0f) return false;
    Projection p;
    p.rightHanded = s < 0;
    p.xs = xs;
    p.ys = ys;
    p.jx = jx;
    p.jy = jy;
    p.a = a;
    p.b = b;
    if (b > 0) {  // depth falls with distance: reversed-Z (near 1, far 0 at a + b/far = 0)
        p.reversedZ = true;
        if (!(a > -0.5f && a < 1e-3f)) return false;
        p.nearZ = b / (1.0f - a);
        p.infiniteFar = a > -1e-7f;
        p.farZ = p.infiniteFar ? 0.0f : -b / a;
    } else {  // depth rises with distance: near 0, far 1
        if (!(a > 0.999f && a < 2.0f)) return false;
        p.nearZ = -b / a;
        p.infiniteFar = a < 1.0f + 1e-7f;
        p.farZ = p.infiniteFar ? 0.0f : b / (1.0f - a);
    }
    if (!(p.nearZ > 1e-4f && p.nearZ < 1e4f)) return false;
    p.fovY = 2.0f * std::atan(1.0f / std::fabs(ys));
    p.aspect = std::fabs(ys) / xs;
    p.ok = true;
    *out = p;
    return true;
}

inline Projection ClassifyProjection(const Mat4& stored) {
    Projection p;
    if (ProjectionRows(stored, &p)) return p;
    if (ProjectionRows(Transpose(stored), &p)) {
        p.transposed = true;
        return p;
    }
    return Projection{};
}

// ---- View-projection products --------------------------------------------------------------------

// v * VP gives clip w = s * z_view, so column 3's first three terms are the camera's forward (or
// back) axis, unit length, while the matrix itself is neither rigid nor a bare projection.
struct ViewProjLike {
    bool ok = false;
    bool transposed = false;
    Vec3 forward;  // the w column's axis, as stored (its sign is the handedness)
};

inline bool ViewProjRows(const Mat4& m, ViewProjLike* out) {
    if (!Finite(m)) return false;
    const Vec3 w{m.m[0][3], m.m[1][3], m.m[2][3]};
    if (std::fabs(Length(w) - 1.0f) > 2e-3f) return false;
    // Exactly axis-aligned (a bare projection's (0,0,1)) is left to ClassifyProjection.
    const Vec3 c0{m.m[0][0], m.m[1][0], m.m[2][0]}, c1{m.m[0][1], m.m[1][1], m.m[2][1]};
    if (Length(c0) < 0.05f || Length(c1) < 0.05f) return false;
    // x and y in clip space are perpendicular to the forward axis.
    if (std::fabs(Dot(c0, w)) > 0.02f * Length(c0) || std::fabs(Dot(c1, w)) > 0.02f * Length(c1)) return false;
    out->forward = w;
    out->ok = true;
    return true;
}

inline ViewProjLike ClassifyViewProj(const Mat4& stored) {
    ViewProjLike v;
    if (ClassifyRigid(stored).ok || ClassifyProjection(stored).ok || IsIdentity(stored)) return v;
    if (ViewProjRows(stored, &v)) return v;
    if (ViewProjRows(Transpose(stored), &v)) {
        v.transposed = true;
        return v;
    }
    return ViewProjLike{};
}

// ---- A constant buffer, scanned --------------------------------------------------------------------

enum class MatKind { Projection, Rigid, ViewProj };

struct MatHit {
    uint32_t offset = 0;
    MatKind kind = MatKind::Rigid;
    Mat4 stored;
    Projection proj;
    Rigid rigid;
    ViewProjLike vp;
};

inline const char* KindName(MatKind k) {
    switch (k) {
        case MatKind::Projection: return "projection";
        case MatKind::Rigid: return "rigid";
        case MatKind::ViewProj: return "view-proj-like";
    }
    return "?";
}

// Every 16-byte-aligned 4x4 (HLSL packs matrices on 16-byte registers) in `size` bytes. An offset
// already inside an earlier hit's 64 bytes is skipped, so one matrix is one hit.
inline std::vector<MatHit> ScanBlob(const uint8_t* data, size_t size, size_t maxHits = 64) {
    std::vector<MatHit> hits;
    if (!data) return hits;
    size_t next = 0;
    for (size_t off = 0; off + 64 <= size && hits.size() < maxHits; off += 16) {
        if (off < next) continue;
        const Mat4 m = LoadMat4(data + off);
        if (IsZero(m) || !Finite(m) || IsIdentity(m)) continue;
        MatHit hit;
        hit.offset = static_cast<uint32_t>(off);
        hit.stored = m;
        hit.proj = ClassifyProjection(m);
        if (hit.proj.ok) {
            hit.kind = MatKind::Projection;
        } else {
            hit.rigid = ClassifyRigid(m);
            if (hit.rigid.ok) {
                hit.kind = MatKind::Rigid;
            } else {
                hit.vp = ClassifyViewProj(m);
                if (!hit.vp.ok) continue;
                hit.kind = MatKind::ViewProj;
            }
        }
        hits.push_back(hit);
        next = off + 64;
    }
    return hits;
}

// ---- TAA jitter across frames ------------------------------------------------------------------------

// The same projection slot over several frames: same scales, x/y terms that move by less than a
// pixel (2 / size in NDC) and not all equal = TAA jitter.
struct JitterResult {
    bool sameLens = false;    // xs, ys, near equal in every frame (to 1e-4 relative)
    bool jitters = false;     // the offsets change, within a pixel
    bool offCentre = false;   // the offsets are constant and non-zero (an asymmetric frustum)
    float maxPixelsX = 0;     // the largest offset seen, in pixels
    float maxPixelsY = 0;
};

inline JitterResult JitterTest(const Projection* frames, size_t count, uint32_t width, uint32_t height) {
    JitterResult r;
    if (count < 2 || !width || !height) return r;
    r.sameLens = true;
    bool varies = false, withinPixel = true;
    for (size_t i = 0; i < count; ++i) {
        const Projection& p = frames[i];
        if (!p.ok) return JitterResult{};
        const Projection& f = frames[0];
        if (std::fabs(p.xs - f.xs) > 1e-4f * f.xs || std::fabs(p.ys - f.ys) > 1e-4f * std::fabs(f.ys) ||
            std::fabs(p.nearZ - f.nearZ) > 1e-4f * f.nearZ)
            r.sameLens = false;
        if (p.jx != f.jx || p.jy != f.jy) varies = true;
        const float px = std::fabs(p.jx) * width * 0.5f, py = std::fabs(p.jy) * height * 0.5f;
        if (px > r.maxPixelsX) r.maxPixelsX = px;
        if (py > r.maxPixelsY) r.maxPixelsY = py;
        if (px > 1.0001f || py > 1.0001f) withinPixel = false;
    }
    r.jitters = r.sameLens && varies && withinPixel;
    r.offCentre = r.sameLens && !varies && (frames[0].jx != 0 || frames[0].jy != 0);
    return r;
}

}  // namespace rv::nsprobe
