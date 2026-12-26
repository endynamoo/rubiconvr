#pragma once
// A death (wreck/WreckTypes.h) as the explosions it makes: shot dead, the big one at once; by the sword, a small one at the wound and the big
// one when the body gives way. Pure: boom_selftest.
#include "boom/BoomTypes.h"
#include "wreck/WreckTypes.h"

namespace rv::boom {

inline V3 Of(wreck::V3 v) { return {v.x, v.y, v.z}; }

// `after`: the world's seconds until a body that was cut or stabbed gives way; below 0: whoever moves the pieces says it (Kind::GivesWay), and
// only the first is made. `floor`: the ground's height under it, or kNoFloor. How many there are: 0 to 2.
inline int OfDeath(const wreck::Death& d, float after, float floor, Blast out[2]) {
    if (d.by == wreck::By::Other) return 0;
    Blast b;
    b.width = d.radius > 0.2f ? 2 * d.radius : 6.0f;
    b.height = d.height > 0.5f ? d.height : 10.0f;
    b.strength = d.strength;
    b.way = Of(d.dir);
    b.speed = Of(d.speed);
    b.floor = floor;
    const V3 body = Of(d.place) + V3{0, 0.52f * b.height, 0};
    if (d.by == wreck::By::Gun) {
        b.kind = Kind::Gun;
        b.at = body;
        out[0] = b;
        return 1;
    }
    b.kind = d.stab ? Kind::Stab : Kind::Cut;
    b.at = Of(d.at);
    out[0] = b;
    if (after < 0) return 1;
    b.kind = Kind::GivesWay;
    b.at = body - V3{0, 0.10f * b.height, 0};  // it has sunk down by then
    b.strength = 1;
    b.speed = {};
    b.after = after;
    out[1] = b;
    return 2;
}

}  // namespace rv::boom
