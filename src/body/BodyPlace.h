#pragma once

// M3, the AC's eyes (docs/AC-EYES.md 1b): where the player AC is in the world, found by watching it
// move. run12 (2026-12-21) showed the first build's choice was a skeleton's rest pose at the model's
// origin, and its "placement" a constant: the AC's world transform is in one of the player's own
// objects (its ~60 modules hang off PlayerIns +0x320 [live]) but the game's classes have no RTTI, so
// nothing names it. The search:
// - candidates: every 16-byte-aligned float triple in the player and the objects up to two steps from
//   it (their first 0x400 bytes), read together a few times a second;
// - kept when, over the samples: it stays within 30 m of the game camera, it is not the camera (over
//   1.5 m from it on average), it is mostly in front of the camera (the chase camera looks at the AC),
//   and it travels 15 m or more WITH the camera: the camera itself moved 15 m in those looks and the
//   candidate's moves follow the camera's (on average within a third of the camera's move, at least
//   0.75 m). World fixtures never move; other things drift away; and nothing qualifies while the camera
//   stands still or orbits a standing AC (the garage);
// - never a splat (x = y = z, not zero: a scalar stored four times, run17's garage choice);
// - ranked by how closely its moves follow the camera's (the chase camera follows the AC), then the
//   nearer the player and the smaller the offset.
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

namespace rv::body {

inline constexpr uint32_t kPlaceScan = 0x400;   // bytes of each object watched
inline constexpr float kFollowRange = 30.0f;    // the chase camera stays within this of the AC
inline constexpr float kMinTravel = 15.0f;      // metres the AC must move before a choice
inline constexpr int kMinSamples = 8;
inline constexpr int kMinCoMoves = 4;           // looks in which the camera moved (over 0.5 m)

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
    float travel = 0;      // metres it moved while watched
    float meanDist = 0;    // its mean distance from the camera
    float residual = 0;    // mean |its move - the camera's move| per look the camera moved in, metres
    float camTravel = 0;   // metres the camera moved in those looks
    int coMoves = 0;       // looks the camera moved in (no residual without them)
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
    };

    void Reset() { *this = PlaceSearch{}; }

    // An object to watch, with its bytes now.
    void AddObject(int node, uint8_t depth, const uint8_t* bytes, size_t size) {
        Object o;
        o.node = node;
        o.depth = depth;
        o.size = size < kPlaceScan ? size : kPlaceScan;
        o.first.assign(bytes, bytes + o.size);
        o.last = o.first;
        const int index = static_cast<int>(objects_.size());
        objects_.push_back(std::move(o));
        for (size_t off = 0; off + 12 <= objects_.back().size; off += 16) {
            V3 v;
            if (!Load(objects_.back().first.data() + off, &v)) continue;
            Slot s;
            s.obj = index;
            s.off = static_cast<uint32_t>(off);
            s.lastV = v;
            slots_.push_back(s);
        }
    }

    size_t Objects() const { return objects_.size(); }
    size_t Slots() const { return slots_.size(); }
    const Object& ObjectAt(int i) const { return objects_[i]; }

    // One look: the camera and each object's bytes now (null: could not be read).
    void Sample(V3 cam, V3 camFwd, const std::vector<const uint8_t*>& bytes) {
        for (size_t i = 0; i < objects_.size() && i < bytes.size(); ++i) {
            if (!bytes[i]) objects_[i].dead = true;
            else if (!objects_[i].dead) objects_[i].last.assign(bytes[i], bytes[i] + objects_[i].size);
        }
        const V3 camMove = cam - lastCam_;
        const bool camMoved = haveCam_ && camwrite::Len(camMove) > 0.5f;
        for (Slot& s : slots_) {
            const Object& o = objects_[s.obj];
            if (s.dead || o.dead) {
                s.dead = true;
                continue;
            }
            V3 v;
            if (!Load(o.last.data() + s.off, &v)) {
                s.dead = true;
                continue;
            }
            const float d = camwrite::Len(v - cam);
            if (d > kFollowRange) {
                s.dead = true;
                continue;
            }
            if (Splat(v)) {
                s.dead = true;
                continue;
            }
            if (s.n > 0) {
                s.travel += camwrite::Len(v - s.lastV);
                if (camMoved) {
                    s.residual += camwrite::Len((v - s.lastV) - camMove);
                    s.camTravel += camwrite::Len(camMove);
                    ++s.residualN;
                }
            }
            s.sumDist += d;
            if (camwrite::Dot(v - cam, camFwd) > 0) ++s.front;
            ++s.n;
            s.lastV = v;
        }
        lastCam_ = cam;
        haveCam_ = true;
        ++samples_;
    }

    int Samples() const { return samples_; }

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
        PlaceChoice c;
        c.obj = best->obj;
        c.off = best->off;
        c.travel = best->travel;
        c.meanDist = static_cast<float>(best->sumDist / best->n);
        c.residual = best->residualN ? static_cast<float>(best->residual / best->residualN) : 0.0f;
        c.camTravel = static_cast<float>(best->camTravel);
        c.coMoves = best->residualN;
        c.samples = best->n;
        c.qualified = qualified;
        FindRotation(objects_[best->obj], best->off, &c);
        *out = c;
        return true;
    }

    // The most travelled candidates, for the probe's log (qualified or not, alive).
    std::vector<PlaceChoice> Top(size_t most) const {
        std::vector<const Slot*> alive;
        for (const Slot& s : slots_)
            if (!s.dead && s.n > 0) alive.push_back(&s);
        std::vector<PlaceChoice> out;
        for (size_t k = 0; k < most && !alive.empty(); ++k) {
            size_t bi = 0;
            for (size_t i = 1; i < alive.size(); ++i)
                if (alive[i]->travel > alive[bi]->travel) bi = i;
            const Slot& s = *alive[bi];
            PlaceChoice c;
            c.obj = s.obj;
            c.off = s.off;
            c.travel = s.travel;
            c.meanDist = static_cast<float>(s.sumDist / s.n);
            c.residual = s.residualN ? static_cast<float>(s.residual / s.residualN) : 0.0f;
            c.camTravel = static_cast<float>(s.camTravel);
            c.coMoves = s.residualN;
            c.samples = s.n;
            c.qualified = Qualified(s) ? 1 : 0;
            out.push_back(c);
            alive.erase(alive.begin() + static_cast<std::ptrdiff_t>(bi));
        }
        return out;
    }

private:
    struct Slot {
        int obj = -1;
        uint32_t off = 0;
        V3 lastV;
        float travel = 0;
        double sumDist = 0;
        double residual = 0;
        double camTravel = 0;
        int residualN = 0;
        int front = 0;
        int n = 0;
        bool dead = false;
    };

    static bool Load(const uint8_t* p, V3* out) {
        float f[3];
        std::memcpy(f, p, 12);
        if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) return false;
        if (std::fabs(f[0]) > 1e5f || std::fabs(f[1]) > 1e5f || std::fabs(f[2]) > 1e5f) return false;
        *out = {f[0], f[1], f[2]};
        return true;
    }

    bool Qualified(const Slot& s) const {
        if (s.dead || s.n < kMinSamples || s.travel < kMinTravel) return false;
        // It moved with the camera: the camera travelled too, and the moves agree.
        if (s.residualN < kMinCoMoves || s.camTravel < kMinTravel) return false;
        const double meanCamMove = s.camTravel / s.residualN;
        if (s.residual / s.residualN > std::max(0.75, meanCamMove / 3.0)) return false;
        if (s.sumDist / s.n < 1.5) return false;  // the camera itself, or a copy of it
        return s.front * 10 >= s.n * 7;
    }

    bool Better(const Slot& a, const Slot& b) const {
        const double ra = a.residualN ? a.residual / a.residualN : 1e9, rb = b.residualN ? b.residual / b.residualN : 1e9;
        if (std::fabs(ra - rb) > 0.05) return ra < rb;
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
