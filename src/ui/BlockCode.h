#pragma once

// A picture into the 4x4 blocks a game's texture is made of (docs/BUTTON-ICONS.md): BC7, BC3 and BC1, for pictures of a button's size.
// Written from Microsoft's documentation of the formats (learn.microsoft.com, "BC7 Format Mode Reference", "Texture Block Compression in
// Direct3D 11"). Small and exact rather than fast: some hundred blocks, once, on a thread of its own.
//
// BC7 is written in three of its eight modes, block by block the one that looks nearest:
//   mode 6: colour and alpha on ONE line of 16 steps (a white shape on clear, a plain edge)
//   mode 4: colour on a line of 4 steps, alpha on one of its own of 8, or the other way round (white lines, their dark hem and clear)
//   mode 5: 4 steps each, with finer ends
//
// Pure: icon_find_selftest reads the blocks back with the format's own rules, icon_swap_selftest with Direct3D.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace rv::blockcode {

using Texel = uint8_t[4];  // R, G, B, A

namespace detail {

// Bits from the lowest up, as BC7 numbers them.
class Bits {
public:
    explicit Bits(uint8_t* out) : out_(out) { std::memset(out, 0, 16); }
    void Put(uint32_t value, int n) {
        for (int i = 0; i < n; ++i, ++at_)
            if (value >> i & 1) out_[at_ >> 3] = static_cast<uint8_t>(out_[at_ >> 3] | 1u << (at_ & 7));
    }
    int At() const { return at_; }

private:
    uint8_t* out_;
    int at_ = 0;
};

inline constexpr int kWeights2[4] = {0, 21, 43, 64};
inline constexpr int kWeights3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
inline constexpr int kWeights4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
inline int Mix(int a, int b, int w) { return ((64 - w) * a + w * b + 32) >> 6; }
inline int Sq(int v) { return v * v; }

// The line through 16 points of N numbers: its two ends (the points' reach along their main direction).
template <int N>
void Line(const float (&p)[16][N], float (&a)[N], float (&b)[N]) {
    float mean[N] = {}, cov[N][N] = {}, axis[N];
    for (const auto& q : p)
        for (int c = 0; c < N; ++c) mean[c] += q[c] / 16;
    for (const auto& q : p)
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j) cov[i][j] += (q[i] - mean[i]) * (q[j] - mean[j]);
    // Start from the widest channel's row, then the power iteration.
    int widest = 0;
    for (int c = 1; c < N; ++c)
        if (cov[c][c] > cov[widest][widest]) widest = c;
    for (int c = 0; c < N; ++c) axis[c] = cov[widest][c];
    for (int k = 0; k < 12; ++k) {
        float next[N] = {}, most = 0;
        for (int i = 0; i < N; ++i) {
            for (int j = 0; j < N; ++j) next[i] += cov[i][j] * axis[j];
            most = std::max(most, std::fabs(next[i]));
        }
        if (most < 1e-6f) break;
        for (int i = 0; i < N; ++i) axis[i] = next[i] / most;
    }
    float len = 0;
    for (const float v : axis) len += v * v;
    float lo = 0, hi = 0;
    if (len > 1e-9f) {
        lo = 1e9f, hi = -1e9f;
        for (const auto& q : p) {
            float t = 0;
            for (int c = 0; c < N; ++c) t += (q[c] - mean[c]) * axis[c];
            lo = std::min(lo, t / len);
            hi = std::max(hi, t / len);
        }
    }
    for (int c = 0; c < N; ++c) {
        a[c] = std::clamp(mean[c] + axis[c] * lo, 0.0f, 255.0f);
        b[c] = std::clamp(mean[c] + axis[c] * hi, 0.0f, 255.0f);
    }
}

// The ends that fit best when each point keeps its step `w` (0 to 64): least squares.
template <int N>
void Refit(const float (&p)[16][N], const int (&w)[16], float (&a)[N], float (&b)[N]) {
    float aa = 0, ab = 0, bb = 0, pa[N] = {}, pb[N] = {};
    for (int i = 0; i < 16; ++i) {
        const float t = static_cast<float>(w[i]) / 64, s = 1 - t;
        aa += s * s, ab += s * t, bb += t * t;
        for (int c = 0; c < N; ++c) pa[c] += s * p[i][c], pb[c] += t * p[i][c];
    }
    const float det = aa * bb - ab * ab;
    if (std::fabs(det) < 1e-4f) return;
    for (int c = 0; c < N; ++c) {
        a[c] = std::clamp((pa[c] * bb - pb[c] * ab) / det, 0.0f, 255.0f);
        b[c] = std::clamp((pb[c] * aa - pa[c] * ab) / det, 0.0f, 255.0f);
    }
}

// How far a block is from the picture for the eye: a colour counts as much as its alpha lets it be seen.
inline int Seen(const Texel (&a)[16], const Texel (&b)[16]) {
    int sum = 0;
    for (int i = 0; i < 16; ++i) {
        sum += Sq(a[i][3] - b[i][3]);
        for (int c = 0; c < 3; ++c) sum += Sq((a[i][c] * a[i][3] - b[i][c] * b[i][3]) / 255);
    }
    return sum;
}

// Mode 6; `out` 16 bytes, `back` what they read as.
inline void Mode6(const Texel (&t)[16], uint8_t* out, Texel (&back)[16]) {
    float p[16][4], a[4], b[4];
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 4; ++c) p[i][c] = t[i][c];
    Line(p, a, b);
    int best = 0x7FFFFFFF, end[2][4] = {}, low[2] = {}, index[16] = {};
    for (int round = 0; round < 3; ++round) {
        int w[16] = {};
        for (int bits = 0; bits < 4; ++bits) {  // the two ends' lowest bits, shared by their four channels
            const int pb[2] = {bits & 1, bits >> 1};
            int e[2][4], full[2][4], idx[16], error = 0;
            for (int c = 0; c < 4; ++c) {
                e[0][c] = std::clamp(static_cast<int>(std::lround((a[c] - static_cast<float>(pb[0])) / 2)), 0, 127);
                e[1][c] = std::clamp(static_cast<int>(std::lround((b[c] - static_cast<float>(pb[1])) / 2)), 0, 127);
                full[0][c] = e[0][c] << 1 | pb[0], full[1][c] = e[1][c] << 1 | pb[1];
            }
            for (int i = 0; i < 16; ++i) {
                int nearest = 0x7FFFFFFF;
                for (int k = 0; k < 16; ++k) {
                    int d = 0;
                    for (int c = 0; c < 4; ++c) d += Sq(Mix(full[0][c], full[1][c], kWeights4[k]) - t[i][c]);
                    if (d < nearest) nearest = d, idx[i] = k;
                }
                error += nearest;
            }
            if (error >= best) continue;
            best = error;
            std::memcpy(end, e, sizeof(end));
            low[0] = pb[0], low[1] = pb[1];
            std::memcpy(index, idx, sizeof(index));
        }
        if (!best) break;
        for (int i = 0; i < 16; ++i) w[i] = kWeights4[index[i]];
        Refit(p, w, a, b);
    }
    if (index[0] & 8) {  // the first texel's highest bit is not stored: it must be 0
        std::swap(end[0], end[1]);
        std::swap(low[0], low[1]);
        for (int& i : index) i = 15 - i;
    }
    Bits o(out);
    o.Put(1u << 6, 7);
    for (int c = 0; c < 4; ++c) o.Put(static_cast<uint32_t>(end[0][c]), 7), o.Put(static_cast<uint32_t>(end[1][c]), 7);
    o.Put(static_cast<uint32_t>(low[0]), 1), o.Put(static_cast<uint32_t>(low[1]), 1);
    for (int i = 0; i < 16; ++i) {
        o.Put(static_cast<uint32_t>(index[i]), i ? 4 : 3);
        for (int c = 0; c < 4; ++c) back[i][c] = static_cast<uint8_t>(Mix(end[0][c] << 1 | low[0], end[1][c] << 1 | low[1], kWeights4[index[i]]));
    }
}

// N channels of `t` from channel `from`, ends of `bits` bits, 4 or 8 steps.
template <int N>
void Steps(const Texel (&t)[16], int from, int bits, int steps, int (&end)[2][N], int (&index)[16], Texel (&back)[16]) {
    const int* const weight = steps == 8 ? kWeights3 : kWeights2;
    float p[16][N], a[N], b[N];
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < N; ++c) p[i][c] = t[i][from + c];
    Line(p, a, b);
    const int most = (1 << bits) - 1;
    int best = 0x7FFFFFFF;
    for (int round = 0; round < 4; ++round) {
        int e[2][N], full[2][N], idx[16] = {}, error = 0;
        for (int c = 0; c < N; ++c) {
            for (int k = 0; k < 2; ++k) {
                e[k][c] = std::clamp(static_cast<int>(std::lround((k ? b[c] : a[c]) * static_cast<float>(most) / 255)), 0, most);
                full[k][c] = e[k][c] << (8 - bits) | e[k][c] >> (2 * bits - 8);
            }
        }
        for (int i = 0; i < 16; ++i) {
            int nearest = 0x7FFFFFFF;
            for (int k = 0; k < steps; ++k) {
                int d = 0;
                for (int c = 0; c < N; ++c) d += Sq(Mix(full[0][c], full[1][c], weight[k]) - t[i][from + c]);
                if (d < nearest) nearest = d, idx[i] = k;
            }
            error += nearest;
        }
        if (error < best) {
            best = error;
            std::memcpy(end, e, sizeof(e));
            std::memcpy(index, idx, sizeof(idx));
            for (int i = 0; i < 16; ++i)
                for (int c = 0; c < N; ++c) back[i][from + c] = static_cast<uint8_t>(Mix(full[0][c], full[1][c], weight[idx[i]]));
        }
        if (!best) break;
        int w[16];
        for (int i = 0; i < 16; ++i) w[i] = weight[idx[i]];
        Refit(p, w, a, b);
    }
    if (index[0] & (steps / 2)) {  // the first texel's highest bit is not stored: it must be 0
        std::swap(end[0], end[1]);
        for (int& i : index) i = steps - 1 - i;
    }
}

// `fine`: the 8 steps go to the colour, not to alpha.
inline void Mode4(const Texel (&t)[16], bool fine, uint8_t* out, Texel (&back)[16]) {
    int rgb[2][3] = {}, alpha[2][1] = {}, ci[16] = {}, ai[16] = {};
    Steps<3>(t, 0, 5, fine ? 8 : 4, rgb, ci, back);
    Steps<1>(t, 3, 6, fine ? 4 : 8, alpha, ai, back);
    Bits o(out);
    o.Put(1u << 4, 5);
    o.Put(0, 2);  // no channel changes places with alpha
    o.Put(fine ? 1 : 0, 1);
    for (int c = 0; c < 3; ++c) o.Put(static_cast<uint32_t>(rgb[0][c]), 5), o.Put(static_cast<uint32_t>(rgb[1][c]), 5);
    o.Put(static_cast<uint32_t>(alpha[0][0]), 6), o.Put(static_cast<uint32_t>(alpha[1][0]), 6);
    for (int i = 0; i < 16; ++i) o.Put(static_cast<uint32_t>(fine ? ai[i] : ci[i]), i ? 2 : 1);
    for (int i = 0; i < 16; ++i) o.Put(static_cast<uint32_t>(fine ? ci[i] : ai[i]), i ? 3 : 2);
}

inline void Mode5(const Texel (&t)[16], uint8_t* out, Texel (&back)[16]) {
    int rgb[2][3] = {}, alpha[2][1] = {}, ci[16] = {}, ai[16] = {};
    Steps<3>(t, 0, 7, 4, rgb, ci, back);
    Steps<1>(t, 3, 8, 4, alpha, ai, back);
    Bits o(out);
    o.Put(1u << 5, 6);
    o.Put(0, 2);  // no channel changes places with alpha
    for (int c = 0; c < 3; ++c) o.Put(static_cast<uint32_t>(rgb[0][c]), 7), o.Put(static_cast<uint32_t>(rgb[1][c]), 7);
    o.Put(static_cast<uint32_t>(alpha[0][0]), 8), o.Put(static_cast<uint32_t>(alpha[1][0]), 8);
    for (int i = 0; i < 16; ++i) o.Put(static_cast<uint32_t>(ci[i]), i ? 2 : 1);
    for (int i = 0; i < 16; ++i) o.Put(static_cast<uint32_t>(ai[i]), i ? 2 : 1);
}

inline uint16_t To565(const float (&c)[3]) {
    const auto q = [](float v, int most) { return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(v * static_cast<float>(most) / 255)), 0, most)); };
    return static_cast<uint16_t>(q(c[0], 31) << 11 | q(c[1], 63) << 5 | q(c[2], 31));
}
inline void From565(uint16_t v, int (&c)[3]) {
    const int r = v >> 11, g = v >> 5 & 63, b = v & 31;
    c[0] = r << 3 | r >> 2, c[1] = g << 2 | g >> 4, c[2] = b << 3 | b >> 2;
}

}  // namespace detail

inline void Bc7(const Texel (&t)[16], uint8_t* out) {
    Texel back[16];
    detail::Mode6(t, out, back);
    int best = detail::Seen(t, back);
    for (int k = 0; k < 3 && best; ++k) {
        uint8_t other[16];
        if (k == 2) detail::Mode5(t, other, back);
        else detail::Mode4(t, k == 1, other, back);
        const int seen = detail::Seen(t, back);
        if (seen >= best) continue;
        best = seen;
        std::memcpy(out, other, 16);
    }
}

// BC1's 8 bytes. `holes`: a texel under half alpha is clear (BC1 itself); without it the colour alone counts (BC3's second half).
inline void Bc1(const Texel (&t)[16], uint8_t* out, bool holes) {
    using namespace detail;
    float p[16][3], a[3], b[3];
    bool clear[16] = {}, any = false;
    int solid = -1;
    for (int i = 0; i < 16; ++i) {
        clear[i] = holes && t[i][3] < 128;
        any |= clear[i];
        if (!clear[i] && solid < 0) solid = i;
    }
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 3; ++c) p[i][c] = t[clear[i] && solid >= 0 ? solid : i][c];
    Line(p, a, b);
    uint16_t e0 = To565(a), e1 = To565(b);
    if (any ? e0 > e1 : e0 < e1) std::swap(e0, e1);  // the order says which kind the block is
    int c0[3], c1[3], step[4][3];
    From565(e0, c0), From565(e1, c1);
    for (int c = 0; c < 3; ++c) {
        step[0][c] = c0[c], step[1][c] = c1[c];
        step[2][c] = any || e0 == e1 ? (c0[c] + c1[c]) / 2 : (2 * c0[c] + c1[c]) / 3;
        step[3][c] = any || e0 == e1 ? 0 : (c0[c] + 2 * c1[c]) / 3;
    }
    uint32_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        uint32_t k = 0;
        if (clear[i]) {
            k = 3;
        } else {
            int nearest = 0x7FFFFFFF;
            for (int s = 0; s < (any || e0 == e1 ? 3 : 4); ++s) {
                const int d = Sq(step[s][0] - t[i][0]) + Sq(step[s][1] - t[i][1]) + Sq(step[s][2] - t[i][2]);
                if (d < nearest) nearest = d, k = static_cast<uint32_t>(s);
            }
        }
        bits |= k << (2 * i);
    }
    std::memcpy(out, &e0, 2), std::memcpy(out + 2, &e1, 2), std::memcpy(out + 4, &bits, 4);
}

// BC3: 8 bytes of alpha in eight steps between the highest and the lowest, then BC1's colour.
inline void Bc3(const Texel (&t)[16], uint8_t* out) {
    int hi = 0, lo = 255;
    for (const auto& x : t) hi = std::max<int>(hi, x[3]), lo = std::min<int>(lo, x[3]);
    out[0] = static_cast<uint8_t>(hi), out[1] = static_cast<uint8_t>(lo);
    uint64_t bits = 0;
    for (int i = 0; i < 16 && hi > lo; ++i) {
        int nearest = 0x7FFFFFFF;
        uint64_t k = 0;
        for (int s = 0; s < 8; ++s) {
            const int v = s == 0 ? hi : s == 1 ? lo : ((8 - s) * hi + (s - 1) * lo) / 7;
            if (detail::Sq(v - t[i][3]) < nearest) nearest = detail::Sq(v - t[i][3]), k = static_cast<uint64_t>(s);
        }
        bits |= k << (3 * i);
    }
    for (int i = 0; i < 6; ++i) out[2 + i] = static_cast<uint8_t>(bits >> (8 * i));
    Bc1(t, out + 8, false);
}

}  // namespace rv::blockcode
