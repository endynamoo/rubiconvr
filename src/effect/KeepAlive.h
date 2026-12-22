#pragma once
// Way A of docs/SWORD-EFFECT.md: one of the game's own effects kept from ageing, with checked data writes. Pure over the bridge's
// memory: sword_effect_selftest.
//
// An effect is freed on the game's threads at any time, and another may be made at the same place. So it is known by six things, all
// read again before every write (Same):
//   - it is still in the manager's own list (the caller walked it this frame)
//   - its class table and its id are the ones it was caught with
//   - its notifier is the same one and points back at it
//   - its handle still names the same instance of the effect library. The library itself sets that to 0 when it frees the instance
//     (+0x2B501B0 is the game's own question "does it live?") [static]
//   - it is playing: not at state 2 (ending), its kill bit not set
//   - it hangs on the player's AC
// Any doubt: nothing is written any more, and it ends by itself as the game wants. The numbers held go on from where they were held, so
// letting go needs no write.
//
// Only 4-byte numbers are written, never anything that is or could be half of a pointer. Which numbers: those that were seconds going up or
// down in every life of this effect seen before (Lesson), or those named in the file (`keep library+0x34`).

#include <cstdint>
#include <cstring>

#include "bridge/SfxObjects.h"
#include "effect/EffectMath.h"

namespace rv::effect::keep {

namespace sfx = bridge::sfx;

inline constexpr uint32_t kFlagStop = 1, kFlagKill = 2;  // of the effect's flags [static]: the library's instance is told to end; is gone
// The library's own objects [static]: an instance's first node; a node's parent, next beside it and first below it.
inline constexpr uint32_t kLibraryNode = 0x70, kNodeParent = 0x20, kNodeNext = 0x28, kNodeChild = 0x30;

// Where a part of an effect is now. 0: it has none, or what is there does not name its parent.
inline uint64_t PlaceOf(bridge::Memory& m, Part part, uint64_t effect, uint64_t library) {
    if (part == Part::Effect) return effect;
    if (part == Part::Library) return library;
    auto step = [&](uint64_t from, uint32_t at, uint64_t parent) -> uint64_t {
        uint64_t to = 0, up = 0;
        if (!from || !m.Read(static_cast<uintptr_t>(from + at), &to) || !bridge::PlausiblePointer(to)) return 0;
        return m.Read(static_cast<uintptr_t>(to + kNodeParent), &up) && up == parent ? to : 0;
    };
    uint64_t root = 0;
    if (!library || !m.Read(static_cast<uintptr_t>(library + kLibraryNode), &root) || !bridge::PlausiblePointer(root)) return 0;
    if (part == Part::Node) return root;
    const uint64_t child = step(root, kNodeChild, root);
    if (part == Part::Child) return child;
    return part == Part::Second ? step(child, kNodeNext, root) : step(child, kNodeChild, child);
}

struct Identity {
    uint64_t address = 0, notifier = 0, library = 0;
    uint32_t vtable = 0;
    int id = 0;
};
inline Identity Of(const sfx::Sfx& s) { return {s.address, s.notifier, s.library, s.vtable, s.id}; }

enum class Doubt : uint8_t { None, NotListed, Gone, Another, LibraryGone, Ending, NotThePlayers, Refused };
inline const char* DoubtText(Doubt d) {
    static constexpr const char* kText[] = {"none", "it left the game's list", "it could not be read", "another effect is there now", "the effect library let it go",
                                            "the game ended it", "it does not hang on the AC any more", "the bridge refused the write"};
    return kText[static_cast<int>(d)];
}

// Is what is there now still the one that was caught? `listed`: this frame's walk of the list met it.
inline Doubt Same(bridge::Memory& m, const bridge::AddressTable& t, const Identity& i, const sfx::Player& player, bool listed, sfx::Sfx* now = nullptr) {
    if (!listed) return Doubt::NotListed;
    sfx::Sfx s;
    if (!sfx::Read(m, t, i.address, &s)) return Doubt::Gone;
    if (s.vtable != i.vtable || s.id != i.id || s.notifier != i.notifier) return Doubt::Another;
    if (!s.library) return Doubt::LibraryGone;
    if (s.library != i.library) return Doubt::Another;
    if (s.state >= sfx::kEnding || (s.flags & kFlagKill)) return Doubt::Ending;
    if (!sfx::HangsOn(s, player)) return Doubt::NotThePlayers;
    if (now) *now = s;
    return Doubt::None;
}

// Whether 4 bytes at `off` may be written at all: not in what is known to be pointers or counts, and not half of what is a pointer now.
inline bool MayWrite(bridge::Memory& m, Part part, uint64_t base, uint32_t off) {
    if (!base || (off & 3) || off + 4 > PartBytes(part)) return false;
    if (part == Part::Effect && (off < 0x14 || (off >= 0x38 && off < 0x58) || off == 0x70 || (off >= 0x78 && off < 0xB0))) return false;
    if (part != Part::Effect && off < 8) return false;  // its class table
    uint64_t whole = 0;
    uint8_t there = 0;
    if (!m.Read(static_cast<uintptr_t>(base + (off & ~7u)), &whole)) return false;
    if (!bridge::PlausiblePointer(whole)) return true;
    // 0.5 with a zero after it reads as an address under 4 GB: that is one only when something is there.
    return !(whole >> 32) && !m.Read(static_cast<uintptr_t>(whole), &there);
}

// What the lives of one effect taught: the numbers that were a clock or a countdown in every one.
struct Lesson {
    int lives = 0;
    Keep keep[kMostKeep];
    int n = 0;
    void Life(const Keep* seen, int count) {
        if (!lives++) {
            for (n = 0; n < count && n < kMostKeep; ++n) keep[n] = seen[n];
            return;
        }
        int left = 0;
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < count; ++k)
                if (seen[k].part == keep[i].part && seen[k].off == keep[i].off) {
                    keep[left++] = keep[i];
                    break;
                }
        n = left;
    }
};

class Holder {
public:
    bool Holding() const { return held_; }
    const Identity& Who() const { return who_; }
    int Count() const { return n_; }
    int Writes() const { return writes_; }
    int Stops() const { return stops_; }  // how often the game told it to end while it was held

    // From now on its numbers stay as they are (or as the file has them). False: nothing to hold, or a doubt.
    bool Take(bridge::Memory& m, const bridge::AddressTable& t, const sfx::Player& player, uint64_t address, const Keep* keep, int count, bool listed) {
        *this = Holder{};
        sfx::Sfx s;
        if (!sfx::Read(m, t, address, &s)) return false;
        who_ = Of(s);
        if (Same(m, t, who_, player, listed) != Doubt::None) return false;
        for (int i = 0; i < count && n_ < kMostKeep; ++i) {
            Number f{keep[i].part, keep[i].off, 0};
            const uint64_t base = PlaceOf(m, f.part, who_.address, who_.library);
            if (!MayWrite(m, f.part, base, f.off)) continue;
            if (keep[i].given) std::memcpy(&f.bits, &keep[i].value, 4);
            else if (!m.Read(static_cast<uintptr_t>(base + f.off), &f.bits)) continue;
            number_[n_++] = f;
        }
        return held_ = n_ > 0;
    }
    // Once a frame. Anything but None: let go, and nothing is written after the doubt.
    Doubt Step(bridge::Memory& m, const bridge::AddressTable& t, const sfx::Player& player, bool listed) {
        if (!held_) return Doubt::Gone;
        sfx::Sfx s;
        Doubt d = Same(m, t, who_, player, listed, &s);
        for (int i = 0; d == Doubt::None && i < n_; ++i) {
            const uint64_t base = PlaceOf(m, number_[i].part, who_.address, who_.library);
            if (MayWrite(m, number_[i].part, base, number_[i].off) && m.WriteBytes(static_cast<uintptr_t>(base + number_[i].off), &number_[i].bits, 4)) ++writes_;
            else d = Doubt::Refused;
        }
        if (d == Doubt::None && (s.flags & kFlagStop)) {
            // Told to end, and still playing: taken back, only if nothing else in there changed in between.
            ++stops_;
            uint32_t seen = 0;
            m.Swap32(static_cast<uintptr_t>(who_.address + sfx::at::kFlags), s.flags, s.flags & ~kFlagStop, &seen);
        }
        if (d != Doubt::None) held_ = false;
        return d;
    }
    void LetGo() { held_ = false; }

private:
    struct Number {
        Part part;
        uint32_t off;
        uint32_t bits;
    };
    Identity who_;
    Number number_[kMostKeep] = {};
    int n_ = 0, writes_ = 0, stops_ = 0;
    bool held_ = false;
};

}  // namespace rv::effect::keep
