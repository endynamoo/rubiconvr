#pragma once

// The ground, as far as somebody has stood on it (docs/WRECK.md "The ground"). We do not have the game's collision; but the game says of every
// character how long ago it stood on the ground (physics +0x248, seen live for the player's AC, docs/SWORD-PUSH.md), and where. So each
// place where the player, an enemy or an ally stands is kept, and the ground under a falling piece is the plane through those near it.
//
//   GroundTrail   the watch's thread keeps the places (wreck/DeathWatch.h), three metres apart
//   GroundPatch   the ones around a death, for the pieces' own thread: patch.Fn is a GroundFn (wreck/PieceMotion.h)
//
// What it cannot know: a wall, a roof nobody has stood on, a hole between two places. Pure: death_watch_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

class GroundTrail {
public:
    static constexpr float kApart = 3;         // m between two places
    static constexpr size_t kMost = 4096;      // the oldest go

    void Clear() {
        at_.clear();
        next_ = 0;
    }
    // Somebody stands there.
    void Stand(V3 p) {
        if (!Finite(p)) return;
        for (const V3& o : at_)
            if ((o.x - p.x) * (o.x - p.x) + (o.z - p.z) * (o.z - p.z) < kApart * kApart && std::fabs(o.y - p.y) < 2) return;
        if (at_.size() < kMost) {
            at_.push_back(p);
        } else {
            at_[next_] = p;
            next_ = (next_ + 1) % kMost;
        }
    }
    // The places within `range` of `about`, seen from there.
    void Near(V3 about, float range, std::vector<V3>* out) const {
        out->clear();
        for (const V3& o : at_) {
            const V3 d = o - about;
            if (d.x * d.x + d.z * d.z < range * range) out->push_back(d);
        }
    }
    size_t Count() const { return at_.size(); }

private:
    std::vector<V3> at_;
    size_t next_ = 0;
};

class GroundPatch {
public:
    static constexpr float kReach = 25;        // m from the nearest place anybody stood at: further off nothing is known
    std::vector<V3> at;                        // from Body::origin

    // The ground under `p` (or a little over it: a piece may lie in it). False: nobody stood near.
    bool Under(V3 p, float* height, V3* normal) const {
        const V3* first = nullptr;
        float least = kReach * kReach;
        for (const V3& o : at) {
            if (o.y > p.y + 2.5f) continue;    // a floor above it
            const float dx = o.x - p.x, dz = o.z - p.z, down = p.y - o.y;
            // Of two floors the upper one, unless the lower one's place is much nearer.
            const float d = dx * dx + dz * dz + 0.05f * down * down;
            if (d < least) {
                least = d;
                first = &o;
            }
        }
        if (!first) return false;
        // The plane through the places around, the near ones first. Held toward level: feet in a row say nothing of the slope across.
        double s = 0, sx = 0, sz = 0, sy = 0, xx = 0, zz = 0, xz = 0, xy = 0, zy = 0;
        for (const V3& o : at) {
            const double x = o.x - p.x, z = o.z - p.z, y = o.y - first->y, off = std::sqrt((o.x - first->x) * (o.x - first->x) + (o.z - first->z) * (o.z - first->z));
            if (off > 14 || std::fabs(y) > 0.55 * off + 0.3) continue;
            const double w = 1 / (4 + x * x + z * z);
            s += w;
            sx += w * x;
            sz += w * z;
            sy += w * y;
            xx += w * x * x;
            zz += w * z * z;
            xz += w * x * z;
            xy += w * x * y;
            zy += w * z * y;
        }
        // Least squares about the weighted middle.
        const double mx = sx / s, mz = sz / s, my = sy / s;
        const double a = xx / s - mx * mx + 1.0, b = xz / s - mx * mz, c = zz / s - mz * mz + 1.0, u = xy / s - mx * my, v = zy / s - mz * my, det = a * c - b * b;
        double gx = (u * c - v * b) / det, gz = (v * a - u * b) / det;
        const double steep = std::sqrt(gx * gx + gz * gz);
        if (steep > 0.6) gx *= 0.6 / steep, gz *= 0.6 / steep;
        *height = first->y + static_cast<float>(my - gx * mx - gz * mz);
        *normal = Unit(V3{static_cast<float>(-gx), 1, static_cast<float>(-gz)});
        return std::isfinite(*height);
    }
    // As PieceMotion wants it: `user` is the patch.
    static bool Fn(void* user, V3 p, float* height, V3* normal) { return static_cast<const GroundPatch*>(user)->Under(p, height, normal); }
};

}  // namespace rv::wreck
