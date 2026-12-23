#pragma once

// M2 step P3, the first real stereo image: alternate-eye rendering (AER), the developer path before true
// same-frame stereo (docs/NATIVE-STEREO-RESEARCH.md section 7). Frame N of the game is drawn from the
// left eye's camera, frame N+1 from the right eye's, and so on; each image at Present goes to the eye it
// was drawn for, with the view (pose + FOV) it was drawn with. Pure (no Windows, D3D or OpenXR code):
// tests/aer_tag_selftest.cpp.
//
// How an image is tagged (never from the parity of a counter alone):
// - "frame k" is the stretch between the game's Present number k and number k+1 (Presents counted
//   from 1 by our Present hook). The camera write (render/CamWrite.cpp) notes in a WriteLog which eye it
//   wrote, with which view, in which frame: the watcher thread knows exactly what it wrote.
// - The game draws a frame's camera some Presents later (the pipeline: the game thread writes the
//   camera, the draw step builds display lists, GXRenderThread submits, then Present). That depth is
//   `lag`: the image presented at Present number j was drawn from the camera of frame j - lag. It is a
//   constant of the engine's pipeline, set in rubiconvr_stereo.txt (default 2, the reading in section 7)
//   and checked in the headset with the `check` word (the right eye drawn wider: with the wrong lag the
//   LEFT eye shows it).
// - A frame with no write of ours keeps the camera we wrote last (the game did not write either: the
//   watcher overwrites every game write at once), so it carries the newest earlier record (at most
//   kCarryFrames back). A frame where two different eyes were written, or the game's own value was left
//   in place (a failed write), is a MISMATCH: its image goes to no eye, and it is counted in the log.

#include <cstdint>

#include "xr/StereoMath.h"

namespace rv::stereo::aer {

inline constexpr int kLeft = 0;
inline constexpr int kRight = 1;
inline constexpr int kNoEye = -1;
inline constexpr int kCarryFrames = 3;
inline constexpr int kLagMax = 4;

// What the camera held through one frame.
struct WriteRecord {
    uint64_t frame = 0;      // the Present count when written (0: an empty record)
    int eye = kNoEye;        // the eye of the last write in the frame
    uint32_t writes = 0;     // our writes in the frame (one per game write, all cameras together)
    bool mixed = false;      // two different eyes were written in this frame (never by design)
    bool gameKept = false;   // a write failed: the game's own camera stayed for this frame
    EyeView view;            // the eye's view of the last write (LOCAL, the FOV the image covers)
    uint64_t headFrame = 0;  // the headset frame whose pose it used
    // Native stereo (both eyes in one frame): the camera written (CSCamera world rows) for the left eye, the
    // right eye's view, and how far the right eye sits along the camera's right axis (game units).
    bool native = false;
    EyeView other;
    float world[16] = {};
    float shift = 0;
    // The camera guard (nstereo/CamGuard.h): the game's own value that `world` replaced (the same slot's, as the
    // watcher saw it) and the game's own vertical FOV in radians (0: not known).
    bool haveGame = false;
    float gameWorld[16] = {};
    float gameFovY = 0;
    // Each eye's temporal inputs (docs/EYE-TEMPORAL.md): the AC's own place and turn in this frame (CSCamera's row order).
    bool haveBody = false;
    float body[16] = {};
};

// The last N frames' records, indexed by frame. Not thread-safe: the camera write keeps it under a lock.
template <int N = 32>
class WriteLog {
public:
    // Our write of `eye` landed in `frame`.
    void Note(uint64_t frame, int eye, const EyeView& view, uint64_t headFrame) {
        if (frame == 0) return;
        WriteRecord& r = Open(frame);
        if (r.writes && r.eye != eye) r.mixed = true;
        r.eye = eye;
        r.view = view;
        r.headFrame = headFrame;
        ++r.writes;
    }

    // Native stereo: the same frame's right eye and the camera written for the left (after Note).
    void NoteNative(uint64_t frame, const EyeView& right, const float world[16], float shift,
                    const float* gameWorld = nullptr, float gameFovY = 0) {
        if (frame == 0) return;
        WriteRecord& r = Open(frame);
        r.native = true;
        r.other = right;
        for (int i = 0; i < 16; ++i) r.world[i] = world[i];
        r.shift = shift;
        r.haveGame = gameWorld != nullptr;
        for (int i = 0; i < 16; ++i) r.gameWorld[i] = gameWorld ? gameWorld[i] : 0.0f;
        r.gameFovY = gameFovY;
    }

    // The AC's own matrix in the same frame (rows right, up, forward, position).
    void NoteBody(uint64_t frame, const float body[16]) {
        if (frame == 0) return;
        WriteRecord& r = Open(frame);
        r.haveBody = true;
        for (int i = 0; i < 16; ++i) r.body[i] = body[i];
    }

    // A write failed in `frame`: the game's camera is what the frame draws.
    void NoteGameKept(uint64_t frame) {
        if (frame == 0) return;
        Open(frame).gameKept = true;
    }

    bool Find(uint64_t frame, WriteRecord* out) const {
        if (frame == 0) return false;
        const WriteRecord& r = slots_[frame % N];
        if (r.frame != frame) return false;
        *out = r;
        return true;
    }

    // The eye for `frame`: the one already written in it, else the other eye from the newest earlier
    // record (at most N - 1 frames back), else the left.
    int EyeFor(uint64_t frame) const {
        WriteRecord r;
        if (Find(frame, &r) && r.eye != kNoEye) return r.eye;
        for (uint64_t back = 1; back < static_cast<uint64_t>(N) && back < frame; ++back) {
            if (Find(frame - back, &r) && r.eye != kNoEye) return r.eye == kLeft ? kRight : kLeft;
        }
        return kLeft;
    }

    void Clear() {
        for (WriteRecord& r : slots_) r = {};
    }

private:
    WriteRecord& Open(uint64_t frame) {
        WriteRecord& r = slots_[frame % N];
        if (r.frame != frame) {
            r = {};
            r.frame = frame;
        }
        return r;
    }

    WriteRecord slots_[N]{};
};

enum class TagStatus : int {
    Ok = 0,     // the frame's own write
    Carried,    // no write in the frame: the newest earlier one (the camera kept it)
    NoWrite,    // nothing of ours in reach: the game's own camera (or nothing yet)
    Mixed,      // two eyes written in the frame: mismatch
    GameKept,   // a write failed in the frame: mismatch
    TooEarly,   // fewer Presents than the lag
};
inline constexpr int kTagStatusCount = 6;

inline const char* TagStatusName(TagStatus s) {
    switch (s) {
        case TagStatus::Ok: return "ok";
        case TagStatus::Carried: return "carried";
        case TagStatus::NoWrite: return "no write";
        case TagStatus::Mixed: return "two eyes in one frame";
        case TagStatus::GameKept: return "the game's camera";
        case TagStatus::TooEarly: return "too early";
    }
    return "?";
}

struct Tag {
    TagStatus status = TagStatus::NoWrite;
    int eye = kNoEye;
    uint64_t frame = 0;      // the frame the image was drawn from (presentSeq - lag)
    uint64_t recordOf = 0;   // the frame of the record used (== frame unless carried)
    EyeView view;
    uint64_t headFrame = 0;
    bool native = false;  // the record's native-stereo part (other, world, shift) is there
    EyeView other;
    float world[16] = {};
    float shift = 0;
    bool haveGame = false;  // the camera guard's part (the game's own camera and FOV for this frame)
    float gameWorld[16] = {};
    float gameFovY = 0;
    bool haveBody = false;  // the AC's own matrix
    float body[16] = {};

    bool Usable() const { return (status == TagStatus::Ok || status == TagStatus::Carried) && eye != kNoEye; }
};

// The tag of the image presented at Present number `presentSeq` (counted from 1).
template <int N>
Tag TagPresent(const WriteLog<N>& log, uint64_t presentSeq, int lag) {
    Tag t;
    if (lag < 0) lag = 0;
    if (presentSeq <= static_cast<uint64_t>(lag)) {
        t.status = TagStatus::TooEarly;
        return t;
    }
    t.frame = presentSeq - static_cast<uint64_t>(lag);
    for (int back = 0; back <= kCarryFrames && static_cast<uint64_t>(back) < t.frame; ++back) {
        WriteRecord r;
        if (!log.Find(t.frame - back, &r)) continue;
        t.recordOf = r.frame;
        if (r.mixed) {
            t.status = TagStatus::Mixed;
        } else if (r.gameKept) {
            t.status = TagStatus::GameKept;
        } else if (r.eye == kNoEye) {
            t.status = TagStatus::NoWrite;
        } else {
            t.status = back == 0 ? TagStatus::Ok : TagStatus::Carried;
            t.eye = r.eye;
            t.view = r.view;
            t.headFrame = r.headFrame;
            t.native = r.native;
            t.other = r.other;
            for (int i = 0; i < 16; ++i) t.world[i] = r.world[i];
            t.shift = r.shift;
            t.haveGame = r.haveGame;
            for (int i = 0; i < 16; ++i) t.gameWorld[i] = r.gameWorld[i];
            t.gameFovY = r.gameFovY;
            t.haveBody = r.haveBody;
            for (int i = 0; i < 16; ++i) t.body[i] = r.body[i];
        }
        return t;
    }
    t.status = TagStatus::NoWrite;
    return t;
}

// The camera guard found which of our cameras a pair was really drawn from (nstereo/CamGuard.h CanRelabel): the pair's tag gets that
// record's poses. Its own lens stays (the one measured in the picture), and its frame: the key both eyes' images carry.
inline void Relabel(Tag* t, const Tag& drawnFrom) {
    t->recordOf = drawnFrom.recordOf;
    t->headFrame = drawnFrom.headFrame;
    t->view.pose = t->eye == kRight ? drawnFrom.other.pose : drawnFrom.view.pose;
    t->other.pose = t->eye == kRight ? drawnFrom.view.pose : drawnFrom.other.pose;
    for (int i = 0; i < 16; ++i) t->world[i] = drawnFrom.world[i];
    t->shift = drawnFrom.shift;
    t->haveBody = drawnFrom.haveBody;
    for (int i = 0; i < 16; ++i) t->body[i] = drawnFrom.body[i];
}

// The last pairs with another label, by frame. Not thread-safe: the pairs' owner keeps it under its lock.
struct Labels {
    static constexpr int kSize = 8;
    struct Label {
        uint64_t frame = 0;
        Tag drawnFrom;
    } last[kSize];
    int next = 0;
    void Add(uint64_t frame, const Tag& drawnFrom) {
        if (!frame) return;
        last[next] = {frame, drawnFrom};
        next = (next + 1) % kSize;
    }
    const Tag* Find(uint64_t frame) const {
        if (!frame) return nullptr;
        for (const Label& l : last)
            if (l.frame == frame) return &l.drawnFrom;
        return nullptr;
    }
};

// ---- The headset side: the newest image of each eye ---------------------------------------------

// The pair to show: the newest image of each eye, from different game frames. `seqLeft`/`seqRight` are
// the images' capture sequence numbers (0: none yet); a pair is new when its newer image is newer than
// the shown pair's id. Its id is the newer of the two (ids only grow).
struct PairPick {
    bool show = false;
    uint64_t id = 0;
    uint64_t skew = 0;  // how far apart the two images are (1 at a steady alternation)
};

inline PairPick NewestPair(uint64_t seqLeft, uint64_t seqRight, uint64_t shownId) {
    PairPick p;
    if (!seqLeft || !seqRight) return p;
    p.id = seqLeft > seqRight ? seqLeft : seqRight;
    p.skew = seqLeft > seqRight ? seqLeft - seqRight : seqRight - seqLeft;
    p.show = p.id > shownId;
    return p;
}

// ---- Pacing, logged once a second --------------------------------------------------------------

struct PaceStats {
    uint64_t presents = 0;
    uint64_t images[2] = {};                 // captured for each eye
    uint64_t dropped[kTagStatusCount] = {};  // presents whose image went to no eye, by tag status
    uint64_t noSlot = 0;                     // tagged, but no free slot (the headset still reading)
    uint64_t pairs = 0;                      // new pairs copied for the headset
    uint64_t layers = 0;                     // projection layers submitted
    uint64_t maxSkew = 0;
    double ageSumMs = 0, ageMaxMs = 0;       // capture (Present) to the headset frame that first shows it
    uint64_t ageCount = 0;

    void AddAge(double ms) {
        ageSumMs += ms;
        if (ms > ageMaxMs) ageMaxMs = ms;
        ++ageCount;
    }
    double AgeAvgMs() const { return ageCount ? ageSumMs / static_cast<double>(ageCount) : 0.0; }
    uint64_t Mismatches() const {
        return dropped[static_cast<int>(TagStatus::Mixed)] + dropped[static_cast<int>(TagStatus::GameKept)];
    }
};

}  // namespace rv::stereo::aer
