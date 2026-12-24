// `assist` (src/aim/AimAssist.h, src/aim/AimTargets.h, docs/AIM-ASSIST.md): the share, the lead, which enemy, what an enemy's speed is taken
// from, the list of enemies over a fake world, and bullets flown at moving enemies with and without it. Run:
//   build\bin\aim_assist_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "aim/AimConfig.h"
#include "aim/AimTargets.h"
#include "aim/ShoulderAssist.h"
#include "bridge_fake.h"

using namespace rv;
using namespace rv::shots;
using bridgetest::Check;

namespace {

bool Near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }
V3 Toward(float yawDeg, float pitchDeg = 0) {
    const float y = yawDeg / kDegPerRad, p = pitchDeg / kDegPerRad;
    return {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
}
bool Same(V3 a, V3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
V3 UnitOrFront(V3 v) {
    V3 d;
    return Unit(v, &d) ? d : V3{0, 0, 1};
}
constexpr V3 kGun{0, 5, 0};   // the muzzle: at the height of an enemy's middle
AssistSettings On(float full = 5, float none = 12, bool lead = true) {
    AssistSettings s;
    s.on = true;
    s.lead = lead;
    s.fullDeg = full;
    s.noneDeg = none;
    return s;
}
AssistEnemy Enemy(uint64_t handle, float yawDeg, float metres, V3 velocity = {}) {
    AssistEnemy e;
    e.handle = handle;
    e.body.at = Toward(yawDeg) * metres;
    e.velocity = velocity;
    return e;
}
// By how much a straight shot passes a standing body's axis.
float Misses(V3 from, V3 dir, const AssistBody& b) {
    V3 on;
    const V3 q = detail::NearestOnAxis(b, from, dir, &on);
    return Len(on - q);
}

// ---- One shot, one enemy ---------------------------------------------------------------------------------------------------

void BendTests() {
    std::printf("---- one shot, one enemy\n");
    const AssistSettings s = On();
    const float size = std::asin(3.5f / 200) * kDegPerRad;  // of an AC at 200 m: a degree
    const AssistBody ac{{0, 0, 200}, 3.5f, 10};
    const Bend on = BendOnto(kGun, Toward(0), ac, {}, 500, s);
    Check(!on.help && Same(on.dir, Toward(0)) && on.offDeg == 0 && on.share == 1, "the ray through its middle: the hand's own, to the bit");
    const Bend in = BendOnto(kGun, Toward(0.2f), ac, {}, 500, s);
    Check(!in.help && Same(in.dir, Toward(0.2f)), "close by its middle: left where the player aims");
    const Bend a = BendOnto(kGun, Toward(5), ac, {}, 500, s);
    Check(a.help && a.share == 1 && Near(a.offDeg, 5 - size, 0.02f) && Misses(kGun, a.dir, ac) < 1.0f, "5 deg beside it: onto it");
    const Bend b = BendOnto(kGun, Toward(9.5f), ac, {}, 500, s);
    Check(b.help && Near(b.share, 0.5f, 0.05f) && Near(b.byDeg, 4.6f, 0.4f), "9.5 deg: half the way");
    const Bend c = BendOnto(kGun, Toward(15.5f), ac, {}, 500, s);
    Check(!c.help && c.share == 0 && Same(c.dir, Toward(15.5f)), "15.5 deg: the hand alone, to the bit");
    // Turning the hand past an enemy moves the shot without a jump, and never backwards.
    float jump = 0, back = 0, was = NAN;
    for (float yaw = -20; yaw <= 20; yaw += 0.05f) {
        const float to = YawDeg(BendOnto(kGun, Toward(yaw), ac, {}, 500, s).dir);
        if (!std::isnan(was)) jump = std::max(jump, std::fabs(to - was)), back = std::max(back, was - to);
        was = to;
    }
    std::printf("      the hand 0.05 deg a step: the shot %.3f deg at most, %.3f backwards\n", jump, back);
    Check(jump < 0.2f, "the hand swept over it: the shot follows without a jump");
    Check(BendOnto(kGun, Toward(180), ac, {}, 500, s).share == 0 && BendOnto(kGun, Toward(91), ac, {}, 500, s).share == 0, "an enemy behind: no help");
    const AssistBody here{{0, 0, 1}, 3.5f, 10};
    Check(!BendOnto(kGun, Toward(40), here, {}, 500, s).help, "one we stand in: no help");
    const AssistBody close{{0, 0, 20}, 3.5f, 10};
    Check(BendOnto(kGun, Toward(9), close, {}, 500, s).offDeg == 0 && BendOnto(kGun, Toward(15), close, {}, 500, s).share == 1, "at 20 m its body is 20 deg wide: who points at its shoulder points at it");
    const AssistBody boss{{0, 0, 150}, 20, 60};
    Check(!BendOnto(kGun, Toward(4, 10), boss, {}, 500, s).help, "a big one: a shot at a place on its body is left there");
    const Bend rim = BendOnto(kGun, Toward(12, 10), boss, {}, 500, s);
    Check(rim.help && Misses(kGun, rim.dir, boss) < 16.5f && Misses(kGun, rim.dir, boss) > 12, "... and one beside it is brought into it, not to its middle");
    {
        // An AC whose lock's point is 7.4 m up, and a helicopter that hangs 23 m over its place.
        AssistBody chest = ac, heli{{0, 0, 200}, 3.5f, 10};
        chest.known = heli.known = true;
        chest.up = 7.4f, heli.up = 23;
        const auto height = [](const Bend& x, float metres) { return kGun.y + std::tan(PitchDeg(x.dir) / kDegPerRad) * metres; };
        Check(Near(height(BendOnto(kGun, Toward(0, 4), chest, {}, 500, s), 200), 7.4f + 0.9f, 0.3f) && !BendOnto(kGun, Toward(0, 0.3f), chest, {}, 500, s).help,
              "the lock's point is known: from above down to it, and the body under it counts as well");
        const float aimed = std::atan2(18.0f, 200.0f) * kDegPerRad;
        const Bend on23 = BendOnto(kGun, Toward(0, aimed), heli, {}, 500, s), below = BendOnto(kGun, Toward(0, 0.5f), heli, {}, 500, s);
        Check(!on23.help && on23.share == 1, "one that does not stand on its place (run81's boss): who points at it is left alone ...");
        Check(below.help && Near(height(below, 200), 23 - 0.9f, 0.4f), "... and who points under it is brought up to it, not down to its place");
    }
    const AssistBody flat{{0, 0, 100}, 5, 3};
    const Bend f = BendOnto({0, 1.5f, 0}, Toward(5), flat, {}, 500, s);
    Check(f.help && std::fabs(PitchDeg(f.dir)) < 0.1f, "wider than it is high: its middle");
    const Bend up = BendOnto(kGun, Toward(0, 5), ac, {}, 500, s);
    Check(up.help && Near(kGun.y + std::tan(PitchDeg(up.dir) / kDegPerRad) * 200, 6.5f, 1.0f), "over its head: down to its upper half");

    const AssistBody brushing{{0, 0, 3}, 3.5f, 10};
    Check(BendOnto(kGun, Toward(60), brushing, {}, 500, s).share == 0 && BendOnto(kGun, Toward(25), brushing, {}, 500, s).byDeg <= 12, "one that brushes us: nothing for a hand that points past it, and never more than 12 deg");
    const float nan = NAN, inf = std::numeric_limits<float>::infinity();
    bool sound = true;
    for (const AssistBody& x : {AssistBody{{nan, 0, 9}}, AssistBody{{0, 0, inf}}, AssistBody{{0, 0, 50}, nan, 10}, AssistBody{{0, 0, 50}, 3, 0}, AssistBody{{0, 0, 50}, -1, 10}})
        sound &= Same(BendOnto(kGun, Toward(3), x, {}, 500, s).dir, Toward(3));
    sound &= !BendOnto({nan, 0, 0}, Toward(3), ac, {}, 500, s).help && !BendOnto(kGun, {0, 0, 0}, ac, {}, 500, s).help && !BendOnto(kGun, {nan, 0, 1}, ac, {}, 500, s).help;
    Check(sound, "numbers that are none: the hand alone");
    const Bend odd = BendOnto(kGun, Toward(3), ac, {nan, 0, 0}, 500, s), none = BendOnto(kGun, Toward(3), ac, {}, nan, s);
    Check(odd.help && odd.leadM == 0 && Finite(odd.dir) && none.help && none.leadM == 0, "a speed that is none: onto it, without a lead");
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> r(-1, 1);
    bool whole = true;
    for (int i = 0; i < 200000; ++i) {
        const AssistBody x{{r(rng) * 300, r(rng) * 100, r(rng) * 300}, 0.2f + 20 * std::fabs(r(rng)), 0.2f + 40 * std::fabs(r(rng))};
        const V3 ray = Toward(r(rng) * 180, r(rng) * 89);
        const AssistSettings s = On(5, 12, i & 1);
        const Bend y = BendOnto({r(rng) * 5, r(rng) * 5, r(rng) * 5}, ray, x, V3{r(rng), r(rng), r(rng)} * 400.0f, 1000 * std::fabs(r(rng)), s);
        whole &= Finite(y.dir) && std::fabs(Len(y.dir) - 1) < 1e-3f && std::isfinite(y.offDeg) && y.share >= 0 && y.share <= 1 && y.byDeg <= s.noneDeg + y.leadDeg + 0.01f;
    }
    Check(whole, "200 000 shots at anything anywhere: always a unit direction, a share from 0 to 1, and never more than 12 deg beside the lead");
}

// ---- The lead --------------------------------------------------------------------------------------------------------------------

void LeadTests() {
    std::printf("---- the lead\n");
    const AssistSettings s = On();
    Check(Near(MeetIn({0, 0, 500}, {}, 500), 1) && Near(MeetIn({0, 0, 100}, {0, 0, -100}, 400), 0.2f) && Near(MeetIn({0, 0, 100}, {0, 0, 100}, 200), 1), "a bullet meets one that stands, comes, goes");
    Check(MeetIn({0, 0, 100}, {0, 0, 600}, 500) < 0 && MeetIn({0, 0, 100}, {0, 0, 500}, 500) < 0 && MeetIn({0, 0, 100}, {}, 0) < 0, "... never one that is faster than it, and none without a speed");
    const AssistBody ac{{0, 0, 200}, 3.5f, 10};
    const V3 v{100, 0, 0};
    const Bend b = BendOnto(kGun, Toward(0), ac, v, 500, s);
    const float t = MeetIn({0, 0, 200}, v, 500);
    AssistBody then = ac;
    then.at = then.at + v * t;
    Check(b.help && b.share == 1 && Near(b.leadM, 100 * t, 0.1f) && Misses(kGun, b.dir, then) < 1, "at an enemy crossing at 100 m/s: before it, where it will be");
    const float lead = YawDeg(then.at);
    const Bend led = BendOnto(kGun, Toward(lead), ac, v, 500, s), half = BendOnto(kGun, Toward(lead / 2), ac, v, 500, s), over = BendOnto(kGun, Toward(lead + 5), ac, v, 500, s);
    Check(!led.help && led.offDeg == 0, "who leads it well by hand is let alone");
    Check(half.offDeg == 0 && half.share == 1 && over.share == 1 && lead > 10, "... and anywhere between the enemy and there is on it (11 deg apart here)");
    {
        // Without a lead of ours (what ships).
        const AssistSettings n = On(5, 12, false);
        const Bend at0 = BendOnto(kGun, Toward(0), ac, v, 500, n), keeps = BendOnto(kGun, Toward(lead), ac, v, 500, n), low = BendOnto(kGun, Toward(lead, -3), ac, v, 500, n),
                   mid = BendOnto(kGun, Toward(lead / 2, 3), ac, v, 500, n), behind = BendOnto(kGun, Toward(-4), ac, v, 500, n);
        Check(!at0.help && at0.share == 1, "no lead given: a shot at the enemy goes to the enemy");
        Check(!keeps.help && low.help && Near(YawDeg(low.dir), lead, 0.8f) && Misses(kGun, low.dir, then) < 1.2f, "... who leads it keeps the lead, and is helped with the height");
        Check(mid.help && Near(YawDeg(mid.dir), lead / 2, 0.8f) && std::fabs(YawDeg(behind.dir)) < 1.0f, "... half a lead stays half a lead; behind it: onto it");
    }
    Check(BendOnto(kGun, Toward(0), ac, v, 0, s).leadM == 0 && !BendOnto(kGun, Toward(0), ac, v, 0, s).help, "the bullet's speed is not known: at the enemy, no lead");
    Check(BendOnto(kGun, Toward(0), ac, v, 60, s).leadM == 0, "a bullet that would never come there: no lead");

    Motion m;
    double now = 10;
    V3 at{0, 0, 200};
    // The game moves it once a frame of 13.9 ms, we look every 2 ms and a bit.
    double frame = now;
    Check(Len(m.Speed(now)) == 0, "seen for the first time: no speed");
    for (; now < 10.02; now += 0.0021) {
        if (now >= frame) at = at + V3{1.39f, 0, 0}, frame += 0.0139;
        m.See(at, now);
    }
    Check(Len(m.Speed(now)) == 0, "for 20 ms: still none");
    float worst = 0;
    for (; now < 11; now += 0.0021) {
        if (now >= frame) at = at + V3{1.39f, 0, 0}, frame += 0.0139;
        m.See(at, now);
        if (now > 10.15) worst = std::max(worst, Len(m.Speed(now) - V3{100, 0, 0}));
    }
    std::printf("      100 m/s in frames of 13.9 ms: known to %.1f m/s\n", worst);
    Check(worst < 5, "from its places over a tenth of a second: 100 m/s to five in a hundred");
    for (double end = now + 0.08; now < end; now += 0.0021) m.See(at, now);
    Check(Len(m.Speed(now)) == 0, "it stops: no speed after 50 ms");
    at = at + V3{0, 0, 120};
    m.See(at, now += 0.002);
    Check(Len(m.Speed(now)) == 0, "put elsewhere: not a speed");
    m.See({NAN, 0, 0}, now += 0.002);
    Check(Len(m.Speed(now)) == 0, "no place: none");

    SpeedBook k;
    k.Weapon(7);
    Check(k.Wants() && k.Speed() == 0, "a new weapon: its bullets are to be looked at");
    k.Add(7, 500);
    Check(k.Speed() == 500 && k.Wants(), "one shot tells");
    k.Add(7, 900), k.Add(7, 505);
    Check(k.Speed() == 505 && !k.Wants(), "three do: the middle one (a charged shot among them is not it), and no more are followed");
    k.Weapon(0);
    Check(k.Speed() == 505, "a look that failed: stays");
    k.Weapon(8);
    Check(k.Speed() == 0 && k.Wants(), "another weapon: anew");
    k.Add(7, 500);
    Check(k.Speed() == 0, "... and a late shot of the first is not its own");
    for (int i = 0; i < SpeedBook::kMostMisses; ++i) k.Add(8, 0);
    Check(!k.Wants() && k.Speed() == 0, "a beam has no bullets: given up, no lead");
    Check(BulletSpeed({0, 0, 500}, {0, 0.2f, 9}) == 500 && BulletSpeed({0, 500, 0}, {0, 0, 9}) == 0 && BulletSpeed({0, 0, 1e9f}, {0, 0, 9}) == 0 && BulletSpeed({0, 0, NAN}, {0, 0, 9}) == 0,
          "a bullet's own field: only along its flight and of a speed there is");
}

// ---- Which enemy -------------------------------------------------------------------------------------------------------------------

void ChoiceTests() {
    std::printf("---- which enemy\n");
    const AssistSettings s = On();
    {
        AssistHand h;
        const AssistEnemy two[] = {Enemy(1, 0, 200), Enemy(2, 8, 200)};
        h.Step(kGun, Toward(1), two, 2, 0, 500, s);
        const uint64_t a = h.Held();
        h.Step(kGun, Toward(5), two, 2, 0, 500, s);
        const uint64_t b = h.Held();
        h.Step(kGun, Toward(7), two, 2, 0, 500, s);
        Check(a == 1 && b == 1 && h.Held() == 2, "two close together: the one nearer to the ray, and past the middle the first is kept a while");
        int hops = 0;
        uint64_t was = h.Held();
        for (int i = 0; i < 400; ++i) {
            h.Step(kGun, Toward(4 + 1.2f * std::sin(i * 0.7f)), two, 2, 0, 500, s);
            hops += h.Held() != was;
            was = h.Held();
        }
        Check(hops == 0, "a hand that shakes right between them: no hopping");
        const Bend gone = h.Step(kGun, Toward(7), two, 1, 0, 500, s);
        Check(h.Held() == 1 && gone.share > 0, "the one it is on dies: the other at once");
        const Bend nobody = h.Step(kGun, Toward(7), two, 0, 0, 500, s);
        Check(h.Held() == 0 && !nobody.help && Same(nobody.dir, Toward(7)), "nobody left: the hand alone");
    }
    {
        AssistHand h;
        const AssistEnemy two[] = {Enemy(1, 0, 200), Enemy(2, 6, 200)};
        h.Step(kGun, Toward(4), two, 2, 1, 500, s);
        const bool locked = h.Held() == 1;
        h.Step(kGun, Toward(13), two, 2, 1, 500, s);
        Check(locked && h.Held() == 2, "the lock's target goes before one a little nearer to the ray, but not before one the hand points at");
        AssistHand l, r;
        l.Step(kGun, Toward(0), two, 2, 0, 500, s), r.Step(kGun, Toward(6), two, 2, 0, 500, s);
        Check(l.Held() == 1 && r.Held() == 2, "each hand its own: two guns, two enemies");
    }
    {
        AssistHand h;
        const AssistEnemy line[] = {Enemy(1, 2, 300), Enemy(2, 2, 100)}, distant[] = {Enemy(1, 2, 600)}, back[] = {Enemy(1, 178, 100)};
        h.Step(kGun, Toward(5), line, 2, 0, 500, s);
        Check(h.Held() == 2, "two in one line: the one in front");
        AssistHand g;
        const bool none = !g.Step(kGun, Toward(5), distant, 1, 0, 500, s).help, lock = g.Step(kGun, Toward(5), distant, 1, 1, 500, s).help;
        Check(none && lock, "600 m off: only when it is locked");
        Check(!g.Step(kGun, Toward(0), back, 1, 1, 500, s).help && !g.Held(), "the locked one behind: no help");
        AssistSettings off = s;
        off.on = false;
        Check(!g.Step(kGun, Toward(5), line, 2, 1, 500, off).help && !g.Held(), "assist off: the hand alone");
    }
}

// ---- The words ------------------------------------------------------------------------------------------------------------------------

void WordTests() {
    std::printf("---- the words\n");
    ConfigParse p = ParseConfig("aim slots\nshoulder reticle\n");
    Check(!p.config.assist.on && !p.config.Assists(), "off without the word");
    p = ParseConfig("aim slots\nassist 6 14\nassist range 300\n");
    Check(p.errors.empty() && !p.config.assist.lead && ParseConfig("aim slots\nassist 6 14\nassist lead on").config.assist.lead && p.config.Assists() && p.config.assist.fullDeg == 6 && p.config.assist.noneDeg == 14 && p.config.assist.rangeM == 300 && p.notes.find("ASSIST") != std::string::npos, "assist 6 14, assist range 300");
    p = ParseConfig("aim slots\nassist 4 9\nassist off");
    Check(!p.config.Assists() && p.errors.empty() && ParseConfig("aim slots\nassist 4 9\nassist off\nassist on").config.assist.noneDeg == 9, "assist off ends it, assist on takes it up again");
    p = ParseConfig("assist on");
    Check(!p.config.Assists() && !p.config.Any() && p.notes.find("aim slots") != std::string::npos, "without `aim slots` there is nothing to help, and it says so");
    bool slips = true;
    for (const char* bad : {"assist", "assist 14 6", "assist 6", "assist 6 60", "assist x 9", "assist 6 14 3", "assist range", "assist range 5", "assist -1 5", "assist nan 9", "assist 6 nan", "assist lead", "assist lead 5"}) {
        const ConfigParse q = ParseConfig(std::string("aim slots\n") + bad);
        const bool named = !q.errors.empty() && !q.config.assist.on && q.config.assist.rangeM == 400;
        if (!named) std::printf("      not caught: %s\n", bad);
        slips &= named;
    }
    Check(slips, "a slip is named and changes nothing");
    Check(!ParseConfig("aim slots\nassist on\ntest 30").config.Assists(), "not while the writer is tested");
}

// ---- The list of enemies, over the game's memory ------------------------------------------------------------------------------------

namespace L = bridge::layout;

struct World {
    static constexpr uintptr_t kHeap = 0x2A000000000ull;
    static constexpr uint64_t kWcm = kHeap + 0x1000, kSets = kHeap + 0x10000, kSet = kHeap + 0x10800, kPlaces = kHeap + 0x11000, kFirst = kHeap + 0x20000;
    static constexpr uint64_t kEach = 0x4000;
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    bridge::AddressTable t;
    bridge::Memory m;
    int count = 0;
    uint64_t player = 0;

    World() : m(&space, img) {
        space.Add(img.base + 0x4E0F000, 0x1000, true, true, false);
        space.Add(img.base + 0x4CB3000, 0x3000, true, true, false);
        space.Add(kHeap, 0x20000 + kEach * 64, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < bridge::kAddrCount; ++i) t.at[i] = {bridge::AddrState::Ok, bridge::Defs()[i].rva, ""};
        for (int a = 0; a < L::kTeams; ++a)
            for (int b = 0; b < L::kTeams; ++b) {
                const bool ours = a >= 1 && a <= 4, theirs = a == 5 || a == 6, ours2 = b >= 1 && b <= 4, theirs2 = b == 5 || b == 6;
                const uint64_t rule = img.base + ((ours && theirs2) || (theirs && ours2) ? 0x4CB0D88 : (ours && ours2) || (theirs && theirs2) ? 0x4CB0D80 : 0x4CB0D98);
                space.Put<uint64_t>(img.base + bridge::rva1900::kTeamTable + (a * L::kTeams + b) * 8ull, rule);
            }
        space.Put<uint64_t>(img.base + bridge::rva1900::kWorldChrMan, kWcm);
        space.Put<uint64_t>(kWcm, img.base + bridge::rva1900::kWorldChrManVtable);
        space.Put<int32_t>(kWcm + L::kWcmSetCount, 1);
        space.Put<uint64_t>(kWcm + L::kWcmSets, kSets);
        space.Put<uint64_t>(kSets, kSet);
        space.Put<uint64_t>(kSet, img.base + 0x3837A18);
        space.Put<uint64_t>(kSet + L::kSetPlaces, kPlaces);
        player = Add(bridge::rva1900::kPlayerInsVtable, 1, {0, 0, 0});
    }
    uint64_t Add(uint32_t vt, uint8_t team, V3 at) {
        const uint64_t c = kFirst + kEach * static_cast<uint64_t>(count);
        const uint64_t table = c + 0x1000, data = c + 0x1400, action = c + 0x1900, stagger = c + 0x1B00, physics = c + 0x2000, ctrl = c + 0x2800, state = c + 0x2A00, entry = c + 0x2B00,
                       effects = c + 0x2C00;
        space.Put<uint64_t>(kPlaces + 0x10ull * count, c);
        space.Put<int32_t>(kSet + L::kSetCount, ++count);
        space.Put<uint64_t>(c + L::kChrEffects, effects);
        space.Put<uint64_t>(c, img.base + vt);
        space.Put<uint64_t>(c + L::kChrHandle, 0x0000001410000000ull + static_cast<uint64_t>(count));
        space.Put<uint64_t>(c + L::kChrEntry, entry);
        space.Put<uint8_t>(entry + L::kEntryLoad, 4);
        space.Put<uint64_t>(c + L::kChrCtrl, ctrl);
        space.Put<uint64_t>(ctrl + L::kCtrlState, state);
        space.Put<uint8_t>(c + L::kChrTeam, team);
        space.Put<uint64_t>(c + L::kChrModules, table);
        const uint64_t modules[][2] = {{L::kModuleData, data}, {L::kModuleAction, action}, {L::kModuleStagger, stagger}, {L::kModulePhysics, physics}};
        for (const auto& x : modules) {
            space.Put<uint64_t>(table + x[0], x[1]);
            space.Put<uint64_t>(x[1] + L::kModuleChr, c);
        }
        space.Put<uint64_t>(data, img.base + bridge::rva1900::kChrDataVtable);
        space.Put<int32_t>(data + L::kDataAp, 5000);
        space.Put<int32_t>(data + L::kDataApMax, 5000);
        space.Put<uint32_t>(physics + L::kPhysicsStateMatch, 9);
        space.Put<float>(physics + L::kPhysicsRadius, 3);
        space.Put<float>(physics + L::kPhysicsHeight, 9);
        Move(c, at);
        return c;
    }
    uint64_t Handle(uint64_t c) {
        uint64_t h = 0;
        m.Read(static_cast<uintptr_t>(c + L::kChrHandle), &h);
        return h;
    }
    void Move(uint64_t c, V3 at) {
        const float p[3] = {at.x, at.y, at.z};
        for (int i = 0; i < 3; ++i) space.Put<float>(c + 0x2000 + L::kPhysicsPos + i * 4ull, p[i]);
    }
    void Ap(uint64_t c, int ap) { space.Put<int32_t>(c + 0x1400 + L::kDataAp, ap); }
    void Flag(uint64_t c, uint8_t v) { space.Put<uint8_t>(c + 0x1400 + L::kDataFlags, v); }
};

void BookTests() {
    std::printf("---- the enemies, over the game's memory\n");
    World w;
    constexpr uint32_t kMt = 0x3833BB8;
    const uint64_t enemy = w.Add(kMt, 5, {0, 0, 100}), ally = w.Add(kMt, 3, {5, 0, 100}), off = w.Add(kMt, 6, {0, 0, 900}), safe = w.Add(kMt, 5, {0, 0, 50});
    w.Flag(safe, L::kDataNoDamage);
    EnemyBook b;
    uint64_t lock[2] = {}, ms = 1000;
    double sec = 1;
    const auto look = [&](int times) -> const std::vector<AssistEnemy>& {
        const std::vector<AssistEnemy>* e = nullptr;
        for (int i = 0; i < times; ++i) w.space.now = ms += 2, sec += 0.002, e = &b.Look(w.m, w.t, w.player, {0, 0, 0}, lock, 400, ms, sec);
        return *e;
    };
    const auto has = [](const std::vector<AssistEnemy>& e, uint64_t handle) { return std::any_of(e.begin(), e.end(), [&](const AssistEnemy& x) { return x.handle == handle; }); };
    {
        const auto& e = look(1);
        Check(e.size() == 1 && has(e, w.Handle(enemy)) && b.Listed() == 5 && b.Sides() && e[0].body.radius == 3 && e[0].body.height == 9 && e[0].body.at.z == 100,
              "one enemy: not the player, no ally, nobody 900 m off, nobody that cannot be hurt; with its size");
        Check(b.Ap(w.Handle(enemy)) == 5000 && b.Ap(w.Handle(ally)) == -1, "... and what it has left");
    }
    {
        lock[1] = w.Handle(off);
        const auto& e = look(130);
        Check(e.size() == 2 && has(e, w.Handle(off)), "a lock's target is among them however far");
        lock[1] = 0;
        Check(look(130).size() == 1, "... and no more when the lock is gone");
    }
    {
        for (int i = 0; i < 70; ++i) {
            w.Move(enemy, {static_cast<float>(i) * 0.7f, 0, 100});  // every 7 looks of 2 ms: 0.7 m ... a frame of 14 ms
            look(7);
        }
        const auto& e = look(1);
        Check(e.size() == 1 && std::fabs(e[0].velocity.x - 50) < 3 && e[0].body.at.x > 48, "it flies at 50 m/s: so it is seen, over the counts between");
    }
    {
        w.Ap(enemy, 0);
        Check(look(1).empty(), "it dies: gone with the next look, not with the next count");
        w.Ap(enemy, 5000);
        Check(look(130).size() == 1, "(there again)");
        w.space.Put<uint64_t>(enemy + L::kChrHandle, 0x1410000077ull);
        Check(look(1).empty(), "another character at its place in memory: not taken for it");
        Check(look(130).size() == 1, "... but found as itself");
    }
    {
        for (int i = 0; i < 40; ++i) w.Add(kMt, 5, {static_cast<float>(i), 0, 60.0f + i});
        const auto& one = look(1);
        const size_t before = one.size();
        const int reads = w.space.queries;
        const auto& e = look(140);
        Check(before <= 1 && e.size() == EnemyBook::kMost && b.Listed() == 45, "forty more: asked about over several looks, the nearest 24 kept");
        (void)reads;
        b.Reset();
        Check(look(1).empty(), "after a menu: anew, a few each look");
    }
    {
        // The lock's point over a kind of enemy: seen on one, known for its like.
        World z;
        const uint64_t a = z.Add(kMt, 5, {0, 200, 100}), b2 = z.Add(kMt, 5, {40, 200, 100}), big = z.Add(kMt, 5, {-40, 200, 100});
        z.space.Put<int32_t>(big + 0x1400 + L::kDataApMax, 23875);
        const auto point = [&](V3 p) {
            const float f[3] = {p.x, p.y, p.z};
            for (int i = 0; i < 3; ++i) z.space.Put<float>(z.player + kPlayerLockPoint + i * 4ull, f[i]);
        };
        EnemyBook c;
        uint64_t locks[2] = {z.Handle(a), z.Handle(a)}, tick = 1000;
        double clock = 1;
        int learned = 0;
        const auto see = [&](int times, uint64_t common) {
            std::vector<AssistEnemy> e;
            for (int i = 0; i < times; ++i) z.space.now = tick += 2, clock += 0.002, e = c.Look(z.m, z.t, z.player, {}, locks, 400, tick, clock, common), learned += c.Learned() != nullptr;
            return e;
        };
        const auto of = [&](const std::vector<AssistEnemy>& e, uint64_t chr) {
            for (const AssistEnemy& x : e)
                if (x.handle == z.Handle(chr)) return x.body;
            return AssistBody{};
        };
        point({2, 207.4f, 100});
        const auto e1 = see(20, z.Handle(a)), e2 = see(100, z.Handle(a));
        Check(!of(e1, a).known && of(e2, a).known && Near(of(e2, a).up, 7.4f) && of(e2, b2).known && !of(e2, big).known && learned == 1,
              "the lock's point: known after a moment, for its like as well, not for another kind; told once");
        point({0, 6, 0});
        const auto e3 = see(200, z.Handle(a));
        Check(Near(of(e3, a).up, 7.4f), "a point that is not at it (the AC's own, while the lock goes): not taken");
        point({NAN, 207, 100});
        see(100, z.Handle(a));
        c.Reset();
        const auto e4 = see(10, 0);
        Check(Near(of(e4, b2).up, 7.4f) && of(e4, b2).known, "after a menu, with nothing locked: still known");
    }
    {
        World x;
        x.Add(kMt, 5, {0, 0, 100});
        x.space.Put<uint64_t>(x.img.base + bridge::rva1900::kWorldChrMan, 0);
        EnemyBook c;
        uint64_t none[2] = {};
        Check(c.Look(x.m, x.t, x.player, {}, none, 400, 1000, 1).empty() && c.Listed() == -1, "no world: nobody");
        World y;
        const uint64_t a = y.Add(kMt, 5, {0, 0, 100});
        y.space.Put<uint64_t>(y.img.base + bridge::rva1900::kTeamTable + (1 * L::kTeams + 5) * 8ull, 0);
        EnemyBook d;
        const bool blind = d.Look(y.m, y.t, y.player, {}, none, 400, 1000, 1).empty() && !d.Sides();
        uint64_t locked[2] = {y.Handle(a), 0};
        EnemyBook f;
        Check(blind && f.Look(y.m, y.t, y.player, {}, locked, 400, 1000, 1).size() == 1, "sides that are not as known: nobody but the lock's target");
    }
}

// ---- Does it hit more? ------------------------------------------------------------------------------------------------------------------

// Made-up shots: a hand that points at the enemy it sees and is off by so many degrees (a normal spread each way), a bullet of 500 m/s in a
// straight line, an AC that keeps its way. `leads`: the hand means the place the bullet would meet it, else the enemy it sees.
enum class Helped { No, Yes, WithLead };
float Hits(float spreadDeg, float metres, float speed, Helped help, bool leads) {
    std::mt19937 rng(11);
    std::normal_distribution<float> off(0, spreadDeg);
    std::uniform_real_distribution<float> way(0, 360);
    int hits = 0;
    constexpr int kShots = 4000;
    for (int i = 0; i < kShots; ++i) {
        AssistEnemy e = Enemy(1, 0, metres, Toward(way(rng)) * speed);
        const V3 mid = e.body.at + V3{0, 5, 0} - kGun, meant = leads ? mid + e.velocity * std::max(MeetIn(mid, e.velocity, 500), 0.0f) : mid;
        V3 dir = Toward(YawDeg(meant) + off(rng), PitchDeg(meant) + off(rng));
        AssistHand h;
        if (help != Helped::No) dir = h.Step(kGun, dir, &e, 1, 0, 500, On(5, 12, help == Helped::WithLead)).dir;
        bool hit = false;
        for (float t = 0; t < 1.5f && !hit; t += 0.002f) {
            AssistBody b = e.body;
            b.at = b.at + e.velocity * t;
            V3 low, high;
            detail::Axis(b, &low, &high);
            const V3 p = kGun + dir * (500 * t);
            const float up = std::clamp(p.y, low.y, high.y);
            hit = Len(p - V3{low.x, up, low.z}) < b.radius;
        }
        hits += hit;
    }
    return 100.0f * hits / kShots;
}

void ShootingTests() {
    std::printf("---- shots at an enemy, made up: hits in a hundred, by hand / helped / helped with `assist lead on`\n");
    bool more = true, well = true;
    for (float spread : {1.0f, 3.0f, 6.0f})
        for (float metres : {80.0f, 200.0f})
            for (float speed : {0.0f, 80.0f}) {
                for (bool leads : {false, true}) {
                    if (leads && speed == 0) continue;
                    const float a = Hits(spread, metres, speed, Helped::No, leads), b = Hits(spread, metres, speed, Helped::Yes, leads), c = Hits(spread, metres, speed, Helped::WithLead, leads);
                    std::printf("      off by %.0f deg, %3.0f m, %2.0f m/s%s: %3.0f / %3.0f / %3.0f\n", spread, metres, speed, speed == 0 ? "" : leads ? ", the hand leads" : ", the hand does not lead", a, b, c);
                    more &= b >= a - 1 && c >= b - 1;
                    if (speed == 0) well &= spread > 3 || b > 95;
                    if (leads) well &= b >= std::min(1.3f * a, 60.0f);
                }
            }
    Check(more, "never fewer than by hand, whether the hand leads or not");
    Check(well, "nearly all at one that stands, and clearly more at one the hand leads");
}

// ---- The shoulders ---------------------------------------------------------------------------------------------------------------

constexpr V3 kEyes{0, 10, 0}, kTube{-2.2f, 9.3f, 3.9f}, kFront{0, 0, 1};  // looking along +Z: the right shoulder's muzzle

ShoulderIn Look(V3 toward, const std::vector<AssistEnemy>& e, uint64_t lock = 0, float speed = 800) {
    ShoulderIn in;
    in.sight = {kEyes, toward};
    in.muzzle = kTube;
    in.front = kFront;
    in.enemies = e.data();
    in.count = static_cast<int>(e.size());
    in.lock = lock;
    in.speed = speed;
    in.learning = !(speed > 0);
    in.gameYaw = 15, in.gamePitch = 20;
    return in;
}
ShoulderOut Shot(const ShoulderIn& in, const AssistSettings& s = On(), bool lead = true, const ReticleSettings& r = {}) { return ShoulderHand{}.Step(in, s, lead, r); }
// How near a shell of `speed` from the muzzle toward `at` comes to the body's axis, while that flies on.
float Passes(V3 at, const AssistEnemy& e, float speed) {
    V3 d;
    if (!Unit(at - kTube, &d)) return 1e9f;
    float least = 1e9f;
    for (float t = 0; t < 2; t += 0.0005f) {
        AssistBody b = e.body;
        b.at = b.at + e.velocity * t;
        V3 low, high;
        detail::Axis(b, &low, &high);
        const V3 p = kTube + d * (speed * t);
        const float y = std::clamp(p.y, low.y, high.y);
        least = std::min(least, Len(p - V3{b.at.x, y, b.at.z}));
    }
    return least;
}
// The game's own shot at the lock: the AC's front turned toward where the shell meets the target, by no more than its limits.
V3 GamesShot(const AssistEnemy& e, float speed) {
    V3 to = e.body.at + V3{0, e.body.height / 2, 0} - kTube;
    const float t = MeetIn(to, e.velocity, speed);
    if (t > 0) to = to + e.velocity * t;
    return kTube + Toward(std::clamp(YawDeg(to), -15.0f, 15.0f), std::clamp(PitchDeg(to), -20.0f, 20.0f)) * 100.0f;
}

void ShoulderTests() {
    std::printf("---- the shoulders\n");
    const std::vector<AssistEnemy> none;
    const ReticleSettings r;
    ReticleAim plain;
    AimAtReticle({kEyes, Toward(7, 2)}, kTube, kFront, 0, r, &plain);
    const ShoulderOut empty = Shot(Look(Toward(7, 2), none));
    Check(empty.to == ShoulderTo::Reticle && Same(empty.aim.point, plain.point), "nobody there: to the reticle, to the bit as without it");
    bool hits = true, better = false;
    for (float far_ : {15.0f, 30.0f, 60.0f, 150.0f, 350.0f})
        for (float beside : {0.0f, 2.0f, 4.5f}) {
            const std::vector<AssistEnemy> e{Enemy(1, 20, far_)};
            const V3 look = Toward(20 + beside, PitchDeg(V3{0, 5 - 10.0f, far_}));
            const ShoulderOut o = Shot(Look(look, e));
            AimAtReticle({kEyes, look}, kTube, kFront, 0, r, &plain);
            hits &= o.to == ShoulderTo::Enemy && o.who == 1 && Passes(o.aim.point, e[0], 800) < 3.4f;
            better |= Passes(plain.point, e[0], 800) > 3.5f;
        }
    Check(hits && better, "an enemy up to 4.5 deg beside the reticle, 15 to 350 m away: hit from the weapon's own muzzle");
    {
        const std::vector<AssistEnemy> close{Enemy(1, 0, 15)};
        const ShoulderOut o = Shot(Look(Toward(0, -18), close));
        AimAtReticle({kEyes, Toward(0, -18)}, kTube, kFront, 0, r, &plain);
        const float was = Misses(kTube, UnitOrFront(plain.point - kTube), close[0].body), is = Misses(kTube, UnitOrFront(o.aim.point - kTube), close[0].body);
        std::printf("      right under the reticle at 15 m: the shot passes its middle by %.2f m, without help by %.2f\n", is, was);
        Check(is < was && is < 1, "close by, right under the reticle: the weapon's place beside the eyes no longer shows");
    }
    {
        const std::vector<AssistEnemy> e{Enemy(1, -40, 200), Enemy(2, 30, 150)};
        const ShoulderOut away = Shot(Look(Toward(0), e, 1));
        Check(away.to == ShoulderTo::Lock && away.who == 1 && Passes(away.aim.point, e[0], 800) < 1 && Near(away.byDeg, 40, 2) && Near(away.bend.offDeg, 40, 2),
              "one locked, nobody under the reticle: to the lock's target, whole, past what the game turns (15 deg)");
        Check(Shot(Look(Toward(28), e, 1)).who == 2, "another under the reticle: that one, not the lock's");
        const ShoulderOut beside = Shot(Look(Toward(22), e, 1));
        Check(beside.who == 1 && Passes(beside.aim.point, e[0], 800) < 1, "... only beside it (7 deg): no half help past both, the lock's target");
        const ShoulderOut share = Shot(Look(Toward(22), e));
        Check(share.who == 2 && share.bend.share > 0 && share.bend.share < 1 && share.byDeg < 8, "... and with nothing locked: the arms' share of help");
        const std::vector<AssistEnemy> far_{Enemy(1, 85, 200), Enemy(2, -20, 150)};
        const ShoulderOut round = Shot(Look(Toward(0), far_, 1)), help = Shot(Look(Toward(-12), far_, 1));
        Check(round.to == ShoulderTo::Reticle && round.lockTooFar && help.who == 2 && help.lockTooFar, "the lock's target 85 deg round: past the limit, so the reticle, or who is near it");
        const std::vector<AssistEnemy> edge{Enemy(1, -10, 200), Enemy(2, 58, 200, Toward(148) * 80.0f)};
        Check(Shot(Look(Toward(58), edge, 1)).who == 1 && Shot(Look(Toward(58), edge)).who == 2, "the one under the reticle flies out past the limit: with a lock its target, not a miss of both");
        const std::vector<AssistEnemy> back{Enemy(1, -50, 200)};
        const ShoulderOut behind = Shot(Look(Toward(55), back, 1));
        Check(behind.who == 1 && Passes(behind.aim.point, back[0], 800) < 1, "it is behind the player's look, but the weapon reaches it: hit");
        Check(Shot(Look(Toward(0), e, 9)).to == ShoulderTo::Game && Shot(Look(Toward(0), e, 9)).why[0], "a lock's target that is not read: the game aims at it");
    }
    {
        const std::vector<AssistEnemy> e{Enemy(1, 10, 200, Toward(100) * 80.0f), Enemy(2, 45, 200, Toward(135) * 80.0f)};
        const ShoulderOut led = Shot(Look(Toward(10), e)), lock = Shot(Look(Toward(-30), e, 2)), not_ = Shot(Look(Toward(10), e), On(), false);
        Check(Passes(led.aim.point, e[0], 800) < 1 && Passes(lock.aim.point, e[1], 800) < 1 && led.bend.leadM > 15, "80 m/s across at 200 m: led, under the reticle and locked, and met");
        Check(Passes(not_.aim.point, e[0], 800) > 10, "`shoulder lead off`: behind it");
        const ShoulderOut near_ = Shot(Look(Toward(10), e, 1, 0)), wide = Shot(Look(Toward(-30), e, 2, 0));
        Check(near_.to == ShoulderTo::Game && near_.why[0], "the shells' speed not known, the target moves and is within the weapon's limits: this shot is the game's, and shows it");
        Check(wide.to == ShoulderTo::Lock && wide.bend.leadM == 0, "... past its limits: ours, at the target");
        ShoulderIn beam = Look(Toward(10), e, 1, 0);
        beam.learning = false;
        Check(Shot(beam).to == ShoulderTo::Lock && Shot(Look(Toward(10), {Enemy(1, 10, 200)}, 0, 0)).to == ShoulderTo::Enemy, "... a weapon without shells, or an enemy that stands: ours");
        Check(Shot(Look(Toward(10), e, 1, 90)).to == ShoulderTo::Game && Shot(Look(Toward(10), e, 0, 90)).bend.leadM == 0, "slow ones (missiles) with a lock: the game's; without: at the enemy, no lead");
    }
    {
        const std::vector<AssistEnemy> here{Enemy(1, 0, 4.5f)};
        const ShoulderOut o = Shot(Look(Toward(0), here, 1));
        Check(o.to == ShoulderTo::Reticle && Finite(o.aim.point), "one that stands in the muzzle: to the reticle, never backwards");
        ShoulderHand h;
        float jump = 0;
        V3 was{};
        const std::vector<AssistEnemy> e{Enemy(1, 0, 200)};
        for (float yaw = -20; yaw <= 20; yaw += 0.05f) {
            const V3 d = UnitOrFront(h.Step(Look(Toward(yaw), e), On(), true, r).aim.point - kTube);
            if (yaw > -20) jump = std::max(jump, AngleDeg(was, d));
            was = d;
        }
        std::printf("      the look 0.05 deg a step past an enemy: the shot %.2f deg at most\n", jump);
        Check(jump < 0.8f, "nothing locked, the look swept past an enemy: the shot follows without a jump");
    }
    // Against the game's own shot at its lock: made-up fights, both led with the shell's true speed.
    {
        std::mt19937 rng(82);
        std::uniform_real_distribution<float> u(-1, 1);
        int games = 0, ours = 0, lost = 0, same = 0, theirs = 0;
        bool sound = true;
        for (int i = 0; i < 4000; ++i) {
            const float yaw = u(rng) * 60, metres = 60 + 170 * (1 + u(rng));
            std::vector<AssistEnemy> e{Enemy(1, yaw, metres, V3{u(rng) * 80, u(rng) * 10, u(rng) * 80}), Enemy(2, u(rng) * 60, metres, V3{u(rng) * 80, 0, u(rng) * 80})};
            // The player looks somewhere: at one of them, or 25 to 75 deg off.
            const float look = i % 3 == 0 ? yaw + u(rng) * 3 : i % 3 == 1 ? u(rng) * 75 : YawDeg(e[1].body.at) + u(rng) * 3;
            const ShoulderOut o = Shot(Look(Toward(look, u(rng) * 4), e, 1));
            const bool game = Passes(GamesShot(e[0], 800), e[0], 800) < 3.5f;
            sound &= o.to != ShoulderTo::Game;
            const bool hit = o.who && Passes(o.aim.point, e[o.who - 1], 800) < 3.5f;
            games += game, ours += hit;
            same += o.who == 1, theirs += o.who == 2;
            lost += game && !hit;
            if (game && !hit)
                std::printf("      lost: to %s, who %d, lock at %.1f deg %.0f m flying (%.0f %.0f %.0f), other at %.1f, look %.1f, off %.1f share %.2f lead %.1f m, off front %.1f%s, passes %.1f m; the game's %.1f\n", ShoulderToText(o.to),
                            static_cast<int>(o.who), yaw, metres, e[0].velocity.x, e[0].velocity.y, e[0].velocity.z, YawDeg(e[1].body.at), look, o.bend.offDeg, o.bend.share, o.bend.leadM, o.aim.offFrontDeg, o.aim.limited ? " LIMITED" : "",
                            o.who ? Passes(o.aim.point, e[o.who - 1], 800) : -1.0f, Passes(GamesShot(e[0], 800), e[0], 800));
        }
        std::printf("      4000 locked shots at targets up to 60 deg off the front, 80 m/s: the game's hit %d, ours %d (%d at the lock's target, %d at the one under the reticle); lost %d that the game's hits\n", games, ours, same,
                    theirs, lost);
        Check(sound && lost == 0 && ours > games * 2, "never worse than the game's own shot, and more than twice as many hits");
    }
    {
        std::mt19937 rng(5);
        std::uniform_real_distribution<float> u(-1, 1);
        bool sound = true;
        for (int i = 0; i < 50000; ++i) {
            const std::vector<AssistEnemy> e{Enemy(1, u(rng) * 180, 200 * std::fabs(u(rng)), V3{u(rng), u(rng), u(rng)} * 300.0f), Enemy(2, u(rng) * 180, 60 * std::fabs(u(rng)))};
            const ShoulderOut o = Shot(Look(Toward(u(rng) * 180, u(rng) * 89), e, i % 3, i % 2 ? 1000 * std::fabs(u(rng)) : 0));
            if (o.to == ShoulderTo::Game) sound &= o.why[0] != 0;
            else sound &= Finite(o.aim.point) && Len(o.aim.point - kTube) > 2 && AngleDeg(o.aim.point - kTube, kFront) < r.limitDeg + 0.1f;
        }
        ShoulderIn bad = Look(Toward(0), none);
        bad.muzzle.x = NAN;
        ShoulderIn blind = Look({0, 0, 0}, none);
        Check(sound && Shot(bad).to == ShoulderTo::Game && Shot(blind).to == ShoulderTo::Game, "50 000 looks at anything anywhere: a place within 60 deg of the front, or the game's with a reason");
    }
    {
        SteadyRow w;
        Check(w.See(0, 0) == 0 && w.See(7, 10) == 7 && w.See(8, 1000) == 7 && w.See(8, 1040) == 7 && w.See(7, 1050) == 7 && w.See(8, 3000) == 7 && w.See(7, 3030) == 7,
              "a charged shot swaps the weapon's row for a moment: the same weapon");
        w.See(8, 5000);
        Check(w.See(8, 5999) == 7 && w.See(8, 6000) == 8 && w.See(0, 6100) == 8, "another row for a second: another weapon");
        ShellBook b;
        Check(b.Wants(7) && !b.Wants(0) && b.Speed(7) == 0, "shells: to be looked at");
        b.Add(7, 800), b.Add(8, 500), b.Add(7, 800), b.Add(7, 800);
        Check(b.Speed(7) == 800 && b.Speed(8) == 500 && !b.Wants(7) && b.Wants(8), "... each row's speed by itself, three shots of each");
        for (uint64_t x = 9; x < 20; ++x) b.Add(x, 100);
        Check(b.Speed(7) == 800 && !b.Wants(30), "... and no more than four rows");
        Check(GuessedMuzzle(0).x > 0 && GuessedMuzzle(1).x == -GuessedMuzzle(0).x && GuessedMuzzle(0).z < 0, "the first shot's muzzle: over its own shoulder, ahead");
    }
    const Config c = ParseConfig("aim slots\nshoulder reticle\nassist 5 12").config, off = ParseConfig("aim slots\nshoulder reticle\nassist 5 12\nassist shoulders off\nshoulder lead off").config;
    Check(c.Assists(1) && c.Assists(2) && c.Assists(3) && c.shoulderLead && !c.assist.lead, "`assist` with `shoulder reticle`: the shoulders too, and led; the arms not");
    Check(off.Assists(1) && !off.Assists(2) && !off.shoulderLead, "`assist shoulders off`, `shoulder lead off`");
    const Config only = ParseConfig("shoulder reticle\nassist 5 12").config, games = ParseConfig("aim slots\nassist 5 12").config;
    Check(only.Assists() && !only.Assists(0) && only.Assists(3) && !games.Assists(2), "... each only where the slot is ours");
    Check(!ParseConfig("assist shoulders maybe").errors.empty() && !ParseConfig("shoulder lead 3").errors.empty(), "... a slip is named");
}

}  // namespace

int main() {
    // Without motion controls the head aims: a lock draws only what homes on it, or what is not known yet
    Check(LockWhenLooking(7, 600, false) == 0 && LockWhenLooking(7, 0, false) == 0 && LockWhenLooking(7, 90, false) == 7 && LockWhenLooking(7, 0, true) == 7 && LockWhenLooking(0, 90, true) == 0 && LockWhenLooking(7, 600, true) == 0, "without motion controls: a lock draws no bullet and no beam to itself, only what homes");

    BendTests();
    LeadTests();
    ChoiceTests();
    WordTests();
    BookTests();
    ShootingTests();
    ShoulderTests();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
