#pragma once
// Which processors a spinning thread of ours may have to itself (docs/FRAME-PACING.md, "Our spinning threads"). Pure.
//
// The camera watcher has the highest priority and spins. AC6 ties threads of its own to single processors: in run81 (a Ryzen 7
// 7800X3D, 16 logical processors, 169 threads) 39 of them to processors 0 to 6, by masks 0x1 to 0x70, and none to 7 to 15. A thread
// tied to the processor the watcher spins on cannot go elsewhere: it waits for as long as the watcher spins (run79: 100 ms, once a
// second). A thread tied to nothing goes to another processor by itself. So the watcher keeps to processors no thread is tied to.
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace rv::camwrite {

// `process`: the processors the process may use. `threads`: each other thread's own mask. `cores`: the logical processors of each
// physical core. The processors no thread is tied to: of whole physical cores, where there are any (a neighbour on the same core slows
// the game's thread). 0: there is none, the watcher stays free to go anywhere and has to give way (WriteRest, "Overdue").
inline uint64_t OwnCores(uint64_t process, std::span<const uint64_t> threads, std::span<const uint64_t> cores) {
    uint64_t tied = 0;
    for (const uint64_t m : threads)
        if (const uint64_t in = m & process; in && in != process) tied |= in;
    const uint64_t loose = process & ~tied;
    uint64_t whole = 0;
    for (const uint64_t c : cores)
        if (c && (c & loose) == c) whole |= c;
    const uint64_t own = whole ? whole : loose;
    // Nobody is tied to anything (yet): no reason to choose. All but one processor tied: that one is as good as any.
    return own == process ? 0 : own;
}

}  // namespace rv::camwrite
