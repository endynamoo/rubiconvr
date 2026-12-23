#pragma once

// Room for one value per bone of an AC's skeleton, and how many bones that may be (docs/LEGS.md 1).
//
// An AC in play has the bones of its kind's skeleton and those its parts bring along. The most seen of each: 210 (four legs) and
// 168 (a tank's leg part: 304 less its skeleton's 136) [live, run12 and run90]. No AC has both, so 378 is more than any should
// have; a third on top of that is the limit. One with more is refused, with its number in the log (body/VrikFrame.h WhyNot).
//
// The room costs memory alone: whatever is done with these arrays each frame goes over the skeleton's own bones and no further.
// Pure: legs_selftest.

#include <algorithm>
#include <type_traits>

namespace rv::body {

inline constexpr int kMostAcBones = 512;

// An array whose values are nobody's until they are set: making one, or copying `n` bones of another, never touches the rest.
template <class T>
class PerBone {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    PerBone() {}
    PerBone(const PerBone&) = delete;  // (whoever holds it knows how many: Take)
    PerBone& operator=(const PerBone&) = delete;
    void Take(const PerBone& o, int n) { std::copy_n(o.at_, std::clamp(n, 0, kMostAcBones), at_); }

    template <class I>
    T& operator[](I bone) { return at_[bone]; }
    template <class I>
    const T& operator[](I bone) const { return at_[bone]; }
    operator T*() { return at_; }
    operator const T*() const { return at_; }

private:
    union {
        T at_[kMostAcBones];
    };
};

}  // namespace rv::body
