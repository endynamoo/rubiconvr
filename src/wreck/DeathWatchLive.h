#pragma once

// The watch on who died, at work (wreck/DeathWatch.h has the rule, docs/WRECK.md the whole). One thread of ours, asleep unless somebody
// wants it: the word `deaths` in rubiconvr_wreck.txt (it then writes each death to the log), or `Want(true)`. It only reads.

#include <cstdint>

#include "wreck/WreckTypes.h"

namespace rv::wreck::deaths {

// Once, at the mod's start, after bridge::Start. `file`: the switch file's whole path.
void Start(const wchar_t* file);
// The breaking bodies are on: look, whatever the file says.
void Want(bool on);

// On the watch's own thread, once each: a death, and one we called dead that has AP again (let the game draw it at once). Keep it under
// some 20 ms, or hand it on: the next death waits meanwhile.
struct Listener {
    void (*died)(const Death& d) = nullptr;
    void (*rose)(uint64_t handle) = nullptr;
};
void Listen(const Listener& l);

// The world's seconds a real one has now: for the pieces' motion (slow motion at a sword's kill).
float WorldSpeed();

}  // namespace rv::wreck::deaths
