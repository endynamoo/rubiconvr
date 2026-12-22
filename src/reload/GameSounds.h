#pragma once
// The game's own sounds of a reload (docs/GAME-SOUNDS.md). The owner, 2026-12-22: "let's just reuse what the game already has
// instead of making new sounds".
//
// The watch, read only: which sounds the game starts while an arm's weapon reloads and when its trigger is pulled on an empty
// one, with their times, their numbers and how far away they are. rubiconvr_reload.txt next to the game's exe, re-read live:
//   sounds watch       the lines `sounds: ...` in the log
//   sounds watch all   and every sound the game starts, in rubiconvr_sounds.csv (the run before it: rubiconvr_sounds_before.csv)
//   sounds off         nothing (the default)
//
// Threads: one of ours, some hundreds of looks a second while it is on. Nothing of the game's is called, written or waited for.

namespace rv::reload::gamesound {

// Once, at the mod's start, after the bridge.
void Start();

}  // namespace rv::reload::gamesound
