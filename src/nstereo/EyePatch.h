#pragma once

// Native stereo step 3 (docs/NATIVE-STEREO-RESEARCH.md 8g): the right eye's view constants, made from the
// left eye's by shifting the camera `s` metres along its own right axis. Pure (no Windows or D3D code):
// tests/nstereo_patch_selftest.cpp.
//
// What the game's constant buffers hold (run10's view-constant search, the garage and a mission [live]):
// matrices in COLUMN-vector form, 16 floats row by row: the view V with row 0 = (R, -R.P), row 1 = (U, -U.P),
// row 2 = (F, -F.P), row 3 = (0, 0, 0, 1) (R, U, F, P: the camera's right, up, forward, position, the
// CSCamera world matrix's rows); projections with row 3 = (0, 0, 1, 0); and their products.
//
// The rule, for any matrix M = K V (a view-projection, a texture projection times the view, V itself): moving
// the camera by s R changes only V's translation column, by -s in row 0, so
//     M' = M - s K[:,0] e3^T,  and K[i][0] = dot(M row i's xyz, R)  (V's rotation is orthonormal),
// i.e. each row's w loses s * dot(its xyz, R). Recognised by:
//   - V: rows 0 and 2's xyz are R and F, row 3 is (0, 0, 0, 1);
//   - K V with a perspective K: row 3 = V's row 2 = (F, -F.P) (a projection copies view z into w), AND
//     K = M V^-1 shaped like a projection (PerspectiveTimesView): clip x from view x and z, clip y from view
//     y and z, depth from z alone. Run41: without that, a row of other data followed by a three-row view
//     ([x; R|tx; U|ty; F|tz]) passed for a view-projection, and the patch wrote into the row before the view;
//   - the camera's world (V's inverse): rows (R.x U.x F.x P.x), ..., or its transpose (CSCamera's own
//     layout, rows R, U, F, P): P becomes P + s R;
//   - each of those also stored transposed (HLSL column-major packing);
//   - inverses of the view-projections found (InverseOf, Sherman-Morrison is not needed: the new one is
//     inverted directly).
// A bare camera position (a float3 at a 16-byte boundary equal to P) moves by s R as well.

#include <cmath>
#include <cstdint>
#include <cstring>

namespace rv::nstereo {

struct EyeCamera {
    float r[3], u[3], f[3], p[3];  // right, up, forward, position (CSCamera world rows)
    float t[3];                    // -R.P, -U.P, -F.P: V's translation column
};

inline EyeCamera MakeEyeCamera(const float w[16]) {
    EyeCamera c;
    for (int i = 0; i < 3; ++i) {
        c.r[i] = w[i];
        c.u[i] = w[4 + i];
        c.f[i] = w[8 + i];
        c.p[i] = w[12 + i];
    }
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    c.t[0] = -dot(c.r, c.p);
    c.t[1] = -dot(c.u, c.p);
    c.t[2] = -dot(c.f, c.p);
    return c;
}

enum PatchKind : uint8_t {
    kNone = 0,
    kView,          // V (or its transpose)
    kViewProj,      // K V with a perspective K (or transposed)
    kWorld,         // V^-1 (or transposed: CSCamera's layout)
    kInvViewProj,   // the inverse of a view-projection found in the same frame
    kPosition,      // a bare camera position
    kView3,         // V as three rows (a float3x4: rows R|tx, U|ty, F|tz; the 4th row is other data)
    kWorld3,        // V^-1 as three rows (rows R.x U.x F.x P.x ...; the 4th row is other data)
    kPatchKinds,
};

inline const char* PatchKindName(uint8_t k) {
    switch (k) {
        case kView: return "view";
        case kViewProj: return "view-proj";
        case kWorld: return "camera world";
        case kInvViewProj: return "inverse view-proj";
        case kPosition: return "position";
        case kView3: return "view (3 rows)";
        case kWorld3: return "camera world (3 rows)";
    }
    return "none";
}

inline bool Close(float a, float b, float rel) { return std::fabs(a - b) <= rel * (1.0f + std::fabs(b)); }
inline bool Close3(const float* a, const float* b, float rel) {
    return Close(a[0], b[0], rel) && Close(a[1], b[1], rel) && Close(a[2], b[2], rel);
}
// Three floats `stride` apart.
inline bool Close3s(const float* a, int stride, const float* b, float rel) {
    return Close(a[0], b[0], rel) && Close(a[stride], b[1], rel) && Close(a[2 * stride], b[2], rel);
}

inline void Transpose(float m[16]) {
    for (int i = 0; i < 4; ++i)
        for (int j = i + 1; j < 4; ++j) {
            const float x = m[i * 4 + j];
            m[i * 4 + j] = m[j * 4 + i];
            m[j * 4 + i] = x;
        }
}

// M (column-vector form, rows as stored) = K V: each row's w -= s * dot(xyz, R).
inline void ShiftKV(float m[16], const EyeCamera& c, float s) {
    for (int i = 0; i < 4; ++i) {
        float* row = m + i * 4;
        row[3] -= s * (row[0] * c.r[0] + row[1] * c.r[1] + row[2] * c.r[2]);
    }
}

// The inverse view-projection, by its structure (column-vector form). With a reversed-Z projection whose depth
// row is (0, 0, A, B) (infinite far: A = 0, B = near, run10/run21; run41's AC test: near 1, far 10000, so
// A = n/(n-f) = -1e-4 and B = 1.0001), VP^-1 = V^-1 P^-1 has row 3 = (0, 0, 1/B, -A/B), column 0 along R,
// column 1 along U, column 2 = P / B, and column 3 = F (less the jitter's small R and U parts) + P * (-A/B).
// The jitter only enters column 3, so this holds for the jittered and the unjittered inverse alike. `t`: stored
// transposed.
inline bool InvViewProjOf(const float m[16], const EyeCamera& c, bool t) {
    auto at = [&](int r, int col) { return t ? m[col * 4 + r] : m[r * 4 + col]; };
    const float w = at(3, 2), w3 = at(3, 3);
    if (!(w > 1e-4f) || at(3, 0) != 0 || at(3, 1) != 0) return false;
    // Row 3's last: -A/B. As a share of 1/B it is n/(f-n): 0 (infinite far) up to 0.5 (a far plane 3x the near).
    if (!(w3 >= 0) || w3 > 0.5f * w) return false;
    // Column 2 / w = P.
    for (int i = 0; i < 3; ++i)
        if (!Close(at(i, 2) / w, c.p[i], 1e-4f)) return false;
    // Columns 0 and 1 along R and U.
    auto along = [&](int col, const float* axis) {
        const float x = at(0, col), y = at(1, col), z = at(2, col);
        const float len = std::sqrt(x * x + y * y + z * z);
        if (!(len > 1e-6f)) return false;
        return std::fabs((x * axis[0] + y * axis[1] + z * axis[2]) / len - 1.0f) < 1e-4f;
    };
    if (!(along(0, c.r) && along(1, c.u))) return false;
    // Column 3 less P's share = F minus the jitter's small R and U parts (run23: the shape alone over-matched):
    // its F part is 1.
    const float c3[3] = {at(0, 3) - w3 * c.p[0], at(1, 3) - w3 * c.p[1], at(2, 3) - w3 * c.p[2]};
    const float fpart = c3[0] * c.f[0] + c3[1] * c.f[1] + c3[2] * c.f[2];
    if (std::fabs(fpart - 1.0f) > 1e-3f) return false;
    if (std::sqrt(c3[0] * c3[0] + c3[1] * c3[1] + c3[2] * c3[2]) > 1.01f) return false;
    // Columns 0 and 1: 1/P00 and 1/P11 of a sane lens.
    auto len = [&](int col) { return std::sqrt(at(0, col) * at(0, col) + at(1, col) * at(1, col) + at(2, col) * at(2, col)); };
    return len(0) > 0.02f && len(0) < 50.0f && len(1) > 0.02f && len(1) < 50.0f;
}

// Every value of a patched matrix finite and within sane bounds (never write garbage into the GPU's inputs).
inline bool Sane(const float* m, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(m[i]) || std::fabs(m[i]) > 1e7f) return false;
    return true;
}

// The most of each kind one frame may patch (run22/23's good seconds: about 20-30 inverse view-projections a
// frame, 100 positions); far above means the matcher is wrong for this frame: nothing of it is patched.
// The first mission (run77) has 60 to 210 views and view-projections in an ordinary frame, over 512 views or 256 inverses in every
// second one: with the caps of the AC test (512, 512, 1024, 256, 2048, 1024, 512) those frames were flat.
inline constexpr uint32_t kMostPerFrame[kPatchKinds] = {0, 8192, 8192, 8192, 8192, 32768, 16384, 8192};

// M = V^-1 K (the camera world times anything: the inverse view-projection): moving the camera by s R gives
// T(s R) M: rows 0..2 gain s R_i times row 3.
inline void ShiftWorldK(float m[16], const EyeCamera& c, float s, bool t) {
    auto at = [&](int r, int col) -> float& { return t ? m[col * 4 + r] : m[r * 4 + col]; };
    for (int col = 0; col < 4; ++col) {
        const float w = at(3, col);
        for (int i = 0; i < 3; ++i) at(i, col) += s * c.r[i] * w;
    }
}

// Whether M (column-vector form, rows as stored, its row 3 already known to be (F, tz)) is K V with K shaped
// like a projection: K = M V^-1, K[i][0] = dot(row i's xyz, R), K[i][1] = dot(row i's xyz, U). A projection (the
// main one, jittered or lens-shifted, or a texture-space one with scales and 0.5 offsets) takes clip x from view
// x and z, clip y from view y and z and depth from z: K00 and K11 are not zero, K01, K10, K20 and K21 are.
// Run41's false match, [other data; R|tx; U|ty; F|tz], has K10 = 1 and K11 = 0.
inline bool PerspectiveTimesView(const float m[16], const EyeCamera& c) {
    auto k = [&](int row, const float* axis) {
        return m[row * 4] * axis[0] + m[row * 4 + 1] * axis[1] + m[row * 4 + 2] * axis[2];
    };
    const float k00 = k(0, c.r), k01 = k(0, c.u), k10 = k(1, c.r), k11 = k(1, c.u), k20 = k(2, c.r), k21 = k(2, c.u);
    const float scale = std::fabs(k00) + std::fabs(k11);
    if (!(std::fabs(k00) > 1e-3f && std::fabs(k11) > 1e-3f && scale < 1e4f)) return false;
    const float tol = 1e-3f * scale;
    return std::fabs(k01) <= tol && std::fabs(k10) <= tol && std::fabs(k20) <= tol && std::fabs(k21) <= tol;
}

// Which camera-built matrix `m` is (the 16 floats as stored), for camera `c`. `transposed`: stored the other
// way. Tolerances: axes 1e-4, positions and translations 1e-4 relative.
inline PatchKind Classify(const float m[16], const EyeCamera& c, bool* transposed) {
    constexpr float kTol = 1e-4f;
    const float w4[4] = {c.f[0], c.f[1], c.f[2], c.t[2]};
    // K V, rows: row 3 = (F, tz).
    if (Close3(m + 12, c.f, kTol) && Close(m[15], c.t[2], kTol) && PerspectiveTimesView(m, c)) {
        *transposed = false;
        // V itself has row 3 = (0,0,0,1): not this branch.
        return kViewProj;
    }
    // K V, transposed: column 3 = (F, tz).
    if (Close3s(m + 3, 4, c.f, kTol) && Close(m[15], w4[3], kTol)) {
        float rows[16];
        std::memcpy(rows, m, sizeof(rows));
        Transpose(rows);
        if (PerspectiveTimesView(rows, c)) {
            *transposed = true;
            return kViewProj;
        }
    }
    const bool lastRow0001 = m[12] == 0 && m[13] == 0 && m[14] == 0 && m[15] == 1;
    const bool lastCol0001 = m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1;
    // V, rows: row 0 = (R, tx), row 2 = (F, tz).
    if (lastRow0001 && Close3(m, c.r, kTol) && Close3(m + 8, c.f, kTol) && Close(m[3], c.t[0], kTol) &&
        Close(m[11], c.t[2], kTol)) {
        *transposed = false;
        return kView;
    }
    // V transposed: column 0 = R, row 3 = translation.
    if (lastCol0001 && Close3s(m, 4, c.r, kTol) && Close3s(m + 2, 4, c.f, kTol) && Close3(m + 12, c.t, kTol)) {
        *transposed = true;
        return kView;
    }
    // The camera's world, CSCamera's layout: rows R, U, F, P.
    if (lastCol0001 && Close3(m, c.r, kTol) && Close3(m + 8, c.f, kTol) && Close3(m + 12, c.p, kTol)) {
        *transposed = true;
        return kWorld;
    }
    // ... and in column-vector form: column 0 = R, column 3 = P.
    if (lastRow0001 && Close3s(m, 4, c.r, kTol) && Close3s(m + 2, 4, c.f, kTol) && Close3s(m + 3, 4, c.p, kTol)) {
        *transposed = false;
        return kWorld;
    }
    // The inverse view-projection (either way round), by its structure.
    if (InvViewProjOf(m, c, false)) {
        *transposed = false;
        return kInvViewProj;
    }
    if (InvViewProjOf(m, c, true)) {
        *transposed = true;
        return kInvViewProj;
    }
    // Three-row forms (float3x4), whatever follows them.
    if (Close3(m, c.r, kTol) && Close3(m + 8, c.f, kTol) && Close(m[3], c.t[0], kTol) && Close(m[7], c.t[1], kTol) &&
        Close(m[11], c.t[2], kTol)) {
        *transposed = false;
        return kView3;
    }
    if (Close3s(m, 4, c.r, kTol) && Close3s(m + 2, 4, c.f, kTol) && Close3s(m + 3, 4, c.p, kTol)) {
        *transposed = false;
        return kWorld3;
    }
    return kNone;
}

// The same matrix for the camera moved by s R. `kind`/`transposed` from Classify.
inline void Patch(float m[16], PatchKind kind, bool transposed, const EyeCamera& c, float s) {
    if (kind == kView || kind == kViewProj) {
        if (transposed) Transpose(m);
        ShiftKV(m, c, s);
        if (transposed) Transpose(m);
    } else if (kind == kWorld) {
        if (transposed) {
            for (int i = 0; i < 3; ++i) m[12 + i] += s * c.r[i];
        } else {
            for (int i = 0; i < 3; ++i) m[i * 4 + 3] += s * c.r[i];
        }
    } else if (kind == kInvViewProj) {
        ShiftWorldK(m, c, s, transposed);
    } else if (kind == kView3) {
        m[3] -= s;  // rows 1 and 2 hold U and F, both perpendicular to R
    } else if (kind == kWorld3) {
        for (int i = 0; i < 3; ++i) m[i * 4 + 3] += s * c.r[i];
    }
}

// ---- What the constants say (run18's question: which camera and which lens were drawn) -----------------

// The main perspective projection as the game stores it: row 3 = (0, 0, 1, 0), positive scales, only small
// jitter in column 2 (the texture-space variants have 0.5 there; shadow cascades are orthographic).
inline bool MainProjection(const float m[16], float* p00, float* p11) {
    if (!(m[12] == 0 && m[13] == 0 && std::fabs(m[14] - 1.0f) < 1e-6f && m[15] == 0)) return false;
    if (m[1] != 0 || m[3] != 0 || m[4] != 0 || m[7] != 0 || m[8] != 0 || m[9] != 0) return false;
    if (!(m[0] > 0.05f && m[0] < 50.0f && m[5] > 0.05f && m[5] < 50.0f)) return false;
    if (std::fabs(m[2]) > 0.02f || std::fabs(m[6]) > 0.02f) return false;
    *p00 = m[0];
    *p11 = m[5];
    return true;
}

// A view matrix (column-vector form): rows 0-2 an orthonormal basis with a translation, row 3 (0, 0, 0, 1).
// Gives the camera's position (-R^T t) and forward (row 2). Not near the origin (|t| > 0.5).
inline bool ViewLike(const float m[16], float pos[3], float fwd[3]) {
    if (!(m[12] == 0 && m[13] == 0 && m[14] == 0 && m[15] == 1)) return false;
    auto dot = [&](int a, int b) { return m[a * 4] * m[b * 4] + m[a * 4 + 1] * m[b * 4 + 1] + m[a * 4 + 2] * m[b * 4 + 2]; };
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(dot(i, i) - 1.0f) > 1e-3f) return false;
        for (int j = i + 1; j < 3; ++j)
            if (std::fabs(dot(i, j)) > 1e-3f) return false;
    }
    const float t[3] = {m[3], m[7], m[11]};
    if (std::fabs(t[0]) + std::fabs(t[1]) + std::fabs(t[2]) < 0.5f) return false;
    for (int i = 0; i < 3; ++i) pos[i] = -(t[0] * m[i] + t[1] * m[4 + i] + t[2] * m[8 + i]);
    for (int i = 0; i < 3; ++i) fwd[i] = m[8 + i];
    return true;
}

// ---- Inverses (for the inverse view-projections) ------------------------------------------------------

// The general 4x4 inverse (cofactors); false when singular.
inline bool Invert(const float m[16], float out[16]) {
    float inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const double det = static_cast<double>(m[0]) * inv[0] + static_cast<double>(m[1]) * inv[4] +
                       static_cast<double>(m[2]) * inv[8] + static_cast<double>(m[3]) * inv[12];
    if (!(std::fabs(det) > 1e-20)) return false;
    const float k = static_cast<float>(1.0 / det);
    for (int i = 0; i < 16; ++i) out[i] = inv[i] * k;
    return true;
}

// Whether `m` equals `want` (16 floats) to `rel` of the largest element.
inline bool SameMatrix(const float m[16], const float want[16], float rel = 2e-4f) {
    float big = 0;
    for (int i = 0; i < 16; ++i) big = std::fmax(big, std::fabs(want[i]));
    const float tol = rel * (1.0f + big);
    for (int i = 0; i < 16; ++i)
        if (!(std::fabs(m[i] - want[i]) <= tol)) return false;
    return true;
}

}  // namespace rv::nstereo
