#pragma once

// The momentum behind a sword swing (docs/SWORD-PUSH.md). The owner, 2026-12-22: "there's momentum behind the swings, and
// the harder you swing, you get a little harder push moving you forward. And if you're in the air, it should be a big
// push." Each physical swing of the AC's sword (blade::Latest) moves the AC toward the enemy and stops short of it.
// Only while rubiconvr_sword_push.txt is next to the game's exe (re-read live); data through the bridge only.

namespace rv::swordpush {

// Once, at the mod's start, after the bridge and the blade.
void Start();

}  // namespace rv::swordpush
