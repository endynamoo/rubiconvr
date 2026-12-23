#pragma once
// What the headset shows when the game has no new pair of eye images: the last pair, or M1's flat screen
// (docs/DROPOUTS.md). Each headset frame, on the XR thread.
//
// The last good pair is submitted again with the poses it was drawn from (StereoKeying.h), so the runtime turns it to
// where the head is now: a slow stretch looks like a slow game, in depth, never like a screen that comes and goes, and
// never like one eye. How old it may get:
// - In play (the game's newest frame was drawn from our camera, or was at most kGraceMs ago): `playMs`, 2 s. A game
//   that shows nothing new for 2 s hangs or loads.
// - Otherwise (a menu, a loading screen, the end of a sortie): the source's own time, 300 ms, as before.
// - Paused with the game's menu on a panel of its own: for as long as the pause.
// - The director gave the view to the game (docs/DIRECTOR.md: a scene, a movie, a load): not at all.
// Then the flat screen, until kPairs new pairs came close together: one stray pair does not bring the eyes back for a
// moment only.
#include <cstdint>

namespace rv::stereo {

class PairHold {
public:
    static constexpr uint32_t kPlayMs = 2000;     // `pairhold` in rubiconvr_native.txt
    static constexpr uint32_t kGraceMs = 1000;    // our camera missing this long: not in play
    static constexpr int kPairs = 3;              // new pairs before the eyes are back ...
    static constexpr uint32_t kTogetherMs = 250;  // ... each this soon after the one before

    enum class Flat { No, NoPair, NotInPlay, TooOld, Settling, Theater, kCount };
    static const char* Name(Flat f) {
        switch (f) {
            case Flat::No: return "stereo";
            case Flat::NoPair: return "no pair yet";
            case Flat::NotInPlay: return "not in play";
            case Flat::TooOld: return "the last pair too old";
            case Flat::Settling: return "waiting for steady pairs";
            case Flat::Theater: return "the game has the view";
            case Flat::kCount: break;
        }
        return "?";
    }

    struct In {
        uint64_t nowMs = 0;
        bool newPair = false;      // this headset frame got one
        bool havePair = false;     // one was shown before (or now)
        bool paused = false;       // the game draws no scene: its pause menu
        bool panel = false;        // ... and that menu is on a panel of its own
        bool theater = false;      // the director: the game has the view, no old pair of ours
        bool everCamera = false;   // the game has drawn from our camera
        uint64_t cameraLostMs = 0; // since its first frame without; 0: its newest frame has it
        uint32_t staleMs = 0;      // the source's own time (0: its pairs never go stale: the test pattern)
        uint32_t playMs = kPlayMs; // 0: `pairhold off`, as before: staleMs always, back at the first new pair
    };

    // What this headset frame shows: Flat::No is the stereo layer (the new pair, or the last one again).
    Flat Frame(const In& in) {
        changed_ = false;
        if (in.newPair) {
            together_ = lastPair_ && in.nowMs - lastPair_ <= kTogetherMs ? together_ + 1 : 1;
            lastPair_ = in.nowMs;
        }
        if (!in.havePair) return Say(Flat::NoPair);
        age_ = in.nowMs - lastPair_;
        if (in.theater) {
            together_ = 0;  // back only with pairs drawn after it
            return Say(Flat::Theater);
        }
        if (!in.staleMs) return Say(Flat::No);
        const bool play = in.playMs && !in.paused && in.everCamera && in.cameraLostMs <= kGraceMs;
        const uint32_t most = play && in.playMs > in.staleMs ? in.playMs : in.staleMs;
        if (age_ > most && !(in.paused && in.panel)) return Say(play ? Flat::TooOld : Flat::NotInPlay);
        if (in.playMs && now_ != Flat::No && together_ < kPairs) {
            if (now_ == Flat::NoPair || in.newPair) return Say(Flat::Settling);
            return Say(now_);
        }
        return Say(Flat::No);
    }
    bool Changed() const { return changed_; }  // the last Frame went to the flat screen or came back
    uint64_t AgeMs() const { return age_; }    // of the pair shown, since it arrived

private:
    Flat Say(Flat f) {
        changed_ = (f == Flat::No) != (now_ == Flat::No);
        now_ = f;
        return f;
    }
    Flat now_ = Flat::NoPair;
    int together_ = 0;
    uint64_t lastPair_ = 0, age_ = 0;
    bool changed_ = false;
};

// A second of headset frames, for the log.
struct PairCounts {
    uint32_t frames = 0, fresh = 0, kept = 0, flat = 0, why[static_cast<int>(PairHold::Flat::kCount)] = {};
    uint64_t oldestMs = 0;
    void Add(PairHold::Flat f, bool newPair, uint64_t ageMs) {
        ++frames;
        if (f != PairHold::Flat::No) {
            ++flat;
            ++why[static_cast<int>(f)];
        } else if (newPair) {
            ++fresh;
        } else {
            ++kept;
            if (ageMs > oldestMs) oldestMs = ageMs;
        }
    }
    PairHold::Flat Mostly() const {
        int best = 0;
        for (int i = 1; i < static_cast<int>(PairHold::Flat::kCount); ++i)
            if (why[i] > (best ? why[best] : 0u)) best = i;
        return static_cast<PairHold::Flat>(best);
    }
};

}  // namespace rv::stereo
