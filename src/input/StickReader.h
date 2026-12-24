#pragma once

// The flight sticks, pedals and throttles on this PC, through Windows' DirectInput (docs/GAMEPAD.md). The mod reads them for the game, and the launcher to
// show and set what each does (input/StickMap.h). A device of our own, beside whatever the game has open: nothing of the game's is touched.
//
// Xbox pads are left out: those come through XInput (input/RealPad.h). One thread at a time.

#include <memory>
#include <string>
#include <vector>

#include "input/StickMap.h"

namespace rv::sticks {

class Reader {
public:
    Reader();
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    // Looks for the devices again if any was plugged in or out since the last call. True: they are others now. Quick when nothing changed; else some
    // tens of milliseconds. Every second or so is enough.
    bool Look();
    std::vector<Device> Devices() const;
    // All of them as they are now. One that does not answer (unplugged) is at rest until Look() finds out.
    const std::vector<Live>& Read();

private:
    struct Parts;
    std::unique_ptr<Parts> parts_;
};

}  // namespace rv::sticks
