// M2 P1: the probe's matrix classification (src/probe/MatrixScan.h). Run:
//   build\bin\ns_matrix_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "probe/CameraScan.h"
#include "probe/MatrixScan.h"

using namespace rv::nsprobe;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

// A row-vector perspective: s = +1 left-handed, -1 right-handed.
Mat4 Persp(float fovY, float aspect, float n, float f, bool reversed, float s, float jx = 0, float jy = 0) {
    Mat4 m;
    const float ys = 1.0f / std::tan(fovY * 0.5f);
    m.m[0][0] = ys / aspect;
    m.m[1][1] = ys;
    m.m[2][0] = jx * s;
    m.m[2][1] = jy * s;
    m.m[2][3] = s;
    float a, b;  // depth = a + b / d
    if (reversed) {
        a = f > 0 ? -n / (f - n) : 0.0f;
        b = f > 0 ? n * f / (f - n) : n;
    } else {
        a = f > 0 ? f / (f - n) : 1.0f;
        b = f > 0 ? -n * f / (f - n) : -n;
    }
    m.m[2][2] = a * s;
    m.m[3][2] = b;
    return m;
}

// A camera world matrix (row-vector): yaw about y, then pitch about x, at `pos`.
Mat4 CameraWorld(float yaw, float pitch, Vec3 pos) {
    Mat4 ry = Identity(), rx = Identity();
    ry.m[0][0] = std::cos(yaw);
    ry.m[0][2] = -std::sin(yaw);
    ry.m[2][0] = std::sin(yaw);
    ry.m[2][2] = std::cos(yaw);
    rx.m[1][1] = std::cos(pitch);
    rx.m[1][2] = std::sin(pitch);
    rx.m[2][1] = -std::sin(pitch);
    rx.m[2][2] = std::cos(pitch);
    Mat4 m = Mul(rx, ry);
    m.m[3][0] = pos.x;
    m.m[3][1] = pos.y;
    m.m[3][2] = pos.z;
    return m;
}
}  // namespace

int main() {
    const float fov = 1.0471976f;  // 60 degrees
    {
        const Projection p = ClassifyProjection(Persp(fov, 16.0f / 9.0f, 0.1f, 0.0f, true, 1));
        Check(p.ok && p.reversedZ && !p.rightHanded && p.infiniteFar && !p.transposed,
              "reversed-Z, infinite far, LH: found");
        Check(Near(p.nearZ, 0.1f, 1e-5f) && Near(p.fovY, fov, 1e-5f) && Near(p.aspect, 16.0f / 9.0f, 1e-4f),
              "its near, FOV and aspect");
    }
    {
        const Projection p = ClassifyProjection(Persp(fov, 1.5f, 0.1f, 2000.0f, true, 1));
        Check(p.ok && p.reversedZ && !p.infiniteFar && Near(p.nearZ, 0.1f, 1e-4f) && Near(p.farZ, 2000.0f, 2.0f),
              "reversed-Z with a far plane: near 0.1, far 2000");
    }
    {
        const Projection p = ClassifyProjection(Persp(fov, 1.5f, 0.5f, 1000.0f, false, 1));
        Check(p.ok && !p.reversedZ && Near(p.nearZ, 0.5f, 1e-4f) && Near(p.farZ, 1000.0f, 1.0f),
              "standard Z (XMMatrixPerspectiveFovLH shape)");
    }
    {
        const Projection p = ClassifyProjection(Persp(fov, 1.5f, 0.5f, 1000.0f, false, -1));
        Check(p.ok && p.rightHanded && !p.reversedZ && Near(p.nearZ, 0.5f, 1e-4f), "standard Z, right-handed");
    }
    {
        const Projection p = ClassifyProjection(Persp(fov, 1.5f, 0.2f, 800.0f, true, -1));
        Check(p.ok && p.rightHanded && p.reversedZ && Near(p.nearZ, 0.2f, 1e-4f) && Near(p.farZ, 800.0f, 1.0f),
              "reversed-Z, right-handed");
    }
    {
        const Projection p = ClassifyProjection(Transpose(Persp(fov, 1.5f, 0.1f, 0.0f, true, 1)));
        Check(p.ok && p.transposed && p.reversedZ, "a transposed (column-major) projection");
    }
    {
        const float j = 0.37f * 2.0f / 1280.0f;
        const Projection p = ClassifyProjection(Persp(fov, 1.5f, 0.1f, 0.0f, true, 1, j, -j));
        Check(p.ok && Near(p.jx, j, 1e-9f) && Near(p.jy, -j, 1e-9f), "jitter terms read in NDC units");
    }
    Check(!ClassifyProjection(Identity()).ok, "identity is no projection");
    {
        Mat4 big = Persp(fov, 1.5f, 0.1f, 0.0f, true, 1);
        big.m[0][1] = 0.3f;
        Check(!ClassifyProjection(big).ok, "a sheared matrix is no projection");
    }

    // Rigid transforms and the camera.
    const Mat4 cam = CameraWorld(0.7f, -0.2f, {120.5f, 33.0f, -870.25f});
    {
        const Rigid r = ClassifyRigid(cam);
        Check(r.ok && !r.transposed && Near(r.det, 1.0f, 1e-4f), "a camera world matrix is rigid");
        Check(MaxAbsDiff(Mul(cam, RigidInverse(cam)), Identity()) < 1e-4f, "RigidInverse inverts it");
        const Rigid view = ClassifyRigid(Transpose(RigidInverse(cam)));
        Check(view.ok && view.transposed, "a transposed view matrix is rigid, flagged transposed");
        const CameraMatch m = MatchCamera(cam, view);
        Check(m.asView && m.error < 1e-3f && m.rotError < 1e-5f, "the view matches the camera as its inverse");
        const CameraMatch self = MatchCamera(cam, ClassifyRigid(cam));
        Check(!self.asView && self.error < 1e-6f, "the world matrix matches as itself");
        Mat4 scaled = cam;
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k) scaled.m[i][k] *= 2.0f;
        Check(!ClassifyRigid(scaled).ok, "a scaled matrix is not rigid");
        Check(!ClassifyRigid(Identity()).ok, "identity is not reported");
    }

    // View-projection products.
    const Mat4 view = RigidInverse(cam);
    const Mat4 proj = Persp(fov, 16.0f / 9.0f, 0.1f, 0.0f, true, 1);
    const Mat4 vp = Mul(view, proj);
    {
        const ViewProjLike v = ClassifyViewProj(vp);
        Check(v.ok && !v.transposed, "view x projection looks like a view-projection");
        const Vec3 camFwd = Row3(cam, 2);
        Check(v.ok && std::fabs(Dot(v.forward, camFwd)) > 0.9999f, "its w column is the camera's forward axis");
        Check(ClassifyViewProj(Transpose(vp)).transposed, "transposed too");
        Check(!ClassifyViewProj(proj).ok && !ClassifyViewProj(view).ok, "a bare projection or view is not one");
    }

    // A constant buffer: padding, a projection, a view, the product, an identity.
    {
        std::vector<uint8_t> cb(0x200, 0);
        const float noise[4] = {3.0f, 7.0f, 0.25f, 1.0f};
        std::memcpy(cb.data() + 0x10, noise, sizeof(noise));
        std::memcpy(cb.data() + 0x40, &proj, 64);
        const Mat4 viewT = Transpose(view);
        std::memcpy(cb.data() + 0x80, &viewT, 64);
        std::memcpy(cb.data() + 0xC0, &vp, 64);
        const Mat4 id = Identity();
        std::memcpy(cb.data() + 0x100, &id, 64);
        const auto hits = ScanBlob(cb.data(), cb.size());
        Check(hits.size() == 3, "three matrices found in the buffer");
        Check(hits.size() == 3 && hits[0].offset == 0x40 && hits[0].kind == MatKind::Projection,
              "the projection at +0x40");
        Check(hits.size() == 3 && hits[1].offset == 0x80 && hits[1].kind == MatKind::Rigid && hits[1].rigid.transposed,
              "the (transposed) view at +0x80");
        Check(hits.size() == 3 && hits[2].offset == 0xC0 && hits[2].kind == MatKind::ViewProj,
              "the view-projection at +0xC0");
        Check(ScanBlob(cb.data(), 0x30).empty() && ScanBlob(nullptr, 64).empty(), "short or no buffers: nothing");
    }

    // TAA jitter across three frames.
    {
        const uint32_t w = 1280, h = 720;
        Projection f[3];
        const float js[3][2] = {{0.25f, -0.33f}, {-0.4f, 0.1f}, {0.05f, 0.45f}};  // pixels
        for (int i = 0; i < 3; ++i)
            f[i] = ClassifyProjection(Persp(fov, 16.0f / 9.0f, 0.1f, 0.0f, true, 1, js[i][0] * 2 / w, js[i][1] * 2 / h));
        const JitterResult j = JitterTest(f, 3, w, h);
        Check(j.sameLens && j.jitters && !j.offCentre && Near(j.maxPixelsY, 0.45f, 1e-3f),
              "sub-pixel offsets that change: TAA jitter");
        Projection same[3] = {f[0], f[0], f[0]};
        const JitterResult s = JitterTest(same, 3, w, h);
        Check(!s.jitters && s.offCentre, "the same offset every frame: off-centre, no jitter");
        Projection none[3];
        for (auto& p : none) p = ClassifyProjection(proj);
        const JitterResult n = JitterTest(none, 3, w, h);
        Check(!n.jitters && !n.offCentre && n.sameLens, "no offsets: no jitter");
        Projection zoom[3] = {f[0], f[1], ClassifyProjection(Persp(1.2f, 16.0f / 9.0f, 0.1f, 0.0f, true, 1))};
        Check(!JitterTest(zoom, 3, w, h).sameLens, "a FOV change is not jitter");
        Projection wide[3];
        for (int i = 0; i < 3; ++i)
            wide[i] = ClassifyProjection(Persp(fov, 1.5f, 0.1f, 0.0f, true, 1, 0.01f * (i + 1), 0));
        Check(!JitterTest(wide, 3, w, h).jitters, "offsets of several pixels are not jitter");
    }

    std::printf("ns_matrix_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
