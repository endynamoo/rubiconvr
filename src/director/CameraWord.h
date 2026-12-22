#pragma once
// Which camera does the game draw: its chase camera, or a scene's? (docs/DIRECTOR.md 3)
// The game keeps four cameras in CSCamera and hands them on within 0.1 ms [live, run53's trace, run68's log]:
//   slot 3   always the chase camera (ChrCam), once each frame while the world runs; not at all while it stands still
//   slot 2   a scene's own camera, written only while there is one
//   slot 1   a copy of slot 3, in a scene of slot 2; and slot 0, the one that is drawn, a copy of slot 1
// While the head camera is ours, ours lands in each slot a microsecond after the game's value. So slot 1 then gets a copy
// of OUR value from slot 3: 1410 of run53's 1427 writes, 16 more the chase camera's own (it was quicker than we were).
// Read as "the game's camera" it is some 27 m from the chase camera for as long as we are at work (run68: the
// director would have ended VR 1.4 s into play). Here a copy of ours out of slot 3 is what it is: the chase camera.
// Pure: director_replay_selftest plays the four slots, ours written into them.
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"
#include "director/DirectorConfig.h"

namespace rv::director {

inline constexpr int kDrawnSlot = 1, kSceneSlot = 2, kChaseSlot = 3;

// After one pass over the cameras. `game`: the last value the game wrote there, as it was before ours.
struct Cameras {
    struct Slot {
        bool have = false, seen = false;  // seen: written in this pass
        camwrite::CamMatrix game;
    } slot[4];
    bool ours = false;            // slot 3 holds a value of ours now, so the game's next write there is seen even if it is
    camwrite::CamMatrix written;  // ... the same as its last: this one
    bool haveRig = false;         // ChrCam's own matrix, if it was read
    camwrite::CamMatrix rig;
};

class CameraWord {
public:
    Tri chase = Tri::Unknown;
    const char* from = "nothing";  // for the log
    float offM = 0, offDeg = 0;    // the drawn camera from what it was nearest to
    camwrite::CamPose drawn;       // the game's own drawn camera (ours, while it is a copy of ours)
    bool haveDrawn = false;

    // True when it says something new.
    bool Note(const Cameras& c, uint64_t nowMs, const Config& words) {
        if (c.slot[kChaseSlot].seen) chaseAt_ = nowMs;
        if (c.slot[kSceneSlot].seen) scene_ = true;
        if (c.ours != ours_) {
            ours_ = c.ours;
            oursAt_ = nowMs;
        }
        if (!c.slot[kDrawnSlot].seen) return false;
        // Slot 2 written since slot 1 was last: a scene's camera is at work, and what slot 1 holds may be a copy of ours out
        // of slot 2. Slot 2's own value is the game's.
        const bool scene = scene_ && c.slot[kSceneSlot].have;
        scene_ = false;
        const Cameras::Slot& now = c.slot[scene ? kSceneSlot : kDrawnSlot];
        if (!now.have) return false;
        drawn = camwrite::FromMatrix(now.game);
        haveDrawn = true;
        chase = Tri::Unknown;
        from = "nothing to compare it with";
        Try(c.haveRig, c.rig, &rig_, words, scene ? "a scene's camera, near the chase camera" : "the chase camera", "not the chase camera");
        Try(c.slot[kChaseSlot].have, c.slot[kChaseSlot].game, &slot_, words, scene ? "a scene's camera, near the chase camera" : "the chase camera",
            "not the chase camera");
        if (!scene) Try(c.ours, c.written, nullptr, words, "the chase camera, ours over it", "not the chase camera");
        if (scene && chase == Tri::No) from = "a scene's camera";
        return true;
    }

    // Since the game last moved its world on. Without ours in slot 3 a camera at rest is written again and again and never
    // seen: nothing is known then, and it says 0.
    uint32_t SilentMs(uint64_t nowMs) const {
        if (!ours_) return 0;
        const uint64_t since = chaseAt_ > oursAt_ ? chaseAt_ : oursAt_;
        return nowMs > since ? static_cast<uint32_t>(nowMs - since < (1u << 30) ? nowMs - since : (1u << 30)) : 0;
    }

private:
    void Try(bool have, const camwrite::CamMatrix& other, SameCam* same, const Config& words, const char* yes, const char* no) {
        if (!have || chase == Tri::Yes || !camwrite::IsLiveCamera(other)) return;
        SameCam once;  // ours: written this very moment, it needs no allowance for the time between
        SameCam& s = same ? *same : once;
        const Tri t = s.Look(drawn, camwrite::FromMatrix(other), words);
        if (chase == Tri::Unknown || t == Tri::Yes || s.offM < offM) {
            offM = s.offM;
            offDeg = s.offDeg;
        }
        chase = t;
        from = t == Tri::Yes ? yes : no;
    }

    uint64_t chaseAt_ = 0, oursAt_ = 0;
    bool ours_ = false, scene_ = false;
    SameCam rig_, slot_;
};

}  // namespace rv::director
