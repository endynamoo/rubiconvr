#pragma once

// Native stereo's bisect kit (`snap`): the two eye images of one frame compared in numbers, so a test says
// "identical", "darker" or "streaked" without anyone reading a picture (run41: three of four comparisons were
// read off stale or unpatched pictures). Pure: tests/nstereo_selftest.cpp.
//
// - identical: with `zeroshift` (or `nopatch all`) the right eye is the same lists with the same constants; any
//   difference then is state or feedback the replay does not reproduce, not a matrix.
// - darker: the right eye's mean brightness as a share of the left's (run41: lighting lost beyond a few metres).
// - streaks: each image's brightness averaged down every column, and how much that mean jumps from one column
//   to the next (its "roughness"); the same along the rows. Full-height vertical streaks make the right eye's
//   columns several times rougher than the left's while the rows stay alike (run41's pair: columns 4.1x, rows
//   0.98x; a screen-space buffer read with a wrong texel height). Parallax moves edges sideways by a few pixels
//   and leaves both near 1.

#include <cmath>
#include <cstdint>
#include <vector>

namespace rv::nstereo {

struct EyeDiff {
    uint64_t pixels = 0;
    uint64_t different = 0;   // pixels with any channel off by more than 2
    uint64_t wayOff = 0;      // ... by more than 24 (`far` is a macro in windows.h)
    double meanLeft = 0, meanRight = 0;  // brightness, 0..255 (the mean of the three colour channels)
    double meanAbs = 0;       // the mean absolute brightness difference
    // The mean jump between neighbouring column means (and row means) of each eye's own brightness.
    double columnRoughLeft = 0, columnRoughRight = 0, rowRoughLeft = 0, rowRoughRight = 0;
    bool Identical() const { return pixels > 0 && different == 0; }
    // Right as a share of left (1 = as bright).
    double Brightness() const { return meanLeft > 0 ? meanRight / meanLeft : 1.0; }
    // Vertical streaks: the right eye's columns rougher than the left's, by more than its rows are.
    double StreakRatio() const {
        const double col = (columnRoughRight + 0.01) / (columnRoughLeft + 0.01);
        const double row = (rowRoughRight + 0.01) / (rowRoughLeft + 0.01);
        return col / row;
    }
    bool Streaked() const { return StreakRatio() > 2.0; }
};

// `left(y)` and `right(y)` give row y's w*4 bytes (three colour channels and alpha, in any order; alpha is
// ignored). `step`: every step-th pixel each way (1: all).
template <class RowsL, class RowsR>
EyeDiff CompareEyes(uint32_t w, uint32_t h, RowsL left, RowsR right, uint32_t step = 1) {
    EyeDiff d;
    if (!w || !h || !step) return d;
    const uint32_t cols = (w + step - 1) / step, rowsN = (h + step - 1) / step;
    std::vector<double> colL(cols, 0.0), colR(cols, 0.0), rowL(rowsN, 0.0), rowR(rowsN, 0.0);
    double sumL = 0, sumR = 0, sumAbs = 0;
    for (uint32_t y = 0, yi = 0; y < h; y += step, ++yi) {
        const uint8_t* a = left(y);
        const uint8_t* b = right(y);
        for (uint32_t x = 0, xi = 0; x < w; x += step, ++xi) {
            const uint8_t* p = a + static_cast<size_t>(x) * 4;
            const uint8_t* q = b + static_cast<size_t>(x) * 4;
            int most = 0;
            for (int c = 0; c < 3; ++c) {
                const int e = p[c] > q[c] ? p[c] - q[c] : q[c] - p[c];
                if (e > most) most = e;
            }
            const double lumL = (p[0] + p[1] + p[2]) / 3.0, lumR = (q[0] + q[1] + q[2]) / 3.0;
            sumL += lumL;
            sumR += lumR;
            sumAbs += std::fabs(lumR - lumL);
            colL[xi] += lumL;
            colR[xi] += lumR;
            rowL[yi] += lumL;
            rowR[yi] += lumR;
            if (most > 2) ++d.different;
            if (most > 24) ++d.wayOff;
            ++d.pixels;
        }
    }
    if (!d.pixels) return d;
    const double n = static_cast<double>(d.pixels);
    d.meanLeft = sumL / n;
    d.meanRight = sumR / n;
    d.meanAbs = sumAbs / n;
    auto rough = [](const std::vector<double>& sums, double per) {
        if (sums.size() < 2) return 0.0;
        double jumps = 0;
        for (size_t i = 1; i < sums.size(); ++i) jumps += std::fabs(sums[i] - sums[i - 1]);
        return jumps / per / static_cast<double>(sums.size() - 1);
    };
    d.columnRoughLeft = rough(colL, static_cast<double>(rowsN));
    d.columnRoughRight = rough(colR, static_cast<double>(rowsN));
    d.rowRoughLeft = rough(rowL, static_cast<double>(cols));
    d.rowRoughRight = rough(rowR, static_cast<double>(cols));
    return d;
}

}  // namespace rv::nstereo
