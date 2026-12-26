#pragma once
// An enemy blows up (docs/BOOM.md): what whoever saw it says, and the way it gets from their thread to the picture.
//
// Pure, no Windows, D3D or game code: boom_selftest.
#include <atomic>
#include <cmath>
#include <cstdint>

#include "camwrite/CamMath.h"

namespace rv::boom {

using camwrite::V3;

enum class Kind : uint8_t {
    Gun,       // shot dead: the big one, at once
    Cut,       // cut through by the sword: a small one, flat along the cut
    Stab,      // run through: a small one, out of the back and out of the wound
    GivesWay,  // the body of one that was cut or stabbed gives way: the big one
};

inline constexpr float kNoFloor = -1e9f;

struct Blast {
    V3 at;                    // world metres: the middle of its body; Cut and Stab: the wound
    float width = 6;          // the enemy's, metres (an AC is 10 m tall, a small one 5)
    float height = 10;
    float strength = 1;       // 0..1
    V3 way{0, 0, 1};          // the way the blow went (the shot's; a stab's; a cut's: the way the blade's tip went)
    Kind kind = Kind::Gun;
    float floor = kNoFloor;   // the ground's height under it, world Y; kNoFloor: not known, then no ring and no jumping splinters
    V3 speed;                 // m/s: how the enemy went when it died; its fire goes on a little with it
    float after = 0;          // the world's seconds from now until it goes off
};

// From any number of threads to one that reads: nobody waits, and nothing is allocated. When it is full the newest is lost.
// (A ring in which every place counts its own turns: a writer takes a place by moving `put_`, fills it, and says so by its count.)
template <typename T, uint32_t N>
class DropBox {
    static_assert(N >= 2 && (N & (N - 1)) == 0);

public:
    DropBox() {
        for (uint32_t i = 0; i < N; ++i) place_[i].turn.store(i, std::memory_order_relaxed);
    }
    bool Put(const T& v) {
        uint32_t at = put_.load(std::memory_order_relaxed);
        for (;;) {
            Place& p = place_[at % N];
            const int32_t ahead = static_cast<int32_t>(p.turn.load(std::memory_order_acquire) - at);
            if (ahead < 0) return false;  // full
            if (ahead > 0) {
                at = put_.load(std::memory_order_relaxed);
                continue;
            }
            if (put_.compare_exchange_weak(at, at + 1, std::memory_order_relaxed)) {
                p.what = v;
                p.turn.store(at + 1, std::memory_order_release);
                return true;
            }
        }
    }
    // One reader.
    bool Take(T* out) {
        Place& p = place_[got_ % N];
        if (p.turn.load(std::memory_order_acquire) != got_ + 1) return false;
        *out = p.what;
        p.turn.store(got_ + N, std::memory_order_release);
        ++got_;
        return true;
    }

private:
    struct Place {
        std::atomic<uint32_t> turn{0};
        T what{};
    };
    Place place_[N];
    std::atomic<uint32_t> put_{0};
    uint32_t got_ = 0;
};

}  // namespace rv::boom
