// Flight sticks (src/input/StickMap.h): the layout two sticks and one start with, the player's own over it, each line of it as text and back, what the game's
// pad gets, and setting a control by moving it. Run:
//   build\\bin\\stick_map_selftest.exe
// By hand only:
//   ... --live       the sticks on this PC, and for 20 s what is moved on them
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "input/StickReader.h"

using namespace rv;
using namespace rv::sticks;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
Device Make(uint16_t vendor, uint16_t product, int nth, const char* name, uint32_t axes, int buttons, int hats) { return {{vendor, product, nth}, name, axes, buttons, hats}; }
const Bind& At(const Map& m, Act a) { return m[static_cast<size_t>(a)]; }
bool Is(const Map& m, Act a, const Device& d, const char* text) { return At(m, a).id == d.id && TextOf(At(m, a)).substr(12) == text; }

const Device kThrust1 = Make(0x044F, 0xB10A, 1, "T.16000M", 0x63, 16, 1), kThrust2 = Make(0x044F, 0xB10A, 2, "T.16000M", 0x63, 16, 1);
const Device kVkbL = Make(0x231D, 0x0201, 1, "VKBsim Gladiator EVO OT L", 0x3F, 32, 1), kVkbR = Make(0x231D, 0x0200, 1, "VKBsim Gladiator EVO R", 0x3F, 32, 1);
const Device kPedals = Make(0x044F, 0xB371, 1, "T-LCM Pedals", 0x23, 0, 0), kThrottle = Make(0x044F, 0xB687, 1, "TWCS Throttle", 0xFF, 14, 1), kPlain = Make(0x046D, 0xC215, 1, "An old joystick", 0x43, 8, 1);

void Layouts() {
    Map m = Defaults({kThrust1, kThrust2}, false);
    Check(Is(m, Act::Forward, kThrust1, "y-") && Is(m, Act::Sideways, kThrust1, "x+") && Is(m, Act::Turn, kThrust2, "x+"), "two alike: the first walks, the second turns");
    Check(Is(m, Act::LeftGun, kThrust1, "b1") && Is(m, Act::RightGun, kThrust2, "b1") && Is(m, Act::LeftShoulder, kThrust1, "b2") && Is(m, Act::RightShoulder, kThrust2, "b2"), "... each trigger is its own arm's gun");
    m = Defaults({kThrust1, kThrust2}, true);
    Check(Is(m, Act::Forward, kThrust2, "y-") && Is(m, Act::RightGun, kThrust1, "b1"), "swapped: the other way round");
    m = Defaults({kVkbR, kVkbL}, false);
    Check(Is(m, Act::Forward, kVkbL, "y-") && Is(m, Act::Turn, kVkbR, "x+"), "a stick that calls itself L is the left one, whichever comes first");
    m = Defaults({kPedals, kVkbL, kVkbR}, false);
    Check(Is(m, Act::Forward, kVkbL, "y-") && Is(m, Act::RightGun, kVkbR, "b1"), "pedals are no stick");
    m = Defaults({kPlain}, false);
    Check(Is(m, Act::Forward, kPlain, "y-") && At(m, Act::Turn).control.kind == Control::None && Is(m, Act::RightGun, kPlain, "b1") && Is(m, Act::LeftGun, kPlain, "b2"), "one stick without a twist: it walks and shoots, and the head turns the AC");
    m = Defaults({kThrust1}, false);
    Check(Is(m, Act::Turn, kThrust1, "rz+"), "... with a twist it turns too");
    bool all = true;
    for (const std::vector<Device>& d : {std::vector<Device>{kThrust1, kThrust2}, std::vector<Device>{kVkbL, kVkbR}, std::vector<Device>{kVkbR}}) {
        const Map q = Defaults(d, false);
        for (int a = 0; a < kActs; ++a) all &= q[static_cast<size_t>(a)].control.kind != Control::None;
        for (int a = 0; a < kActs; ++a)
            for (int b = 0; b < a; ++b) all &= !(q[static_cast<size_t>(a)] == q[static_cast<size_t>(b)]);
    }
    Check(all, "everything has a place, and no two things the same one");
    m = Defaults({}, false);
    Check(At(m, Act::Forward).control.kind == Control::None && padmap::IsNeutral(ToPad(m, {})), "no stick: nothing");
    // A third one that is no stick for a hand, first in the list or last
    const Device vjoy = Make(0x1234, 0xBEAD, 1, "vJoy Device", 0xFF, 32, 0), box = Make(0x231D, 0x0100, 1, "Button box", 0x03, 40, 0);
    Device sony = Make(0x054C, 0x0CE6, 1, "Wireless Controller", 0x3F, 15, 1);
    sony.gamepad = true;
    using Two = std::array<int, 2>;
    Check(Hands({kThrottle, kThrust1}, false) == Two{-1, 1}, "a stick and its throttle: the stick alone, and the throttle waits to be set");
    Check(Hands({vjoy, kVkbL, kVkbR}, false) == Two{1, 2} && Hands({sony, kVkbR, kVkbL}, false) == Two{2, 1} && Hands({box, kVkbL, kVkbR}, false) == Two{1, 2}, "vJoy, a PlayStation pad or a box beside two sticks: the two sticks");
    Check(Hands({vjoy, kThrust1}, false) == Two{-1, 1} && Hands({sony, kThrust1}, false) == Two{-1, 1}, "... beside one stick: that one alone");
    Check(Hands({kThrust1, kVkbR}, false) == Two{0, 1} && Hands({kThrust1, kVkbL}, false) == Two{1, 0}, "two makes, and one says its hand: the other has the other hand");
    Check(Hands({kVkbR, Make(0x231D, 0x0200, 2, "VKBsim Gladiator EVO R", 0x3F, 32, 1), kVkbL}, false) == Two{2, 0}, "two right ones and a left one: a left and a right");
    Check(Hands({vjoy}, false) == Two{-1, 0} && Hands({sony}, false) == Two{-1, 0} && Hands({kThrottle}, false) == Two{-1, -1}, "only vJoy, as when the real ones are hidden, or only a pad: it plays. Only a throttle: nothing");
    Check(Hands({vjoy, Make(0x1234, 0xBEAD, 2, "vJoy Device", 0xFF, 32, 0)}, false) == Two{0, 1}, "two of vJoy: a pair");
}

void Text() {
    for (const char* t : {"231d-0200-1 x+", "231d-0200-1 y-", "044f-b10a-2 rz+", "044f-b10a-2 s2-", "044f-b10a-12 b1", "044f-b10a-1 b128", "044f-b10a-1 h1u", "044f-b10a-1 h4l", "none"}) {
        Bind b;
        Check(Parse(t, &b) && TextOf(b) == t, std::string("as text and back: ") + t);
    }
    Bind b;
    Check(Parse("231D-0200-1 X", &b) && TextOf(b) == "231d-0200-1 x+", "capitals, and an axis without its way");
    for (const char* t : {"", "x+", "231d-0200-1", "231d-0200-1 ", "231d-0200-0 b1", "231d-0200-1 b0", "231d-0200-1 b129", "231d-0200-1 h1", "231d-0200-1 h1x", "231d-0200-1 h5u", "231d-0200-1 q", "231d-0200-1 b1x", "zz-1 b1"})
        Check(!Parse(t, &b), std::string("refused: '") + t + "'");
    const std::string ini = "\xEF\xBB\xBFscale=100\r\nsticks.jump=231d-0200-1 b9\r\nSticks.Dodge = none\r\nsticks.menu=nonsense\r\n;sticks.scan=none\r\nsticks.fly=none\r\nsticks.swap=on\r\nsticks.turn=044f-b371-1 rz-\r\n";
    const Loaded l = Load(ini, {kVkbL, kVkbR, kPedals});
    Check(l.swap && Is(l.map, Act::Jump, kVkbR, "b9") && At(l.map, Act::Dodge).control.kind == Control::None && Is(l.map, Act::Turn, kPedals, "rz-"), "launcher.ini: the player's own over the layout, pedals too");
    Check(Is(l.map, Act::Menu, kVkbL, "b7") && l.errors.find("sticks.menu=nonsense") != std::string::npos && l.errors.find("sticks.fly") != std::string::npos, "... what is not understood changes nothing and is named");
    Check(Load("", {kVkbL}).errors.empty(), "nothing chosen: no complaint");
}

void Pads() {
    using namespace padmap;
    const sticks::Map m = Defaults({kVkbL, kVkbR}, false);
    std::vector<Live> v = {{kVkbL, {}}, {kVkbR, {}}};
    Check(IsNeutral(ToPad(m, v)), "at rest: at rest");
    v[0].now.axis[0] = 0.04f, v[1].now.axis[0] = -0.05f;
    Check(IsNeutral(ToPad(m, v)), "a little beside the middle: at rest");
    v[0].now.axis[0] = 0, v[0].now.axis[1] = -1, v[1].now.axis[0] = 1;
    XPad p = ToPad(m, v);
    Check(p.ly == 32767 && p.lx == 0 && p.rx == 32767 && p.ry == 0, "pushed forward and to the right: walks forward, turns right");
    v[0].now.axis[0] = 1;
    p = ToPad(m, v);
    Check(p.lx == p.ly && p.lx > 23000 && p.lx < 23300, "a corner is no faster than straight ahead");
    v[0].now.axis[0] = 0, v[0].now.axis[1] = -0.08f, v[1].now.axis[0] = -0.08f;
    p = ToPad(m, v);
    Check(p.ly > 6500 && p.ly < 8000 && p.rx < -6500 && p.rx > -8000, "just past the middle the game already hears it");
    v[0].now = v[1].now = State{};
    v[0].now.button[0] = 1ull | 1ull << 1 | 1ull << 3, v[1].now.button[0] = 1ull << 2 | 1ull << 6, v[0].now.hat[0] = 0;
    p = ToPad(m, v);
    Check(p.leftTrigger == 255 && !p.rightTrigger && p.buttons == (kLeftShoulder | kLeftThumb | kA | kStart | kDpadUp), "buttons and the hat are the game's own buttons");
    v[0].now.hat[0] = 18000;
    Check((ToPad(m, v).buttons & (kDpadUp | kDpadDown)) == kDpadDown, "the hat down");
    v[0].now.hat[0] = 9000;
    Check(!(ToPad(m, v).buttons & (kDpadUp | kDpadDown)), "... to the side: neither");
    v[0].now.hat[0] = 31500;
    Check((ToPad(m, v).buttons & kDpadUp) != 0, "... up and to the left: up");
    v.erase(v.begin());
    p = ToPad(m, v);
    Check(!p.lx && !p.ly && !p.leftTrigger && (p.buttons & kA), "the left one unplugged: the right one goes on");
    sticks::Map q = m;
    q[static_cast<size_t>(Act::Jump)] = {kPedals.id, {Control::Axis, 5, 1}};
    std::vector<Live> w = {{kPedals, {}}};
    w[0].now.axis[5] = -1;
    Check(!(ToPad(q, w).buttons & kA), "a pedal that rests at its end presses nothing");
    w[0].now.axis[5] = 0.8f;
    Check((ToPad(q, w).buttons & kA) != 0, "... pressed it is a button");
}

void Learning() {
    std::vector<Live> before = {{kPedals, {}}, {kVkbR, {}}};
    before[0].now.axis[5] = -1, before[1].now.button[0] = 1ull << 4;   // the pedal rests at its end, and a switch stands on
    std::vector<Live> now = before;
    Bind b;
    Check(!Moved(before, now, false, &b), "nothing moved");
    now[1].now.axis[0] = 0.4f;
    Check(!Moved(before, now, true, &b), "a little is nothing");
    now[1].now.axis[0] = 0, now[1].now.axis[1] = -0.8f;
    Check(Moved(before, now, true, &b) && TextOf(b) == "231d-0200-1 y-", "pushed forward: that axis, that way");
    now = before;
    now[0].now.axis[5] = 0.2f;
    Check(Moved(before, now, true, &b) && TextOf(b) == "044f-b371-1 rz+", "a pedal from its end");
    now = before;
    now[1].now.button[0] |= 1ull << 11;
    Check(Moved(before, now, false, &b) && TextOf(b) == "231d-0200-1 b12" && !Moved(before, now, true, &b), "a button; where an axis is wanted it does not count");
    now = before;
    now[1].now.hat[0] = 27000;
    Check(Moved(before, now, false, &b) && TextOf(b) == "231d-0200-1 h1l", "the hat to the left");
    now = before;
    now[1].now.button[0] = 0;
    Check(!Moved(before, now, false, &b), "the switch let go: nothing");
}

int Watch() {
    Reader reader;
    reader.Look();
    const std::vector<Device> d = reader.Devices();
    std::printf("%zu device(s)\n", d.size());
    for (const Device& x : d) std::printf("  %04x-%04x-%d \"%s\" axes 0x%02X, %d buttons, %d hats\n", x.id.vendor, x.id.product, x.id.nth, x.name.c_str(), x.axes, x.buttons, x.hats);
    if (d.empty()) return 0;
    const Loaded l = Load("", d);
    for (int a = 0; a < kActs; ++a) std::printf("  %-15s %s\n", kActWords[a], TextOf(l.map[static_cast<size_t>(a)]).c_str());
    std::vector<Live> before = reader.Read();
    for (int i = 0; i < 1000; ++i, Sleep(20)) {
        Bind b;
        const std::vector<Live>& now = reader.Read();
        if (Moved(before, now, false, &b)) std::printf("  moved: %s\n", TextOf(b).c_str()), before = now;
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--live")) return Watch();
    Layouts();
    Text();
    Pads();
    Learning();
    {   // whatever is plugged in here: it is looked for and read without a fault, and again when nothing changed
        Reader reader;
        reader.Look();
        const size_t n = reader.Devices().size();
        Check(reader.Read().size() == n && !reader.Look(), "this PC's own are looked for and read (" + std::to_string(n) + ")");
    }
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
