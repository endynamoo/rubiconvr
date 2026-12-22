#pragma once

// The camera guard (docs/CAMERA-GUARD.md): was this frame drawn with OUR camera, or with the game's own?
// Pure (no Windows or D3D code): tests/cam_guard_selftest.cpp.
//
// Why: the head camera is written into the game's camera object right after the game writes its own value
// (render/CamWrite.cpp). The renderer reads that object on its own clock; when its read falls into the few
// microseconds between the two writes, the WHOLE frame is drawn from the game's third-person camera with the
// game's lens: one frame of another picture in the headset (runs 45-49, 2026-12-22: about 0.1 to 0.2 a second;
// 4 a second while the write waited up to 1 ms). The watcher cannot see it (its camera is in place when it
// looks), but the frame's constants say which camera it was drawn with: native stereo already scans them at
// Present (nstereo/EyeScan.h).
//
// The evidence, per frame:
// - the view matrices (V in rows, last row 0 0 0 1: the shape the shaders' main view has, some dozens a frame)
//   at a camera WE wrote, this frame's or one of the last few: those the scan's exact matcher took (axes and
//   translations to 1e-4) and those it did not that still sit there (a few mm, a tenth of a degree);
// - the same kind of view at a value the GAME wrote into a camera slot (the watcher saw it: CamWrite keeps each);
// - whatever else of ours was matched (view-projections, inverses, bare positions);
// - the main projections in the constants, by lens: ours (the FOV we wrote), the game's (the FOV it wrote).
// The verdict: ours / the game's / unknown (no camera found: menus, loading, a paused scene). Views are counted
// like for like and the larger count wins: something that reads the camera object later than the renderer does
// may put a few matrices of the other camera into the same frame.

#include <cmath>
#include <cstdint>

namespace rv::nstereo::guard {

enum class Verdict : uint8_t { Unknown = 0, Ours, Games };
inline constexpr int kVerdicts = 3;

enum class Why : uint8_t {
    NoCamera = 0,  // nothing of ours and nothing of the game's found
    OurView,       // matrices of a camera we wrote
    GameView,      // more views at a camera value the game wrote than at ours
    GameLens,      // our camera's place, but only the game's lens (none of ours)
};

inline const char* VerdictName(Verdict v) {
    switch (v) {
        case Verdict::Ours: return "ours";
        case Verdict::Games: return "the game's";
        case Verdict::Unknown: break;
    }
    return "unknown";
}

// A camera's place: its position and forward axis.
struct Cam {
    float pos[3] = {};
    float fwd[3] = {};
};

// From a CSCamera world matrix (rows right, up, forward, position).
inline Cam CamOfWorld(const float w[16]) {
    Cam c;
    for (int i = 0; i < 3; ++i) {
        c.fwd[i] = w[8 + i];
        c.pos[i] = w[12 + i];
    }
    return c;
}

struct Tolerance {
    float posM = 0.005f;    // a few millimetres...
    float posRel = 2e-5f;   // ...plus what a float loses far from the origin (a view's position is -R^T t)
    float fwdDeg = 0.1f;    // the forward axis
    float lensRel = 0.01f;  // a projection's vertical scale against the lens expected
};

inline float Distance(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// The angle between two directions, in degrees (180 when one has no length).
inline float AngleDeg(const float a[3], const float b[3]) {
    const double la = std::sqrt(static_cast<double>(a[0]) * a[0] + static_cast<double>(a[1]) * a[1] + static_cast<double>(a[2]) * a[2]);
    const double lb = std::sqrt(static_cast<double>(b[0]) * b[0] + static_cast<double>(b[1]) * b[1] + static_cast<double>(b[2]) * b[2]);
    if (!(la > 1e-6) || !(lb > 1e-6)) return 180.0f;
    // From the cross product too: acos alone loses small angles.
    const double cx = static_cast<double>(a[1]) * b[2] - static_cast<double>(a[2]) * b[1];
    const double cy = static_cast<double>(a[2]) * b[0] - static_cast<double>(a[0]) * b[2];
    const double cz = static_cast<double>(a[0]) * b[1] - static_cast<double>(a[1]) * b[0];
    const double dot = static_cast<double>(a[0]) * b[0] + static_cast<double>(a[1]) * b[1] + static_cast<double>(a[2]) * b[2];
    return static_cast<float>(std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dot) * 57.29577951308232);
}

// Whether a view found in the constants (its camera position and forward) sits at camera `c`.
inline bool SameView(const float pos[3], const float fwd[3], const Cam& c, const Tolerance& t = {}) {
    float big = 0;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(pos[i]) || !std::isfinite(fwd[i])) return false;
        big = std::fmax(big, std::fabs(c.pos[i]));
    }
    if (!(Distance(pos, c.pos) <= t.posM + t.posRel * big)) return false;
    return AngleDeg(fwd, c.fwd) <= t.fwdDeg;
}

enum class Whose : uint8_t { Neither = 0, Ours, Games };

// One view against our camera and the game's (ours first: where both are the same place, it is ours).
inline Whose WhoseView(const float pos[3], const float fwd[3], const Cam& ours, const Cam& game,
                       const Tolerance& t = {}) {
    if (SameView(pos, fwd, ours, t)) return Whose::Ours;
    if (SameView(pos, fwd, game, t)) return Whose::Games;
    return Whose::Neither;
}

// A projection's vertical scale (its [1][1]) for a vertical field of view in radians; 0 when it is not one.
inline float P11OfFovY(float fovY) {
    if (!(fovY > 0.01f && fovY < 3.1f)) return 0.0f;
    return 1.0f / std::tan(0.5f * fovY);
}

// Whether the two lenses can be told apart at all (both known, and further apart than the tolerance twice).
inline bool LensesDiffer(float oursP11, float gameP11, const Tolerance& t = {}) {
    if (!(oursP11 > 0) || !(gameP11 > 0)) return false;
    return std::fabs(oursP11 - gameP11) > 2.0f * t.lensRel * std::fmax(oursP11, gameP11);
}

// One main projection's lens: ours, the game's, or neither (also when the two cannot be told apart).
inline Whose WhoseLens(float p11, float oursP11, float gameP11, const Tolerance& t = {}) {
    if (!(p11 > 0) || !LensesDiffer(oursP11, gameP11, t)) return Whose::Neither;
    if (std::fabs(p11 - oursP11) <= t.lensRel * oursP11) return Whose::Ours;
    if (std::fabs(p11 - gameP11) <= t.lensRel * gameP11) return Whose::Games;
    return Whose::Neither;
}

// What one frame's constants held.
struct Evidence {
    uint32_t oursViews = 0;  // views (rows, last row 0 0 0 1) at a camera we wrote: exact, or within the tolerance
    uint32_t gameViews = 0;  // the same kind of view, of none of ours, at a camera value the game wrote
    uint32_t oursOther = 0;  // other matrices and bare positions of a camera we wrote
    uint32_t oursLens = 0;   // main projections with our lens
    uint32_t gameLens = 0;   // ... with the game's
};

struct Result {
    Verdict verdict = Verdict::Unknown;
    Why why = Why::NoCamera;
    bool mixed = false;         // ours, but some views at the game's camera were there too (counted, shown)
    bool gameLensOnly = false;  // unknown, and the only lens found was the game's (counted, shown)
};

// The verdict. More views at the game's camera than at ours: the game's. Else, with anything of ours in place,
// ours, unless the lens is only the game's (our place with the game's FOV is another picture too). Nothing of
// either: unknown, and the frame goes through (the game's lens alone is not enough: the constants read may
// simply not hold the main view).
inline Result Judge(const Evidence& e) {
    Result r;
    if (e.gameViews > e.oursViews) {
        r.verdict = Verdict::Games;
        r.why = Why::GameView;
        return r;
    }
    if (e.oursViews > 0 || e.oursOther > 0) {
        if (e.gameLens > 0 && e.oursLens == 0) {
            r.verdict = Verdict::Games;
            r.why = Why::GameLens;
            return r;
        }
        r.verdict = Verdict::Ours;
        r.why = Why::OurView;
        r.mixed = e.gameViews > 0;
        return r;
    }
    r.gameLensOnly = e.gameLens > 0 && e.oursLens == 0;
    return r;
}

// One frame, or a few, are kept from the headset; a longer run is not a lost race but a state (a scene's own
// camera, a matcher that is wrong here): after kMostInARow in a row the frames go through again (counted), so
// the picture can never freeze. And never more than an allowance over time: kBudget frames at once, one more
// every kRefillFrames frames (about 40 a second at 120 frames a second; lost races are a few a second at the very
// most), so a verdict that is wrong every other frame cannot take the picture apart either.
inline constexpr int kMostInARow = 3;
inline constexpr int kBudget = 30;
inline constexpr int kRefillFrames = 3;

struct Run {
    int inARow = 0;
    int budget = kBudget;
    int sinceRefill = 0;
    // One frame's verdict, in order. True: keep this frame from the headset.
    bool Withhold(Verdict v, int most = kMostInARow) {
        if (++sinceRefill >= kRefillFrames) {
            sinceRefill = 0;
            if (budget < kBudget) ++budget;
        }
        if (v != Verdict::Games) {
            inARow = 0;
            return false;
        }
        if (inARow < 1000000) ++inARow;
        if (inARow > most || budget <= 0) return false;
        --budget;
        return true;
    }
};

// The scene not drawn. The pause menu (run54, 2026-12-22): the game goes on writing its camera and presenting, but
// draws no scene, only its last picture again behind the menu (27 lists a frame against 54, no matrix of any camera
// in the constants). Each such image carried the head's newest pose, so the whole world turned with the head (the
// owner: "inverts controls of HMD", "the game is frozen"). While that lasts the last real pair stays up, at the pose
// it was drawn from: the world stands still and the head looks around in it.
// A frame in which nothing matched but the game drew about as much as before is not this (a layout the scan does not
// know): it is held for at most kUnsure frames, then shown, so a wrong guess never freezes the picture.
struct StillScene {
    static constexpr int kUnsure = 3;
    int run = 0;         // frames in a row with no camera in them
    float lists = 0;     // the lists of a drawn frame, averaged; 0: none seen yet
    // One frame in order. True: keep it from the headset. `held`: the scene is not drawn (not just one odd frame).
    bool Frame(bool anyCamera, size_t frameLists, bool* held) {
        *held = false;
        if (anyCamera) {
            run = 0;
            const float n = static_cast<float>(frameLists);
            lists = lists > 0 ? lists + (n - lists) * 0.1f : n;
            return false;
        }
        if (!(lists > 0)) return false;  // no scene drawn yet: nothing to hold
        if (run < 1000000) ++run;
        *held = static_cast<float>(frameLists) < lists * 0.8f;
        return *held || run <= kUnsure;
    }
};

// The last frames kept from the headset, by frame number: written by the thread that judges, asked by the thread
// that picks the image to show (each under its own lock; this is plain data).
struct WithheldSet {
    static constexpr int kSize = 16;
    uint64_t frames[kSize] = {};
    int next = 0;
    void Add(uint64_t frame) {
        if (!frame || Has(frame)) return;
        frames[next] = frame;
        next = (next + 1) % kSize;
    }
    bool Has(uint64_t frame) const {
        if (!frame) return false;
        for (uint64_t f : frames)
            if (f == frame) return true;
        return false;
    }
};

}  // namespace rv::nstereo::guard
