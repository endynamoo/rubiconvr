// What the player's thread asks of the rest of the mod (sound/Player.h ConnectHeadset): the head and hands as the
// headset last had them, whether the AC is in play, the vibrations' way out. Reads only.
#include <windows.h>

#include "render/CamWrite.h"
#include "sound/Player.h"
#include "xr/GameEyeSource.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

namespace rv::sound {
namespace {

constexpr uint64_t kOldMs = 300;

bool ReadWhere(Where* w) {
    stereo::HeadSnapshot head;
    *w = Where{};
    if (!xrstereo::ReadPose(&head) || !head.valid) return false;
    w->head = true;
    w->headPose = head.head;
    w->timeNs = head.displayTime;
    stereo::HandsSnapshot hands;
    if (!xrinput::NewestHands(&hands) || GetTickCount64() - hands.tickMs > kOldMs) return true;
    for (int i = 0; i < 2; ++i) {
        w->hand[i] = hands.aimValid[i] != 0;
        w->handPose[i] = hands.aim[i];
    }
    w->timeNs = hands.displayTime;
    return true;
}

// The camera at the AC's eyes (not the garage, a menu, a scene), and the game drawing (not its pause menu).
bool Playing() { return camwrite::AcEyesOn() && !stereo::gameeyes::SceneStill(); }

}  // namespace

void ConnectHeadset() {
    ConnectWhere(&ReadWhere);
    ConnectPlaying(&Playing);
#if __has_include("xr/HandTouch.h")  // the vibrations' way out came with the reloads' hands (feat/reload-hands)
    ConnectVibration([](int hand, float strength, float ms, float hz) { xrinput::Vibrate(hand, strength, ms, hz); });
#endif
}

}  // namespace rv::sound
