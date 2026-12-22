#pragma once
// Is the game loading, so that the frame's lists must not run again for the right eye? (docs/DROPOUTS.md)
//
// Why it matters: a load frees and refills the memory its lists read, and a replay over freed memory hung the GPU
// (run13, docs/NATIVE-STEREO-RESEARCH.md 8i). The first rule took any slow frame for a load (over 40 ms, later 150)
// and gave the right eye up for 120 frames. In play that is wrong twice: heavy fights are slow too, and 120 frames at
// 20 a second are 6 s without a new picture (run53: five times in one sortie, run60 once; both on the flat screen).
//
// The signs used now:
// - Our camera is not in the frame (AerTag.h: no usable left eye): a menu, a loading screen, the garage with
//   `anchor ac`. There is no right eye to draw, so nothing is replayed. The loads of runs 53, 58, 60 and 61 looked like that.
// - The AC eyes' gate is on (in play): a slow frame is only a slow frame, unless it also did a load's work: the copy
//   queue's lists (4051 until play begins; at most 76 in a whole second of play), or less than half of the usual
//   lists. Or it took over a second, whatever it did.
// - No gate (the camera at another anchor): not known to be in play, so the first rule stays.
// The right eye is back after kSettle normal frames in a row. A signal the game could see early still makes its own
// frame unsafe (ReplayPlan.h), load or not: that is what keeps the replay off memory given back in play.
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

struct FrameSigns {
    double frameMs = 0;    // since the Present before
    bool unsafe = false;   // a signal the game could see before the replay
    bool camera = false;   // the frame was drawn from a camera we wrote, for native stereo
    bool gate = false;     // the AC eyes' gate: in play
    size_t lists = 0;      // on the present queue
    uint64_t copies = 0;   // lists on copy queues since the Present before
    uint64_t nowMs = 0;
};

class LoadWatch {
public:
    static constexpr double kSlowMs = 150.0;      // a slow frame: looked at more closely
    static constexpr double kLongMs = 1000.0;     // a load, whatever else it did
    static constexpr uint64_t kCopies = 100;      // copy-queue lists in one slow frame: a load's uploads
    static constexpr int kSettle = 3;             // normal frames in a row before the right eye is back
    static constexpr uint64_t kGateMs = 2000;     // in play this long after the gate was last on (it can miss a beat)
    static constexpr int kNoCameraFrames = 30;    // without our camera this long: the game's signals are not held
    enum class Why { None, Copies, FewLists, Long, Slow };

    ReplaySkip Judge(const FrameSigns& f) {
        noCamera_ = f.camera ? 0 : (std::min)(noCamera_ + 1, kNoCameraFrames);
        if (f.gate) gateAt_ = f.nowMs, gateSeen_ = true;
        const bool play = gateSeen_ && f.nowMs - gateAt_ <= kGateMs;
        const bool slow = f.frameMs > kSlowMs;
        const double lists = static_cast<double>(f.lists);
        Why why = Why::None;
        if (f.frameMs > kLongMs) why = Why::Long;
        else if (slow && f.copies >= kCopies) why = Why::Copies;
        else if (slow && usual_ > 0 && lists * 2.0 < usual_) why = Why::FewLists;
        else if (slow && !play) why = Why::Slow;
        if (f.camera && !slow) usual_ = usual_ > 0 ? usual_ + (lists - usual_) / 32.0 : lists;
        began_ = why != Why::None && left_ == 0;
        if (why != Why::None) why_ = why;
        bool loading = false;
        if (why == Why::Slow) {
            left_ = kLoadingCooldown;
            loading = true;
        } else if (why != Why::None) {
            left_ = (std::max)(left_, kSettle);
            loading = true;
        } else if (left_ > 0) {
            if (play) left_ = (std::min)(left_, kSettle);  // the gate is on since: in play
            loading = true;
            if (!slow) --left_;
        }
        if (!f.camera) return ReplaySkip::NoCamera;
        if (loading) return ReplaySkip::Loading;
        return f.unsafe ? ReplaySkip::Unsafe : ReplaySkip::None;
    }

    // The game's signals are held for the replay (off: none is coming, so none can keep the game waiting).
    bool Hold() const { return noCamera_ < kNoCameraFrames; }
    bool Began() const { return began_; }  // the last frame judged began a load
    Why Reason() const { return why_; }
    static const char* Name(Why w) {
        switch (w) {
            case Why::None: return "none";
            case Why::Copies: return "the copy queue's uploads";
            case Why::FewLists: return "less than half of the usual lists";
            case Why::Long: return "over a second";
            case Why::Slow: return "a slow frame, and not known to be in play";
        }
        return "?";
    }

private:
    int left_ = 0, noCamera_ = 0;
    double usual_ = 0;  // the lists of a normal frame
    uint64_t gateAt_ = 0;
    bool gateSeen_ = false, began_ = false;
    Why why_ = Why::None;
};

// The right eye's patch pauses (it shows the left's view meanwhile: one eye twice) only when the GPU itself is in
// trouble with it: run23's right eye ran for seconds and hung the GPU. Three frames whose right eye took this long on
// the GPU within the window. Three slow frames of the game's were enough before, for 30 s: every heavy fight.
class PatchPause {
public:
    static constexpr double kGpuMs = 100.0;
    static constexpr uint64_t kWindowMs = 2000, kPauseMs = 5000;
    // True: pause now, for kPauseMs.
    bool Ran(double rightEyeGpuMs, uint64_t nowMs) {
        if (rightEyeGpuMs <= kGpuMs) return false;
        const bool third = count_ >= 2 && nowMs - at_[1] < kWindowMs;
        at_[1] = at_[0];
        at_[0] = nowMs;
        ++count_;
        if (third) count_ = 0;
        return third;
    }

private:
    uint64_t at_[2] = {};
    int count_ = 0;
};

}  // namespace rv::nstereo
