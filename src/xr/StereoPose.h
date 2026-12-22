#pragma once

// The head and eyes for the game's camera (M2/M3): every headset frame the XR thread publishes the
// predicted head pose and both eyes' poses and FOVs (LOCAL space, for the frame's predicted display
// time); the game-side camera code reads the newest whenever it likes. Lock-free both ways: a
// sequence lock over atomic words (no torn reads, no data race, the writer never waits; a reader
// retries only while a write is in progress). Pure: tests/stereo_pose_selftest.cpp.
//
//   rv::stereo::HeadSnapshot s;
//   if (rv::xrstereo::ReadPose(&s) && s.valid) { ... s.eye[0].pose, s.eye[0].fov, s.eyeOffset[0] ... }
//
// The game's camera for eye i: view = ViewMatrix(s.eye[i].pose) (or the game's head camera with
// s.eyeOffset[i] added in its own space), projection = ProjectionReversedZ(s.eye[i].fov, near, far)
// (StereoMath.h). The image it renders goes back with the same frameId (StereoKeying.h).

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "xr/StereoMath.h"

namespace rv::stereo {

struct HeadSnapshot {
    uint64_t frameId = 0;        // the headset frame this was located for (the id an eye image keys on)
    int64_t displayTime = 0;     // XrTime (ns) the poses are predicted for
    int64_t displayPeriod = 0;   // ns between headset frames
    Pose head;                   // VIEW in LOCAL (between the eyes)
    EyeView eye[2];              // 0 left, 1 right, as xrLocateViews gave them
    Vec3 eyeOffset[2];           // each eye in the head's own space (x right): ±IPD/2 on most headsets
    float ipdM = 0;              // the distance between the eyes
    uint32_t eyeWidth = 0, eyeHeight = 0;  // the per-eye render size (recommended x launcher scale)
    uint32_t valid = 0;          // 1: both eyes' poses were valid (tracked) this frame
};

// A sequence lock over a trivially copyable T, stored as relaxed atomic words.
template <class T>
class SeqBox {
    static_assert(std::is_trivially_copyable_v<T>);
    static constexpr size_t kWords = (sizeof(T) + 3) / 4;

public:
    // One writer only.
    void Write(const T& value) {
        uint32_t words[kWords] = {};
        std::memcpy(words, &value, sizeof(T));
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (size_t i = 0; i < kWords; ++i) data_[i].store(words[i], std::memory_order_relaxed);
        seq_.store(s + 2, std::memory_order_release);
    }

    // Any thread. False when nothing was written yet, or a write kept overlapping (`tries` times).
    bool Read(T* out, int tries = 64) const {
        uint32_t words[kWords];
        for (int t = 0; t < tries; ++t) {
            const uint32_t a = seq_.load(std::memory_order_acquire);
            if (a == 0) return false;
            if (a & 1u) continue;
            for (size_t i = 0; i < kWords; ++i) words[i] = data_[i].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == a) {
                std::memcpy(out, words, sizeof(T));
                return true;
            }
        }
        return false;
    }

    uint32_t Writes() const { return seq_.load(std::memory_order_acquire) / 2; }

private:
    std::atomic<uint32_t> seq_{0};
    std::atomic<uint32_t> data_[kWords]{};
};

// The snapshot from two located views and the head (VIEW in LOCAL; headValid false: the eyes'
// midpoint is used).
inline HeadSnapshot MakeSnapshot(uint64_t frameId, int64_t displayTime, int64_t period, const EyeView& left,
                                 const EyeView& right, const Pose& head, bool headValid, bool eyesValid,
                                 EyeSize size) {
    HeadSnapshot s;
    s.frameId = frameId;
    s.displayTime = displayTime;
    s.displayPeriod = period;
    s.eye[0] = left;
    s.eye[1] = right;
    s.head = headValid ? head : MidPose(left.pose, right.pose);
    s.eyeOffset[0] = EyeOffsetInHead(s.head, left.pose);
    s.eyeOffset[1] = EyeOffsetInHead(s.head, right.pose);
    s.ipdM = Ipd(left.pose, right.pose);
    s.eyeWidth = size.width;
    s.eyeHeight = size.height;
    s.valid = eyesValid ? 1u : 0u;
    return s;
}

}  // namespace rv::stereo
