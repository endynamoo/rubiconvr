#pragma once

// Whole-picture jumps (docs/FLICKER-METER.md "Jumps"): does each pair's PICTURE sit where the pose it is shown with says?
// Pure (no Windows or D3D code): tests/jump_selftest.cpp, and tools/flicker_offline.cpp for a recording.
//
// The flicker meter's cells (FlickerMath.h) find a part of the picture that is wrong for one frame. A good picture shown
// with the wrong pose is not that: every cell has a neighbour of its own colour a little to the side, and the runtime turns
// the whole of it for one frame (runs 86 and 87, 2026-12-23: "whole flashes", in both eyes alike). So here each picture
// is laid over the one before it, turned by what the two poses say, and what is left is measured, in degrees:
// - a third of an eye across, half of it down: six zones, each with its own shift (the floor passes, a far wall does not);
// - what the world itself does (walking, flying) is the same from pair to pair: the usual step of the zone, the middle one
//   of the pairs around it;
// - THERE AND BACK: the step into a pair is off by so much and the step out of it by as much the other way. That is one
//   pair with a wrong pose, or drawn from another place;
// - JUMPED AND STAYED: the step in is off and the next one is not (the view was moved);
// - STOOD: the pair before was shown again, and the world then moves two steps at once.
// Two zones at least must say the same: an arm or a rocket is not the picture.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "flicker/FlickerMath.h"

namespace rv::flicker::jump {

inline constexpr int kZX = 3, kZY = 2, kZones = kZX * kZY;
inline constexpr int kFar = 6;        // how far the first, rough look goes: cells of twice the size, so 12 cells, some 15 degrees
inline constexpr int kAround = 4;     // steps before and after the two judged that say what is usual
inline constexpr int kSteps = 2 * kAround + 2;
inline constexpr float kDeg = 57.29578f;

inline int ZoneX(int z) { return z % kZX * kW / kZX; }
inline int ZoneY(int z) { return z / kZX * kH / kZY; }

struct Picture {
    PairInfo info;
    float y[2][kCells];  // each eye's brightness, a little smoothed
};

inline void TakeLuma(const uint8_t* rgbx, size_t pitch, float* out) {
    static thread_local float raw[kCells];
    for (int y = 0; y < kH; ++y) {
        const uint8_t* p = rgbx + static_cast<size_t>(y) * pitch;
        for (int x = 0; x < kW; ++x, p += 4) raw[y * kW + x] = (77.0f * p[0] + 150.0f * p[1] + 29.0f * p[2]) / 256.0f;
    }
    // 1 2 1 each way: thin lines (the arena's floor) are narrower than a cell and would hop from one to the next.
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const int xl = std::max(x - 1, 0), xr = std::min(x + 1, kW - 1);
            float sum = 0;
            for (int k = -1; k <= 1; ++k) {
                const float* row = raw + std::clamp(y + k, 0, kH - 1) * kW;
                sum += (k ? 1.0f : 2.0f) * (row[xl] + 2.0f * row[x] + row[xr]);
            }
            out[y * kW + x] = sum / 16.0f;
        }
}

// One picture's movement against the one before, the turn between their poses taken out. Degrees; to the right and up.
struct Step {
    bool ok[kZones] = {};
    float x[kZones] = {}, y[kZones] = {};
};

class Aligner {
public:
    Step Measure(const Picture& before, const Picture& now, int eye) {
        Warp(before, now, eye);
        const float* q = now.y[eye];
        int cx = 0, cy = 0;
        Rough(q, &cx, &cy);
        for (int y = 1; y < kH - 1; ++y)
            for (int x = 1; x < kW - 1; ++x) {
                const int i = y * kW + x;
                gx_[i] = (q[i + 1] - q[i - 1]) * 0.5f;
                gy_[i] = (q[i + kW] - q[i - kW]) * 0.5f;
            }
        Step s;
        const View& v = now.info.view[eye];
        const float stepX = v.Ok() ? (v.r - v.l) / kW : 2.0f / kW, stepY = v.Ok() ? (v.u - v.d) / kH : 2.0f / kH;
        const float left = v.Ok() ? v.l : -1.0f, up = v.Ok() ? v.u : 1.0f;
        for (int z = 0; z < kZones; ++z) {
            float best = 1e9f, bx = 0, by = 0;
            // From no shift and from the rough one: the floor's grid looks alike a square further on.
            for (int from = 0; from < (cx || cy ? 2 : 1); ++from) {
                float sx = from ? static_cast<float>(cx) : 0.0f, sy = from ? static_cast<float>(cy) : 0.0f;
                const float cost = Fine(q, z, &sx, &sy);
                if (cost < 0) continue;
                if (cost + 0.15f * std::hypot(sx, sy) < best) {
                    best = cost + 0.15f * std::hypot(sx, sy);
                    bx = sx;
                    by = sy;
                }
            }
            if (best > 1e8f) continue;
            const float tx = left + (static_cast<float>(ZoneX(z)) + kW / (2.0f * kZX)) * stepX;
            const float ty = up - (static_cast<float>(ZoneY(z)) + kH / (2.0f * kZY)) * stepY;
            s.ok[z] = true;
            s.x[z] = -bx * stepX / (1.0f + tx * tx) * kDeg;
            s.y[z] = by * stepY / (1.0f + ty * ty) * kDeg;
        }
        return s;
    }

private:
    // `before` as it would look from `now`'s pose. `seen_`: what it showed.
    void Warp(const Picture& before, const Picture& now, int eye) {
        const View &a = now.info.view[eye], &b = before.info.view[eye];
        const bool views = a.Ok() && b.Ok();
        float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // now's axes in before's
        if (now.info.haveCamera && before.info.haveCamera)
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 3; ++k)
                    m[i][k] = before.info.world[i * 4] * now.info.world[k * 4] + before.info.world[i * 4 + 1] * now.info.world[k * 4 + 1] +
                              before.info.world[i * 4 + 2] * now.info.world[k * 4 + 2];
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                float cx = static_cast<float>(x), cy = static_cast<float>(y);
                bool ok = true;
                if (views) {
                    const float tx = a.l + (cx + 0.5f) * (a.r - a.l) / kW, ty = a.u - (cy + 0.5f) * (a.u - a.d) / kH;
                    const float vz = m[2][0] * tx + m[2][1] * ty + m[2][2];
                    ok = vz > 0.05f;
                    if (ok) {
                        cx = ((m[0][0] * tx + m[0][1] * ty + m[0][2]) / vz - b.l) * kW / (b.r - b.l) - 0.5f;
                        cy = (b.u - (m[1][0] * tx + m[1][1] * ty + m[1][2]) / vz) * kH / (b.u - b.d) - 0.5f;
                    }
                }
                const int i = y * kW + x;
                seen_[i] = ok && cx >= 0 && cy >= 0 && cx <= kW - 1 && cy <= kH - 1;
                w_[i] = seen_[i] ? At(before.y[eye], cx, cy) : 0.0f;
            }
        // Where all the cells round it were seen too: past the edge of what was seen there is nothing to go by.
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const int i = y * kW + x;
                bool all = x > 0 && y > 0 && x < kW - 1 && y < kH - 1;
                for (int k = 0; all && k < 9; ++k) all = seen_[i + (k / 3 - 1) * kW + k % 3 - 1];
                core_[i] = all;
            }
    }

    static float At(const float* p, float x, float y) {
        const int ix = std::clamp(static_cast<int>(x), 0, kW - 2), iy = std::clamp(static_cast<int>(y), 0, kH - 2);
        const float fx = x - static_cast<float>(ix), fy = y - static_cast<float>(iy);
        const float* r = p + iy * kW + ix;
        return (r[0] * (1 - fx) + r[1] * fx) * (1 - fy) + (r[kW] * (1 - fx) + r[kW + 1] * fx) * fy;
    }

    // The shift of the whole picture, to two cells: now(x) = before(x + shift). 0 unless another is clearly better.
    void Rough(const float* q, int* bx, int* by) {
        constexpr int w = kW / 2, h = kH / 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int i = y * 2 * kW + x * 2;
                qh_[y * w + x] = (q[i] + q[i + 1] + q[i + kW] + q[i + kW + 1]) * 0.25f;
                wh_[y * w + x] = (w_[i] + w_[i + 1] + w_[i + kW] + w_[i + kW + 1]) * 0.25f;
                sh_[y * w + x] = seen_[i] && seen_[i + 1] && seen_[i + kW] && seen_[i + kW + 1];
            }
        auto cost = [&](int sx, int sy) {
            float sum = 0;
            int n = 0;
            for (int y = std::max(0, -sy); y < std::min(h, h - sy); ++y)
                for (int x = std::max(0, -sx); x < std::min(w, w - sx); ++x) {
                    const int j = (y + sy) * w + x + sx;
                    if (!sh_[j]) continue;
                    sum += std::min(std::fabs(wh_[j] - qh_[y * w + x]), 24.0f);
                    ++n;
                }
            return n > w * h / 4 ? sum / static_cast<float>(n) : 1e9f;
        };
        const float none = cost(0, 0);
        float best = none;
        *bx = *by = 0;
        if (none < 1.2f) return;  // it lies on the other as it is, or nearly
        for (int sy = -kFar; sy <= kFar; ++sy)
            for (int sx = -kFar; sx <= kFar; ++sx) {
                const float c = cost(sx, sy);
                if (c >= best) continue;
                best = c;
                *bx = sx * 2;
                *by = sy * 2;
            }
        if (best > none * 0.7f) *bx = *by = 0;
    }

    // The zone's shift to a part of a cell, from the one given. What still differs, in levels; under 0: nothing to go by.
    float Fine(const float* q, int zone, float* sx, float* sy) const {
        const int x0 = std::max(ZoneX(zone), 1), x1 = std::min((zone % kZX + 1) * kW / kZX, kW - 1);
        const int y0 = std::max(ZoneY(zone), 1), y1 = std::min((zone / kZX + 1) * kH / kZY, kH - 1);
        float scale = 12.0f, left = 0;
        for (int round = 0; round < 9; ++round) {
            double xx = 0, xy = 0, yy = 0, xe = 0, ye = 0, sum = 0, weights = 0;
            int n = 0;
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x) {
                    const float px = static_cast<float>(x) + *sx, py = static_cast<float>(y) + *sy;
                    if (px < 1 || py < 1 || px > kW - 2 || py > kH - 2) continue;
                    if (!core_[static_cast<int>(py + 0.5f) * kW + static_cast<int>(px + 0.5f)]) continue;
                    const float gx = gx_[y * kW + x], gy = gy_[y * kW + x];
                    const float e = At(w_, px, py) - q[y * kW + x];
                    const float k = 1.0f / (1.0f + e * e / (scale * scale));  // what does not go with the rest (an arm) counts little
                    xx += k * gx * gx;
                    xy += k * gx * gy;
                    yy += k * gy * gy;
                    xe += k * gx * e;
                    ye += k * gy * e;
                    sum += k * std::fabs(e);
                    weights += k;
                    ++n;
                }
            const int all = (x1 - x0) * (y1 - y0);
            if (n * 2 < all || weights * 4 < n) return -1;
            left = static_cast<float>(sum / weights);
            const double mid = (xx + yy) * 0.5, half = std::sqrt((xx - yy) * (xx - yy) * 0.25 + xy * xy);
            if ((mid - half) / weights < 0.6) return -1;  // plain, or lines one way only: it could slide unseen
            const double det = xx * yy - xy * xy;
            const float dx = static_cast<float>(-(yy * xe - xy * ye) / det), dy = static_cast<float>(-(xx * ye - xy * xe) / det);
            *sx += std::clamp(dx, -1.5f, 1.5f);
            *sy += std::clamp(dy, -1.5f, 1.5f);
            if (std::fabs(*sx) > 2 * kFar + 3 || std::fabs(*sy) > 2 * kFar + 3) return -1;
            scale = std::max(3.0f, left * 2.0f);
            if (std::fabs(dx) + std::fabs(dy) < 0.01f) break;
        }
        return left;
    }

    float w_[kCells], gx_[kCells] = {}, gy_[kCells] = {};
    bool seen_[kCells], core_[kCells];
    float qh_[kCells / 4], wh_[kCells / 4];
    bool sh_[kCells / 4];
};

enum class Kind : uint8_t { No = 0, ThereAndBack, Stayed };

struct Jump {
    Kind kind = Kind::No;
    PairInfo pair;         // the pair that sat elsewhere
    uint64_t seq[3] = {};  // the pair before, it, the pair after
    Eye eye = Eye::Both;
    float deg = 0;         // how far off, degrees (the zones that say so, the middle one)
    float right = 0, up = 0;
    float usual = 0;       // the usual step of those zones
    float turn = 0;        // how far the camera it is shown with turned since the pair before, degrees
    float travel = 0;      // ... and went, metres
    bool zone[2][kZones] = {};
    uint32_t notes = 0;    // the pair's own, and:
    bool keptBeside = false;  // a pair kept back just before or after it
    bool relabelBeside = false;  // the pair before or after it has another frame's pose
};

struct Second {
    uint64_t pairs = 0, judged = 0, plain = 0;  // got; judged; of them with too little to go by in both eyes
    uint64_t back[3] = {}, stayed = 0;          // there and back, by eye (Eye)
    uint64_t relabelled = 0, kept = 0, otherCamera = 0, none = 0;  // of those there and back
    float most = 0, mostStayed = 0;
    uint64_t stood = 0;                         // headset frames that showed the pair before again
    float stoodMost = 0;                        // the world's step after the longest, degrees
    uint64_t lens = 0;                          // the part of the view shown changed
    double turn = 0, usual = 0;                 // sums over the judged ones
};

class Judge {
public:
    // One more pair, as Meter::Push. `least`: degrees. True: `out` tells of an earlier pair (kAround + 1 pairs back).
    bool Push(const PairInfo& info, const uint8_t* const rgbx[2], size_t pitch, float least, const NoteBook* notes, Jump* out) {
        *out = Jump{};
        ++now_.pairs;
        if (have_ && (info.ms - pictures_[at_].info.ms > 100.0 || info.gameFrame < pictures_[at_].info.gameFrame)) have_ = steps_ = 0;
        const int last = at_;
        at_ = 1 - at_;
        Picture& p = pictures_[at_];
        p.info = info;
        for (int e = 0; e < 2; ++e) TakeLuma(rgbx[e], pitch, p.y[e]);
        if (!have_) {
            have_ = 1;
            return false;
        }
        const Picture& b = pictures_[last];
        Entry& s = ring_[next_];
        next_ = (next_ + 1) % kSteps;
        steps_ = std::min(steps_ + 1, kSteps);
        s = Entry{};
        s.to = info;
        for (int e = 0; e < 2; ++e) s.eye[e] = align_.Measure(b, p, e);
        s.game = info.gameFrame && b.info.gameFrame ? std::clamp(static_cast<int>(info.gameFrame - b.info.gameFrame), 1, 8) : 1;
        s.head = info.headFrame > b.info.headFrame ? std::min<int>(static_cast<int>(info.headFrame - b.info.headFrame), 8) : 1;
        if (info.haveCamera && b.info.haveCamera) {
            float dot = 0, d = 0;
            for (int i = 0; i < 3; ++i) {
                dot += info.world[8 + i] * b.info.world[8 + i];
                d += (info.world[12 + i] - b.info.world[12 + i]) * (info.world[12 + i] - b.info.world[12 + i]);
            }
            s.turn = std::acos(std::clamp(dot, -1.0f, 1.0f)) * kDeg;
            s.travel = std::sqrt(d);
        }
        for (uint64_t f = b.info.gameFrame + 1; notes && b.info.gameFrame && f < info.gameFrame && f < b.info.gameFrame + 9; ++f) {
            FrameNote n;
            if (notes->Read(f, &n) && (n.bits & kNoteWithheld)) s.kept = true;
        }
        now_.stood += static_cast<uint64_t>(s.head - 1);
        for (int e = 0; e < 2; ++e) {
            const View &x = info.view[e], &y = b.info.view[e];
            if (std::fabs(x.l - y.l) + std::fabs(x.r - y.r) + std::fabs(x.u - y.u) + std::fabs(x.d - y.d) > 0.02f) {
                ++now_.lens;
                break;
            }
        }
        if (steps_ < kSteps) return false;
        return Look(least, out);
    }

    Second Take() {
        const Second s = now_;
        now_ = Second{};
        return s;
    }
    void Forget() { have_ = steps_ = 0; }

private:
    struct Entry {
        Step eye[2];
        PairInfo to;
        int game = 1, head = 1;
        float turn = 0, travel = 0;
        bool kept = false;
    };
    const Entry& Of(int i) const { return ring_[(next_ + i) % kSteps]; }  // 0: the oldest

    static float Middle(float* v, int n) {
        std::sort(v, v + n);
        return n & 1 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) * 0.5f;
    }

    struct EyeSay {
        int zones = 0, there = 0, stayed = 0;
        bool hit[kZones] = {};
        float x = 0, y = 0, deg = 0, usual = 0, usualAll = 0;
    };

    // One eye of the pair between the steps kAround (into it) and kAround + 1 (out of it).
    EyeSay Say(int e, float least) const {
        const Entry &in = Of(kAround), &out = Of(kAround + 1);
        EyeSay r;
        float ox[kZones] = {}, oy[kZones] = {}, usual[kZones] = {};
        int kind[kZones] = {};
        float usuals[kZones];
        for (int z = 0; z < kZones; ++z) {
            if (!in.eye[e].ok[z] || !out.eye[e].ok[z]) continue;
            float vx[kSteps], vy[kSteps], off[kSteps];
            int n = 0;
            // Without a pose the head's own turning is still in: only the nearest steps can say what is usual then.
            const int reach = in.to.haveCamera ? kAround : 2;
            for (int i = kAround - reach; i < kAround + 2 + reach; ++i) {
                if (i == kAround || i == kAround + 1 || !Of(i).eye[e].ok[z]) continue;
                vx[n] = Of(i).eye[e].x[z] / static_cast<float>(Of(i).game);
                vy[n++] = Of(i).eye[e].y[z] / static_cast<float>(Of(i).game);
            }
            if (n < reach) continue;
            float sx[kSteps], sy[kSteps];
            std::copy(vx, vx + n, sx);
            std::copy(vy, vy + n, sy);
            const float mx = Middle(sx, n), my = Middle(sy, n);
            for (int i = 0; i < n; ++i) off[i] = std::hypot(vx[i] - mx, vy[i] - my);
            const float loose = Middle(off, n);  // how uneven it is anyway
            const float ax = in.eye[e].x[z] - mx * static_cast<float>(in.game), ay = in.eye[e].y[z] - my * static_cast<float>(in.game);
            const float bx = out.eye[e].x[z] - mx * static_cast<float>(out.game), by = out.eye[e].y[z] - my * static_cast<float>(out.game);
            ox[z] = (ax - bx) * 0.5f;
            oy[z] = (ay - by) * 0.5f;
            usual[z] = std::hypot(mx, my);
            usuals[r.zones++] = usual[z];
            const float there = std::hypot(ox[z], oy[z]), both = std::hypot(ax + bx, ay + by) * 0.5f;
            const float a = std::hypot(ax, ay), b = std::hypot(bx, by);
            if (there >= least && there >= 2.5f * loose && both <= 0.5f * there) kind[z] = 1;
            else if (a >= 2.0f * least && a >= 4.0f * loose && b <= 0.3f * a) {
                kind[z] = 2;
                ox[z] = ax;
                oy[z] = ay;
            }
        }
        if (!r.zones) return r;
        r.usualAll = Middle(usuals, r.zones);
        for (const int k : {1, 2}) {
            float sx = 0, sy = 0;
            for (int z = 0; z < kZones; ++z)
                if (kind[z] == k) {
                    sx += ox[z];
                    sy += oy[z];
                }
            float deg[kZones], use[kZones];
            int n = 0;
            for (int z = 0; z < kZones; ++z) {
                const bool with = kind[z] == k && ox[z] * sx + oy[z] * sy > 0;
                r.hit[z] = with;
                if (!with) continue;
                deg[n] = std::hypot(ox[z], oy[z]);
                use[n++] = usual[z];
            }
            if (n < (k == 1 ? 2 : 3)) continue;
            (k == 1 ? r.there : r.stayed) = n;
            r.x = sx / static_cast<float>(n);
            r.y = sy / static_cast<float>(n);
            r.deg = Middle(deg, n);
            r.usual = Middle(use, n);
            return r;
        }
        for (bool& h : r.hit) h = false;
        return r;
    }

    bool Look(float least, Jump* out) {
        const Entry &in = Of(kAround), &after = Of(kAround + 1);
        ++now_.judged;
        now_.turn += in.turn;
        const EyeSay s[2] = {Say(0, least), Say(1, least)};
        if (!s[0].zones && !s[1].zones) {
            ++now_.plain;
            return false;
        }
        now_.usual += s[0].zones ? s[0].usualAll : s[1].usualAll;
        if (in.head > 1) now_.stoodMost = std::max(now_.stoodMost, std::max(s[0].usualAll, s[1].usualAll) * static_cast<float>(in.game));
        const bool back = s[0].there || s[1].there, stayed = !back && s[0].stayed && s[1].stayed && in.to.seq != backSeq_ + 1;  // (the way back is no jump of its own)
        if (!back && !stayed) return false;
        const bool l = back ? s[0].there != 0 : true, r = back ? s[1].there != 0 : true;
        const EyeSay& w = !l || (r && s[1].deg > s[0].deg) ? s[1] : s[0];
        out->kind = back ? Kind::ThereAndBack : Kind::Stayed;
        out->pair = in.to;
        out->seq[0] = Of(kAround - 1).to.seq;
        out->seq[1] = in.to.seq;
        out->seq[2] = after.to.seq;
        out->eye = l && r ? Eye::Both : l ? Eye::Left : Eye::Right;
        out->deg = w.deg;
        out->right = w.x;
        out->up = w.y;
        out->usual = w.usual;
        out->turn = in.turn;
        out->travel = in.travel;
        out->notes = in.to.notes;
        out->keptBeside = in.kept || after.kept;
        for (int e = 0; e < 2; ++e)
            for (int z = 0; z < kZones; ++z) out->zone[e][z] = s[e].hit[z];
        if (!back) {
            ++now_.stayed;
            now_.mostStayed = std::max(now_.mostStayed, w.deg);
            return true;
        }
        backSeq_ = in.to.seq;
        ++now_.back[static_cast<int>(out->eye)];
        now_.most = std::max(now_.most, w.deg);
        // Between two pairs with a wrong pose a good one looks like the odd one.
        out->relabelBeside = ((Of(kAround - 1).to.notes | after.to.notes) & kNoteRelabelled) != 0;
        if ((out->notes & kNoteRelabelled) || out->relabelBeside) ++now_.relabelled;
        else if (out->notes & (kNoteOtherCamera | kNoteNoCamera | kNoteCarried)) ++now_.otherCamera;
        else if (out->keptBeside) ++now_.kept;
        else ++now_.none;
        return true;
    }

    Picture pictures_[2];
    Entry ring_[kSteps];
    Aligner align_;
    int at_ = 0, have_ = 0, next_ = 0, steps_ = 0;
    uint64_t backSeq_ = 0;  // the last pair found there and back
    Second now_;
};

// ---- In words -----------------------------------------------------------------------------------------------------------------

inline std::string SecondText(const Second& s) {
    auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    const double j = static_cast<double>(std::max<uint64_t>(s.judged, 1));
    char t[1024];
    std::snprintf(t, sizeof(t),
                  "jumps: 1s: %llu pairs judged (%llu too plain to tell); THERE AND BACK for one pair in %llu (both eyes %llu, left only %llu, right only "
                  "%llu), at most %.2f deg; of them with (or beside one with) another frame's pose %llu, drawn from another camera %llu, beside a pair kept back "
                  "%llu, NO KNOWN CAUSE %llu; jumped and stayed %llu (at most %.2f deg); the pair before shown again %llu times, the world then moving "
                  "%.2f deg at once; the part of the view shown changed %llu times; a pair's usual turn %.2f deg, the world's own step %.2f deg",
                  n(s.judged), n(s.plain), n(s.back[0] + s.back[1] + s.back[2]), n(s.back[2]), n(s.back[0]), n(s.back[1]), s.most, n(s.relabelled),
                  n(s.otherCamera), n(s.kept), n(s.none), n(s.stayed), s.mostStayed, n(s.stood), s.stoodMost, n(s.lens), s.turn / j,
                  s.usual / j);
    return t;
}

inline std::string JumpText(const Jump& j) {
    char t[512];
    std::snprintf(t, sizeof(t),
                  "jump: game frame %llu: the whole picture %.2f deg off (%.2f right, %.2f up) for %s, %s; the camera it is shown with turned %.2f deg "
                  "and went %.2f m since the pair before, the world's usual step there %.2f deg; its notes: %s%s",
                  static_cast<unsigned long long>(j.pair.gameFrame), j.deg, j.right, j.up,
                  j.kind == Kind::ThereAndBack ? "this pair alone" : "good", EyeName(j.eye), j.turn, j.travel, j.usual, NotesText(j.notes).c_str(),
                  j.relabelBeside ? "; beside one with another frame's pose" : j.keptBeside ? "; beside a pair kept back" : "");
    return t;
}

// For the pictures: the same three pairs, the zones marked.
inline Finding ToFinding(const Jump& j) {
    Finding f;
    f.jumped = true;
    f.pair = j.pair;
    for (int k = 0; k < 3; ++k) f.seq[k] = j.seq[k];
    f.eye = j.eye;
    f.cause = j.notes & kNotesCamera ? Cause::Camera : Cause::None;
    f.text = JumpText(j);
    f.score = 1e9 * j.deg;  // before any flicker of a part, after eyes that differ for good
    for (int e = 0; e < 2; ++e)
        for (int t = 0; t < kTiles; ++t) f.marked[e][t] = j.zone[e][t / kTX * kZY / kTY * kZX + t % kTX * kZX / kTX];
    return f;
}

}  // namespace rv::flicker::jump
