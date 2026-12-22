#pragma once

// Long frames (`long` in rubiconvr_pace.txt; docs/FRAME-PACING.md "Long frames"): which part of a game frame came
// late, when the frame took longer than a limit. Pure: long_frame_selftest. The stamps, the thread that writes the
// lines: render/LongFrameLive.cpp.
//
// A frame runs from one Present to the next (our hook's entry). In it, moments are stamped (Mark). Each has a usual time,
// learned from the frames before. A moment that comes late makes the later ones late too, so what counts is how much
// later EACH made the frame than it already was: the biggest such step is the part that was late.
//
//   usual  |ours|Present|hold|......render thread......|......camera write|.next Present
//   this   |ours|Present|hold|......render thread......|..............................camera write|.next Present
//                                                        ^ this step: "the game's camera write, late by 15 ms"
//
// The step says WHERE the time went, not why. For the why, each record also has what was counted meanwhile: how long
// the game kept reading a fence whose signal WE hold (nstereo/StallWatch.h), or one the GPU had not reached; how long
// the threads really ran (a thread that did not run was waiting, or had no processor); page faults, bytes read, pipelines
// ("shaders") made.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace rv::longframe {

// The limit: `long` alone, and the range `long <ms>` takes. 11 ms is for 120 Hz (8.3 ms a frame).
inline constexpr double kDefaultMs = 11.0, kLeastMs = 4.0, kMostMs = 200.0;

enum Mark : int {
    kOurs = 0,     // our own work in the Present is done (the eyes' copies, the right eye's lists)
    kPresent,      // the game's own Present returned
    kReleased,     // our hold is over
    kFirstList,    // the first command list from another thread than the render thread (never one of ours)
    kRenderList,   // the render thread's first command list
    kCamera,       // the game wrote its camera
    kEnd,          // the next Present
    kMarks,
};

// What was late when the time went between the moment before and this one.
inline const char* PartName(int m) {
    switch (m) {
        case kOurs: return "our own work in the Present";
        case kPresent: return "the game's Present call";
        case kReleased: return "our hold";
        case kFirstList: return "the game's first list";
        case kRenderList: return "the render thread's first list";
        case kCamera: return "the game's camera write";
        case kEnd: return "the next Present";
    }
    return "?";
}

// ms after the frame's start; negative: not seen in this frame.
struct Times {
    double at[kMarks] = {-1, -1, -1, -1, -1, -1, -1};
};

// The usual time of each moment. Down to an earlier one at once (a frame is never early by accident for long), up slowly:
// single late frames hardly move it, a slower scene does within about a second.
class Usual {
public:
    static constexpr uint32_t kReady = 30;  // frames it was seen in before it is judged by

    void Learn(const Times& t) {
        for (int m = 0; m < kMarks; ++m) {
            const double x = t.at[m];
            if (x < 0) continue;
            if (!n_[m]++) at_[m] = x;
            else if (x < at_[m]) at_[m] += (x - at_[m]) / 8.0;
            else at_[m] += (std::min)(x - at_[m], 1.0) / 16.0;
        }
    }
    bool Ready(int m = kEnd) const { return n_[m] >= kReady; }
    double At(int m) const { return at_[m]; }

private:
    double at_[kMarks] = {};
    uint32_t n_[kMarks] = {};
};

struct Late {
    int part = -1;      // the Mark the biggest step ended at (-1: nothing known, or nothing was late)
    double byMs = 0;    // that step
    double overMs = 0;  // the whole frame, over its usual length
};

inline Late Judge(const Times& t, const Usual& usual) {
    Late late;
    if (t.at[kEnd] < 0 || !usual.Ready()) return late;
    late.overMs = t.at[kEnd] - usual.At(kEnd);
    int order[kMarks], n = 0;
    for (int m = 0; m < kMarks; ++m)
        if (t.at[m] >= 0 && usual.Ready(m)) order[n++] = m;
    // In the order they usually come; the marks' own order where two come together.
    std::stable_sort(order, order + n, [&](int a, int b) { return a != kEnd && (b == kEnd || usual.At(a) < usual.At(b)); });
    double already = 0;
    for (int i = 0; i < n; ++i) {
        const double by = t.at[order[i]] - usual.At(order[i]);
        if (by - already > late.byMs) {
            late.byMs = by - already;
            late.part = order[i];
        }
        already = (std::max)(already, by);
    }
    return late;
}

// Who ran: the thread that presents, the one with the first list, the render thread.
enum Who : int { kPresenter = 0, kFirst, kRender, kWho };
struct Ran {
    float ms = -1, ofMs = 0;  // it ran `ms` of the `ofMs` between two of its own stamps; negative: not known
};

struct Record {
    Times t;
    double usualMs = 0;
    Late late;
    Ran ran[kWho];
    double heldMs = 0;    // the game kept reading a fence that only waits for a signal we hold
    double gpuMs = 0;     // ... one the GPU had not reached
    double shaderMs = 0;  // making pipelines, all threads together (finished in this frame)
    uint32_t shaders = 0;
    bool shadersCounted = false;
    uint32_t faults = 0;  // page faults (all kinds)
    double readMb = 0;    // read from files
    int64_t endTicks = 0;
};

inline constexpr double kHeldMs = 2.0;       // from here on a frame counts as one that waited for a signal of ours
inline constexpr double kGpuMs = 2.0;        // ... or for the GPU
inline constexpr uint32_t kManyFaults = 500;  // 2 MB touched for the first time
inline constexpr double kReadMb = 1.0;

inline void Append(std::string* to, const char* text) { *to += text; }
template <typename... A> void Append(std::string* to, const char* format, A... a) {
    char t[256];
    std::snprintf(t, sizeof(t), format, a...);
    *to += t;
}

// After "long: ": one frame. `agoMs`: how long before the line was written it ended.
inline std::string FrameText(const Record& r, double agoMs) {
    std::string s;
    Append(&s, "a frame of %.1f ms (usually %.1f), ended %.0f ms ago: ", r.t.at[kEnd], r.usualMs, agoMs);
    if (r.late.part >= 0) Append(&s, "%s, late by %.1f ms", PartName(r.late.part), r.late.byMs);
    else Append(&s, "no part known to be late");
    Append(&s, "; at ms:");
    static const char* const kShort[kMarks] = {"our work done", "Present back", "hold over", "first list", "render thread", "camera", "next Present"};
    for (int m = 0; m < kMarks; ++m) {
        if (r.t.at[m] >= 0) Append(&s, "%s %s %.1f", m ? "," : "", kShort[m], r.t.at[m]);
        else Append(&s, "%s %s -", m ? "," : "", kShort[m]);
    }
    if (r.heldMs >= 0.05) Append(&s, "; the game waited %.1f ms for a signal WE hold", r.heldMs);
    if (r.gpuMs >= 0.05) Append(&s, "; %.1f ms for the GPU", r.gpuMs);
    static const char* const kThread[kWho] = {"the presenting thread", "the first list's", "the render thread"};
    bool any = false;
    for (int w = 0; w < kWho; ++w) {
        if (r.ran[w].ms < 0) continue;
        Append(&s, "%s %s %.1f of %.1f ms", any ? "," : "; ran:", kThread[w], r.ran[w].ms, r.ran[w].ofMs);
        any = true;
    }
    Append(&s, "; page faults %u, read %.1f MB, ", r.faults, r.readMb);
    if (r.shadersCounted) Append(&s, "shaders made %u (%.1f ms)", r.shaders, r.shaderMs);
    else Append(&s, "shaders not counted");
    return s;
}

// A second's long frames.
struct Second {
    static constexpr int kWorst = 3;
    uint64_t n = 0, held = 0, gpu = 0, shaders = 0, faults = 0, reads = 0;
    uint64_t byPart[kMarks + 1] = {};  // the last: no part known
    double overMs = 0, usualMs = 0;
    struct Worst {
        double ms = 0;
        int part = -1;
        double heldMs = 0;
    } worst[kWorst];

    void Add(const Record& r) {
        ++n;
        ++byPart[r.late.part >= 0 ? r.late.part : kMarks];
        if (r.heldMs >= kHeldMs) ++held;
        if (r.gpuMs >= kGpuMs) ++gpu;
        if (r.shaders) ++shaders;
        if (r.faults >= kManyFaults) ++faults;
        if (r.readMb >= kReadMb) ++reads;
        overMs += (std::max)(r.late.overMs, 0.0);
        usualMs = r.usualMs;
        Worst w{r.t.at[kEnd], r.late.part, r.heldMs};
        for (Worst& have : worst)
            if (w.ms > have.ms) std::swap(w, have);
    }
};

// After "long: ": the second. `lost`: long frames that did not fit the ring (counted, not looked at); `unwritten`: looked
// at, but without a line of their own; `costUs`: what the stamping took of a frame, on the presenting thread.
inline std::string SecondText(const Second& s, double seconds, uint64_t frames, double limitMs, uint64_t lost, uint64_t unwritten,
                              double costUs) {
    const double sec = seconds > 0 ? seconds : 1.0;
    std::string t;
    Append(&t, "%.1f s, %llu frames, %llu over %.1f ms, together %.0f ms too long", sec, static_cast<unsigned long long>(frames),
           static_cast<unsigned long long>(s.n + lost), limitMs, s.overMs);
    if (s.usualMs > 0) Append(&t, " (%.1f frames)", s.overMs / s.usualMs);
    Append(&t, "; late:");
    bool any = false;
    for (int m = 0; m <= kMarks; ++m) {
        if (!s.byPart[m]) continue;
        Append(&t, "%s %s %llu", any ? "," : "", m == kMarks ? "not known" : PartName(m), static_cast<unsigned long long>(s.byPart[m]));
        any = true;
    }
    if (!any) Append(&t, " none");
    Append(&t, "; with a wait for a signal WE hold %llu, for the GPU %llu, a shader made %llu, many page faults %llu, files read %llu",
           static_cast<unsigned long long>(s.held), static_cast<unsigned long long>(s.gpu), static_cast<unsigned long long>(s.shaders),
           static_cast<unsigned long long>(s.faults), static_cast<unsigned long long>(s.reads));
    Append(&t, "; the worst:");
    any = false;
    for (const Second::Worst& w : s.worst) {
        if (w.ms <= 0) break;
        Append(&t, "%s %.1f ms (%s", any ? "," : "", w.ms, w.part >= 0 ? PartName(w.part) : "not known");
        if (w.heldMs >= kHeldMs) Append(&t, ", %.1f of it our held signal", w.heldMs);
        Append(&t, ")");
        any = true;
    }
    if (!any) Append(&t, " none");
    if (unwritten) Append(&t, "; %llu without a line", static_cast<unsigned long long>(unwritten));
    if (lost) Append(&t, "; %llu not looked at", static_cast<unsigned long long>(lost));
    Append(&t, "; stamping %.1f us a frame", costUs);
    return t;
}

}  // namespace rv::longframe
