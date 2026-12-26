#pragma once
// The roughness of fire and smoke (docs/BOOM.md "The fire"): one cube of numbers, worked out once a run, that fits onto itself on every side.
//
//   x: lumps. Balls packed at random, small ones on large ones, as in a head of cauliflower: 1 on a lump, 0 in the folds
//      between them. (Worley's cells, turned round, in three sizes. "A cellular texture basis function", 1996.)
//   y: slow uneven stains, for what is still hot and what is not. (Values at a grid's corners, evened out between them, in two sizes.)
//
// Written for this. Pure: boom_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace rv::boom {

inline constexpr int kNoiseSide = 64, kNoiseMips = 5;  // 64, 32, 16, 8, 4

struct NoiseCube {
    std::vector<uint8_t> mip[kNoiseMips];  // two bytes a place: x, y
};

namespace detail {
inline uint32_t Mix3(int x, int y, int z, uint32_t salt) {
    uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u ^ static_cast<uint32_t>(y) * 0xD8163841u ^ static_cast<uint32_t>(z) * 0xCB1AB31Fu ^ salt * 0x9E3779B9u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    return h ^ (h >> 15);
}
inline float Unit01(uint32_t h) { return static_cast<float>(h >> 8) / 16777216.0f; }

// 1 at a cell's own point, 0 far from all of them. `n` cells a side; x, y, z in cells.
class Cells {
public:
    Cells(int n, uint32_t salt) : n_(n), at_(static_cast<size_t>(n) * n * n * 3) {
        size_t i = 0;
        for (int z = 0; z < n; ++z)
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                    for (uint32_t k = 0; k < 3; ++k) at_[i++] = Unit01(Mix3(x, y, z, salt + k));
    }
    float At(float x, float y, float z) const {
        const int cx = static_cast<int>(x), cy = static_cast<int>(y), cz = static_cast<int>(z);
        float least = 9;
        for (int k = -1; k <= 1; ++k)
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const float* p = &at_[(static_cast<size_t>((cz + k + n_) % n_) * n_ * n_ + static_cast<size_t>((cy + j + n_) % n_) * n_ + static_cast<size_t>((cx + i + n_) % n_)) * 3];
                    const float dx = static_cast<float>(cx + i) + p[0] - x, dy = static_cast<float>(cy + j) + p[1] - y, dz = static_cast<float>(cz + k) + p[2] - z;
                    least = std::min(least, dx * dx + dy * dy + dz * dz);
                }
        return std::max(1.0f - least, 0.0f);  // a ball's own roundness
    }

private:
    int n_;
    std::vector<float> at_;
};
inline float Stain(float x, float y, float z, int n, uint32_t salt) {
    const int cx = static_cast<int>(x), cy = static_cast<int>(y), cz = static_cast<int>(z);
    auto ease = [](float t) { return t * t * (3 - 2 * t); };
    const float u = ease(x - static_cast<float>(cx)), v = ease(y - static_cast<float>(cy)), w = ease(z - static_cast<float>(cz));
    float s = 0;
    for (int k = 0; k < 8; ++k) {
        const int i = k & 1, j = k >> 1 & 1, l = k >> 2;
        s += (i ? u : 1 - u) * (j ? v : 1 - v) * (l ? w : 1 - w) * Unit01(Mix3((cx + i) % n, (cy + j) % n, (cz + l) % n, salt));
    }
    return s;
}
}  // namespace detail

inline NoiseCube MakeNoise() {
    NoiseCube c;
    constexpr int n = kNoiseSide;
    std::vector<float> lump(static_cast<size_t>(n) * n * n), stain(lump.size());
    const detail::Cells big(4, 11), mid(9, 23), least(18, 37);
    size_t i = 0;
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x, ++i) {
                const float u = (static_cast<float>(x) + 0.5f) / n, v = (static_cast<float>(y) + 0.5f) / n, w = (static_cast<float>(z) + 0.5f) / n;
                lump[i] = 0.58f * big.At(u * 4, v * 4, w * 4) + 0.28f * mid.At(u * 9, v * 9, w * 9) + 0.14f * least.At(u * 18, v * 18, w * 18);
                stain[i] = 0.62f * detail::Stain(u * 5, v * 5, w * 5, 5, 51) + 0.38f * detail::Stain(u * 11, v * 11, w * 11, 11, 77);
            }
    // Spread over the whole of 0..1: the two hundredths at either end are cut.
    for (std::vector<float>* f : {&lump, &stain}) {
        std::vector<float> s;
        s.reserve(f->size() / 7 + 1);
        for (size_t k = 0; k < f->size(); k += 7) s.push_back((*f)[k]);
        const auto lo = s.begin() + static_cast<ptrdiff_t>(s.size() / 50), hi = s.begin() + static_cast<ptrdiff_t>(s.size() - s.size() / 50);
        std::nth_element(s.begin(), lo, s.end());
        const float a = *lo;
        std::nth_element(s.begin(), hi, s.end());
        const float b = *hi;
        for (float& x : *f) x = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    }
    int side = n;
    for (int m = 0; m < kNoiseMips; ++m) {
        c.mip[m].resize(lump.size() * 2);
        for (size_t k = 0; k < lump.size(); ++k) {
            c.mip[m][2 * k] = static_cast<uint8_t>(lump[k] * 255 + 0.5f);
            c.mip[m][2 * k + 1] = static_cast<uint8_t>(stain[k] * 255 + 0.5f);
        }
        const int half = side / 2;
        auto smaller = [&](std::vector<float>* f) {
            std::vector<float> h(static_cast<size_t>(half) * half * half);
            size_t k = 0;
            for (int z = 0; z < half; ++z)
                for (int y = 0; y < half; ++y)
                    for (int x = 0; x < half; ++x) {
                        float s = 0;
                        for (int q = 0; q < 8; ++q)
                            s += (*f)[(static_cast<size_t>(2 * z + (q >> 2)) * side + static_cast<size_t>(2 * y + (q >> 1 & 1))) * side + static_cast<size_t>(2 * x + (q & 1))];
                        h[k++] = s / 8;
                    }
            *f = std::move(h);
        };
        if (m + 1 < kNoiseMips) {
            smaller(&lump);
            smaller(&stain);
        }
        side = half;
    }
    return c;
}

}  // namespace rv::boom
