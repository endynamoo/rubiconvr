// The flicker meter's judgement (src/flicker/FlickerMath.h) on a recording: raw frames of 80 x 80 RGBX pixels on stdin,
// as ffmpeg makes them (a recording shows one eye, so both eyes get the same picture, and no camera is known: a place's
// range reaches one cell each way):
//   ffmpeg -v error -ss 12 -t 3 -i run.mp4 -an -fps_mode passthrough -vf "scale=80:80:flags=area,format=rgb0" -f rawvideo - |
//     build\bin\flicker_offline.exe [level <n>] [tiles <n>] [reach <0..4>] [list] [jumps <n>]
// `jumps`: whole-picture jumps too (flicker/JumpMath.h). A recording has no poses: the head's own turning is in the steps, so only a
// picture that goes back and forth against an even turning shows, and a pair with a wrong pose never does.
// A picture the same as the one before (the recording was faster than the game) is left out, as the mod only looks at
// new pairs. Frame numbers count the frames that came in, from 0. Build: cmake --build build --target flicker_offline.
#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "flicker/FlickerMath.h"
#include "flicker/JumpMath.h"

using namespace rv::flicker;

int main(int argc, char** argv) {
    std::string words = "on";
    int reach = 1;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "reach" && i + 1 < argc) reach = std::clamp(std::atoi(argv[++i]), 0, kReachMost);
        else words += std::string(" ") + argv[i];
    }
    const Config cfg = ParseConfig(words);
    for (const std::string& e : cfg.errors) std::printf("%s (ignored)\n", e.c_str());
    _setmode(_fileno(stdin), _O_BINARY);
    auto meter = std::make_unique<Meter>();
    meter->reachWithoutCamera = reach;
    std::vector<uint8_t> frame(static_cast<size_t>(kCells) * 4), last;
    std::vector<uint64_t> number;  // the frame number of each pair pushed
    std::vector<Finding> found;
    int heat[kTiles] = {};
    auto jumps = std::make_unique<jump::Judge>();
    std::vector<jump::Jump> jumped;
    uint64_t in = 0, same = 0;
    for (; std::fread(frame.data(), 1, frame.size(), stdin) == frame.size(); ++in) {
        if (!last.empty()) {
            uint64_t d = 0;
            for (size_t i = 0; i < frame.size(); ++i)
                if (i % 4 != 3) d += static_cast<uint64_t>(std::abs(frame[i] - last[i]));
            if (static_cast<double>(d) / (kCells * 3) < 0.1) {
                ++same;
                continue;
            }
        }
        last = frame;
        PairInfo p;
        p.seq = number.size();
        p.gameFrame = p.headFrame = number.size() + 1;
        p.ms = static_cast<double>(number.size()) * 8.3;
        number.push_back(in);
        const uint8_t* const eyes[2] = {frame.data(), frame.data()};
        jump::Jump j;
        if (cfg.jumps && jumps->Push(p, eyes, static_cast<size_t>(kW) * 4, static_cast<float>(cfg.jumps) * 0.1f, nullptr, &j)) jumped.push_back(j);
        Finding f;
        if (meter->Push(p, eyes, static_cast<size_t>(kW) * 4, cfg, nullptr, &f) && f.flicker) {
            found.push_back(f);
            for (int t = 0; t < kTiles; ++t) heat[t] += f.marked[0][t];
        }
    }
    const Second s = meter->Take();
    std::printf("%llu frames, %llu the same as the one before; judged %llu; flickering %zu, over a quarter of the picture %llu, only "
                "brighter %llu; brightness jumps %llu (at most %+.1f)\n",
                static_cast<unsigned long long>(in), static_cast<unsigned long long>(same), static_cast<unsigned long long>(s.judged), found.size(),
                static_cast<unsigned long long>(s.whole), static_cast<unsigned long long>(s.brighter), static_cast<unsigned long long>(s.jumps),
                s.jumpMost);
    if (cfg.jumps) {
        std::printf("%s\n", jump::SecondText(jumps->Take()).c_str());
        for (const jump::Jump& j : jumped)
            std::printf("  frame %llu: %.2f deg off (%.2f right, %.2f up) %s, the usual step %.2f\n", static_cast<unsigned long long>(number[static_cast<size_t>(j.pair.seq)]),
                        j.deg, j.right, j.up, j.kind == jump::Kind::ThereAndBack ? "there and back" : "for good", j.usual);
    }
    std::printf("where (count per tile, top to bottom):\n");
    for (int y = 0; y < kTY; ++y) {
        for (int x = 0; x < kTX; ++x) std::printf(" %3d", heat[y * kTX + x]);
        std::printf("\n");
    }
    auto print = [&](const Finding& f) {
        std::printf("  frame %llu: %d tiles, mostly %s, %.0f levels%s\n", static_cast<unsigned long long>(number[static_cast<size_t>(f.pair.seq)]),
                    f.tiles[0], RegionName(f.region), f.level, f.brighter ? ", only brighter" : "");
    };
    if (cfg.list) {
        std::printf("all of them:\n");
        for (const Finding& f : found) print(f);
    }
    std::stable_sort(found.begin(), found.end(), [](const Finding& a, const Finding& b) { return a.score > b.score; });
    std::printf("the worst:\n");
    for (size_t i = 0; i < found.size() && i < 8; ++i) print(found[i]);
    return 0;
}
