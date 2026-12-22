#pragma once

// The VR UI's safety net (docs/VR-UI.md 2c): while the split runs, does the game's scene still reach the back
// buffer? Runs 53 to 55 (2026-12-22): the split took the scene's own target, the game drew on, the camera followed
// the head, and every image was the same for minutes. Nothing in the log said so. So a few texels of the back
// buffer are looked at some fifteen times a second (ui/UiLook.h), and when they stay the same while the scene is
// being drawn and the camera the mod wrote moved, the split is switched off for the session. "The same", two ways:
// - to the last bit, for kFrozenMs (in run 55's recording nothing changes but the codec's own key frames);
// - each patch's mean brightness within kNear, for kNearMs and a larger turn or move: the same if the game's last
//   pass lays noise (a dither, a grain) over the frozen picture, which a recording is too coarse to show. Only for
//   a picture with some contrast between the patches (fog and dark rooms look alike in every direction).
// Pure (no Windows, D3D or OpenXR code): tests/scene_watch_selftest.cpp.
//
// Not counted (each starts the watch over): the split off; no scene drawn since the last look (the pause menu
// keeps a still picture on purpose); no camera of ours for the image (menus, cutscenes). A picture of one single
// colour (a fade to black) proves little, so it must last kFlatMs.

#include <cmath>
#include <cstdint>

namespace rv::ui {

// One look at the back buffer.
struct Look {
    uint64_t ms = 0;       // when
    uint64_t hash = 0;     // of the texels looked at
    bool flat = false;     // they are all one colour
    float mean[9] = {};    // each patch's mean brightness, 0 to 255
    bool split = false;    // the split ran
    bool scene = false;    // the game drew its scene (a bind of several targets with a depth) since the last look
    bool camera = false;   // `forward` and `pos` are the camera the mod wrote for this image
    float forward[3] = {};
    float pos[3] = {};
};

class SceneWatch {
public:
    static constexpr uint64_t kFrozenMs = 1500;  // the same picture this long
    static constexpr uint64_t kFlatMs = 6000;    // one colour this long
    static constexpr int kMinLooks = 8;
    static constexpr float kTurnDeg = 2.0f;      // the camera turned this far meanwhile
    static constexpr float kMoved = 0.25f;       // or moved this far (the game's units)
    static constexpr float kNear = 0.5f;         // the tolerant way: means this close, of 255
    static constexpr float kContrast = 8.0f;     // the brightest patch over the darkest, at least
    static constexpr uint64_t kNearMs = 4000;
    static constexpr float kNearTurnDeg = 10.0f;
    static constexpr float kNearMoved = 2.0f;

    // True when the scene stopped reaching the back buffer.
    bool Feed(const Look& l) {
        if (!l.split || !l.scene || !l.camera) {
            exact_ = near_ = Run{};
            return false;
        }
        exact_.Add(l, l.hash == exact_.first.hash);
        near_.Add(l, Near(l, near_.first));
        const bool exact = exact_.Holds(l.flat ? kFlatMs : kFrozenMs, kTurnDeg, kMoved);
        const bool nearly = Contrast(l) >= kContrast && near_.Holds(kNearMs, kNearTurnDeg, kNearMoved);
        told_ = exact || !nearly ? exact_ : near_;
        return exact || nearly;
    }

    // For the log: how long the picture has been the same, over how many looks, and what the camera did meanwhile.
    uint64_t SameMs() const { return told_.ms; }
    int Looks() const { return told_.looks; }
    float TurnDeg() const { return told_.turn; }
    float Moved() const { return told_.move; }

private:
    // The looks in a row that show the same picture, and what the camera did since the first of them.
    struct Run {
        Look first;
        int looks = 0;
        uint64_t ms = 0;
        float turn = 0.0f, move = 0.0f;

        void Add(const Look& l, bool same) {
            if (!looks || !same || l.ms < first.ms) {
                *this = Run{};
                first = l;
                looks = 1;
                return;
            }
            ++looks;
            ms = l.ms - first.ms;
            const float t = AngleDeg(first.forward, l.forward);
            const float d[3] = {l.pos[0] - first.pos[0], l.pos[1] - first.pos[1], l.pos[2] - first.pos[2]};
            const float m = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (t > turn) turn = t;
            if (m > move) move = m;
        }
        bool Holds(uint64_t forMs, float turnDeg, float moved) const {
            return looks >= kMinLooks && ms >= forMs && (turn >= turnDeg || move >= moved);
        }
    };

    static bool Near(const Look& a, const Look& b) {
        for (int i = 0; i < 9; ++i)
            if (!(std::fabs(a.mean[i] - b.mean[i]) <= kNear)) return false;
        return true;
    }
    static float Contrast(const Look& l) {
        float lo = l.mean[0], hi = l.mean[0];
        for (const float m : l.mean) {
            lo = m < lo ? m : lo;
            hi = m > hi ? m : hi;
        }
        return hi - lo;
    }
    static float AngleDeg(const float a[3], const float b[3]) {
        const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        const float la = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        const float lb = std::sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        if (!(la > 0.0f) || !(lb > 0.0f)) return 0.0f;
        float c = dot / (la * lb);
        c = c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c);
        return std::acos(c) * 57.2957795f;
    }

    Run exact_, near_, told_;
};

}  // namespace rv::ui
