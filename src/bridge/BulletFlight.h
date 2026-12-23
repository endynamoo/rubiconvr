#pragma once

// The game bridge's view of a bullet that is flying (docs/AIM-ASSIST.md 7): who fired it, where it is, how fast it goes and which way, and the one
// thing written into it, the direction of its speed. Everything here was read from the exe on disk (1.9.0.0) and is [static] but for the place, the
// handle and the speed's length, which were seen live (docs/SHOT-AIM.md 3):
//   - the bullet's frame (+0x690D80): age += dt; the last speed = the speed; the last place = the place; the flying state's step (+0x680B00), which
//     turns the speed when the bullet homes (+0x68BFE0) and pulls and brakes it (+0x6935D0); place += speed * dt (+0x6A0E60), and the bullet's
//     model is turned along its speed. The hits are then looked for around that place (+0x6929E0). So the speed is the whole flight.
//   - the game's own turn of a flying bullet toward a point (+0x68ABF0) writes the same speed, and nothing else that the next frame does not make anew.
//   - a bullet's place in the pool gets a new handle the moment the bullet ends (+0x687600): an old handle never fits again.
// Nothing is written but by compare-and-swap against the speed just read, right after the class and the handle. Pure: bullet_steer_selftest.

#include <cmath>
#include <cstdint>
#include <cstring>

#include "bridge/AimObjects.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kMgrFlying = 0x08;           // CSBulletManager: -> the newest live bullet
inline constexpr uint32_t kBulletStart = 0x10;         // where it was made
inline constexpr uint32_t kBulletOwn = 0x60;           // the speed the weapon gave it, and ...
inline constexpr uint32_t kBulletCarried = 0x70;       // ... what it took along from the shooter: together the first of the next
inline constexpr uint32_t kBulletSpeed = 0x80;         // metres a second, 16 bytes, 16-aligned
inline constexpr uint32_t kBulletSlowed = 0xF0;        // -> something that blends its speed with another one: such a bullet is left alone
inline constexpr uint32_t kBulletStates = 0x110;       // -> its states in turn: 1 waits, 2 flies, 3 a drone, 4 bursts, 5 is over
inline constexpr uint32_t kBulletNext = 0x128;         // -> the next live bullet
inline constexpr uint32_t kBulletState = 0x194;        // which of them now
inline constexpr uint32_t kBulletAge = 0x1A0;          // seconds, one frame's more each frame
inline constexpr uint32_t kBulletFlags = 0x22C;        // bit 0: begun, and not over
inline constexpr size_t kBulletHead = 0x230;           // all of the above in one look
inline constexpr uint32_t kBulletFlyRow = 0x2F8;       // -> the flying state's parameter row (shared: read only)
inline constexpr uint32_t kBulletOwner = 0xCE0;        // the shooter's handle (8 bytes)
inline constexpr uint32_t kRowHoming = 0x92;           // int16, degrees a second: how fast the bullet homes by itself
inline constexpr uint32_t kStateFlies = 2;
}  // namespace layout

struct FlyingBullet {
    uint64_t address = 0, handle = 0;
    float start[3] = {}, place[3] = {}, speed[4] = {};  // the fourth word goes back as it was
    float own[3] = {}, carried[3] = {};                 // what the gun gave it, and what it took along of the shooter's speed
    float age = 0;
    bool flies = false;    // begun, not over, in its flying state, and nothing else slows it
};

class LiveBullets {
public:
    static LiveBullets Find(Memory& m, const AddressTable& t) {
        LiveBullets b;
        uint64_t mgr = 0;
        const uintptr_t at = t.Get(Addr::BulletManager);
        b.vt_ = t.Get(Addr::BulletInsVtable);
        if (!at || !b.vt_ || !m.Read(at, &mgr) || !PlausiblePointer(mgr) || !m.Read(static_cast<uintptr_t>(mgr + layout::kMgrBullets), &b.pool_) ||
            !PlausiblePointer(b.pool_))
            return {};
        b.m_ = &m;
        b.mgr_ = mgr;
        return b;
    }
    bool ok() const { return m_ != nullptr; }
    uint64_t Pool() const { return pool_; }

    // Calls each(place in the pool, address, handle) for the live bullets, the newest first. A bullet outside the pool (the game makes more when it is full) is
    // passed over. How many there were; -1: the list is not as read from the exe (or the game was changing it).
    template <class F>
    int Walk(F&& each) const {
        uint64_t at = 0;
        if (!m_ || !m_->Read(static_cast<uintptr_t>(mgr_ + layout::kMgrFlying), &at)) return -1;
        int n = 0;
        for (; at; ++n) {
            uint8_t b[layout::kBulletNext + 8];
            uint64_t vt = 0, handle = 0;
            if (n > static_cast<int>(2 * layout::kPoolCount) || !PlausiblePointer(at) || !m_->ReadBytes(static_cast<uintptr_t>(at), b, sizeof(b))) return -1;
            std::memcpy(&vt, b, 8);
            std::memcpy(&handle, b + layout::kInsHandle, 8);
            if (vt != vt_) return -1;
            const uint32_t i = static_cast<uint32_t>(handle) & 0x3FFFu;
            if (InPool(at, i)) each(i, at, handle);
            std::memcpy(&at, b + layout::kBulletNext, 8);
        }
        return n;
    }
    // One bullet now. False: it is over, its place has another one, or it cannot be read.
    bool Read(uint64_t address, uint64_t handle, FlyingBullet* out) const {
        uint8_t b[layout::kBulletHead];
        if (!m_ || !InPool(address, static_cast<uint32_t>(handle) & 0x3FFFu) || !m_->ReadBytes(static_cast<uintptr_t>(address), b, sizeof(b))) return false;
        const auto get = [&](uint32_t off, void* to, size_t n) { std::memcpy(to, b + off, n); };
        uint64_t vt = 0, h = 0, states = 0, slowed = 0;
        uint32_t which = 0;
        get(0, &vt, 8);
        get(layout::kInsHandle, &h, 8);
        if (vt != vt_ || h != handle) return false;
        FlyingBullet f;
        f.address = address;
        f.handle = handle;
        get(layout::kBulletStart, f.start, 12);
        get(layout::kBulletPos, f.place, 12);
        get(layout::kBulletSpeed, f.speed, 16);
        get(layout::kBulletOwn, f.own, 12);
        get(layout::kBulletCarried, f.carried, 12);
        get(layout::kBulletAge, &f.age, 4);
        get(layout::kBulletStates, &states, 8);
        get(layout::kBulletState, &which, 4);
        get(layout::kBulletSlowed, &slowed, 8);
        uint32_t state = 0;
        f.flies = (b[layout::kBulletFlags] & 1) && !slowed && which < 6 && m_->Read(static_cast<uintptr_t>(states + which * 4ull), &state) && state == layout::kStateFlies;
        for (const float v : {f.own[0], f.own[1], f.own[2], f.start[0], f.start[1], f.start[2], f.place[0], f.place[1], f.place[2], f.speed[0], f.speed[1], f.speed[2], f.speed[3], f.age})
            if (!std::isfinite(v)) return false;
        *out = f;
        return true;
    }
    // Who fired it, and out of which weapon slot.
    bool Shooter(const FlyingBullet& b, uint64_t* owner, int* slot) const {
        uint8_t s = 0xFF;
        if (!m_ || !m_->Read(static_cast<uintptr_t>(b.address + layout::kBulletOwner), owner) || !m_->Read(static_cast<uintptr_t>(b.address + layout::kBulletSlot), &s)) return false;
        *slot = s;
        return true;
    }
    // How fast it homes by itself, degrees a second; false: not read.
    bool Homing(const FlyingBullet& b, int* degPerSec) const {
        uint64_t row = 0;
        int16_t v = 0;
        if (!m_ || !m_->Read(static_cast<uintptr_t>(b.address + layout::kBulletFlyRow), &row) || !PlausibleRow(row) || !m_->Read(static_cast<uintptr_t>(row + layout::kRowHoming), &v)) return false;
        *degPerSec = v;
        return true;
    }

    enum class Turn { Done, Moved, Gone, Refused };
    // Its speed's direction: `to` in place of `b.speed`, both as they lie there. The class and the handle once more, then two swaps of eight bytes that only take
    // when nobody has written since `b` was read. Moved: the game was at it, look again. The length must stay the length.
    Turn Steer(const FlyingBullet& b, const float to[3]) const {
        uint64_t vt = 0, h = 0;
        float was = 0, now = 0;
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(to[i])) return Turn::Refused;
            was += b.speed[i] * b.speed[i];
            now += to[i] * to[i];
        }
        if (!m_ || !(was > 1) || !(std::fabs(std::sqrt(now / was) - 1) < 0.01f) || !InPool(b.address, static_cast<uint32_t>(b.handle) & 0x3FFFu)) return Turn::Refused;
        if (!m_->Read(static_cast<uintptr_t>(b.address), &vt) || vt != vt_ || !m_->Read(static_cast<uintptr_t>(b.address + layout::kInsHandle), &h) || h != b.handle) return Turn::Gone;
        const float next[4] = {to[0], to[1], to[2], b.speed[3]};
        uint64_t old[2], put[2], seen = 0;
        std::memcpy(old, b.speed, 16);
        std::memcpy(put, next, 16);
        const auto at = static_cast<uintptr_t>(b.address + layout::kBulletSpeed);
        for (int i = 0; i < 2; ++i) {
            if (old[i] == put[i]) continue;
            if (!m_->Swap64(at + i * 8ull, old[i], put[i], &seen)) return Turn::Refused;
            if (seen != old[i]) return Turn::Moved;
        }
        return Turn::Done;
    }

private:
    bool InPool(uint64_t at, uint32_t i) const { return i < layout::kPoolCount && at == pool_ + static_cast<uint64_t>(i) * layout::kBulletSize; }
    Memory* m_ = nullptr;
    uint64_t mgr_ = 0, pool_ = 0, vt_ = 0;
};

}  // namespace rv::bridge
