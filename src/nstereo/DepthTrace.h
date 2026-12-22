#pragma once

// What the game does with the scene's depth target over a frame (docs/UPSCALE.md "Each eye's depth"), from the
// replay's own records: which textures of the screen's size are bound as depth, by which lists, and the states their
// transitions leave them in. Read-only. Pure (no Windows or D3D code): tests/depth_trace_selftest.cpp.
//
// Why: `steady` can follow the camera's travel only with each eye's depth. A copy of it needs the texture, that
// nothing writes it again after the scene (the HUD's passes bind a depth of the same size: the same one?), and its
// state at the end of the frame, since a wrong state in a barrier can remove the device.

#include <cstdint>
#include <string>
#include <vector>

#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

struct DepthBind {
    uint64_t resource = 0;
    uint32_t list = 0;    // the list's place in the frame, in the order submitted
    uint32_t colours = 0;  // render targets bound with it
};

struct DepthUse {
    uint64_t resource = 0;
    uint32_t binds = 0, firstList = 0, lastList = 0;
    uint32_t transitions = 0;
    bool parts = false;                 // some transitions name one subresource (depth or stencil alone)
    uint32_t firstBefore = 0, lastAfter = 0;  // D3D12_RESOURCE_STATES; meaningful with transitions
};

// One entry for each texture, in the order first bound. `transitions`: the frame's, in the order submitted.
inline std::vector<DepthUse> TraceDepth(const std::vector<DepthBind>& binds, const std::vector<Transition>& transitions) {
    std::vector<DepthUse> out;
    for (const DepthBind& b : binds) {
        if (!b.resource) continue;
        DepthUse* u = nullptr;
        for (DepthUse& x : out)
            if (x.resource == b.resource) u = &x;
        if (!u) {
            out.push_back({});
            u = &out.back();
            u->resource = b.resource;
            u->firstList = u->lastList = b.list;
        }
        ++u->binds;
        if (b.list < u->firstList) u->firstList = b.list;
        if (b.list > u->lastList) u->lastList = b.list;
    }
    for (DepthUse& u : out) {
        for (const Transition& t : transitions) {
            if (t.resource != u.resource) continue;
            if (!u.transitions) u.firstBefore = t.before;
            u.lastAfter = t.after;
            if (t.subresource != 0xFFFFFFFFu) u.parts = true;
            ++u.transitions;
        }
    }
    return out;
}

// Whether two frames tell the same story (the textures may change places, so not by address alone).
inline bool SameStory(const std::vector<DepthUse>& a, const std::vector<DepthUse>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].resource != b[i].resource || a[i].firstBefore != b[i].firstBefore || a[i].lastAfter != b[i].lastAfter ||
            (a[i].transitions == 0) != (b[i].transitions == 0) || a[i].parts != b[i].parts)
            return false;
    return true;
}

}  // namespace rv::nstereo
