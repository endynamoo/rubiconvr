// The VR controls -> one XInput-shaped pad (src/input/PadMap.h), the Steam action names and values,
// and the lock-free snapshot between the XR thread and the game's input calls
// (src/input/PadSnapshot.h). Run: build\bin\pad_map_selftest.exe
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <thread>

#include "input/PadMap.h"
#include "input/PadSnapshot.h"
#include "input/PlayButtons.h"

using namespace rv::padmap;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    // In play B dodges (the game's quick boost, X) and X is the boost's switch; in a menu both are themselves.
    {
        PlayButtons b;
        Check(b.Step(kB, true) == kX && b.Step(kB, true) == kX && b.Step(0, true) == 0, "in play B is the quick boost, as long as it is down");
        Check(b.Step(kX | kA, true) == (kB | kA) && b.Step(0, true) == 0, "... X the boost, and the others are themselves");
        Check(b.Step(kB, false) == kB && b.Step(kX | kB, false) == (kX | kB) && b.Step(0, false) == 0, "in a menu B goes back");
        Check(b.Step(kB, false) == kB && b.Step(kB, true) == kB && b.Step(0, true) == 0 && b.Step(kB, true) == kX,
              "the B that closes the menu is no dodge; the next one is");
        Check(b.Step(kB, false) == kX && b.Step(kB | kX, true) == (kX | kB), "a dodge stays one until it is let go; both at once: both");
        b.Reset();
        Check(b.Step(kB, false) == kB, "controls lost: all over again");
    }
    // Sticks: the deadzone, full deflection, direction kept, no overflow.
    {
        VrControls c;
        c.lx = 0.10f;
        c.ly = 0.05f;
        XPad p = Map(c, 0);
        Check(p.lx == 0 && p.ly == 0, "a stick inside the deadzone is centred");
        c.lx = 1.0f;
        c.ly = 0.0f;
        p = Map(c, 0);
        Check(p.lx == 32767 && p.ly == 0, "full right is 32767");
        c.lx = -1.0f;
        p = Map(c, 0);
        Check(p.lx == -32767, "full left is -32767");
        c.lx = 0.0f;
        c.ly = 1.0f;
        p = Map(c, 0);
        Check(p.ly == 32767 && p.lx == 0, "up is +y (XInput's and OpenXR's up)");
        c.ly = 0.55f;
        p = Map(c, 0);
        Check(p.ly > 0 && p.ly < 32767, "half way is part way");
        c.rx = 2.0f;
        c.ry = 2.0f;
        p = Map(c, 0);
        Check(p.rx > 23000 && p.rx <= 32767 && p.rx == p.ry, "past the edge: clamped, the diagonal kept");
        c.rx = std::numeric_limits<float>::quiet_NaN();
        p = Map(c, 0);
        Check(p.rx == 0 && p.ry == 0, "a NaN stick is centred");
    }
    // Triggers: the deadzone and the scale.
    {
        VrControls c;
        c.leftTrigger = 0.03f;
        c.rightTrigger = 1.0f;
        XPad p = Map(c, 0);
        Check(p.leftTrigger == 0 && p.rightTrigger == 255, "triggers: rest is 0, full is 255");
        c.leftTrigger = 0.5f;
        p = Map(c, 0);
        Check(p.leftTrigger > 110 && p.leftTrigger < 140, "a half pull is about half");
    }
    // The default layout: each control on its game action.
    {
        struct Case {
            void (*set)(VrControls&);
            uint16_t want;
            const char* what;
        };
        const Case cases[] = {
            {[](VrControls& c) { c.a = true; }, kA, "A jumps (pad A)"},
            {[](VrControls& c) { c.b = true; }, kB, "B boosts (pad B)"},
            {[](VrControls& c) { c.x = true; }, kX, "X quick boosts (pad X)"},
            {[](VrControls& c) { c.y = true; }, kY, "Y shift control (pad Y)"},
            {[](VrControls& c) { c.menu = true; }, kStart, "menu opens the menu (Start)"},
            {[](VrControls& c) { c.leftStickClick = true; }, kLeftThumb, "left stick click: assault boost (L3)"},
            {[](VrControls& c) { c.rightStickClick = true; }, kRightThumb, "right stick click: target assist (R3)"},
            {[](VrControls& c) { c.leftGrip = 1.0f; }, kLeftShoulder, "left grip: left shoulder weapon (LB)"},
            {[](VrControls& c) { c.rightGrip = 1.0f; }, kRightShoulder, "right grip: right shoulder weapon (RB)"},
        };
        for (const Case& k : cases) {
            VrControls c;
            k.set(c);
            Check(Map(c, 0).buttons == k.want, k.what);
        }
        VrControls rest;
        rest.leftRest = rest.rightRest = true;
        Check(IsNeutral(Map(rest, 0)), "thumb rests press nothing (they take magazines)");
        Check(IsNeutral(Map(VrControls{}, 0)), "nothing held: a neutral pad");
    }
    // Grips: hysteresis.
    {
        VrControls c;
        c.rightGrip = 0.45f;
        Check(!(Map(c, 0).buttons & kRightShoulder), "a grip at 0.45 does not press from rest");
        Check((Map(c, kRightShoulder).buttons & kRightShoulder) != 0, "... but holds a press already made");
        c.rightGrip = 0.30f;
        Check(!(Map(c, kRightShoulder).buttons & kRightShoulder), "released below 0.35");
        // A charged shot: one long squeeze that sags and trembles, with the other hand and the triggers at work.
        const float squeeze[] = {0.1f, 0.4f, 0.6f, 1.0f, 0.8f, 0.5f, 0.38f, 0.52f, 0.36f, 0.9f, 0.3f, 0.45f, 0.1f};
        uint16_t was = 0;
        int presses = 0, held = 0;
        bool alone = true;
        for (float v : squeeze) {
            VrControls h;
            h.leftGrip = v;
            h.rightTrigger = 1.0f;
            const XPad p = Map(h, was);
            const bool down = (p.buttons & kLeftShoulder) != 0;
            presses += down && !(was & kLeftShoulder);
            held += down;
            alone &= !(p.buttons & ~kLeftShoulder) && !p.leftTrigger && p.rightTrigger == 255;
            was = p.buttons;
        }
        Check(presses == 1 && held == 8, "a grip held through a sagging squeeze: one press, held to the end");
        Check(alone, "a grip presses its shoulder and nothing else");
        c = VrControls{};
        c.leftGrip = c.rightGrip = 1.0f;
        Check(Map(c, 0).buttons == (kLeftShoulder | kRightShoulder), "both grips: both shoulders");
        bool only = true;
        for (const Row& r : kDefaultLayout) {
            const bool grip = r.source == Source::LeftGrip || r.source == Source::RightGrip;
            only &= grip == (r.target == Target::Button && (r.button == kLeftShoulder || r.button == kRightShoulder)) &&
                    r.source != Source::LeftThumbRest && r.source != Source::RightThumbRest;
        }
        Check(only, "the layout: the shoulders are the grips' alone, and no thumb rest is in it");
    }
    // A custom layout row (a change of plan is a row, not code).
    {
        const Row layout[] = {{Source::RightThumbRest, Target::Button, kRightShoulder}};
        VrControls c;
        c.rightRest = true;
        Check(Map(c, 0, layout, 1).buttons == kRightShoulder, "a layout table row maps a thumb rest to RB");
    }
    // Merge: a real pad keeps working.
    {
        XPad real;
        real.buttons = kA;
        real.lx = 1000;
        real.rightTrigger = 200;
        XPad vr;
        XPad m = Merge(real, vr);
        Check(m == real, "VR at rest: the real pad as it is");
        vr.buttons = kB;
        vr.rx = -5000;
        vr.rightTrigger = 100;
        m = Merge(real, vr);
        Check(m.buttons == (kA | kB), "buttons from both");
        Check(m.lx == 1000 && m.rx == -5000, "each stick from whichever is off centre");
        Check(m.rightTrigger == 200, "triggers: the larger");
    }
    // A real pad for those who play without motion controls.
    {
        XPad p;
        p.lx = 5000, p.ly = -5000, p.rx = -6000, p.ry = 6000, p.leftTrigger = 30, p.rightTrigger = 12;
        Check(IsNeutral(Rested(p)), "a pad that rests a little beside zero is at rest");
        p = {};
        p.lx = 32767, p.ry = -32768, p.leftTrigger = 255, p.buttons = kX | kDpadUp;
        XPad r = Rested(p);
        Check(r.lx == 32767 && r.ry <= -32766 && r.leftTrigger == 255 && r.buttons == p.buttons && !r.ly && !r.rx, "... all the way is all the way, and the buttons are as they are");
        p = {};
        p.lx = 20000, p.ly = 20000;
        r = Rested(p);
        Check(r.lx == r.ly && r.lx > 15000 && r.lx < 20000, "... the direction stays");
        p.ry = 20000, p.rx = 9000;
        Check(PadInPlay(p, true).ry == 0 && PadInPlay(p, true).rx == 9000 && PadInPlay(p, false).ry == 20000, "in play the right stick only turns; in a menu it is whole");
        XPad vr;
        vr.buttons = kB;
        Check(Merge(p, vr).buttons == kB && Merge(p, vr).lx == 20000, "the VR controllers work beside it");
    }
    // Steam Input: the manifest's names and values.
    {
        Check(kSteamActionCount == 18, "18 actions: 2 sticks, 2 triggers, 14 buttons (the manifest)");
        Check(SteamActionIndex("pad_r_down") == static_cast<int>(SteamAction::A), "pad_r_down is A");
        Check(SteamActionIndex("pad_r_right") == static_cast<int>(SteamAction::B), "pad_r_right is B");
        Check(SteamActionIndex("pad_r_left") == static_cast<int>(SteamAction::X), "pad_r_left is X");
        Check(SteamActionIndex("pad_r_up") == static_cast<int>(SteamAction::Y), "pad_r_up is Y");
        Check(SteamActionIndex("pad_c_right") == static_cast<int>(SteamAction::Start), "pad_c_right is Start");
        Check(SteamActionIndex("PAD_L_SHOULDER") == static_cast<int>(SteamAction::LeftShoulder), "names: any case");
        Check(SteamActionIndex("left_analog_controls") == 0 && IsAnalog(SteamAction::LeftStick), "the left stick");
        Check(SteamActionIndex("pad_x") == -1 && SteamActionIndex(nullptr) == -1 && SteamActionIndex("") == -1,
              "unknown names: none");
        Check(!IsAnalog(SteamAction::DpadUp) && IsAnalog(SteamAction::RightTrigger), "analogue vs digital");
        bool everyButton = true;
        uint16_t all = 0;
        for (int i = 0; i < kSteamActionCount; ++i) {
            const auto a = static_cast<SteamAction>(i);
            if (!IsAnalog(a)) {
                everyButton = everyButton && SteamButton(a) != 0;
                all |= SteamButton(a);
            }
        }
        Check(everyButton && all == 0xF3FF, "the 14 digital actions are XInput's 14 buttons, once each");

        XPad p;
        p.buttons = kA | kRightShoulder;
        p.lx = 32767;
        p.ly = -32767;
        p.leftTrigger = 255;
        Check(SteamDigital(p, SteamAction::A) && SteamDigital(p, SteamAction::RightShoulder) &&
                  !SteamDigital(p, SteamAction::B),
              "digital action data from the pad's buttons");
        float x = 0, y = 0;
        SteamAnalog(p, SteamAction::LeftStick, x, y);
        Check(x == 1.0f && y == -1.0f, "stick action data -1..1");
        SteamAnalog(p, SteamAction::LeftTrigger, x, y);
        Check(x == 1.0f && y == 0.0f, "trigger action data 0..1 in x");
        SteamAnalog(p, SteamAction::RightTrigger, x, y);
        Check(x == 0.0f, "an untouched trigger: 0");
    }
    // The snapshot: nothing before the first write; a write read back; never torn under a race.
    {
        rv::padsnapshot::SeqSnapshot<rv::padsnapshot::Published> snap;
        rv::padsnapshot::Published out;
        Check(!snap.Read(out), "nothing published yet: no pad");
        rv::padsnapshot::Published in;
        in.pad.buttons = kA;
        in.pad.ly = 1234;
        in.flags = rv::padsnapshot::kFocused;
        in.tickMs = 1000;
        snap.Write(in);
        Check(snap.Read(out) && out.pad == in.pad && out.tickMs == 1000, "a write reads back");
        Check(rv::padsnapshot::Live(out, 1100, 250) && !rv::padsnapshot::Live(out, 1300, 250),
              "live within 250 ms only");
        out.flags = 0;
        Check(!rv::padsnapshot::Live(out, 1100, 250), "not focused: not live");

        rv::padsnapshot::SeqSnapshot<rv::padsnapshot::Published> race;  // a fresh one
        std::atomic<bool> stop{false};
        std::atomic<int> torn{0};
        std::thread writer([&] {
            for (uint32_t i = 1; i < 200000; ++i) {
                rv::padsnapshot::Published v;
                v.pad.lx = static_cast<int16_t>(i & 0x7FFF);
                v.pad.rx = static_cast<int16_t>(i & 0x7FFF);
                v.changes = i;
                v.tickMs = i;
                race.Write(v);
            }
            stop = true;
        });
        std::thread reader([&] {
            while (!stop) {
                rv::padsnapshot::Published v;
                if (race.Read(v) && (v.pad.lx != v.pad.rx || v.changes != v.tickMs)) ++torn;
            }
        });
        writer.join();
        reader.join();
        Check(torn == 0, "200000 writes against a reader: never a torn pad");
    }

    std::printf("pad_map_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
