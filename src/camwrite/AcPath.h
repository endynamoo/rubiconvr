#pragma once

// The camera's path meter (docs/CAMERA-PATH.md): does the camera go where the AC goes, frame by frame? One note a
// game frame, made by the camera watcher when it has written the camera the picture is drawn from (slot 0);
// everything else happens on the keeper's thread: one `path:` line a second, and with the head file's `path csv`
// every frame as a row of rubiconvr_ac_path.csv.
//
// Per frame: the AC's place the camera was put at (`used`), the AC's place in the game's memory read again AFTER
// the write (`body`: the frame's AC is drawn there; run57's drawn root matrix was it to the millimetre over 409
// frames at 89 m/s), when that place last changed and next changed, the head pose's display time, and the root the
// AC really was drawn with, when something saw it (Drawn).
//
// Pure (no Windows, no game code): ac_path_selftest.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>

#include "camwrite/CamMath.h"

namespace rv::acpath {

using camwrite::Len;
using camwrite::V3;

inline constexpr float kMoving = 5.0f;    // metres a second: slower frames do not count
inline constexpr float kOffCm = 5.0f;     // the body this far from the camera's place: a bad frame
inline constexpr float kJump = 50.0f;     // metres in one frame: a load, not a move

struct Note {
    int64_t qpc = 0;           // when the camera was written
    uint64_t present = 0;      // real Presents so far
    V3 used, body;
    bool bodyOk = false;       // `body` could be read
    uint8_t step = 0;          // liveplace::Step in use
    bool taken = false;        // the camera write read the place itself
    bool watched = false;      // the changes of the place were watched (`path csv`)
    int64_t readQpc = 0;       // the anchor thread's read it started from
    float ahead = 0;           // metres the read was moved by for this camera
    uint32_t moves = 0;        // times the place changed since the note before
    int64_t firstMove = 0;     // the first of them (0: none)
    int64_t lastMove = 0;      // the newest change ever seen (0: none)
    int64_t displayTime = 0;   // nanoseconds: what the head pose in this camera is predicted for
    uint64_t headFrame = 0;
};

// One writer, one reader, never waiting: a full ring drops the new one.
template <typename T, uint32_t N>
class Ring {
    static_assert((N & (N - 1)) == 0);

public:
    bool Push(const T& v) {
        const uint32_t w = w_.load(std::memory_order_relaxed);
        if (w - r_.load(std::memory_order_acquire) >= N) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        items_[w & (N - 1)] = v;
        w_.store(w + 1, std::memory_order_release);
        return true;
    }
    bool Pop(T* out) {
        const uint32_t r = r_.load(std::memory_order_relaxed);
        if (r == w_.load(std::memory_order_acquire)) return false;
        *out = items_[r & (N - 1)];
        r_.store(r + 1, std::memory_order_release);
        return true;
    }
    uint32_t TakeDropped() { return dropped_.exchange(0, std::memory_order_relaxed); }

private:
    T items_[N];
    std::atomic<uint32_t> w_{0}, r_{0}, dropped_{0};
};

// Sees the AC's place change between two notes (the watcher looks about a million times a second).
struct MoveWatch {
    bool have = false;
    V3 last;
    uint32_t moves = 0;
    int64_t first = 0, newest = 0;

    // Whether `p` is a new place: then call Moved with the time (the clock is only read for a change).
    bool Changed(V3 p) {
        if (have && std::memcmp(&p, &last, sizeof(p)) == 0) return false;
        const bool counts = have;
        have = true;
        last = p;
        return counts;
    }
    void Moved(int64_t now) {
        if (!moves) first = now;
        ++moves;
        newest = now;
    }
    void Take(Note* n) {
        n->watched = true;
        n->moves = moves;
        n->firstMove = moves ? first : 0;
        n->lastMove = newest;
        moves = 0;
        first = 0;
    }
};

// A running mean, mean square and maximum.
struct Rms {
    uint32_t n = 0;
    double sq = 0, sum = 0, hi = 0;
    void Add(double v) {
        ++n;
        sq += v * v;
        sum += v;
        hi = std::max(hi, std::fabs(v));
    }
    double Value() const { return n ? std::sqrt(sq / n) : 0; }
    double Mean() const { return n ? sum / n : 0; }
};

// One frame, worked out once the frames after it are in.
struct Row {
    Note n;
    double dtMs = 0;           // since the note before (0: the first, or after a jump)
    double speed = 0;          // the body's in this frame, m/s
    double cruise = 0;         // ... over the nine frames around it: a frame without a step still flies
    V3 way;                    // its direction of travel over them (zero when it stands)
    double gapCm = 0;          // the body from the camera's place
    double aheadCm = 0;        // ... along the way: + the body is ahead of the camera (the camera is late)
    double bodyStepCm = 0, cameraStepCm = 0;
    double shakeCm = 0;        // the camera's step against the body's, as vectors: what the body trembles by
    double clockCm = 0;        // the body's step against its speed (over nine frames) times this frame's time
    double clockLagCm = 0;     // ... times the time of the frame before (a game that moves by its last frame's time)
    double movedBeforeMs = -1; // from the place's newest change to the camera's write
    double movedAfterMs = -1;  // from the camera's write to the place's next change
    bool drawnOk = false;      // the root the AC was drawn with is known
    V3 drawn;
    double drawnGapCm = 0;     // it from the camera's place
    double drawnAheadCm = 0;   // ... along the way
    double drawnOffCm = 0;     // it from the AC's place in the game's memory when its pose was read
};

struct Second {
    uint32_t frames = 0, moving = 0, taken = 0, off = 0, late = 0, noBody = 0, watched = 0;  // late: off, the body ahead
    double speedSum = 0, speedHi = 0;
    Rms gap, shake, clock, clockLag, drawn, drawnOffPlace;
    uint32_t drawnOff = 0;     // frames with the drawn root over kOffCm from the camera's place
    uint32_t moves[3] = {};    // frames in which the place changed 0, 1, 2 or more times
    double beforeLo = -1, beforeHi = -1, afterLo = -1, afterHi = -1;
    uint32_t oldReads = 0;     // frames whose anchor was read more than 2 ms before the write
};

inline void Widen(double* lo, double* hi, double v) {
    if (v < 0) return;
    *lo = *lo < 0 ? v : std::min(*lo, v);
    *hi = std::max(*hi, v);
}

// The notes in order, each kept until the four after it are in (its draws are submitted in that time).
class Book {
public:
    static constexpr size_t kWait = 4, kSpan = 9;

    explicit Book(double qpcPerSec) : perSec_(qpcPerSec > 0 ? qpcPerSec : 1) {}

    // `row` is called for each frame that is complete.
    template <typename F>
    void Add(const Note& n, F&& row) {
        Row r;
        r.n = n;
        if (!rows_.empty()) {
            Row& p = rows_.back();
            const double dt = static_cast<double>(n.qpc - p.n.qpc) / perSec_;
            if (n.firstMove > p.n.qpc) p.movedAfterMs = static_cast<double>(n.firstMove - p.n.qpc) / perSec_ * 1000.0;
            const V3 b = n.body - p.n.body, c = n.used - p.n.used;
            if (dt > 0.001 && dt < 0.2 && n.bodyOk && p.n.bodyOk && Len(b) < kJump && Len(c) < kJump) {
                r.dtMs = dt * 1000.0;
                r.bodyStepCm = Len(b) * 100.0;
                r.cameraStepCm = Len(c) * 100.0;
                r.shakeCm = Len(c - b) * 100.0;
                r.speed = Len(b) / dt;
            }
        }
        if (n.bodyOk) r.gapCm = Len(n.used - n.body) * 100.0;
        if (n.lastMove && n.lastMove <= n.qpc) r.movedBeforeMs = static_cast<double>(n.qpc - n.lastMove) / perSec_ * 1000.0;
        rows_.push_back(r);
        while (rows_.size() > kSpan) rows_.pop_front();
        if (rows_.size() < kSpan) return;
        Row& done = rows_[kSpan - 1 - kWait];  // complete now, with frames on both sides of it for its speed
        double cm = 0, ms = 0;
        bool whole = true;
        for (size_t i = 1; i < rows_.size(); ++i) {
            whole = whole && rows_[i].dtMs > 0;
            cm += rows_[i].bodyStepCm;
            ms += rows_[i].dtMs;
        }
        done.cruise = done.speed;
        if (whole && ms > 0) {
            done.cruise = cm / ms * 10.0;
            const V3 way = rows_.back().n.body - rows_.front().n.body;
            const float len = Len(way);
            if (len > 0.01f) done.way = way * (1.0f / len);
            done.aheadCm = static_cast<double>(camwrite::Dot(done.n.body - done.n.used, done.way)) * 100.0;
            done.drawnAheadCm = done.drawnOk ? static_cast<double>(camwrite::Dot(done.drawn - done.n.used, done.way)) * 100.0 : 0;
            done.clockCm = done.bodyStepCm - cm / ms * done.dtMs;
            done.clockLagCm = done.bodyStepCm - cm / ms * rows_[kSpan - 2 - kWait].dtMs;
        }
        Count(done, whole);
        row(static_cast<const Row&>(done));
    }

    // The root the AC of frame `present` was drawn with, and its place in the game's memory when that pose was read.
    void Drawn(uint64_t present, V3 at, V3 place) {
        for (size_t i = rows_.size(); i-- > 0;) {
            Row& r = rows_[i];
            if (r.n.present != present) continue;
            r.drawnOk = true;
            r.drawn = at;
            r.drawnGapCm = Len(at - r.n.used) * 100.0;
            r.drawnOffCm = Len(at - place) * 100.0;
            return;
        }
    }

    Second Take() {
        const Second s = s_;
        s_ = Second{};
        return s;
    }

private:
    void Count(const Row& r, bool whole) {
        ++s_.frames;
        if (r.n.taken) ++s_.taken;
        if (r.n.watched) ++s_.watched;
        if (!r.n.bodyOk) {
            ++s_.noBody;
            return;
        }
        if (r.n.readQpc && static_cast<double>(r.n.qpc - r.n.readQpc) / perSec_ > 0.002) ++s_.oldReads;
        if (r.dtMs <= 0 || (r.cruise < kMoving && r.gapCm <= kOffCm)) return;  // a camera running on after a stop counts
        ++s_.moving;
        s_.speedSum += r.cruise;
        s_.speedHi = std::max(s_.speedHi, r.cruise);
        s_.gap.Add(r.gapCm);
        s_.shake.Add(r.shakeCm);
        if (r.gapCm > kOffCm) {
            ++s_.off;
            if (r.aheadCm > 0) ++s_.late;
        }
        if (whole) {
            s_.clock.Add(r.clockCm);
            s_.clockLag.Add(r.clockLagCm);
        }
        if (r.n.watched) {
            ++s_.moves[std::min<uint32_t>(r.n.moves, 2)];
            if (r.n.moves) Widen(&s_.beforeLo, &s_.beforeHi, r.movedBeforeMs);
            Widen(&s_.afterLo, &s_.afterHi, r.movedAfterMs);
        }
        if (r.drawnOk) {
            s_.drawn.Add(r.drawnGapCm);
            s_.drawnOffPlace.Add(r.drawnOffCm);
            if (r.drawnGapCm > kOffCm) ++s_.drawnOff;
        }
    }

    double perSec_;
    std::deque<Row> rows_;
    Second s_;
};

// The line of a second, after "path: ".
inline std::string SecondText(const Second& s, const char* step) {
    char t[1200];
    if (!s.moving) {
        std::snprintf(t, sizeof(t), "step %s | %u frames, none of them moving at %.0f m/s or more%s", step, s.frames,
                      static_cast<double>(kMoving), s.noBody ? " (the AC's place could not be read again)" : "");
        return t;
    }
    char drawn[240] = "", watch[240] = "";
    if (s.drawn.n)
        std::snprintf(drawn, sizeof(drawn),
                      " | the root it was DRAWN with, from the camera's place: %.1f cm avg, %.1f max, over %.0f cm in %u of %u "
                      "(from its place in memory at that pose: %.1f max)",
                      s.drawn.Mean(), s.drawn.hi, static_cast<double>(kOffCm), s.drawnOff, s.drawn.n, s.drawnOffPlace.hi);
    if (s.watched)
        std::snprintf(watch, sizeof(watch), " | its place changed 0/1/2+ times in %u/%u/%u frames, %.2f..%.2f ms before the camera's write, next "
                      "%.2f..%.2f ms after it",
                      s.moves[0], s.moves[1], s.moves[2], s.beforeLo, s.beforeHi, s.afterLo, s.afterHi);
    std::snprintf(t, sizeof(t),
                  "step %s | %u moving frames, %.0f m/s avg, %.0f max | the AC (its place read again after the write) from the "
                  "camera's place: %.1f cm avg, %.1f MAX, over %.0f cm in %u frames (the camera behind it in %u) | the "
                  "camera's step against the AC's: %.1f cm rms, %.1f max | the AC's step against the clock: %.1f cm rms (%.1f by the frame before's time) | the anchor thread's read "
                  "a frame old in %u, the place taken at the write in %u%s%s",
                  step, s.moving, s.speedSum / s.moving, s.speedHi, s.gap.Mean(), s.gap.hi, static_cast<double>(kOffCm), s.off,
                  s.late, s.shake.Value(), s.shake.hi, s.clock.Value(), s.clockLag.Value(), s.oldReads, s.taken, watch, drawn);
    return t;
}

inline constexpr const char* kCsvHeader =
    "t_ms,present,dt_ms,speed,cruise,body_x,body_y,body_z,used_x,used_y,used_z,gap_cm,body_ahead_cm,body_step_cm,"
    "camera_step_cm,shake_cm,clock_cm,clock_lag_cm,step,taken,read_age_us,ahead_cm,moves,moved_before_ms,moved_after_ms,display_ms,head_frame,drawn,drawn_x,"
    "drawn_y,drawn_z,drawn_gap_cm,drawn_ahead_cm,drawn_off_place_cm";

// `start`, `startDisplay`: the first row's times.
inline int CsvRow(char* out, size_t size, const Row& r, int64_t start, int64_t startDisplay, double qpcPerSec) {
    const Note& n = r.n;
    return std::snprintf(
        out, size,
        "%.4f,%llu,%.4f,%.3f,%.3f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.1f,"
        "%.3f,%u,%.4f,%.4f,%.4f,%llu,%d,%.5f,%.5f,%.5f,%.3f,%.3f,%.3f",
        static_cast<double>(n.qpc - start) / qpcPerSec * 1000.0, static_cast<unsigned long long>(n.present), r.dtMs, r.speed, r.cruise,
        static_cast<double>(n.body.x), static_cast<double>(n.body.y), static_cast<double>(n.body.z), static_cast<double>(n.used.x),
        static_cast<double>(n.used.y), static_cast<double>(n.used.z), r.gapCm, r.aheadCm, r.bodyStepCm, r.cameraStepCm, r.shakeCm, r.clockCm,
        r.clockLagCm, static_cast<int>(n.step), n.taken ? 1 : 0,
        n.readQpc ? static_cast<double>(n.qpc - n.readQpc) / qpcPerSec * 1e6 : -1.0, static_cast<double>(n.ahead) * 100.0, n.moves,
        r.movedBeforeMs, r.movedAfterMs, static_cast<double>(n.displayTime - startDisplay) / 1e6,
        static_cast<unsigned long long>(n.headFrame), r.drawnOk ? 1 : 0, static_cast<double>(r.drawn.x),
        static_cast<double>(r.drawn.y), static_cast<double>(r.drawn.z), r.drawnGapCm, r.drawnAheadCm, r.drawnOffCm);
}

}  // namespace rv::acpath
