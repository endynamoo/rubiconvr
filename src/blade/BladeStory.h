#pragma once
// The energy blade's picture: which blade belongs into which picture (docs/BLADE.md "The picture"). The last frames'
// blades are kept in the AC's own space, by the game frame they are of, and put into the world with the AC of the frame
// a picture was drawn from: at 200 m/s the AC moves 2 m a frame, so a blade of any other frame would stand beside the weapon.
//
// The trail is kept there too, against the AC's body: in the world it would be left behind at once while the AC boosts, a
// line of light over 20 m long that says nothing of the swing. So it shows how the arm moved, as the pilot sees it.
//
// Not thread-safe (blade/BladeDraw.cpp has the lock). Pure: blade_draw_selftest.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "blade/BladeDrawConfig.h"
#include "blade/BladeMesh.h"
#include "blade/BladeTypes.h"
#include "body/BodyPose.h"
#include "reload/WellMath.h"
#include "xr/AerTag.h"

namespace rv::blade {

using body::Xf;

inline V3 Of(P3 p) { return {p.x, p.y, p.z}; }
inline bool Sane(V3 v) { return body::Finite(v) && camwrite::Len(v) < 1e5f; }

// What the arms' thread knows after it solved a frame.
struct FrameIn {
    uint64_t frame = 0;   // the present count at the camera write
    double at = 0;        // seconds, any steady clock
    bool placed = false;  // the AC's place was read
    Xf ac;                // from the AC's space into the world
    Blade blade[kArms];
    int blockCount = 0;
    Block block[kMostBlocks];  // the AC's arms, in its space
};

class Story {
public:
    static constexpr int kBack = 3;  // how many frames an older one stands in for a missing one

    void Step(const FrameIn& in) {
        if (!in.frame) return;
        Body b;
        b.at = in.at;
        b.placed = in.placed && Sane(in.ac.t);
        b.ac = in.ac;
        b.blockCount = in.blockCount;
        for (int i = 0; i < in.blockCount && i < kMostBlocks; ++i) b.block[i] = in.block[i];
        for (int i = 0; i < kArms; ++i) b.arm[i] = Take(in.blade[i], in, i);
        bodies_.Put(in.frame, b);
    }

    // The left eye's camera of a picture, in the world: it goes with the AC, so it says how far a frame's AC is from another's.
    void Camera(uint64_t frame, V3 at) { cameras_.Put(frame, at); }

    struct Seen {
        bool body = false;  // the frame's AC was known, or one of a few before it
        int late = 0;       // ... that many frames before
        int lateBlade = 0;  // the same for the blade in it
        int blades = 0;
    };
    // The blades of game frame `frame`, in the world. False: none.
    bool Shots(uint64_t frame, const DrawConfig& c, BeamShot out[kArms], Block* blocks, int* blockCount, Seen* seen) const {
        *seen = Seen{};
        *blockCount = 0;
        for (int i = 0; i < kArms; ++i) out[i] = BeamShot{};
        const int64_t wanted = static_cast<int64_t>(frame) + c.lag;
        if (c.off || wanted <= 0) return false;
        const uint64_t f = static_cast<uint64_t>(wanted);
        // The AC of that frame. An older one is brought along by as much as the camera went since.
        const Body* b = nullptr;
        int late = 0;
        for (int back = 0; back <= kBack && f > static_cast<uint64_t>(back) && !b; ++back) {
            const Body* x = bodies_.At(f - static_cast<uint64_t>(back), 0);
            if (x && x->placed) {
                b = x;
                late = back;
            }
        }
        if (!b) return false;
        Xf ac = b->ac;
        if (late) {
            const V3 *now = cameras_.At(frame, 0), *then = cameras_.At(frame - static_cast<uint64_t>(late), 0);
            if (now && then && camwrite::Len(*now - *then) < 50.0f) ac.t = ac.t + (*now - *then);
        }
        seen->body = true;
        seen->late = late;
        for (int i = 0; i < b->blockCount && i < kMostBlocks; ++i)
            blocks[(*blockCount)++] = {body::Apply(ac, b->block[i].a), body::Apply(ac, b->block[i].b), b->block[i].radius};
        for (int i = 0; i < kArms; ++i) One(f, i, ac, c, &out[i], seen);
        return seen->blades > 0;
    }

    void Clear() {
        bodies_.Clear();
        cameras_.Clear();
        for (Last& l : last_) l = Last{};
    }

private:
    struct Place {
        bool has = false;
        bool dark = false;  // the frame said so itself: no older one stands in
        V3 root, tip;       // in the AC's space
        float lit = 0, swing = 0, rootSpeed = 0, tipSpeed = 0;
        uint32_t run = 0;   // the same number: one unbroken burning
        double born = -10;  // when it was switched on
        double at = 0;
    };
    struct Body {
        double at = 0;
        bool placed = false;
        Xf ac;
        Place arm[kArms];
        int blockCount = 0;
        Block block[kMostBlocks];
    };
    struct Last {
        Place place;
        uint64_t frame = 0;
        bool on = false;
        double born = -10;
    };

    // This frame's blade in the AC's space. One of another frame, a dark one or one without a place is none.
    Place Take(const Blade& blade, const FrameIn& in, int arm) {
        Last& l = last_[arm];
        Place p;
        const V3 root = Of(blade.root), tip = Of(blade.tip);
        const bool fresh = blade.frame == 0 || blade.frame == in.frame;
        if (!fresh) return p;  // late: the last one stands in, and says nothing about the switch
        if (blade.there && blade.on && !l.on) l.born = in.at;
        l.on = blade.there && blade.on;
        if (!blade.there || !(blade.lit > 0)) {
            l.place.has = false;  // out: the next one starts a new trail
            p.dark = true;
            return p;
        }
        if (!in.placed || !Sane(root) || !Sane(tip) || camwrite::Len(tip - root) > 200.0f) return p;
        p.has = true;
        p.root = body::ToLocalDir(in.ac, root - in.ac.t);
        p.tip = body::ToLocalDir(in.ac, tip - in.ac.t);
        p.lit = std::min(blade.lit, 1.0f);
        p.swing = std::isfinite(blade.swing) ? std::clamp(blade.swing, 0.0f, 1.0f) : 0.0f;
        p.at = in.at;
        p.born = l.born;
        const double dt = in.at - l.place.at;
        const float rootWent = camwrite::Len(p.root - l.place.root), tipWent = camwrite::Len(p.tip - l.place.tip);
        const bool goesOn = l.place.has && in.frame > l.frame && in.frame - l.frame <= kBack + 1 && dt > 0 && dt < 0.1 && rootWent < 4.0f &&
                            tipWent < 14.0f;
        p.run = goesOn ? l.place.run : ++runs_;
        if (goesOn && dt > 0.001) {
            p.rootSpeed = static_cast<float>(rootWent / dt);
            p.tipSpeed = static_cast<float>(tipWent / dt);
        }
        l.place = p;
        l.frame = in.frame;
        return p;
    }

    void One(uint64_t f, int arm, const Xf& ac, const DrawConfig& c, BeamShot* out, Seen* seen) const {
        const Place* now = nullptr;
        int back = 0;
        for (; back <= kBack && f > static_cast<uint64_t>(back) && !now; ++back) {
            const Body* x = bodies_.At(f - static_cast<uint64_t>(back), 0);
            if (!x) continue;
            if (x->arm[arm].has) now = &x->arm[arm];
            else if (x->arm[arm].dark) return;
        }
        if (!now) return;
        --back;
        seen->lateBlade = std::max(seen->lateBlade, back);
        ++seen->blades;
        out->on = true;
        out->root = body::Apply(ac, now->root);
        out->tip = body::Apply(ac, now->tip);
        out->lit = now->lit;
        out->flash = FlashAt(static_cast<float>(now->at - now->born));
        out->light = Waver(now->at, c.flicker);
        out->time = static_cast<float>(std::fmod(now->at, 512.0));
        if (!c.trail) return;
        for (int i = 0; i < kTrailFrames + kBack && f > static_cast<uint64_t>(back + i) && out->points < kTrailFrames; ++i) {
            const Body* x = bodies_.At(f - static_cast<uint64_t>(back + i), 0);
            if (!x || !x->arm[arm].has) continue;
            const Place& p = x->arm[arm];
            if (p.run != now->run) break;
            TrailPoint& t = out->trail[static_cast<size_t>(out->points++)];
            t = {body::Apply(ac, p.root), body::Apply(ac, p.tip), static_cast<float>(now->at - p.at), p.rootSpeed, p.tipSpeed, p.swing};
            if (t.age >= kTrailLife) break;
        }
    }
    reload::ByFrame<Body, 32> bodies_;
    reload::ByFrame<V3, 32> cameras_;
    Last last_[kArms];
    uint32_t runs_ = 0;
};

// ---- Pictures without it --------------------------------------------------------------------------------------------

// Why a picture has no blade.
enum class Missing : uint8_t { No, Dark, NoAc, Others, NotReady, Busy, Failed, NoPicture, kCount };
inline const char* MissingText(Missing m) {
    switch (m) {
        case Missing::No: return "it has one";
        case Missing::Dark: return "the arms' thread says there is none";
        case Missing::NoAc: return "nobody told of the arms, or of the AC's place, for four frames";
        case Missing::Others: return "the game's own is shown";
        case Missing::NotReady: return "not ready";
        case Missing::Busy: return "the GPU behind";
        case Missing::Failed: return "not drawn";
        case Missing::NoPicture: return "no pair of ours (the window has the game's picture, the headset keeps the pair before)";
        default: return "?";
    }
}

// A light that is gone for a picture or a few and back again is a flash, and nobody asked for it: each one is counted, with what
// its first picture lacked. Switched off, it stays away for longer.
class Gaps {
public:
    static constexpr uint32_t kMost = 15;  // pictures: longer is no gap
    // Each picture of ours, in order, by its game frame.
    void Picture(uint64_t frame, Missing m) {
        if (last_ && frame > last_ + 1) {
            const uint64_t between = frame - last_ - 1;
            for (uint64_t i = 0; i < between && i <= kMost; ++i) One(Missing::NoPicture);
        }
        last_ = std::max(last_, frame);
        One(m);
    }
    uint32_t Times(Missing m) const { return times_[static_cast<int>(m)]; }
    uint32_t All() const {
        uint32_t n = 0;
        for (uint32_t t : times_) n += t;
        return n;
    }
    uint32_t Longest() const { return longest_; }
    void Zero() {  // the counts alone: an open gap goes on
        for (uint32_t& t : times_) t = 0;
        longest_ = 0;
    }

private:
    void One(Missing m) {
        if (m == Missing::No) {
            if (open_) {
                ++times_[static_cast<int>(why_)];
                longest_ = std::max(longest_, open_);
            }
            had_ = true;
            open_ = 0;
        } else if (had_) {
            if (!open_) why_ = m;
            if (++open_ > kMost) had_ = false, open_ = 0;
        }
    }
    uint32_t times_[static_cast<int>(Missing::kCount)] = {};
    uint32_t longest_ = 0, open_ = 0;
    uint64_t last_ = 0;
    bool had_ = false;
    Missing why_ = Missing::No;
};

// ---- `test`: a blade ahead of the seat, with no weapon, no arms and no AC ---------------------------------------------

// The seat's space (OpenXR's LOCAL) into the game's world, by the picture's own left eye: where that eye was in the seat
// and the camera it was drawn with are the same thing twice. `scale`: AC metres to one of the player's.
struct Seat {
    stereo::Pose eye;
    V3 right, up, forward, at;
    float scale = 8.19f;

    V3 World(stereo::Vec3 p) const {
        const stereo::Vec3 d = stereo::ToLocal(eye, p);
        return at + (right * d.x + up * d.y - forward * d.z) * scale;
    }
};
inline Seat SeatOf(const stereo::aer::Tag& t) {
    Seat s;
    s.eye = t.view.pose;
    s.right = {t.world[0], t.world[1], t.world[2]};
    s.up = {t.world[4], t.world[5], t.world[6]};
    s.forward = {t.world[8], t.world[9], t.world[10]};
    s.at = {t.world[12], t.world[13], t.world[14]};
    const float apart = stereo::Ipd(t.view.pose, t.other.pose);
    const float k = apart > 0.02f ? t.shift / apart : 0.0f;
    if (k > 0.5f && k < 50.0f) s.scale = k;
    return s;
}

// Where the test's blade is, `at` seconds on the clock: before the pilot, a little to the left, leaning ahead; with
// `swing` it slashes across and back, and goes off and on every eight seconds. In the player's metres, x right, y up,
// z back, from the seat's own middle.
struct TestPose {
    stereo::Vec3 root, tip;
    float lit = 1, swing = 0;
    double born = -10;
};
inline TestPose TestAt(double at, bool swing) {
    TestPose t;
    float turn = 0.32f;
    if (swing) {
        const double cycle = std::fmod(at, 8.0), part = std::fmod(at, 1.6);
        // Two slashes in 1.6 s, each 0.22 s long.
        const float k = Smooth(0.30f, 0.52f, static_cast<float>(part)) - Smooth(1.10f, 1.32f, static_cast<float>(part));
        turn = -1.15f + 2.3f * k;
        const bool moves = (part > 0.30 && part < 0.52) || (part > 1.10 && part < 1.32);
        t.swing = moves ? 1.0f : 0.0f;
        t.lit = static_cast<float>(std::clamp(cycle / 0.15, 0.0, 1.0) - std::clamp((cycle - 7.0) / 0.3, 0.0, 1.0));
        t.born = at - cycle;
    }
    t.root = {-0.06f + 0.05f * std::sin(turn), -0.32f, -0.72f};
    const float lean = 0.55f, length = Tuning{}.length / 8.19f;
    t.tip = {t.root.x + length * std::sin(turn) * std::cos(lean * 0.6f), t.root.y + length * std::cos(turn) * std::cos(lean),
             t.root.z - length * (0.25f + 0.75f * std::cos(turn)) * std::sin(lean)};
    return t;
}

inline BeamShot TestShot(double at, const DrawConfig& c, const Seat& seat, const stereo::Pose& middle) {
    // Only the way the seat faces, not the tilt the head had when it was set.
    const stereo::Vec3 ahead = stereo::Rotate(middle.q, {0, 0, -1});
    const float n = std::sqrt(ahead.x * ahead.x + ahead.z * ahead.z);
    const float s = n > 1e-3f ? ahead.x / n : 0.0f, k = n > 1e-3f ? -ahead.z / n : 1.0f;  // right of straight ahead
    auto world = [&](stereo::Vec3 p) {
        return seat.World({middle.p.x + p.x * k - p.z * s, middle.p.y + p.y, middle.p.z + p.x * s + p.z * k});
    };
    const bool swing = c.test == DrawConfig::Test::Swing;
    const TestPose now = TestAt(at, swing);
    BeamShot b;
    b.on = now.lit > 0;
    b.root = world(now.root);
    b.tip = world(now.tip);
    b.lit = now.lit;
    b.flash = FlashAt(static_cast<float>(at - now.born));
    b.light = Waver(at, c.flicker);
    b.time = static_cast<float>(std::fmod(at, 512.0));
    if (!c.trail || !swing) return b;
    constexpr double kStep = 1.0 / 90.0;
    for (int i = 0; i < kTrailFrames; ++i) {
        const double t = at - i * kStep;
        const TestPose p = TestAt(t, true), before = TestAt(t - kStep, true);
        if (!(p.lit > 0)) break;
        const float to = seat.scale * static_cast<float>(1.0 / kStep);
        b.trail[static_cast<size_t>(b.points++)] = {world(p.root), world(p.tip), static_cast<float>(i * kStep),
                                                    stereo::Length(stereo::Sub(p.root, before.root)) * to,
                                                    stereo::Length(stereo::Sub(p.tip, before.tip)) * to, p.swing};
    }
    return b;
}

}  // namespace rv::blade
