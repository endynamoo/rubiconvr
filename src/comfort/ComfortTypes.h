#pragma once
// Comfort for pilots who get sick (docs/COMFORT.md): what the parts of the feature tell each other. The owner, 2026-12-26: "We need to add comfort
// options and brainstorm motion sickness software solutions we can implement like floating crosses or maybe a visor or maybe reduced
// horizontal FOV or vignette as well."
//
//   the measure (comfort/MotionLive.*)   what moves the pilot's view that is not their own head    -> Motion, once a game frame
//   the view    (comfort/Vignette*)      the edges close while it moves; a fixed narrower view; the blink
//   the anchors (comfort/Anchors*)       things that stay with the pilot's room: visor, cockpit, crosses, horizon
//   the turn    (comfort/Turning*)       snap turns, turning speed, the AC's own turns in steps
//   the camera  (comfort/Steady*)        shakes, dips and jolts of the camera taken out; what the hands feel instead
//
// Plain data, no Windows, D3D or game code. The frame rate is never touched by any of it.
#include <cstdint>

namespace rv::comfort {

struct V3 {
    float x = 0, y = 0, z = 0;
};

// Seat axes: right, up, ahead of the VIEW'S BASE (body/BodyLock.h B), the game's metres (8.19 to one of the pilot's). The pilot's own head and
// steps in the room are never in it.
struct Motion {
    uint64_t frame = 0;     // the present count at the camera write
    uint64_t tickMs = 0;    // older than 250 ms: nobody measures any more, everything opens
    bool play = false;      // the head camera is at the AC's eyes; false: menu, garage, scene, loading
    V3 velocity;            // m/s
    V3 push;                // m/s2, evened over some 50 ms
    float turn = 0;         // rad/s of the view's base, over 0 to the right: the stick, the auto-turn, a lock
    float shake = 0;        // 0..1: how unsteady the camera's place is just now (hits, landings)
    float moving = 0, pushing = 0, turning = 0;  // 0..1 each: its share, as `amount` takes it
    float amount = 0;       // 0..1: how far the view closes and the anchors come out. Quick to come, slow to go
};

enum class Shape : uint8_t { Round, Sides, Floor };       // Sides: only left and right close; Floor: the ground ahead stays open
enum class Around : uint8_t { None, Visor, Cockpit };     // Visor: a helmet's rim, with the head. Cockpit: struts, with the seat

// rubiconvr_comfort.txt (ComfortConfig.h has the words). Everything off is the game as it was.
struct Config {
    bool on = false;
    int vignette = 0;           // 0 off, 1 light, 2 medium, 3 strong
    Shape shape = Shape::Round;
    float narrow = 0;           // degrees taken off either side, always, also at rest; what is hidden need not be drawn
    Around around = Around::None;
    float aroundLight = 0.5f;   // 0..1 how clearly it is seen at rest
    int crosses = 0;            // 0 off, 1 while moving, 2 always
    int horizon = 0;            // the same
    int snap = 0;               // degrees a flick of the stick; 0: smooth
    bool repeat = false;        // a stick held to the side steps again every 0.35 s
    bool blink = false;         // a short dark at a snap, and at a quick boost
    float turnSpeed = 1;        // times the stick's own
    bool steady = false;        // no shake, no dips, soft landings
    int lunge = 0;              // the sword's lunge (push/SoftLunge.h): 0 softly while `steady` is on, 1 softly, 2 as it is without any of this
    float rumble = 0;           // 0..1 the push of a boost, felt in the hand it comes from
    float test = -1;            // 0..1: Motion::amount held there, to look at the pictures; under 0: as measured
    // For tuning the view (comfort/VignetteLive.h); not on the launcher's page.
    uint8_t tint = 0;           // what the edges close to: 0 a dim tone of the picture's own, 1 grey, 2 black
    float blinkHold = 60;       // milliseconds the short dark stays
    float blinkDark = 1;        // times how dark the moment asks for (a snap 1, a boost 0.85)
};

// The sword's lunge begins and ends softly.
inline bool SoftLunge(const Config& c) { return c.on && (c.lunge == 1 || (c.lunge == 0 && c.steady)); }

}  // namespace rv::comfort
