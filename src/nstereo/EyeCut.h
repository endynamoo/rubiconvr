#pragma once

// Native stereo: the part of the game's image an eye never sees is not drawn (docs/GPU-COST.md). The game draws one
// symmetric 16:9 view for both eyes, and each eye keeps only its own part of it (upscale/StereoUpscaleMath.h PlanEye):
// with `fit width` on a Quest 3, 2082 of 2560 columns. A scissor on every pass into a target of the screen's size
// spares the pixels outside that part (plus a border), in the game's lists for the left eye and in their mirrors for the
// right. Pure (no Windows or D3D code): tests/eye_cut_selftest.cpp.
//
// What stays there instead: both eyes draw into the same targets, and what one eye leaves out the other draws (the left
// eye does not see the right end, the right eye not the left), so a pass that reads the whole image (bloom, the exposure)
// finds the other eye's last picture there, not a hole. Clears are left whole (a clear of a part is slower).

#include <cstddef>
#include <cstdint>

namespace rv::nstereo {

// As D3D12_RECT: right and bottom are the first column and row outside.
struct CutRect {
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    bool Empty() const { return right <= left || bottom <= top; }
};

// The part of an eye's image that goes to the headset, in its pixels.
struct KeptPart {
    uint32_t x = 0, y = 0, w = 0, h = 0, imgW = 0, imgH = 0;
};

inline CutRect Intersect(const CutRect& a, const CutRect& b) {
    CutRect r{a.left > b.left ? a.left : b.left, a.top > b.top ? a.top : b.top, a.right < b.right ? a.right : b.right,
              a.bottom < b.bottom ? a.bottom : b.bottom};
    return r.Empty() ? CutRect{} : r;
}

// What each eye draws of a target of width x height. width 0: everything.
struct EyeCut {
    int32_t width = 0, height = 0;
    CutRect eye[2];  // left, right
    bool On() const { return width > 0; }
    bool Same(const EyeCut& o) const {
        auto same = [](const CutRect& a, const CutRect& b) {
            return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
        };
        return width == o.width && height == o.height && same(eye[0], o.eye[0]) && same(eye[1], o.eye[1]);
    }
    // The share of the pixels eye `e` is spared.
    double Spared(int e) const {
        if (!On()) return 0.0;
        const double all = static_cast<double>(width) * height;
        return 1.0 - static_cast<double>(eye[e].right - eye[e].left) * (eye[e].bottom - eye[e].top) / all;
    }
};

// The border drawn around the kept part: the passes that look at their neighbours (ambient occlusion, reflections, the
// anti-aliasing) find real pixels there.
// (camwrite/StereoConfig.h kDefaultCutBorder)
inline constexpr double kCutWorth = 0.02;  // less than this spared in both eyes: not cut at all

// From the two eyes' kept parts of images of one size. Off when they do not fit together or it is not worth it.
inline EyeCut MakeCut(const KeptPart kept[2], int border) {
    EyeCut c;
    const KeptPart& a = kept[0];
    if (!a.imgW || !a.imgH || a.imgW != kept[1].imgW || a.imgH != kept[1].imgH || a.imgW > 16384 || a.imgH > 16384) return c;
    const int32_t w = static_cast<int32_t>(a.imgW), h = static_cast<int32_t>(a.imgH);
    for (int e = 0; e < 2; ++e) {
        const KeptPart& k = kept[e];
        if (!k.w || !k.h || k.x + k.w > k.imgW || k.y + k.h > k.imgH) return EyeCut{};
        const int32_t x = static_cast<int32_t>(k.x), y = static_cast<int32_t>(k.y);
        c.eye[e] = Intersect({x - border, y - border, x + static_cast<int32_t>(k.w) + border, y + static_cast<int32_t>(k.h) + border},
                             {0, 0, w, h});
    }
    c.width = w;
    c.height = h;
    if (c.Spared(0) < kCutWorth && c.Spared(1) < kCutWorth) return EyeCut{};
    return c;
}

// What NEITHER eye draws would show the passes that read the whole image (bloom, the exposure) a picture from long ago, or whatever else the
// memory held. That is so with the narrower view (comfort/VignetteStory.h), which takes the far left from the left eye and the far right from
// the right one. So each draws its side out to the end in every other frame, in turns: what stands there is two frames old at most, and every
// frame costs the same.
inline EyeCut InTurns(EyeCut c, uint64_t frame) {
    if (!c.On()) return c;
    if (frame & 1) {
        if (c.eye[0].right >= c.width && c.eye[1].right >= c.width) return c;
        CutRect& wide = c.eye[c.eye[1].right >= c.eye[0].right ? 1 : 0];
        wide.right = c.width;
    } else {
        CutRect& wide = c.eye[c.eye[0].left <= c.eye[1].left ? 0 : 1];
        wide.left = 0;
    }
    return c;
}

// One command list's scissors while it is recorded: what the game asked for, and what each eye's list gets. The cut is
// taken once, at the list's Reset, so a recording is cut throughout or not at all.
class CutState {
public:
    static constexpr uint32_t kMost = 16;  // D3D12's most scissors

    void Reset(const EyeCut& cut) {
        cut_ = cut;
        n_ = 0;
        screen_ = false;
    }
    bool On() const { return cut_.On(); }
    int32_t Width() const { return cut_.width; }
    int32_t Height() const { return cut_.height; }

    // The game's RSSetScissorRects. True: the lists get Out() instead of the game's own.
    bool Scissors(uint32_t n, const CutRect* rects) {
        if (!On()) return false;
        n_ = rects && n <= kMost ? n : 0;
        for (uint32_t i = 0; i < n_; ++i) game_[i] = rects[i];
        return screen_ && n_ > 0;
    }
    // New targets; `screen`: of the cut's size. True: the scissors must be set again (Out()): they stay when the targets
    // change, and what they must be has changed.
    bool Targets(bool screen) {
        if (!On() || screen == screen_) return false;
        screen_ = screen;
        return n_ > 0;
    }
    // ClearState: the list has no scissors now.
    void Forget() { n_ = 0; }

    uint32_t Count() const { return n_; }
    void Out(int eye, CutRect* out) const {
        for (uint32_t i = 0; i < n_; ++i) out[i] = screen_ ? Intersect(game_[i], cut_.eye[eye]) : game_[i];
    }

private:
    EyeCut cut_;
    CutRect game_[kMost];
    uint32_t n_ = 0;
    bool screen_ = false;
};

}  // namespace rv::nstereo
