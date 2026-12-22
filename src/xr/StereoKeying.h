#pragma once

// Native stereo's keying (DESIGN.md 5b item 8): every eye image carries the game frame id it was
// rendered for and the view (pose + FOV) it was rendered with. The headset shows the newest frame
// id that has BOTH eyes, and submits for each eye the view that eye's image was rendered with, never
// the newest located pose (the compositor reprojects from the submitted pose to the display's; a
// newer pose with an older image would put the world in the wrong place by the head's motion).
// Pure: tests/stereo_keying_selftest.cpp.
//
// The rule follows Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// docs/NATIVE-STEREO.md B12-C "Present keying" (present_key=frame: an image keyed by the engine's
// frame id, not by the order of presents, so an image never gets the other eye's pose).

#include <cstdint>

#include "xr/StereoMath.h"

namespace rv::stereo {

// One eye image as its source made it.
struct EyeRecord {
    uint64_t frameId = 0;  // 0: empty
    EyeView view;          // the pose and FOV it was rendered with
    int slot = -1;         // the source's own index of the image
};

struct EyePair {
    uint64_t frameId = 0;  // 0: none
    EyeRecord eye[2];
};

// The last `N` images of each eye, in any order they arrive (the two eyes of a frame need not come
// together, and a frame may lose one eye: it is never shown half). Single-threaded: the XR thread's.
template <int N = 4>
class PairBook {
public:
    // Adds (or replaces) eye 0/1's image of `rec.frameId`; the oldest of that eye goes when full.
    // Returns the record that was pushed out (frameId 0: none), so its slot can be freed.
    EyeRecord Add(int eye, const EyeRecord& rec) {
        EyeRecord out;
        if (eye < 0 || eye > 1 || rec.frameId == 0) return out;
        EyeRecord* list = records_[eye];
        int at = -1;
        for (int i = 0; i < N; ++i) {
            if (list[i].frameId == rec.frameId) at = i;
        }
        if (at < 0) {
            for (int i = 0; i < N && at < 0; ++i) {
                if (list[i].frameId == 0) at = i;
            }
        }
        if (at < 0) {
            at = 0;
            for (int i = 1; i < N; ++i) {
                if (list[i].frameId < list[at].frameId) at = i;
            }
        }
        if (list[at].frameId != rec.frameId) out = list[at];
        list[at] = rec;
        return out;
    }

    // The newest frame id newer than `after` with both eyes; false: none (keep showing the last pair).
    bool Newest(uint64_t after, EyePair* out) const {
        uint64_t best = 0;
        int bi[2] = {-1, -1};
        for (int i = 0; i < N; ++i) {
            const uint64_t id = records_[0][i].frameId;
            if (id == 0 || id <= after || id <= best) continue;
            for (int j = 0; j < N; ++j) {
                if (records_[1][j].frameId == id) {
                    best = id;
                    bi[0] = i;
                    bi[1] = j;
                }
            }
        }
        if (!best) return false;
        out->frameId = best;
        out->eye[0] = records_[0][bi[0]];
        out->eye[1] = records_[1][bi[1]];
        return true;
    }

    // Forgets every record up to and including `frameId` (shown, or older than what was shown),
    // calling `drop(record)` for each so its slot is freed.
    template <class Fn>
    void DropUpTo(uint64_t frameId, Fn&& drop) {
        for (auto& list : records_) {
            for (int i = 0; i < N; ++i) {
                if (list[i].frameId != 0 && list[i].frameId <= frameId) {
                    drop(list[i]);
                    list[i] = {};
                }
            }
        }
    }

    void Clear() {
        for (auto& list : records_) {
            for (int i = 0; i < N; ++i) list[i] = {};
        }
    }

private:
    EyeRecord records_[2][N]{};
};

// The view each eye's projection layer submits: the one its image was rendered with. `latest` (the
// newest located view) is ignored on purpose; it is in the signature so the rule is visible and tested.
inline EyeView ViewToSubmit(const EyePair& pair, int eye, const EyeView& latest) {
    (void)latest;
    return pair.eye[eye < 0 ? 0 : (eye > 1 ? 1 : eye)].view;
}

// How many headset frames old the shown pair is (its id against the newest requested): logged as
// the stereo path's latency.
inline uint64_t PairAge(uint64_t newestRequested, uint64_t shown) {
    return newestRequested > shown ? newestRequested - shown : 0;
}

}  // namespace rv::stereo
