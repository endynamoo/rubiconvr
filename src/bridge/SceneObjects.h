#pragma once
// The game's own word for a real-time scene and for a movie (docs/CUTSCENES.md 2.2 and 3.2). Read-only.
// [static, 1.9.0.0] The scene manager (CSRemo) holds a CSRemoMan at +0x08; bit 0 of its +0x150 is what the game itself
// asks in 62 places (+0x11DD630, which reads [[CSRemo] + 8] + 0x150): on from the scene's prologue, off when it is
// finished. The movies (CSMovie) keep the full-screen one at +0xF0; its byte +0x168 is what +0x16EE560 answers: on from
// the request until it is over. The four beside it are pictures inside menus and are not looked at.
// Pure: director_selftest.
#include <cstdint>

#include "bridge/Addresses.h"
#include "bridge/Memory.h"

namespace rv::bridge {

namespace layout {
inline constexpr uint32_t kRemoMan = 0x08;
inline constexpr uint32_t kRemoFlags = 0x150;
inline constexpr uint32_t kRemoPlaying = 1;
inline constexpr uint32_t kMovieMain = 0xF0;
inline constexpr uint32_t kMovieBusy = 0x168;
}  // namespace layout

struct SceneWord {
    int scene = -1, movie = -1;  // -1: could not be read; 0 no, 1 yes
    uint32_t flags = 0;          // the scene manager's, for the log
};

inline SceneWord ReadScenes(Memory& m, const AddressTable& t) {
    SceneWord w;
    uint64_t remo = 0, man = 0;
    const uintptr_t remoSlot = t.Get(Addr::CSRemo), movieSlot = t.Get(Addr::CSMovie);
    if (remoSlot && m.Read(remoSlot, &remo) && m.HasVtable(remo, t.Get(Addr::CSRemoVtable)) &&
        m.Read(static_cast<uintptr_t>(remo + layout::kRemoMan), &man) && m.HasVtable(man, t.Get(Addr::CSRemoManVtable)) &&
        m.Read(static_cast<uintptr_t>(man + layout::kRemoFlags), &w.flags))
        w.scene = (w.flags & layout::kRemoPlaying) != 0 ? 1 : 0;
    uint64_t movies = 0, main = 0;
    uint8_t busy = 0;
    if (movieSlot && m.Read(movieSlot, &movies) && m.HasVtable(movies, t.Get(Addr::CSMovieVtable)) &&
        m.Read(static_cast<uintptr_t>(movies + layout::kMovieMain), &main)) {
        if (!main) w.movie = 0;  // the game's own answer to that
        else if (m.HasVtable(main, t.Get(Addr::CSMovieInsVtable)) && m.Read(static_cast<uintptr_t>(main + layout::kMovieBusy), &busy) && busy <= 1)
            w.movie = busy;
    }
    return w;
}

}  // namespace rv::bridge
