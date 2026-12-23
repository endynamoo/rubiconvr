#pragma once
// Whether a character is alive (docs/DIRECTOR.md, docs/BLADE.md "The hits"): its AP and the most it can have, from its data
// module, and the game's own "it is to die" bit. Read-only, and only over a module that points back at the character.
// [static, 1.9.0.0]; the AP was read live for the blade's hits. Pure: director_selftest.
#include <atomic>
#include <cstdint>

#include "bridge/Memory.h"
#include "bridge/TargetObjects.h"

namespace rv::bridge {

struct Life {
    bool ok = false;
    int32_t ap = 0, most = 0;
    bool dying = false;
    bool Down() const { return ok && (ap <= 0 || dying); }
};

inline Life ReadLife(Memory& m, uint64_t chr) {
    Life l;
    uint64_t modules = 0, data = 0, back = 0;
    uint8_t dying = 0;
    if (!PlausiblePointer(chr) || !m.Read(static_cast<uintptr_t>(chr + layout::kChrModules), &modules) || !PlausiblePointer(modules) ||
        !m.Read(static_cast<uintptr_t>(modules + layout::kModuleData), &data) || !PlausiblePointer(data) ||
        !m.Read(static_cast<uintptr_t>(data + layout::kModuleChr), &back) || back != chr ||
        !m.Read(static_cast<uintptr_t>(data + layout::kDataAp), &l.ap) || !m.Read(static_cast<uintptr_t>(data + layout::kDataApMax), &l.most) ||
        !m.Read(static_cast<uintptr_t>(chr + layout::kChrDying), &dying))
        return l;
    l.dying = (dying & 1) != 0;
    l.ok = l.most > 0 && l.most < 100000000 && l.ap <= l.most && l.ap >= -100000000;
    return l;
}

// The player's: down only when it was seen alive before (a sortie's AC has no AP yet while it loads), and at two looks.
class LifeWatch {
public:
    // -1 not known, 0 alive, 1 down.
    int Look(uint64_t player, const Life& l) {
        if (player != player_) {
            player_ = player;
            alive_ = false;
            down_ = 0;
        }
        if (!l.ok) return -1;
        if (!l.Down()) {
            alive_ = true;
            down_ = 0;
            return 0;
        }
        if (!alive_) return -1;
        if (down_ < 2) ++down_;
        return down_ >= 2 ? 1 : 0;
    }

private:
    uint64_t player_ = 0;
    bool alive_ = false;
    int down_ = 0;
};

// The player's AC is destroyed: set by the AC eyes' thread every tick (body/AcEyes.cpp), for whoever asks whether this is still play. The menu
// that comes then stands over the running game (run84: its up and down were the wrong way round, turned to where the view looked).
inline std::atomic<bool> g_playerDown{false};

}  // namespace rv::bridge
