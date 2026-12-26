#pragma once

// The energy blade (docs/BLADE.md): what the parts of the feature tell each other. The owner, 2026-12-22: "the sword we
// will make a toggle that cost energy over time, super awesome and overpowered, we'll tune it a little later". Plain
// data, no Windows or game code.
//
//   the hand    (blade/Blade.cpp)       the toggle, the swing, and a Blade published once per camera write
//   the energy  (blade/BladeEnergy.cpp) takes the cost from the AC's energy, and says how much is left
//   the hits    (blade/BladeHits.cpp)   turns a swing into the game's own damage
//   the picture (blade/BladeDraw.cpp)   the beam, its glow and its trail, in both eyes
//   the sound   (blade/BladeSound.cpp)  ignition, hum, swing, hit, off
//
// Without rubiconvr_blade.txt nothing here runs, and the trigger does the game's own slash. With rubiconvr_sword.txt the
// same parts carry the game's sword by its own rules (blade/Sword.h, docs/GAME-SWORD.md).

#include <cstdint>

namespace rv::blade {

inline constexpr int kArms = 2;  // the arm slot that holds the blade: 0 left, 1 right

struct P3 {
    float x = 0, y = 0, z = 0;  // world metres, the game's axes
};

enum class Off : uint8_t { None, Toggle, NoEnergy, Stowed, NotInPlay, NoBlade, Used };  // Used: the sword's swings are spent (blade/Sword.h)

// One blade, whole, once per camera write.
struct Blade {
    uint64_t frame = 0;      // the game frame it is of: the present count at the camera write (vrik::Solution::frame), so that
                             // the picture is drawn with the blade of its own frame. 0: not said
    uint64_t tickMs = 0;
    bool there = false;      // the slot holds a melee weapon that can be a blade
    bool on = false;
    float lit = 0;           // 0..1: how far it has come out (ignition and going out)
    Off why = Off::None;     // why it last went off
    P3 root, tip;            // where the beam is this frame
    P3 rootBefore, tipBefore;  // ... and was the frame before: the swept quad is what it cut
    float dt = 0;            // seconds between the two
    float tipSpeed = 0;      // m/s against the AC's body: its own travel taken out; in a stab, the swing's speed it is worth
    float swing = 0;         // 0 at rest .. 1 a full swing: the damage, the sound and the trail follow it
    uint32_t swings = 0;     // counts each swing
    float swingTop = 0;      // m/s: the fastest the tip has been in the swing that `swings` counts, so far
    bool stab = false;       // ... that one is a stab: the hand drove the blade ahead along itself. A stab is a swing in all else
    double swungAt = -1;     // when that one was counted (seconds of QueryPerformanceCounter): for whoever looks late
    uint32_t hits = 0;       // counts each hit (the hits' part)
    float energyShare = -1;  // 0..1 of the AC's energy left; -1: not read
    uint8_t arm = 0;         // the arm slot it is in (kArms)
    double at = -1;          // when root and tip were read (seconds, as swungAt): it stands still with them in a pause
    bool steady = false;     // the arm is the player's: tracked, posed by us, not on its way back from a jump. Else its way is no force
    bool burns = false;      // `rules contact`: it is in an enemy and burns there
};

// What it costs and does. First values, overpowered on purpose (the owner): tuned in the headset later.
struct Tuning {
    float drainShare = 0.06f;   // of the whole energy a second while it is on: about 16 s from full
    float igniteShare = 0.03f;  // once, at each switching on
    float length = 9.0f;        // metres, out of the weapon
    float width = 0.35f;
    float damage = 4.0f;        // times the weapon's own slash
    float burnDrain = 0;        // of the whole energy a second, on top of drainShare, while it burns in an enemy
    float lunge = 0;            // energy units: what each lunge of a swing costs (push/SwordPush.cpp)
    bool contact = false;       // `rules contact`: a blade that is out may cut at any time, not only in a swing
};

}  // namespace rv::blade
