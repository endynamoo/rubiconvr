#pragma once

// The camera guard (docs/CAMERA-GUARD.md): was this frame drawn with OUR camera, or with the game's own?
// Pure (no Windows or D3D code): tests/cam_guard_selftest.cpp.
//
// Why: the head camera is written into the game's camera object right after the game writes its own value
// (render/CamWrite.cpp). The renderer reads that object on its own clock; when its read falls into the few
// microseconds between the two writes, the WHOLE frame is drawn from the game's third-person camera with the
// game's lens: one frame of another picture in the headset (runs 45-49, 2026-12-22: about 0.1 to 0.2 a second;
// 4 a second while the write waited up to 1 ms). A read BEFORE the game's write draws the frame from our camera of
// the frame before (run56: one frame's travel, 1 m, behind). The watcher cannot see either (its camera is in place
// when it looks), but the frame's constants say which camera it was drawn with: native stereo already scans them
// at Present (nstereo/EyeScan.h).
//
// The evidence, per frame, is EVERY matrix and bare position of a camera in the constants, by whose it is (When):
// - this frame's: a value we wrote in the frame the image is tagged with, or one in the same place;
// - ours, but of another frame (newer or older): the picture is a frame's travel away from the pose it is shown at;
// - the game's own value (the third-person camera; never its copies of ours, render/CamWrite.cpp AddCandidate).
// And the main projections, by lens: ours (the FOV we wrote), the game's (the FOV it wrote).
// The larger count wins, like against like: a frame holds 5 to 50 whole views but 145 to 320 matrices and positions
// in all. Until run58 only the whole views were compared: 6 left-over views of the frame before against 5 of this
// frame's called a frame "the game's" whose 145 other values were all this frame's (docs/CAMERA-GUARD.md 2). Where
// the count of whole views says another camera, that camera's other values are counted too (EyeScan.h CountCamera).

#include <cmath>
#include <cstdint>

namespace rv::nstereo::guard {

enum class Verdict : uint8_t { Unknown = 0, Ours, Games, Older, Newer };
inline constexpr int kVerdicts = 5;
// The picture is of another camera than the one it is shown with.
inline bool Elsewhere(Verdict v) { return v == Verdict::Games || v == Verdict::Older || v == Verdict::Newer; }

// Whose a camera value is, against the frame's own record.
enum class When : uint8_t { This = 0, Newer, Older, Games };
inline constexpr int kWhens = 4;

enum class Why : uint8_t {
    NoCamera = 0,  // nothing of ours and nothing of the game's found
    OurView,       // matrices of a camera we wrote
    GameView,      // more at a camera value the game wrote than at ours
    GameLens,      // our camera's place, but only the game's lens (none of ours)
    OtherFrame,    // more at our camera of another frame than at this frame's
};

inline const char* VerdictName(Verdict v) {
    switch (v) {
        case Verdict::Ours: return "ours";
        case Verdict::Games: return "the game's";
        case Verdict::Older: return "an older one of ours";
        case Verdict::Newer: return "a newer one of ours";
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

// Two cameras nobody can tell apart in the headset: 2 cm and a twentieth of a degree.
inline bool SamePlace(const Cam& a, const Cam& b) { return Distance(a.pos, b.pos) < 0.02f && AngleDeg(a.fwd, b.fwd) < 0.05f; }

// A camera value we wrote (`ours`) or the game did, written in `frame`, against the frame the image was drawn from
// (`recordOf`, at `current`). The three slots of one frame are written some 40 microseconds apart, now and then with
// a newer head pose in the last: they are all this frame's.
inline When WhenOf(const Cam& c, bool ours, uint64_t frame, const Cam& current, uint64_t recordOf) {
    if (SamePlace(c, current)) return When::This;
    if (!ours) return When::Games;
    if (frame == recordOf) return When::This;
    return frame > recordOf ? When::Newer : When::Older;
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
    uint32_t oursViews = 0;  // views (rows, last row 0 0 0 1) at this frame's camera: exact, or within the tolerance
    uint32_t oursOther = 0;  // other matrices and bare positions of it
    uint32_t gameViews = 0;  // at a value the game wrote: its views, or everything once counted (CountCamera)
    uint32_t newer = 0;      // at our camera of a newer frame, the same way
    uint32_t older = 0;      // ... of an older one
    uint32_t oursLens = 0;   // main projections with our lens
    uint32_t gameLens = 0;   // ... with the game's
};

struct Result {
    Verdict verdict = Verdict::Unknown;
    Why why = Why::NoCamera;
    bool mixed = false;         // ours, but some values of another camera were there too (counted, shown)
    bool gameLensOnly = false;  // unknown, and the only lens found was the game's (counted, shown)
};

// The verdict. More at another camera than at this frame's: that camera's. Else, with anything of ours in place,
// ours, unless the lens is only the game's (our place with the game's FOV is another picture too). Nothing of
// either: unknown, and the frame goes through (the game's lens alone is not enough: the constants read may
// simply not hold the main view).
inline Result Judge(const Evidence& e) {
    Result r;
    const uint32_t ours = e.oursViews + e.oursOther;
    if (e.gameViews > ours && e.gameViews >= e.older && e.gameViews >= e.newer) {
        r.verdict = Verdict::Games;
        r.why = Why::GameView;
        return r;
    }
    if (e.older > ours || e.newer > ours) {
        r.verdict = e.older >= e.newer ? Verdict::Older : Verdict::Newer;
        r.why = Why::OtherFrame;
        return r;
    }
    if (ours > 0) {
        if (e.gameLens > 0 && e.oursLens == 0) {
            r.verdict = Verdict::Games;
            r.why = Why::GameLens;
            return r;
        }
        r.verdict = Verdict::Ours;
        r.why = Why::OurView;
        r.mixed = e.gameViews > 0 || e.older > 0 || e.newer > 0;
        return r;
    }
    r.gameLensOnly = e.gameLens > 0 && e.oursLens == 0;
    return r;
}

// One frame, or a few, are kept from the headset; a longer run is not a lost race but a state (a scene's own
// camera, a matcher that is wrong here): after kMostInARow in a row the frames go through again (counted), so
// the picture can never freeze. And never more than an allowance over time: kBudget frames at once, one more
// every kRefillFrames frames (about 40 a second at 120 frames a second; real ones are about one a second at the very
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
        if (!Elsewhere(v)) {
            inARow = 0;
            return false;
        }
        if (inARow < 1000000) ++inARow;
        if (inARow > most || budget <= 0) return false;
        --budget;
        return true;
    }
};

// A frame of ANOTHER camera of OURS is a good picture with the wrong label (run81: 3 to 7 frames a second, each held back and the pair
// before it shown twice): the camera written one frame earlier, or later, than the Presents counted. The right eye is made from
// whichever of our last cameras the frame holds, so both eyes are right; only the pose they are shown with is not. When that camera's
// own record is still there, the pair gets that pose and is shown. `back`: how many frames before the counted one it was written.
// `recordAt`: the camera of the record found for it; `drawnFrom`: the camera the constants hold; `patched`: the scan looked for it.
inline constexpr int kRelabelMost = 3;
inline bool CanRelabel(Verdict v, int back, bool haveRecord, const Cam& recordAt, const Cam& drawnFrom, bool patched) {
    if (v == Verdict::Older ? back < 1 || back > kRelabelMost : v == Verdict::Newer ? back > -1 || back < -kRelabelMost : true) return false;
    return haveRecord && patched && SamePlace(recordAt, drawnFrom);
}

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
