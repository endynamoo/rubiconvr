#pragma once

// The flicker meter's judgement (docs/FLICKER-METER.md): which frames flickered in the headset, where, in which eye
// and with what the mod knows about them. Pure (no Windows or D3D code): tests/flicker_selftest.cpp, and
// tools/flicker_offline.cpp for a recording.
//
// It gets each pair of eye images as they went to the headset, shrunk to 80 x 80 cells (each cell the mean colour of
// its part), with the view each covers and the camera it was drawn from. For the pair in the MIDDLE of three:
// - a cell flickers when its colour lies outside the range of the same place in the pair before AND in the pair
//   after, on the same side, while those two agree (A-B-A). The same place: turned by how the camera turned between
//   the two (known), and the range widened by how far it travelled (near things move more than far ones, and how near
//   they are is not known). A steady turn or a flight is A-B-C and does not count;
// - a tile (5 x 5 cells) flickers when three in ten of its cells do: a spark or a thin line is smaller than that;
// - a frame flickers when enough tiles of an eye do (`tiles`, 2).
// Then the two eyes against each other: a tile that flickers in one eye and not at the same place (as far as the
// distance between the eyes can move it) in the other is that eye's own; and, a few times a second, tiles that differ
// between the eyes by more than that distance explains, for most of a second: a light or an object missing in one.
//
// What the mod knows comes as bits (flicker/FrameNotes.h). A bit is a cause only when it is as odd as the frame: set
// in this one and not in the ones before and after, or the other way round. A repeated pair or a skipped game frame
// beside it is said, but is no cause: neither puts a wrong picture into the headset.

#include <emmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "flicker/FrameNotes.h"

namespace rv::flicker {

inline constexpr int kW = 80, kH = 80, kCells = kW * kH;  // one eye's small image (kW: a multiple of 16)
inline constexpr int kTile = 5, kTX = kW / kTile, kTY = kH / kTile, kTiles = kTX * kTY;
static_assert(kW % 16 == 0 && kW % kTile == 0 && kH % kTile == 0);

// ---- The switch file ---------------------------------------------------------------------------------------------------

inline constexpr const wchar_t* kFlickerFile = L"rubiconvr_flicker.txt";  // next to the game's exe
inline constexpr int kPicturesDefault = 10, kPicturesMost = 100;          // a run
inline constexpr double kPictureEveryMs = 15000.0;                        // the worst one of each stretch this long

struct Config {
    bool on = false;
    bool list = false;    // each frame that flickered gets a line of its own (at most 10 a second)
    int pictures = 0;     // `snap [n]`: at most this many events a run are kept as pictures
    int level = 6;        // how far a cell's colour must be outside (0..255)
    int tiles = 2;        // tiles of one eye that make a frame flicker
    int jumps = 0;        // `jumps [n]`: whole-picture jumps too, of n tenths of a degree or more (flicker/JumpMath.h); 0: not looked for
    std::vector<std::string> errors;
};

// Words, any case, any lines; '#' starts a comment. `on` | `off` | `snap [n]` (on, and pictures) | `list` |
// `level <2..60>` | `tiles <1..64>` | `jumps [1..50]` (on, and whole-picture jumps, 5 tenths of a degree). `off` anywhere is off;
// a file without `on`, `snap` or `jumps` measures nothing.
inline Config ParseConfig(std::string_view text) {
    std::vector<std::string> words;
    std::string w;
    bool comment = false;
    auto put = [&] {
        if (!w.empty()) words.push_back(w);
        w.clear();
    };
    for (char ch : text) {
        if (ch == '\n') comment = false;
        if (ch == '#') comment = true;
        if (comment || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f') {
            put();
            continue;
        }
        w += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    }
    put();
    auto number = [](const std::string& s, int* out) {
        if (s.empty() || s.size() > 5) return false;
        for (char c : s)
            if (c < '0' || c > '9') return false;
        *out = std::atoi(s.c_str());
        return true;
    };
    Config c;
    bool off = false;
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string& x = words[i];
        int n = 0;
        const bool has = i + 1 < words.size() && number(words[i + 1], &n);
        if (x == "on") {
            c.on = true;
        } else if (x == "off") {
            off = true;
        } else if (x == "list") {
            c.list = true;
        } else if (x == "snap") {
            c.on = true;
            c.pictures = has ? std::clamp(n, 1, kPicturesMost) : kPicturesDefault;
            i += has;
        } else if (x == "jumps") {
            c.on = true;
            c.jumps = has ? std::clamp(n, 1, 50) : 5;
            i += has;
        } else if (x == "level" || x == "tiles") {
            const int lo = x == "level" ? 2 : 1, hi = x == "level" ? 60 : 64;
            if (has && n >= lo && n <= hi) (x == "level" ? c.level : c.tiles) = n;
            else c.errors.push_back(x + " takes a number from " + std::to_string(lo) + " to " + std::to_string(hi));
            i += has;
        } else {
            c.errors.push_back("unknown word '" + x + "'");
        }
    }
    if (off) c.on = false;
    return c;
}

// ---- What comes in ---------------------------------------------------------------------------------------------------------

// What an eye's image covers, as tangents at distance 1 (left and down negative).
struct View {
    float l = -1, r = 1, u = 1, d = -1;
    bool Ok() const { return r > l && u > d && std::isfinite(l) && std::isfinite(r) && std::isfinite(u) && std::isfinite(d); }
};

struct PairInfo {
    uint64_t seq = 0;        // the pairs measured, 1, 2, ...
    uint64_t gameFrame = 0;  // the game frame it was drawn from (0: not known)
    uint64_t headFrame = 0;  // the headset frame that first showed it
    double ms = 0;
    uint32_t notes = 0;      // Note bits
    View view[2];
    bool haveCamera = false;
    float world[16] = {};    // rows right, up, forward, position
    float shift = 0;         // the right eye along the right axis
};

// ---- Images ------------------------------------------------------------------------------------------------------------------

struct Planes {
    alignas(16) uint8_t c[3][kCells];  // R, G, B
};

// The lowest (or highest) of each cell and its eight neighbours; at the edge, of those there are.
inline void Spread(const uint8_t* in, uint8_t* out, bool highest) {
    auto pick = [highest](__m128i a, __m128i b) { return highest ? _mm_max_epu8(a, b) : _mm_min_epu8(a, b); };
    alignas(16) uint8_t mid[kCells];
    alignas(16) uint8_t row[kW + 32];
    for (int y = 0; y < kH; ++y) {
        const uint8_t* s = in + y * kW;
        row[15] = s[0];
        std::memcpy(row + 16, s, kW);
        row[16 + kW] = s[kW - 1];
        for (int x = 0; x < kW; x += 16) {
            const __m128i left = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 15 + x));
            const __m128i here = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 16 + x));
            const __m128i right = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 17 + x));
            _mm_store_si128(reinterpret_cast<__m128i*>(mid + y * kW + x), pick(pick(left, here), right));
        }
    }
    for (int y = 0; y < kH; ++y) {
        const uint8_t* above = mid + std::max(y - 1, 0) * kW;
        const uint8_t* here = mid + y * kW;
        const uint8_t* below = mid + std::min(y + 1, kH - 1) * kW;
        for (int x = 0; x < kW; x += 16) {
            auto load = [x](const uint8_t* p) { return _mm_load_si128(reinterpret_cast<const __m128i*>(p + x)); };
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + y * kW + x), pick(pick(load(above), load(here)), load(below)));
        }
    }
}

// One eye of one pair, with the range of colours around each cell (one cell each way).
struct EyeImage {
    Planes px, lo, hi;
    float luma = 0;  // the whole picture's

    void Take(const uint8_t* rgbx, size_t pitch) {
        uint64_t sum[3] = {};
        for (int y = 0; y < kH; ++y) {
            const uint8_t* p = rgbx + static_cast<size_t>(y) * pitch;
            for (int x = 0; x < kW; ++x, p += 4)
                for (int c = 0; c < 3; ++c) {
                    px.c[c][y * kW + x] = p[c];
                    sum[c] += p[c];
                }
        }
        luma = static_cast<float>((77.0 * sum[0] + 150.0 * sum[1] + 29.0 * sum[2]) / 256.0 / kCells);
        for (int c = 0; c < 3; ++c) {
            Spread(px.c[c], lo.c[c], false);
            Spread(px.c[c], hi.c[c], true);
        }
    }
};

struct Shot {
    PairInfo info;
    EyeImage eye[2];
};

// ---- The camera between two pairs ------------------------------------------------------------------------------------------

// Where each cell of one image is in another, by the camera's turn alone.
struct Where {
    bool same = true;            // (nearly) the same cell everywhere: `at` is not filled in
    int16_t at[kCells] = {};     // -1: outside the other image
};

inline void Turned(const PairInfo& from, const PairInfo& to, int eye, Where* w) {
    w->same = true;
    const View &a = from.view[eye], &b = to.view[eye];
    if (!a.Ok() || !b.Ok()) return;
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // from's axes in to's
    if (from.haveCamera && to.haveCamera)
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                m[i][k] = to.world[i * 4] * from.world[k * 4] + to.world[i * 4 + 1] * from.world[k * 4 + 1] +
                          to.world[i * 4 + 2] * from.world[k * 4 + 2];
    const float stepX = (a.r - a.l) / kW, stepY = (a.u - a.d) / kH;
    const float perX = kW / (b.r - b.l), perY = kH / (b.u - b.d);
    auto place = [&](float x, float y, float* cx, float* cy) {  // a cell's centre there, in cells
        const float tx = a.l + (x + 0.5f) * stepX, ty = a.u - (y + 0.5f) * stepY;
        const float vz = m[2][0] * tx + m[2][1] * ty + m[2][2];
        if (!(vz > 0.05f)) return false;
        *cx = ((m[0][0] * tx + m[0][1] * ty + m[0][2]) / vz - b.l) * perX - 0.5f;
        *cy = (b.u - (m[1][0] * tx + m[1][1] * ty + m[1][2]) / vz) * perY - 0.5f;
        return true;
    };
    float most = 0;
    for (const float x : {0.0f, kW * 0.5f, kW - 1.0f})
        for (const float y : {0.0f, kH * 0.5f, kH - 1.0f}) {
            float cx = 0, cy = 0;
            most = place(x, y, &cx, &cy) ? std::max({most, std::fabs(cx - x), std::fabs(cy - y)}) : 1e9f;
        }
    if (most < 0.1f) return;
    w->same = false;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            float cx = 0, cy = 0;
            int at = -1;
            if (place(static_cast<float>(x), static_cast<float>(y), &cx, &cy) && cx > -0.5f && cy > -0.5f && cx < kW - 0.5f && cy < kH - 0.5f)
                at = std::min(static_cast<int>(cy + 0.5f), kH - 1) * kW + std::min(static_cast<int>(cx + 0.5f), kW - 1);
            w->at[y * kW + x] = static_cast<int16_t>(at);
        }
}

inline constexpr float kNearM = 6.0f;  // travel is taken as if everything were this near (the AC stands about 10 m tall)
inline constexpr int kReachMost = 4;   // cells

// How many cells each way the range must reach for the camera's travel. No camera: `without`.
inline int ReachFor(const PairInfo& a, const PairInfo& b, bool same, int without) {
    if (!a.haveCamera || !b.haveCamera) return without;
    float d = 0;
    for (int i = 12; i < 15; ++i) d += (a.world[i] - b.world[i]) * (a.world[i] - b.world[i]);
    const View& v = a.view[0];
    const float cells = v.Ok() ? std::sqrt(d) / kNearM / ((v.r - v.l) / kW) : 0.0f;
    if (same && cells < 0.15f) return 0;
    return std::isfinite(cells) ? std::min(kReachMost, 1 + static_cast<int>(std::min(cells, 100.0f) + 0.5f)) : kReachMost;
}

// ---- One eye of the middle pair ----------------------------------------------------------------------------------------------

struct EyeFind {
    uint8_t cells[kTiles] = {};  // cells of each tile that flicker
    bool hit[kTiles] = {};
    int tiles = 0, tilesSeen = 0;
    int hitCells = 0, upCells = 0;  // in the tiles hit; of them those brighter than before and after
    double force = 0;               // the sum of what those cells are outside by
    float jump = 0;                 // the whole picture's brightness, this pair alone (0: no jump)
};

// The range of colours in `e`, `reach` cells each way.
struct Range {
    const Planes* lo = nullptr;
    const Planes* hi = nullptr;
    Planes a[2], b[2];  // room for the wider ones
    void Of(const EyeImage& e, int reach) {
        lo = reach ? &e.lo : &e.px;
        hi = reach ? &e.hi : &e.px;
        for (int k = 1; k < reach; ++k) {
            Planes &l = a[k & 1], &h = b[k & 1];
            for (int c = 0; c < 3; ++c) {
                Spread(lo->c[c], l.c[c], false);
                Spread(hi->c[c], h.c[c], true);
            }
            lo = &l;
            hi = &h;
        }
    }
};

inline bool Agree(int around, int one, int other) { return around * 20 <= std::min(one, other) * 13; }  // under 0.65

// How far cell `i` of `B` lies outside the ranges of its places in the pair before and the one after (0: it does not, or
// those two do not agree). `brighter`: above them.
inline int Outside(const EyeImage& B, const EyeImage& A, const EyeImage& C, const Range& ra, const Range& rc, int i, int ia, int ic,
                   bool* brighter) {
    int best = 0;
    for (int c = 0; c < 3; ++c) {
        const int b = B.px.c[c][i];
        const int above = b - std::max(ra.hi->c[c][ia], rc.hi->c[c][ic]);
        const int below = std::min(ra.lo->c[c][ia], rc.lo->c[c][ic]) - b;
        const int m = std::max(above, below);
        if (m <= best) continue;
        const int a = A.px.c[c][ia], d = C.px.c[c][ic];
        if (!Agree(std::abs(a - d), std::abs(b - a), std::abs(b - d))) continue;
        best = m;
        *brighter = above > below;
    }
    return best;
}

// `toA`, `toC`: where this pair's cells are in the pair before and the one after. While the camera turns, a cell must be
// outside at the turned place (the world) and at its own (what turns with the camera: the AC's arms when the AC turns).
// `work`: room for the ranges. `level`: Config::level.
inline EyeFind JudgeEye(const Shot& before, const Shot& now, const Shot& after, int eye, const Where& toA, const Where& toC, int reach,
                        int level, Range work[2]) {
    EyeFind f;
    const EyeImage &A = before.eye[eye], &B = now.eye[eye], &C = after.eye[eye];
    work[0].Of(A, reach);
    work[1].Of(C, reach);
    const bool still = toA.same && toC.same;
    uint8_t seen[kTiles] = {}, up[kTiles] = {};
    int force[kTiles] = {};
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const int i = y * kW + x;
            const int ia = toA.same ? i : toA.at[i], ic = toC.same ? i : toC.at[i];
            if (ia < 0 || ic < 0) continue;
            const int t = y / kTile * kTX + x / kTile;
            ++seen[t];
            bool brighter = false;
            int m = Outside(B, A, C, work[0], work[1], i, ia, ic, &brighter);
            if (m < level) continue;
            if (!still) {
                bool ignored = false;
                m = std::min(m, Outside(B, A, C, work[0], work[1], i, i, i, &ignored));
                if (m < level) continue;
            }
            ++f.cells[t];
            up[t] += brighter;
            force[t] += m;
        }
    for (int t = 0; t < kTiles; ++t) {
        if (seen[t] * 2 < kTile * kTile) continue;
        ++f.tilesSeen;
        if (f.cells[t] * 10 < seen[t] * 3) continue;
        f.hit[t] = true;
        ++f.tiles;
        f.hitCells += f.cells[t];
        f.upCells += up[t];
        f.force += force[t];
    }
    const float da = B.luma - A.luma, dc = B.luma - C.luma;
    if (da * dc > 0 && std::min(std::fabs(da), std::fabs(dc)) > 1.5f &&
        std::fabs(A.luma - C.luma) < 0.65f * std::min(std::fabs(da), std::fabs(dc)))
        f.jump = (da + dc) * 0.5f;
    return f;
}

// ---- The two eyes against each other ----------------------------------------------------------------------------------------

// The same direction in the other eye's image, in cells (a column, a row); outside: under 0 or past the end.
struct Across {
    int col[kW], row[kH];
    Across(const View& from, const View& to) {
        for (int x = 0; x < kW; ++x) {
            const float t = from.l + (static_cast<float>(x) + 0.5f) * (from.r - from.l) / kW;
            col[x] = static_cast<int>(std::floor((t - to.l) / (to.r - to.l) * kW));
        }
        for (int y = 0; y < kH; ++y) {
            const float t = from.u - (static_cast<float>(y) + 0.5f) * (from.u - from.d) / kH;
            row[y] = static_cast<int>(std::floor((to.u - t) / (to.u - to.d) * kH));
        }
    }
};

// How many cells the distance between the eyes moves something that is 0.8 m away (nearer is the AC's own head).
inline int ApartCells(const PairInfo& p) {
    const View& v = p.view[0];
    const float shift = p.shift != 0 ? std::fabs(p.shift) : 0.065f;
    const float cells = v.Ok() ? shift / 0.8f / ((v.r - v.l) / kW) : 0.0f;
    return std::clamp(std::isfinite(cells) ? static_cast<int>(std::ceil(cells)) : 6, 1, 6);
}

inline constexpr int kSideLevel = 14;    // how far outside the other eye's range counts
inline constexpr float kSideKeep = 11.0f / 12.0f;  // of a tile's share at each look; a few dozen looks a second
inline constexpr float kSideLasting = 0.8f;

struct Sides {
    float share[2][kTiles] = {};  // how steadily each tile of an eye differs from the other eye (0..1)
    float bias[2][kTiles] = {};   // the right eye brighter (+) or darker (-) there, levels
    int looks = 0;
    void Clear() { *this = Sides{}; }

    void Look(const Shot& s) {
        const View &l = s.info.view[0], &r = s.info.view[1];
        if (!l.Ok() || !r.Ok()) return;
        ++looks;
        const int apart = ApartCells(s.info);
        for (int e = 0; e < 2; ++e) {
            const Across to(s.info.view[e], s.info.view[1 - e]);
            const EyeImage &me = s.eye[e], &other = s.eye[1 - e];
            const int step = e == 0 ? -2 : 2;  // what is near is further left in the right eye's image
            uint8_t seen[kTiles] = {}, odd[kTiles] = {};
            int sum[kTiles] = {};
            for (int y = 0; y < kH; ++y) {
                const int oy = to.row[y];
                if (oy < 0 || oy >= kH) continue;
                for (int x = 0; x < kW; ++x) {
                    const int ox = to.col[x];
                    const int last = ox + (e == 0 ? -apart : apart);
                    if (ox < 0 || ox >= kW || last < 0 || last >= kW) continue;  // not in the other eye's view
                    const int t = y / kTile * kTX + x / kTile, i = y * kW + x;
                    ++seen[t];
                    int most = 0;  // signed: the other eye above (+) or below (-)
                    for (int c = 0; c < 3; ++c) {
                        int lo = 255, hi = 0;
                        for (int k = 0, at = ox; k <= apart + 1; k += 2, at += step) {
                            const int j = oy * kW + std::clamp(at, 0, kW - 1);
                            lo = std::min<int>(lo, other.lo.c[c][j]);
                            hi = std::max<int>(hi, other.hi.c[c][j]);
                        }
                        const int v = me.px.c[c][i];
                        const int d = v < lo ? lo - v : v > hi ? hi - v : 0;
                        if (std::abs(d) > std::abs(most)) most = d;
                    }
                    if (std::abs(most) < kSideLevel) continue;
                    ++odd[t];
                    sum[t] += most;
                }
            }
            for (int t = 0; t < kTiles; ++t) {
                // Half of it: what only one eye sees past a near object's edge is two or three cells wide.
                const bool differs = seen[t] * 2 >= kTile * kTile && odd[t] * 2 >= seen[t];
                share[e][t] = share[e][t] * kSideKeep + (differs ? 1.0f - kSideKeep : 0.0f);
                if (differs) {
                    const float d = static_cast<float>(sum[t]) / odd[t] * (e == 0 ? 1.0f : -1.0f);
                    bias[e][t] += (d - bias[e][t]) * 0.2f;
                }
            }
        }
    }
    // The tiles that go on differing, of the eye that shows more of them; and how the right one differs there.
    int Lasting(float* right, int regions[9]) const;
};

// ---- Where -------------------------------------------------------------------------------------------------------------------

inline int RegionOf(int tile) { return std::min(tile / kTX * 3 / kTY, 2) * 3 + std::min(tile % kTX * 3 / kTX, 2); }
inline const char* RegionName(int r) {
    static const char* const names[9] = {"top left",    "top",    "top right",    "left", "the middle", "right",
                                         "bottom left", "bottom", "bottom right"};
    return r >= 0 && r < 9 ? names[r] : "?";
}

inline int Sides::Lasting(float* right, int regions[9]) const {
    int n[2] = {};
    for (int e = 0; e < 2; ++e)
        for (int t = 0; t < kTiles; ++t) n[e] += share[e][t] > kSideLasting;
    const int e = n[1] > n[0] ? 1 : 0;
    double sum = 0;
    for (int i = 0; i < 9; ++i) regions[i] = 0;
    for (int t = 0; t < kTiles; ++t) {
        if (share[e][t] <= kSideLasting) continue;
        sum += bias[e][t];
        ++regions[RegionOf(t)];
    }
    *right = n[e] ? static_cast<float>(sum / n[e]) : 0.0f;
    return n[e];
}

// ---- Why --------------------------------------------------------------------------------------------------------------------

enum class Cause : uint8_t { Camera = 0, Arms, Right, Early, Hud, None };
inline constexpr int kCauses = 6;
inline const char* CauseName(Cause c) {
    switch (c) {
        case Cause::Camera: return "another camera";
        case Cause::Arms: return "the arm write";
        case Cause::Right: return "the right eye's constants";
        case Cause::Early: return "signals let go early";
        case Cause::Hud: return "the HUD in the picture";
        case Cause::None: break;
    }
    return "NO KNOWN CAUSE";
}

// The bits of the middle frame that neither neighbour has, or both have and it has not.
inline uint32_t OddBits(uint32_t before, uint32_t now, uint32_t after) { return (now ^ before) & (now ^ after); }

inline Cause CauseOf(uint32_t odd) {
    if (odd & kNotesCamera) return Cause::Camera;
    if (odd & kNotesArms) return Cause::Arms;
    if (odd & kNotesRight) return Cause::Right;
    if (odd & kNoteEarly) return Cause::Early;
    if (odd & kNoteHudIn) return Cause::Hud;
    return Cause::None;
}

// ---- What comes out ------------------------------------------------------------------------------------------------------------

enum class Eye : uint8_t { Left = 0, Right, Both };
inline const char* EyeName(Eye e) { return e == Eye::Left ? "left eye only" : e == Eye::Right ? "right eye only" : "both eyes"; }

struct Finding {
    bool flicker = false;
    bool sides = false;      // instead: the two eyes go on differing (now, not in one frame)
    bool jumped = false;     // instead: the whole picture sat elsewhere (flicker/JumpMath.h); `text` says how
    std::string text;
    PairInfo pair;           // the middle one
    uint64_t seq[3] = {};    // the three pairs
    Eye eye = Eye::Both;
    int tiles[2] = {};
    int region = 4;
    float level = 0;         // how far outside, on average
    bool brighter = false;   // only ever brighter than around it
    bool whole = false;      // over a quarter of an eye's picture
    float jump = 0;          // the whole picture's brightness, this pair alone
    uint32_t odd = 0;        // the notes it is alone with
    Cause cause = Cause::None;
    bool repeated = false, skipped = false;  // a pair shown twice, a game frame not shown, just before or after it
    int reach = 0;           // the range's cells for the camera's travel
    int lasting = 0;         // `sides`: how many tiles
    float right = 0;         // ... and the right eye brighter (+) or darker (-) by
    double score = 0;        // for the pictures: the worst first
    bool marked[2][kTiles] = {};  // the tiles, for the picture
};

struct Second {
    uint64_t pairs = 0, judged = 0;  // got; judged (the middle of three in a row)
    uint64_t flicker = 0, eye[3] = {}, brighter = 0, whole = 0, moving = 0;
    uint64_t cause[kCauses] = {};
    uint64_t noneRepeated = 0, noneSkipped = 0;  // of those without a cause: beside a repeated pair, a skipped frame
    uint64_t where[9] = {};
    uint64_t jumps = 0;
    float jumpMost = 0;
    uint64_t repeats = 0, skips = 0, skippedWithheld = 0, skippedNoRight = 0;
    int lasting = 0;
    float right = 0;
    int lastingWhere[9] = {};
};

class Meter {
public:
    // Without a camera (a recording): how many cells each way the range reaches.
    int reachWithoutCamera = 1;

    // One more pair. `rgbx`: each eye's kH rows of kW cells, `pitch` bytes apart. True: `out` tells about the pair
    // before it. `notes`: for the frames that got no pair (nullptr: none).
    bool Push(const PairInfo& info, const uint8_t* const rgbx[2], size_t pitch, const Config& cfg, const NoteBook* notes,
              Finding* out) {
        *out = Finding{};
        ++now_.pairs;
        if (have_ && (info.ms - At(0).info.ms > 100.0 || info.gameFrame < At(0).info.gameFrame)) Forget();  // a menu, a load
        if (have_) Gap(At(0).info, info, notes);
        next_ = (next_ + 1) % 3;
        Shot& s = shots_[next_];
        s.info = info;
        for (int e = 0; e < 2; ++e) s.eye[e].Take(rgbx[e], pitch);
        have_ = std::min(have_ + 1, 3);
        if (have_ < 3) return false;
        ++now_.judged;
        Judge(cfg, out);
        if (++sinceSides_ >= kSidesEvery) {
            sinceSides_ = 0;
            sides_.Look(At(1));
            now_.lasting = sides_.Lasting(&now_.right, now_.lastingWhere);
            if (!out->flicker && now_.lasting >= kSidesTiles && (sidesSaid_ == 0 || info.ms - sidesSaid_ > kSidesAgainMs)) {
                sidesSaid_ = info.ms;
                SidesFinding(out);
            }
        }
        return out->flicker || out->sides;
    }

    // Forgets the pairs seen (the next ones do not follow them).
    void Forget() {
        have_ = 0;
        sides_.Clear();
    }

    Second Take() {
        const Second s = now_;
        now_ = Second{};
        now_.lasting = s.lasting;  // a state: it stays until looked at again
        now_.right = s.right;
        std::copy(std::begin(s.lastingWhere), std::end(s.lastingWhere), std::begin(now_.lastingWhere));
        return s;
    }

private:
    static constexpr int kSidesEvery = 4, kSidesTiles = 3;
    static constexpr double kSidesAgainMs = 300000.0;  // each takes one of the run's pictures

    const Shot& At(int back) const { return shots_[(next_ + 3 - back) % 3]; }

    void Gap(const PairInfo& a, const PairInfo& b, const NoteBook* notes) {
        if (b.headFrame > a.headFrame + 1) now_.repeats += b.headFrame - a.headFrame - 1;
        if (!a.gameFrame || b.gameFrame <= a.gameFrame + 1) return;
        const uint64_t n = b.gameFrame - a.gameFrame - 1;
        now_.skips += n;
        FrameNote note;
        for (uint64_t f = a.gameFrame + 1; notes && f < b.gameFrame && f < a.gameFrame + 1 + 32; ++f) {
            if (!notes->Read(f, &note)) continue;
            if (note.bits & kNoteWithheld) ++now_.skippedWithheld;
            else if (note.bits & kNoteNoRight) ++now_.skippedNoRight;
        }
    }

    // Which eye's own: each tile hit is looked for at the same place in the other eye, one tile around.
    static Eye WhichEye(const PairInfo& p, const EyeFind f[2]) {
        if (!p.view[0].Ok() || !p.view[1].Ok()) return f[0].tiles && f[1].tiles ? Eye::Both : f[0].tiles ? Eye::Left : Eye::Right;
        int alone[2] = {}, both = 0;
        for (int e = 0; e < 2; ++e) {
            const Across to(p.view[e], p.view[1 - e]);
            for (int t = 0; t < kTiles; ++t) {
                if (!f[e].hit[t]) continue;
                const int x = to.col[t % kTX * kTile + kTile / 2], y = to.row[t / kTX * kTile + kTile / 2];
                if (x < 0 || y < 0 || x >= kW || y >= kH) continue;  // the other eye does not see it: says nothing
                bool there = false;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int ox = x / kTile + dx, oy = y / kTile + dy;
                        if (ox >= 0 && oy >= 0 && ox < kTX && oy < kTY) there |= f[1 - e].cells[oy * kTX + ox] >= 3;
                    }
                ++(there ? both : alone[e]);
            }
        }
        if (both >= std::max(alone[0], alone[1])) return Eye::Both;
        return alone[0] > alone[1] ? Eye::Left : Eye::Right;
    }

    void Judge(const Config& cfg, Finding* out) {
        const Shot &a = At(2), &b = At(1), &c = At(0);
        EyeFind f[2];
        for (int e = 0; e < 2; ++e) {
            Turned(b.info, a.info, e, &toA_);
            Turned(b.info, c.info, e, &toC_);
            // As wide as the wider of the two steps needs.
            const bool same = toA_.same && toC_.same;
            out->reach = std::max(ReachFor(b.info, a.info, same, reachWithoutCamera), ReachFor(b.info, c.info, same, reachWithoutCamera));
            f[e] = JudgeEye(a, b, c, e, toA_, toC_, out->reach, cfg.level, work_);
        }
        const float jump = std::fabs(f[0].jump) > std::fabs(f[1].jump) ? f[0].jump : f[1].jump;
        if (jump != 0) {
            ++now_.jumps;
            if (std::fabs(jump) > std::fabs(now_.jumpMost)) now_.jumpMost = jump;
        }
        if (std::max(f[0].tiles, f[1].tiles) < cfg.tiles) return;
        out->flicker = true;
        out->pair = b.info;
        for (int k = 0; k < 3; ++k) out->seq[k] = At(2 - k).info.seq;
        out->eye = WhichEye(b.info, f);
        int regions[9] = {};
        for (int e = 0; e < 2; ++e) {
            out->tiles[e] = f[e].tiles;
            out->whole |= f[e].tiles * 4 > f[e].tilesSeen;
            for (int t = 0; t < kTiles; ++t) {
                regions[RegionOf(t)] += f[e].hit[t];
                out->marked[e][t] = f[e].hit[t];
            }
        }
        out->region = static_cast<int>(std::max_element(regions, regions + 9) - regions);
        const int cells = f[0].hitCells + f[1].hitCells;
        const double force = f[0].force + f[1].force;
        out->level = cells ? static_cast<float>(force / cells) : 0.0f;
        out->brighter = (f[0].upCells + f[1].upCells) * 20 >= cells * 19;
        out->jump = jump;
        out->odd = OddBits(a.info.notes, b.info.notes, c.info.notes);
        out->cause = CauseOf(out->odd);
        out->repeated = b.info.headFrame > a.info.headFrame + 1 || c.info.headFrame > b.info.headFrame + 1;
        out->skipped = a.info.gameFrame && (b.info.gameFrame > a.info.gameFrame + 1 || c.info.gameFrame > b.info.gameFrame + 1);
        // The pictures are for what is not understood: one eye's own and no known cause first, a flash of light last.
        out->score = force * (out->eye == Eye::Both ? 1.0 : 2.0) * (out->cause == Cause::None ? 2.0 : 1.0) * (out->brighter ? 0.25 : 1.0);

        ++now_.flicker;
        ++now_.eye[static_cast<int>(out->eye)];
        ++now_.cause[static_cast<int>(out->cause)];
        ++now_.where[out->region];
        now_.brighter += out->brighter;
        now_.whole += out->whole;
        now_.moving += out->reach > 1;
        if (out->cause == Cause::None) {
            now_.noneRepeated += out->repeated;
            now_.noneSkipped += out->skipped;
        }
    }

    void SidesFinding(Finding* out) const {
        out->sides = true;
        out->pair = At(1).info;
        for (int k = 0; k < 3; ++k) out->seq[k] = At(2 - k).info.seq;
        out->lasting = now_.lasting;
        out->right = now_.right;
        out->region = static_cast<int>(std::max_element(now_.lastingWhere, now_.lastingWhere + 9) - now_.lastingWhere);
        out->score = 1e12;  // rare, and worth a picture whatever else happened
        for (int e = 0; e < 2; ++e)
            for (int t = 0; t < kTiles; ++t) out->marked[e][t] = sides_.share[e][t] > kSideLasting;
    }

    Shot shots_[3];
    Range work_[2];
    Where toA_, toC_;
    int next_ = 0, have_ = 0;
    Sides sides_;
    int sinceSides_ = 0;
    double sidesSaid_ = 0;
    Second now_;
};

// ---- In words -----------------------------------------------------------------------------------------------------------------

template <class Count>
inline std::string WhereText(const Count counts[9]) {
    std::string s;
    bool used[9] = {};
    for (int n = 0; n < 3; ++n) {  // the three places it happens most
        int best = -1;
        for (int i = 0; i < 9; ++i)
            if (!used[i] && counts[i] > 0 && (best < 0 || counts[i] > counts[best])) best = i;
        if (best < 0) break;
        used[best] = true;
        s += (s.empty() ? "" : ", ") + std::string(RegionName(best)) + " " + std::to_string(static_cast<unsigned long long>(counts[best]));
    }
    return s.empty() ? "nowhere" : s;
}

// The second's line. `missed`: pairs the meter's thread was too slow for.
inline std::string SecondText(const Second& s, uint64_t missed) {
    auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    char t[1024];
    std::snprintf(t, sizeof(t),
                  "1s: %llu pairs judged (%llu not read in time), FLICKER in %llu: left eye only %llu, right eye only %llu, both %llu; NO KNOWN CAUSE "
                  "%llu (beside a repeated pair %llu, beside a skipped frame %llu); another camera %llu, the arm write %llu, the right "
                  "eye's constants %llu, signals let go early %llu, the HUD %llu; where: %s; only brighter (a shot, a spark) %llu, over a "
                  "quarter of the picture %llu, while flying %llu",
                  n(s.judged), n(missed), n(s.flicker), n(s.eye[0]), n(s.eye[1]), n(s.eye[2]), n(s.cause[static_cast<int>(Cause::None)]),
                  n(s.noneRepeated), n(s.noneSkipped), n(s.cause[static_cast<int>(Cause::Camera)]), n(s.cause[static_cast<int>(Cause::Arms)]),
                  n(s.cause[static_cast<int>(Cause::Right)]), n(s.cause[static_cast<int>(Cause::Early)]),
                  n(s.cause[static_cast<int>(Cause::Hud)]), WhereText(s.where).c_str(), n(s.brighter), n(s.whole), n(s.moving));
    return t;
}

// The second line of it: brightness, the two eyes, the pairs.
inline std::string SecondMore(const Second& s) {
    auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
    char t[768];
    std::string sides = "the two eyes agree";
    if (s.lasting) {
        std::snprintf(t, sizeof(t), "LEFT AND RIGHT DIFFER for good in %d of %d tiles (%s), the right %.0f levels %s", s.lasting, kTiles,
                      WhereText(s.lastingWhere).c_str(), std::fabs(s.right), s.right < 0 ? "darker" : "brighter");
        sides = t;
    }
    std::snprintf(t, sizeof(t),
                  "1s: the whole picture's brightness jumped for one frame %llu times (at most %+.1f of 255); %s; pairs shown again %llu; game "
                  "frames never shown %llu (kept back %llu, no right eye %llu)",
                  n(s.jumps), s.jumpMost, sides.c_str(), n(s.repeats), n(s.skips), n(s.skippedWithheld), n(s.skippedNoRight));
    return t;
}

inline std::string NotesText(uint32_t bits) {
    static constexpr struct {
        uint32_t bit;
        const char* text;
    } kText[] = {
        {kNoteArms, "arms written"},
        {kNoteArmsNoPose, "arms: no pose fits"},
        {kNoteArmsNone, "arms: none solved"},
        {kNoteArmsDoubt, "arms: bones not told apart"},
        {kNoteArmsReach, "arms: out of reach"},
        {kNoteArmsRough, "arms: place only roughly known"},
        {kNoteOtherCamera, "another camera"},
        {kNoteNoCamera, "no camera found"},
        {kNoteWithheld, "kept back"},
        {kNoteRightAsLeft, "right eye drawn as the left"},
        {kNoteRightPart, "right eye: some constants left alone"},
        {kNoteEarly, "signals let go early"},
        {kNoteNoRight, "no right eye"},
        {kNoteHudIn, "HUD in the picture"},
        {kNoteCarried, "camera carried over from an earlier frame"},
        {kNoteRelabelled, "shown with the pose of another frame's camera"},
    };
    std::string s;
    for (const auto& k : kText)
        if (bits & k.bit) s += (s.empty() ? "" : ", ") + std::string(k.text);
    return s.empty() ? "nothing" : s;
}

// One finding, for the log and beside its picture.
inline std::string FindingText(const Finding& f) {
    if (f.jumped) return f.text;
    char t[768];
    if (f.sides) {
        std::snprintf(t, sizeof(t), "game frame %llu: left and right differ for good in %d tiles, mostly %s, the right %.0f levels %s",
                      static_cast<unsigned long long>(f.pair.gameFrame), f.lasting, RegionName(f.region), std::fabs(f.right),
                      f.right < 0 ? "darker" : "brighter");
        return t;
    }
    std::snprintf(t, sizeof(t),
                  "game frame %llu: %s, %d and %d tiles (left, right), mostly %s, %.0f levels%s%s; %s (alone with: %s; its notes: "
                  "%s)%s%s; range %d cells",
                  static_cast<unsigned long long>(f.pair.gameFrame), EyeName(f.eye), f.tiles[0], f.tiles[1], RegionName(f.region), f.level,
                  f.brighter ? ", only brighter" : "", f.whole ? ", over a quarter of the picture" : "", CauseName(f.cause),
                  NotesText(f.odd).c_str(), NotesText(f.pair.notes).c_str(), f.repeated ? "; beside a repeated pair" : "",
                  f.skipped ? "; beside a skipped frame" : "", f.reach);
    return t;
}

// The picture of a finding: the pairs before, at and after it from left to right, the left eye above the right one;
// red lines round the tiles found, in the middle pair. `image`: [pair * 2 + eye], w * h RGBA pixels.
struct Sheet {
    static constexpr uint32_t kGap = 8;
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> px;  // RGBA
};
inline Sheet MakeSheet(const Finding& f, const std::vector<uint8_t> image[6], uint32_t w, uint32_t h) {
    Sheet s;
    s.w = w * 3 + Sheet::kGap * 2;
    s.h = h * 2 + Sheet::kGap;
    s.px.assign(static_cast<size_t>(s.w) * s.h * 4, 0);
    for (int i = 0; i < 6; ++i) {
        const uint32_t x0 = static_cast<uint32_t>(i / 2) * (w + Sheet::kGap), y0 = static_cast<uint32_t>(i % 2) * (h + Sheet::kGap);
        if (image[i].size() < static_cast<size_t>(w) * h * 4) continue;
        for (uint32_t y = 0; y < h; ++y)
            std::memcpy(s.px.data() + (static_cast<size_t>(y0 + y) * s.w + x0) * 4, image[i].data() + static_cast<size_t>(y) * w * 4,
                        static_cast<size_t>(w) * 4);
        if (i / 2 != 1) continue;
        const bool* hit = f.marked[i % 2];
        auto at = [&](uint32_t x, uint32_t y) { return static_cast<int>(y * kTY / h) * kTX + static_cast<int>(x * kTX / w); };
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                if (!hit[at(x, y)]) continue;
                const bool edge = x == 0 || y == 0 || x + 1 == w || y + 1 == h || !hit[at(x - 1, y)] || !hit[at(x + 1, y)] ||
                                  !hit[at(x, y - 1)] || !hit[at(x, y + 1)];
                if (!edge) continue;
                uint8_t* p = s.px.data() + (static_cast<size_t>(y0 + y) * s.w + x0 + x) * 4;
                p[0] = 255;
                p[1] = p[2] = 0;
            }
    }
    return s;
}

// A picture's file name: "143501-250_f123456_right-eye-only_no-known-cause.png".
inline std::string PictureName(int hour, int minute, int second, int ms, const Finding& f) {
    char t[160];
    std::snprintf(t, sizeof(t), "%02d%02d%02d-%03d_f%llu_%s_%s.png", hour, minute, second, ms, static_cast<unsigned long long>(f.pair.gameFrame),
                  f.sides ? "left against right" : EyeName(f.eye), f.sides ? "lasting" : f.jumped ? "whole picture jumped" : CauseName(f.cause));
    std::string s = t;
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool plain = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!plain) c = '-';
    }
    return s;
}

}  // namespace rv::flicker
