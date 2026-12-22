#pragma once
// In play B is the DODGE and X the boost; the owner, 2026-12-22: "I think we're missing a dodge button though. It should be on B.
// It should be a dodge and dash." The game has its quick boost, a burst the way the left stick points, on X and the boost's
// switch on B, so in play the two change places. In a menu both are what they say: B goes back.
//
// A button keeps the meaning it was pressed with until it is let go: the B that closes the pause menu is no dodge.
// One thread (xr/XrInput.cpp). Pure: pad_map_selftest.
#include <cstdint>

#include "input/PadMap.h"

namespace rv::padmap {

class PlayButtons {
public:
    uint16_t Step(uint16_t buttons, bool play) {
        uint16_t out = static_cast<uint16_t>(buttons & ~(kB | kX));
        for (int i = 0; i < 2; ++i) {
            const uint16_t self = i ? kX : kB, other = i ? kB : kX;
            if (!(buttons & self)) as_[i] = 0;
            else if (!as_[i]) as_[i] = play ? other : self;
            out = static_cast<uint16_t>(out | as_[i]);
        }
        return out;
    }
    void Reset() { as_[0] = as_[1] = 0; }

private:
    uint16_t as_[2] = {};  // B, X: what each is while it is down
};

}  // namespace rv::padmap
