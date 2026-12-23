#pragma once

// How the XR thread leaves a running session (docs/EXIT.md): OpenXR lets a session end only once the runtime
// says STOPPING, which xrRequestExitSession asks for; frames go on meanwhile (some runtimes only answer from
// their frame loop). They are empty: no layer, nothing of the game's read. Bounded: after kStoppingMs the
// session is destroyed as it is, which OpenXR allows at any time. Pure: xr_exit_selftest.

#include <cstdint>

namespace rv::xrexit {

enum class Step : int {
    Render,   // as always
    Request,  // xrRequestExitSession, once
    Empty,    // one frame with no layers, then the events again
    Destroy,  // out of the loop: everything the session made is destroyed
};

inline constexpr uint64_t kStoppingMs = 800;

struct Plan {
    bool requested = false;
    bool refused = false;
    uint64_t requestedAt = 0;

    // `running`: between xrBeginSession and xrEndSession (the events were pumped just before).
    Step Next(bool leaving, bool running, uint64_t now) {
        if (!leaving) return Step::Render;
        if (!running || refused) return Step::Destroy;
        if (!requested) {
            requested = true;
            requestedAt = now;
            return Step::Request;
        }
        return now - requestedAt >= kStoppingMs ? Step::Destroy : Step::Empty;
    }
    // xrRequestExitSession failed (the session or the runtime is lost): nothing to wait for.
    void Refused() { refused = true; }
};

}  // namespace rv::xrexit
