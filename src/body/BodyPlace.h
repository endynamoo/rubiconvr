#pragma once

// M3, the AC's eyes (docs/AC-EYES.md 1b): where the player AC is in the world, found by watching it
// move. The game's classes have no RTTI, so nothing names the AC's world transform; it is found by what
// it does. The test (run19, 2026-12-21: comparing paths failed: the best candidates moved 0.37 x as far
// as the camera, and one far look killed every candidate):
// - candidates: every 16-byte-aligned float triple in the player's objects (up to four steps from it,
//   their first 0x800 bytes), read together a few times a second, the camera read just before and just
//   after them;
// - **the chase camera keeps the AC at nearly the same place in its own frame** (behind and above it,
//   looking at it), while the AC moves through the world and the camera turns round it. So a candidate
//   qualifies when, over 8 or more looks: its position in the camera's frame (right, up, forward) stays
//   within 2 m, or a fifth of its distance, of its mean (the spread); it got 15 m or more away from
//   where it was first seen (the AC really moved: the garage's AC never does, and a value that only
//   jitters never gets far); it is in front of the camera in 70 % of the looks and, on average, where a
//   chase camera has the AC (5-40 m ahead, within 8 m up or down, 10 m aside); it is not the camera (1.5 m
//   or more away on average); it was within 30 m of the camera in 75 % of the looks; over 12 looks (3 s);
//   a camera cut (a jump over 25 m between looks: a load) forgets everything seen before it;
// - a Havok character (hknpCharacterProxy / hknpCharacterRigidBody, found by RTTI) wins when it qualifies;
// - never a splat (x = y = z, not zero: a scalar stored in all lanes, run17's garage choice);
// - ranked by the smallest spread; among those within 0.5 m of it, the lowest in the camera's frame
//   (the AC's root is at its feet, where the rest pose starts), then the nearer the player.
// Its turn, when there is one: a rigid row matrix ending at the position, else a unit yaw-only
// quaternion within 0x80 bytes of it that turned between the first and the last sample.
// Pure (no Windows or game code): body_place_selftest.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "body/BodyPose.h"
#include "camwrite/CamMath.h"

namespace rv::body {

inline constexpr uint32_t kPlaceScan = 0x800;   // bytes of each object watched
inline constexpr float kFollowRange = 30.0f;    // the chase camera stays within this of the AC
inline constexpr float kMinExtent = 15.0f;      // metres the AC must get from where it was first seen
inline constexpr float kMinSpread = 2.0f;       // the camera-frame spread allowed (or a fifth of the distance)
inline constexpr int kMinSamples = 12;          // looks (3 s at four a second: run22 chose after 8, in a load)
inline constexpr float kCutJump = 25.0f;        // the camera jumping this far between looks: a cut or a load
// Where the AC can sit in the chase camera's frame (run22's load chose a point 18 m straight below it).
inline constexpr float kChaseMinForward = 5.0f, kChaseMaxForward = 40.0f, kChaseMaxUp = 8.0f, kChaseMaxRight = 10.0f;

// A scalar stored in all three lanes (x = y = z, not all zero): not a position.
inline bool Splat(V3 v) {
    return std::fabs(v.x - v.y) < 1e-4f && std::fabs(v.y - v.z) < 1e-4f && std::fabs(v.x) > 1e-3f;
}

// How the AC's turn is stored next to its position.
enum class RotKind : uint8_t { None, Matrix, Quat };

inline const char* RotText(RotKind k) {
    switch (k) {
        case RotKind::Matrix: return "a row matrix ending at it";
        case RotKind::Quat: return "a yaw quaternion near it";
        case RotKind::None: return "none found (the eyes use the head's height only)";
    }
    return "?";
}

struct PlaceChoice {
    int obj = -1;          // index of the object (AddObject order)
    uint32_t off = 0;      // the position's offset in it
    RotKind rot = RotKind::None;
    uint32_t rotOff = 0;   // the matrix's first row, or the quaternion
    float extent = 0;      // metres it got from where it was first seen
    float meanDist = 0;    // its mean distance from the camera
    float spread = 0;      // how far its position in the camera's frame wandered (RMS, metres)
    V3 camLocal;           // its mean position in the camera's frame (right, up, forward)
    int samples = 0;
    int qualified = 0;     // how many candidates qualified
};

// A unit quaternion turning only about +Y (|x|, |z| under 0.05).
inline bool YawQuat(const uint8_t* p, Quat* out) {
    float f[4];
    std::memcpy(f, p, 16);
    for (float v : f)
        if (!std::isfinite(v)) return false;
    const float n = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2] + f[3] * f[3]);
    if (std::fabs(n - 1) > 0.01f || std::fabs(f[0]) > 0.05f || std::fabs(f[2]) > 0.05f) return false;
    *out = {f[0], f[1], f[2], f[3]};
    return true;
}

inline float QuatYawDeg(Quat q) { return YawDeg(camwrite::RotateV(q, V3{0, 0, 1})); }

class PlaceSearch {
public:
    struct Object {
        int node = -1;   // the walk's node (for its path)
        uint8_t depth = 0;
        size_t size = 0;
        std::vector<uint8_t> first, last;  // the first and the newest bytes
        bool dead = false;                 // a read failed: its candidates are gone
        bool preferred = false;            // a Havok character (proxy or rigid body): wins when it qualifies
    };

    void Reset() { *this = PlaceSearch{}; }

    // An object to watch, with its bytes now.
    void AddObject(int node, uint8_t depth, const uint8_t* bytes, size_t size, bool preferred = false) {
        Object o;
        o.node = node;
        o.depth = depth;
        o.preferred = preferred;
        o.size = size < kPlaceScan ? size : kPlaceScan;
        o.first.assign(bytes, bytes + o.size);
        o.last = o.first;
        const int index = static_cast<int>(objects_.size());
        objects_.push_back(std::move(o));
        for (size_t off = 0; off + 12 <= objects_.back().size; off += 16) {
            V3 v;
            if (!Load(objects_.back().first.data() + off, &v) || Splat(v)) continue;
            Slot s;
            s.obj = index;
            s.off = static_cast<uint32_t>(off);
            slots_.push_back(s);
        }
    }

    size_t Objects() const { return objects_.size(); }
    size_t Slots() const { return slots_.size(); }
    const Object& ObjectAt(int i) const { return objects_[i]; }

    // One look: the camera (its pose at the time of the reads) and each object's bytes now (null: could
    // not be read).
    void Sample(const camwrite::CamPose& cam, const std::vector<const uint8_t*>& bytes) {
        // A camera cut (a load, a scene, a respawn): everything seen so far is forgotten.
        if (haveCam_ && camwrite::Len(cam.pos - lastCam_) > kCutJump) {
            for (Slot& s : slots_) {
                const bool dead = s.dead;
                const int obj = s.obj;
                const uint32_t off = s.off;
                s = Slot{};
                s.obj = obj;
                s.off = off;
                s.dead = dead;
            }
            ++cuts_;
        }
        lastCam_ = cam.pos;
        haveCam_ = true;
        for (size_t i = 0; i < objects_.size() && i < bytes.size(); ++i) {
            if (!bytes[i]) objects_[i].dead = true;
            else if (!objects_[i].dead) objects_[i].last.assign(bytes[i], bytes[i] + objects_[i].size);
        }
        for (Slot& s : slots_) {
            const Object& o = objects_[s.obj];
            if (s.dead || o.dead) {
                s.dead = true;
                continue;
            }
            V3 v;
            if (!Load(o.last.data() + s.off, &v) || Splat(v)) {
                s.dead = true;
                continue;
            }
            const V3 d = v - cam.pos;
            const float dist = camwrite::Len(d);
            if (dist > 4 * kFollowRange) {  // far away for good: something else
                s.dead = true;
                continue;
            }
            if (!s.n) s.first = v;
            s.extent = std::max(s.extent, camwrite::Len(v - s.first));
            if (dist > kFollowRange) {
                ++s.outRange;
                ++s.n;
                continue;
            }
            const V3 local{camwrite::Dot(d, cam.right), camwrite::Dot(d, cam.up), camwrite::Dot(d, cam.fwd)};
            ++s.inRange;
            s.sum[0] += local.x;
            s.sum[1] += local.y;
            s.sum[2] += local.z;
            s.sumSq[0] += static_cast<double>(local.x) * local.x;
            s.sumSq[1] += static_cast<double>(local.y) * local.y;
            s.sumSq[2] += static_cast<double>(local.z) * local.z;
            s.sumDist += dist;
            if (local.z > 0) ++s.front;
            ++s.n;
        }
        ++samples_;
    }

    int Samples() const { return samples_; }
    int Cuts() const { return cuts_; }

    // The best qualified candidate (false: none yet).
    bool Best(PlaceChoice* out) const {
        const Slot* best = nullptr;
        int qualified = 0;
        for (const Slot& s : slots_) {
            if (!Qualified(s)) continue;
            ++qualified;
            if (!best || Better(s, *best)) best = &s;
        }
        if (!best) return false;
        // Among the about-as-steady ones (within 0.5 m of the steadiest: the AC's root, its parts, the
        // ground under it), the lowest in the camera's frame: the root is at the AC's feet, where the
        // skeleton's rest pose starts.
        const float limit = Spread(*best) + 0.5f;
        for (const Slot& s : slots_) {
            if (&s == best || !Qualified(s) || Spread(s) > limit) continue;
            if (objects_[s.obj].preferred != objects_[best->obj].preferred) continue;
            const double ys = s.sum[1] / s.inRange, yb = best->sum[1] / best->inRange;
            if (ys < yb - 0.05) best = &s;
        }
        PlaceChoice c = Describe(*best);
        c.qualified = qualified;
        FindRotation(objects_[best->obj], best->off, &c);
        *out = c;
        return true;
    }

    // For the probe's log: the candidates that got 5 m or more from where they started, steadiest in the
    // camera's frame first (qualified or not).
    std::vector<PlaceChoice> Top(size_t most) const {
        std::vector<const Slot*> moved;
        for (const Slot& s : slots_)
            if (!s.dead && s.inRange > 1 && s.extent >= 5.0f) moved.push_back(&s);
        std::sort(moved.begin(), moved.end(), [](const Slot* a, const Slot* b) { return Spread(*a) < Spread(*b); });
        std::vector<PlaceChoice> out;
        for (size_t k = 0; k < most && k < moved.size(); ++k) {
            PlaceChoice c = Describe(*moved[k]);
            c.qualified = Qualified(*moved[k]) ? 1 : 0;
            out.push_back(c);
        }
        return out;
    }

private:
    struct Slot {
        int obj = -1;
        uint32_t off = 0;
        V3 first;
        float extent = 0;
        double sum[3] = {}, sumSq[3] = {};
        double sumDist = 0;
        int inRange = 0, outRange = 0, front = 0, n = 0;  // (not near/far: windows.h macros)
        bool dead = false;
    };

    // The RMS distance of its camera-frame positions from their mean.
    static float Spread(const Slot& s) {
        if (s.inRange < 2) return 1e9f;
        double var = 0;
        for (int i = 0; i < 3; ++i) {
            const double m = s.sum[i] / s.inRange;
            var += std::max(0.0, s.sumSq[i] / s.inRange - m * m);
        }
        return static_cast<float>(std::sqrt(var));
    }

    PlaceChoice Describe(const Slot& s) const {
        PlaceChoice c;
        c.obj = s.obj;
        c.off = s.off;
        c.extent = s.extent;
        c.meanDist = s.inRange ? static_cast<float>(s.sumDist / s.inRange) : 0.0f;
        c.spread = Spread(s);
        if (s.inRange)
            c.camLocal = {static_cast<float>(s.sum[0] / s.inRange), static_cast<float>(s.sum[1] / s.inRange),
                          static_cast<float>(s.sum[2] / s.inRange)};
        c.samples = s.n;
        return c;
    }

    static bool Load(const uint8_t* p, V3* out) {
        float f[3];
        std::memcpy(f, p, 12);
        if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
        if (std::fabs(f[0]) > 1e5f || std::fabs(f[1]) > 1e5f || std::fabs(f[2]) > 1e5f) return false;
        *out = {f[0], f[1], f[2]};
        return true;
    }

    bool Qualified(const Slot& s) const {
        if (s.dead || s.n < kMinSamples || s.extent < kMinExtent) return false;
        if (s.inRange * 4 < s.n * 3) return false;              // within range in 75 % of the looks
        if (s.sumDist / s.inRange < 1.5) return false;          // the camera itself, or a copy of it
        if (s.front * 10 < s.inRange * 7) return false;         // in front of the camera
        // Where a chase camera has the AC: ahead, not far above or below, not far aside.
        const double right = s.sum[0] / s.inRange, up = s.sum[1] / s.inRange, fwd = s.sum[2] / s.inRange;
        if (fwd < kChaseMinForward || fwd > kChaseMaxForward || std::fabs(up) > kChaseMaxUp ||
            std::fabs(right) > kChaseMaxRight)
            return false;
        const float allowed = std::max(kMinSpread, 0.2f * static_cast<float>(s.sumDist / s.inRange));
        return Spread(s) <= allowed;
    }

    bool Better(const Slot& a, const Slot& b) const {
        const bool pa = objects_[a.obj].preferred, pb = objects_[b.obj].preferred;
        if (pa != pb) return pa;
        const float sa = Spread(a), sb = Spread(b);
        if (std::fabs(sa - sb) > 0.1f) return sa < sb;
        const Object &oa = objects_[a.obj], &ob = objects_[b.obj];
        if (oa.depth != ob.depth) return oa.depth < ob.depth;
        if (a.obj != b.obj) return a.obj < b.obj;
        return a.off < b.off;
    }

    // A rigid row matrix whose translation row is the position; else a yaw quaternion near it that
    // turned between the first and the last look.
    static void FindRotation(const Object& o, uint32_t posOff, PlaceChoice* c) {
        if (posOff >= 0x30 && posOff + 16 <= o.size) {
            Xf x;
            V3 pos;
            if (LoadRigid(o.last.data() + posOff - 0x30, &x) && Load(o.last.data() + posOff, &pos) &&
                camwrite::Len(x.t - pos) < 1e-3f) {
                c->rot = RotKind::Matrix;
                c->rotOff = posOff - 0x30;
                return;
            }
        }
        uint32_t bestOff = 0, bestGap = 0xFFFFFFFF;
        const uint32_t lo = posOff > 0x80 ? posOff - 0x80 : 0;
        for (uint32_t off = lo; off + 16 <= o.size && off <= posOff + 0x80; off += 4) {
            if (off + 16 > posOff && off < posOff + 12) continue;  // overlaps the position
            Quat a, b;
            if (!YawQuat(o.first.data() + off, &a) || !YawQuat(o.last.data() + off, &b)) continue;
            if (std::fabs(YawDiffDeg(QuatYawDeg(a), QuatYawDeg(b))) < 5.0f) continue;  // never turned
            const uint32_t gap = off > posOff ? off - posOff : posOff - off;
            if (gap < bestGap) {
                bestGap = gap;
                bestOff = off;
            }
        }
        if (bestGap != 0xFFFFFFFF) {
            c->rot = RotKind::Quat;
            c->rotOff = bestOff;
        }
    }

    std::vector<Object> objects_;
    std::vector<Slot> slots_;
    V3 lastCam_;
    bool haveCam_ = false;
    int cuts_ = 0;
    int samples_ = 0;
};

// ---- The placement, read every frame ----------------------------------------------------------------

struct Placement {
    V3 pos;
    bool hasRot = false;
    Xf rot;  // rotation rows (t unused)
};

// From the object's bytes at the chosen offsets.
inline bool ReadPlacementBytes(const uint8_t* obj, size_t size, uint32_t posOff, RotKind rot, uint32_t rotOff,
                               Placement* out) {
    if (posOff + 12 > size) return false;
    float f[3];
    std::memcpy(f, obj + posOff, 12);
    if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
    if (Splat({f[0], f[1], f[2]})) return false;
    Placement p;
    p.pos = {f[0], f[1], f[2]};
    if (rot == RotKind::Matrix && rotOff + 64 <= size) {
        Xf x;
        if (LoadMat4Xf(obj + rotOff, &x)) {
            p.hasRot = true;
            p.rot = x;
        }
    } else if (rot == RotKind::Quat && rotOff + 16 <= size) {
        Quat q;
        if (YawQuat(obj + rotOff, &q)) {
            p.hasRot = true;
            p.rot = FromQs({{}, q, {1, 1, 1}});
        }
    }
    p.rot.t = {};
    *out = p;
    return true;
}

// A model-space point in the world: turned by the placement when it has a turn; without one, only
// the point's height is kept (an AC's head is almost straight above its origin).
inline V3 PlaceModelPoint(const Placement& p, V3 model) {
    if (p.hasRot) return p.pos + ApplyDir(p.rot, model);
    return p.pos + V3{0, model.y, 0};
}

}  // namespace rv::body
