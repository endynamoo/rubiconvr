#pragma once

// The game bridge's view of the game's sound engine (docs/GAME-SOUNDS.md): Audiokinetic's Wwise, linked into
// armoredcore6.exe, whose public functions the exe exports by name. Data only, nothing is called and nothing written.
// All [static], read from the plain first .text of 1.9.0.0 (+0x2CF67D0, +0x2D405D0, +0x2D40D20, +0x2D40D90, +0x2D42F10,
// +0x2CEB27D) until the watch has seen it live:
//
//   the counter    [exe +0x4FD62E8] (exported: AK::SoundEngine::g_PlayingID): how many sounds were started so far. Every
//                  start takes the next number, its playing id
//   what plays     [exe +0x4FD62B8] -> +0x00 the buckets, +0x08 how many; in bucket (id % how many) the items, one to the next
//                  by +0x70: +0x34 the event, +0x38 the game object it was started on, +0x54 its playing id. An item goes when
//                  its sound has ended
//   the objects    [exe +0x4FD6330] -> +0x28 the buckets, +0x30 how many; a node: +0x00 next, +0x08 the object's id,
//                  +0x10 the object: +0x38 its parts (+0x40 how many), the first of them its places (+0x20)
//   the events     [exe +0x4FD6310] -> +0xE8 the buckets, +0xF0 how many; a node: +0x08 next, +0x10 the event's id
//
// Sounds start and end on the game's threads under locks of its own that we do not take: so a walk may meet a node that is just
// going. Every step is a guarded read, every node's id has to fall into the bucket it was found in, and a walk is short: what
// does not hold is "not found", asked again a moment later. sound_watch_selftest walks it on a fake memory.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"

namespace rv::bridge::snd {

namespace at {
inline constexpr uint32_t kPlayBuckets = 0x00, kPlayCount = 0x08;
inline constexpr uint32_t kItemEvent = 0x34, kItemObject = 0x38, kItemId = 0x54, kItemNext = 0x70, kItemBytes = 0x78;
inline constexpr uint32_t kObjectBuckets = 0x28, kObjectCount = 0x30;
inline constexpr uint32_t kNodeNext = 0x00, kNodeId = 0x08, kNodeObject = 0x10;
inline constexpr uint32_t kParts = 0x38, kPartCount = 0x40, kPlaces = 0x20;
inline constexpr uint32_t kEventBuckets = 0xC0 + 0x28, kEventCount = 0xC0 + 0x30;
inline constexpr uint32_t kEventNext = 0x08, kEventId = 0x10;
}  // namespace at

inline constexpr uint32_t kMostBuckets = 1u << 20;
inline constexpr int kMostInBucket = 256;

struct Playing {
    uint32_t id = 0;      // the playing id
    uint32_t event = 0;   // what was asked for: the number of the event's name
    uint64_t object = 0;  // on what
};

// Wwise's AkTransform: where an object is and which way it looks. The game's world, metres.
struct Spot {
    float front[3] = {}, top[3] = {}, pos[3] = {};
    bool Sane() const {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(front[i]) || !std::isfinite(top[i]) || !std::isfinite(pos[i]) || std::fabs(pos[i]) > 1e6f) return false;
        return true;
    }
};
static_assert(sizeof(Spot) == 36);

namespace detail {
struct Buckets {
    uint64_t at = 0;
    uint32_t count = 0;
};
// The table at `owner`: false when it is not there or makes no sense.
inline bool ReadBuckets(Memory& m, uint64_t owner, uint32_t buckets, uint32_t count, Buckets* out) {
    return PlausiblePointer(owner) && m.Read(static_cast<uintptr_t>(owner + buckets), &out->at) && PlausiblePointer(out->at) &&
           m.Read(static_cast<uintptr_t>(owner + count), &out->count) && out->count > 0 && out->count <= kMostBuckets;
}
inline uint64_t Owner(Memory& m, const AddressTable& t, Addr a) {
    const uintptr_t slot = t.Get(a);
    uint64_t p = 0;
    return slot && m.Read(slot, &p) && PlausiblePointer(p) ? p : 0;
}
}  // namespace detail

// How many sounds the game has started so far. False: not read.
inline bool Started(Memory& m, const AddressTable& t, uint32_t* count) {
    const uintptr_t at = t.Get(Addr::SoundCounter);
    return at && m.Read(at, count);
}

// The sound with this playing id, while it plays. False: not there (not yet, or it has ended).
inline bool Find(Memory& m, const AddressTable& t, uint32_t playingId, Playing* out) {
    detail::Buckets b;
    if (!playingId || !detail::ReadBuckets(m, detail::Owner(m, t, Addr::SoundPlaying), at::kPlayBuckets, at::kPlayCount, &b)) return false;
    const uint32_t bucket = playingId % b.count;
    uint64_t item = 0;
    if (!m.Read(static_cast<uintptr_t>(b.at + bucket * 8ull), &item)) return false;
    for (int i = 0; i < kMostInBucket && PlausiblePointer(item); ++i) {
        uint8_t d[at::kItemBytes];
        if (!m.ReadBytes(static_cast<uintptr_t>(item), d, sizeof(d))) return false;
        Playing p;
        std::memcpy(&p.id, d + at::kItemId, 4);
        std::memcpy(&p.event, d + at::kItemEvent, 4);
        std::memcpy(&p.object, d + at::kItemObject, 8);
        if (p.id % b.count != bucket) return false;  // freed under us, or not what we take it for
        if (p.id == playingId) {
            *out = p;
            return p.event != 0;
        }
        std::memcpy(&item, d + at::kItemNext, 8);
    }
    return false;
}

// The object with this id: true while the game has it registered. `spot` (may be null): where it is; `placed` false when it was
// never given a place.
inline bool FindObject(Memory& m, const AddressTable& t, uint64_t object, Spot* spot, bool* placed) {
    if (placed) *placed = false;
    detail::Buckets b;
    if (!detail::ReadBuckets(m, detail::Owner(m, t, Addr::SoundObjects), at::kObjectBuckets, at::kObjectCount, &b)) return false;
    // The game divides the id's low half only (+0x2D42F1E).
    const uint32_t bucket = static_cast<uint32_t>(object) % b.count;
    uint64_t node = 0;
    if (!m.Read(static_cast<uintptr_t>(b.at + bucket * 8ull), &node)) return false;
    for (int i = 0; i < kMostInBucket && PlausiblePointer(node); ++i) {
        uint64_t n[3];
        static_assert(at::kNodeNext == 0 && at::kNodeId == 8 && at::kNodeObject == 16);
        if (!m.ReadBytes(static_cast<uintptr_t>(node), n, sizeof(n)) || static_cast<uint32_t>(n[1]) % b.count != bucket) return false;
        if (n[1] == object) {
            uint32_t parts = 0;
            uint64_t list = 0, first = 0, places = 0;
            if (!PlausiblePointer(n[2])) return false;
            if (spot && m.Read(static_cast<uintptr_t>(n[2] + at::kPartCount), &parts) && parts > 0 &&
                m.Read(static_cast<uintptr_t>(n[2] + at::kParts), &list) && PlausiblePointer(list) &&
                m.Read(static_cast<uintptr_t>(list), &first) && PlausiblePointer(first) &&
                m.Read(static_cast<uintptr_t>(first + at::kPlaces), &places) && places && m.Read(static_cast<uintptr_t>(places), spot) &&
                spot->Sane() && placed)
                *placed = true;
            return true;
        }
        node = n[0];
    }
    return false;
}

// Whether the game has this event in memory now: one it cannot play is never asked for.
inline bool HasEvent(Memory& m, const AddressTable& t, uint32_t event) {
    detail::Buckets b;
    if (!event || !detail::ReadBuckets(m, detail::Owner(m, t, Addr::SoundEvents), at::kEventBuckets, at::kEventCount, &b)) return false;
    const uint32_t bucket = event % b.count;
    uint64_t node = 0;
    if (!m.Read(static_cast<uintptr_t>(b.at + bucket * 8ull), &node)) return false;
    for (int i = 0; i < kMostInBucket && PlausiblePointer(node); ++i) {
        uint32_t id = 0;
        if (!m.Read(static_cast<uintptr_t>(node + at::kEventId), &id) || id % b.count != bucket) return false;
        if (id == event) return true;
        if (!m.Read(static_cast<uintptr_t>(node + at::kEventNext), &node)) return false;
    }
    return false;
}

}  // namespace rv::bridge::snd
