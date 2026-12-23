#pragma once

// The VRIK body's answer for one game frame (body/VrikFrame.h solves it, body/Vrik.cpp publishes it): every
// bone's transform with the player's arms and chest in it, beside the game's own pose it was solved from.
// Where it is written is somebody else's business: Vrik.cpp puts it into the pose's arrays, and the draw data's
// writer can take the same answer (vrik::LatestSolution in body/Vrik.h). Pure, trivially copyable, but to be copied with
// CopySolution and handed over in a SolutionBox: both take the skeleton's own bones and leave the empty room behind them.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "body/BodyPose.h"
#include "body/PerBone.h"

namespace rv::vrik {

inline constexpr int kMostBones = body::kMostAcBones;

enum : uint8_t {
    kMovedModel = 1,  // the bone's model-space transform is not the game's
    kMovedLocal = 2,  // ... and its place in its parent is not either (the rest are carried by their parents)
};

struct Solution {
    uint64_t frame = 0;       // the present count at the camera write the solve belongs to (vrik::Kick's)
    uint64_t poseFrame = 0;   // the one its game pose was read in: `frame`, or an earlier one when this look was torn
    uint64_t tickMs = 0;      // GetTickCount64 at the solve
    uint32_t count = 0;       // solves so far
    uint32_t layout = 0;      // acEyes::LayoutGeneration of the skeleton the bone numbers belong to
    int32_t bones = 0;        // the skeleton's bone count; 0: nothing is posed now (the game's pose stands)
    float fade[2] = {};       // how far each arm is the player's (0 left, 1 right; 0..1), already in `solved`
    // The AC's own matrix as the solve read it (the physics module's): world = acPos + acTurn * model. `placed` false:
    // not read this once, or a test pose.
    bool placed = false;
    camwrite::V3 acPos;
    stereo::Quat acTurn;
    // A weapon that is stowed, or on its way (carry/CarryPose.h), by arm slot. Its mesh hangs on its arm somewhere below the
    // elbow, and not always on the weapon bone: the right gun goes with the hand, the left sword with the wrist [live, run62
    // and run63's palettes]. So this says where that hand and that wrist would be if they still carried it there; the bones
    // in `solved` are the real hand's (and the weapon bone, which is in its holster). carry/CarryPalette.h reads it.
    uint8_t away[2] = {};
    int32_t handBone[2] = {-1, -1}, wristBone[2] = {-1, -1}, weaponBone[2] = {-1, -1};
    body::Qs awayHand[2], awayWrist[2];

    // By bone number, the first `bones` of each; what is behind them means nothing.
    uint8_t moved[kMostBones] = {};  // kMovedModel | kMovedLocal
    uint8_t below[kMostBones] = {};  // while a weapon is away: 1 and 2 the left arm's bones below the elbow (2: at or under the Hand), 3 and 4 the right's
    body::Qs game[kMostBones];       // the game's own pose, model space
    body::Qs solved[kMostBones];     // with the arms and the chest posed, model space (a bone not moved: the game's)
    body::Qs local[kMostBones];      // the same pose, each bone in its parent
};
static_assert(std::is_trivially_copyable_v<Solution> && std::is_standard_layout_v<Solution>);

// The bytes of an answer of `bones` bones that say something: `part(first byte, how many)`, in words of four.
template <class Part>
void EachPart(int bones, Part&& part) {
    const size_t n = static_cast<size_t>(std::clamp(bones, 0, kMostBones));
    part(size_t{0}, offsetof(Solution, moved));
    if (!n) return;
    const size_t flags = (n + 3) / 4 * 4;
    part(offsetof(Solution, moved), flags);
    part(offsetof(Solution, below), flags);
    for (const size_t at : {offsetof(Solution, game), offsetof(Solution, solved), offsetof(Solution, local)}) part(at, n * sizeof(body::Qs));
}
static_assert(offsetof(Solution, moved) % 4 == 0 && kMostBones % 4 == 0 && sizeof(body::Qs) % 4 == 0 && alignof(Solution) >= 4);

inline void CopySolution(const Solution& from, Solution* to) {
    if (&from == to) return;
    EachPart(from.bones, [&](size_t at, size_t bytes) {
        std::memcpy(reinterpret_cast<uint8_t*>(to) + at, reinterpret_cast<const uint8_t*>(&from) + at, bytes);
    });
}

// The newest answer, for any thread: a sequence lock as stereo::SeqBox (xr/StereoPose.h) is one.
class SolutionBox {
public:
    // One writer only.
    void Write(const Solution& s) {
        const uint32_t seq = seq_.load(std::memory_order_relaxed);
        seq_.store(seq + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        EachPart(s.bones, [&](size_t at, size_t bytes) {
            const uint8_t* from = reinterpret_cast<const uint8_t*>(&s) + at;
            for (size_t i = 0; i < bytes / 4; ++i) {
                uint32_t word;
                std::memcpy(&word, from + i * 4, 4);
                data_[at / 4 + i].store(word, std::memory_order_relaxed);
            }
        });
        seq_.store(seq + 2, std::memory_order_release);
    }

    // Any thread. False when nothing was written yet, or a write kept overlapping (`tries` times): then `out` is half of something.
    bool Read(Solution* out, int tries = 64) const {
        for (int t = 0; t < tries; ++t) {
            const uint32_t seq = seq_.load(std::memory_order_acquire);
            if (seq == 0) return false;
            if (seq & 1u) continue;
            // (A count from the middle of a write is some number: EachPart keeps it within the room, and the look is thrown away below.)
            const int bones = static_cast<int>(data_[offsetof(Solution, bones) / 4].load(std::memory_order_relaxed));
            EachPart(bones, [&](size_t at, size_t bytes) {
                uint8_t* to = reinterpret_cast<uint8_t*>(out) + at;
                for (size_t i = 0; i < bytes / 4; ++i) {
                    const uint32_t word = data_[at / 4 + i].load(std::memory_order_relaxed);
                    std::memcpy(to + i * 4, &word, 4);
                }
            });
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == seq) return true;
        }
        return false;
    }

private:
    std::atomic<uint32_t> seq_{0};
    std::atomic<uint32_t> data_[sizeof(Solution) / 4]{};
};

}  // namespace rv::vrik
