#pragma once
// The pieces and the molten faces of an enemy cut apart in both finished eyes (docs/WRECK.md "Our own painter"): what stands between native
// stereo, which has the eyes, the enemies in pieces (EnemyMesh.h) and the painter (WreckPass.h). Off by itself while nobody is in pieces.

namespace rv::reload::view {
struct EyeShot;  // reload/MagazineView.h
}

namespace rv::wreck::draw {

// Whether an eye's depth and tag are wanted at all: one load.
bool Wants();
// Present, for each finished eye, the left one first. Never waits.
void DrawEye(const reload::view::EyeShot& e);
// Our own slow thread (EnemyMesh.cpp's): makes and frees what the painter needs. `on`: enemies are kept ready to come apart.
void Keep(bool on);

}  // namespace rv::wreck::draw
