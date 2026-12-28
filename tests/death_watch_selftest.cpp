// Who died, by what, from where (src/wreck/DeathWatch.h; docs/WRECK.md "The break and the motion"): the rule with made-up looks, and the
// reading over a made-up game's memory. Run:
//   build\bin\death_watch_selftest.exe
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "bridge_fake.h"
#include "wreck/DeathWatch.h"

using namespace rv::wreck;
namespace bridge = rv::bridge;
namespace L = rv::bridge::layout;

namespace {

void Check(bool ok, const std::string& what) { bridgetest::Check(ok, what.c_str()); }
std::string Num(double v) {
    char s[40];
    std::snprintf(s, sizeof(s), "%.4g", v);
    return s;
}
bool Near(V3 a, V3 b, float by = 1e-3f) { return Len(a - b) <= by; }

constexpr uint64_t kPlayer = 0x1410000001, kFoe = 0x1410000002, kOther = 0x1410000003;

// A fight at 80 looks a second: the player's AC at the origin, 6 m of eyes, an enemy ahead.
struct Fight {
    DeathRule rule;
    DeathFrame f;
    DeathLook foe;
    std::vector<Death> dead;
    uint64_t diedAt = 0, told = 0;
    std::function<void(Fight&)> each;

    Fight() {
        f.nowMs = 100000;
        f.player = kPlayer;
        foe.handle = kFoe;
        foe.ap = foe.apMost = 9000;
        foe.place = {0, 0, 80};
        foe.radius = 2;
        foe.height = 9;
    }
    void Run(int ms) {
        for (const uint64_t end = f.nowMs + static_cast<uint64_t>(ms); f.nowMs < end;) {
            f.nowMs += 12;
            if (each) each(*this);
            const size_t before = dead.size();
            rule.Step(f, {foe}, &dead);
            if (dead.size() > before && !told) told = f.nowMs;
        }
    }
    void Die(uint64_t by) {
        foe.ap = 0;
        foe.dead = true;
        foe.attacker = by;
        diedAt = f.nowMs;
    }
    int Late() const { return static_cast<int>(told - diedAt); }
};

// Hybrid mode: the game swings its own sword, and nobody but the trigger and the blow says so.
void OwnSlashTests() {
    auto kill = [](bool slash, float z, int blow, uint64_t by) {
        Fight g;
        g.foe.place = {0, 0, z};
        g.f.slash = slash;
        g.Run(400);
        g.foe.ap -= blow;
        g.Run(60);
        g.Die(by);
        g.Run(200);
        return g.dead.empty() ? Death{} : g.dead[0];
    };
    Fight whole;
    const int most = whole.foe.apMost;
    const Death d = kill(true, 9, most / 3, kPlayer);
    Check(d.by == By::Sword && !d.stab && d.strength > 0.9f, "own slash: beside the player, with a heavy blow: by the sword");
    Check(std::fabs(Len(d.normal) - 1) < 1e-3f && d.normal.y > 0.8f && std::fabs(Dot(d.normal, d.dir)) < 1e-3f, "own slash: a level cut, a little aslant");
    Check(kill(false, 9, most / 3, kPlayer).by == By::Gun, "own slash: no trigger was pulled: a gun");
    Check(kill(true, 60, most / 3, kPlayer).by == By::Gun, "own slash: 60 m away: a gun, though the trigger was pulled");
    Check(kill(true, 9, 0, 77).by == By::Other, "own slash: somebody else killed it: not ours");
    Fight shot;  // the last bullet of a rifle, at a sword's length
    shot.foe.place = {0, 0, 9};
    shot.foe.ap = 80;
    shot.f.slash = shot.f.shot = true;
    shot.Run(400);
    shot.Die(kPlayer);
    shot.Run(200);
    Check(shot.dead.size() == 1 && shot.dead[0].by == By::Gun, "own slash: a light blow is a bullet's, when a gun was fired");

    // run108, 10:31:14: an AC of 11250 with 1149 left. One strike of the pulse blade takes 836, the next the last 313: no tenth of its AP, and it burst.
    auto last = [](bool fired, bool slash) {
        Fight g;
        g.foe.place = {0, 0, 9};
        g.foe.apMost = 11250;
        g.foe.ap = 1149;
        g.f.slash = slash;
        g.f.shot = fired;
        g.Run(1500);
        g.foe.ap -= 836;
        g.Run(1200);
        g.Die(kPlayer);
        g.Run(200);
        return g.dead.size() == 1 ? g.dead[0].by : By::Other;
    };
    Check(last(false, true) == By::Sword, "own slash: the last strike takes only what was left, and is the sword's all the same");
    Check(last(true, true) == By::Gun, "own slash: ... with a gun firing as well a blow so light is the gun's");
    Check(last(false, false) == By::Gun, "own slash: ... and without the trigger it is a gun's");
    Fight both;  // the strike and the rifle at once: 836 of 11250 is a strike
    both.foe.place = {0, 0, 9};
    both.foe.apMost = 11250;
    both.foe.ap = 836;
    both.f.slash = both.f.shot = true;
    both.Run(400);
    both.Die(kPlayer);
    both.Run(200);
    Check(both.dead.size() == 1 && both.dead[0].by == By::Sword, "own slash: a strike's weight, while a gun fires too: the sword's");
}

void GunTests() {
    Fight g;
    g.f.gun[1] = {true, {1.5f, 5, 2}, Unit(V3{-1.5f, 0.5f, 78})};
    g.Run(500);
    Check(g.dead.empty(), "gun: alive, nothing");
    for (int i = 0; i < 6; ++i) {
        g.foe.ap -= 90;  // a rifle
        g.Run(120);
    }
    g.foe.ap = 40;
    g.Run(24);
    g.Die(kPlayer);
    g.Run(600);
    Check(g.dead.size() == 1, "gun: one death, once: " + Num(static_cast<double>(g.dead.size())));
    if (g.dead.empty()) return;
    const Death& d = g.dead[0];
    Check(d.by == By::Gun && !d.stab && d.handle == kFoe && Len2(d.normal) == 0, "gun: by a gun");
    Check(g.Late() <= 30, "gun: " + Num(g.Late()) + " ms late");
    Check(Near(d.dir, g.f.gun[1].dir), "gun: along the gun's ray");
    Check(std::fabs(d.at.x) < 2.1f && d.at.y > 1 && d.at.y < 9 && d.at.z > 77 && d.at.z < 80, "gun: hit on its near side: " + Num(d.at.y) + ", " + Num(d.at.z));

    // How strong: a rifle's bullet, a bazooka, a small machine by one shot.
    auto kill = [](int most, int left, std::vector<int> shots) {
        Fight k;
        k.foe.apMost = most;
        k.foe.ap = left;
        k.Run(300);
        for (int s : shots) {
            k.foe.ap -= s;
            k.Run(200);
        }
        k.Die(kPlayer);
        k.Run(100);
        return k.dead.empty() ? -1.0f : k.dead[0].strength;
    };
    const float rifle = kill(9000, 400, {90, 90, 90, 90}), bazooka = kill(9000, 1500, {}), late = kill(9000, 1700, {1650}), small = kill(470, 470, {});
    Check(rifle > 0.3f && rifle < 0.45f, "gun: a rifle on an AC: " + Num(rifle));
    Check(bazooka > 0.6f && bazooka < 0.8f, "gun: a bazooka: " + Num(bazooka));
    Check(std::fabs(late - bazooka) < 0.06f, "gun: a bazooka and a last scratch count as the bazooka: " + Num(late));
    Check(small == 1, "gun: a small machine by one shot: " + Num(small));

    // No gun points at it (missiles, a shot that flew for a second): from the player to it.
    Fight m;
    m.f.gun[0] = {true, {0, 5, 0}, {1, 0, 0}};
    m.foe.place = {30, 10, 40};
    m.Run(100);
    m.Die(kPlayer);
    m.Run(100);
    Check(m.dead.size() == 1 && Near(m.dead[0].dir, Unit(V3{30, 10.4f, 40}), 0.01f), "gun: none points at it: from the AC to the enemy");
    // A ray that is no ray.
    Fight n;
    n.f.gun[0] = {true, {NAN, 5, 0}, {0, 0, 1}};
    n.f.gun[1] = {true, {0, 5, 0}, {0, 0, 0}};
    n.Run(100);
    n.Die(kPlayer);
    n.Run(100);
    Check(n.dead.size() == 1 && Finite(n.dead[0].at) && std::fabs(Len(n.dead[0].dir) - 1) < 1e-3f, "gun: a ray of no numbers");
}

void OtherTests() {
    Fight g;
    g.Run(200);
    g.Die(kOther);
    g.Run(200);
    Check(g.dead.size() == 1 && g.dead[0].by == By::Other, "others: another's kill is not the player's");
    Fight s;
    s.Run(200);
    s.Die(~0ull);
    s.Run(200);
    Check(s.dead.size() == 1 && s.dead[0].by == By::Other, "others: a script's");
    Fight a;
    a.foe.hostile = false;
    a.Run(200);
    a.Die(kPlayer);
    a.Run(200);
    Check(a.dead.size() == 1 && a.dead[0].by == By::Other, "others: an ally by the player's stray shot is left whole");
    // One that lay there dead when it came in range, and one that flew off alive.
    Fight l;
    l.Die(kPlayer);
    l.Run(500);
    Check(l.dead.empty(), "others: dead when it was first seen");
    Fight o;
    o.Run(200);
    o.foe.gone = true;
    o.Run(500);
    Check(o.dead.empty(), "others: gone alive");
    // Its AP comes back: a boss between two halves of its fight.
    Fight b;
    b.foe.rises = true;
    b.Run(200);
    b.Die(kPlayer);
    b.Run(200);
    Check(b.dead.size() == 1 && b.dead[0].by == By::Other, "others: one that gets up again is not broken");
    Fight u;
    u.Run(200);
    u.Die(kPlayer);
    u.Run(100);
    Check(u.dead.size() == 1 && u.dead[0].by == By::Gun && u.rule.Risen().empty(), "rises: dead");
    u.foe.dead = false;
    u.foe.ap = 9000;
    int rose = 0;
    u.each = [&](Fight& x) { rose += static_cast<int>(x.rule.Risen().size()); };
    u.Run(120);
    Check(rose == 1, "rises: said once, when it has AP again: " + Num(rose));
    u.Die(kPlayer);
    u.Run(100);
    Check(u.dead.size() == 2 && u.dead[1].by == By::Gun, "rises: and it can die again");
}

void SwordTests() {
    // The hits' thread tells of the kill as it makes it; the slash's plane comes a frame later.
    const V3 plane = Unit(V3{0.3f, 1, 0.1f}), way = Unit(V3{1, -0.3f, 0});
    for (const bool late : {false, true}) {
        Fight g;
        g.foe.place = {0, 0, 9};
        g.f.swinging = true;
        g.f.blade = {0, 5, 6};
        g.f.gun[1] = {true, {0, 5, 0}, {0, 0, 1}};  // the other hand's gun points at it all the while
        g.Run(300);
        g.Die(kPlayer);
        // Our look may come before the hits' thread has published.
        const uint64_t published = g.f.nowMs + (late ? 14 : 0), slash = published + 20;
        g.each = [&](Fight& x) {
            if (x.f.nowMs < published) return;
            SwordKill k;
            k.tickMs = published;
            k.handle = kFoe;
            k.at = {0.5f, 5, 8};
            k.level = 0.9f;
            if (x.f.nowMs >= slash) {
                k.planed = true;
                k.normal = plane;
                k.dir = way;
            } else {
                k.normal = {1, 0, 0};
                k.dir = {0, 1, 0};
            }
            x.rule.Sword(k);
        };
        g.Run(400);
        const std::string name = late ? "sword, told late: " : "sword: ";
        Check(g.dead.size() == 1 && g.dead[0].by == By::Sword, name + "by the sword, not the gun, once");
        if (g.dead.empty()) continue;
        Check(Near(g.dead[0].normal, plane) && Near(g.dead[0].dir, way) && Near(g.dead[0].at, {0.5f, 5, 8}), name + "by the slash's own plane");
        Check(g.Late() <= 80 && std::fabs(g.dead[0].strength - 0.9f) < 1e-4f, name + Num(g.Late()) + " ms after");
    }
    // No slash is drawn (its file is off): the blade's own turning after 60 ms.
    Fight g;
    g.foe.place = {0, 0, 9};
    g.Run(200);
    g.Die(kPlayer);
    SwordKill k;
    k.tickMs = g.f.nowMs;
    k.handle = 0;  // not said: the one it is in
    k.at = {0.5f, 5, 8};
    k.normal = plane;
    k.dir = way;
    g.rule.Sword(k);
    g.Run(300);
    Check(g.dead.size() == 1 && g.dead[0].by == By::Sword && Near(g.dead[0].normal, plane) && g.Late() >= 60 && g.Late() <= 90, "sword: no slash: the blade's own plane, " + Num(g.Late()) + " ms after");
    // A stab: no plane, the way of the blade.
    Fight s;
    s.foe.place = {0, 0, 9};
    s.Run(200);
    s.Die(kPlayer);
    k.stab = k.planed = true;
    k.tickMs = s.f.nowMs;
    k.dir = {0, 0.1f, 2};
    s.rule.Sword(k);
    s.Run(100);
    Check(s.dead.size() == 1 && s.dead[0].stab && Len2(s.dead[0].normal) == 0 && Near(s.dead[0].dir, Unit(V3{0, 0.1f, 2})), "stab: along the blade, no plane");
    // One swing through two at once, and a gun's kill 30 m off in the same moment.
    DeathRule rule;
    DeathFrame f;
    f.nowMs = 5000;
    f.player = kPlayer;
    f.swinging = true;
    f.blade = {0, 5, 5};
    DeathLook a, b, c;
    a.handle = 11;
    b.handle = 12;
    c.handle = 13;
    a.ap = b.ap = c.ap = a.apMost = b.apMost = c.apMost = 100;
    a.place = {-2, 0, 6};
    b.place = {2, 0, 6};
    c.place = {0, 0, 40};
    std::vector<Death> dead;
    for (int i = 0; i < 10; ++i, f.nowMs += 12) rule.Step(f, {a, b, c}, &dead);
    for (DeathLook* x : {&a, &b, &c}) x->dead = true, x->ap = 0, x->attacker = kPlayer;
    for (uint64_t h : {11ull, 12ull}) {
        SwordKill q;
        q.tickMs = f.nowMs;
        q.handle = h;
        q.at = {0, 5, 6};
        q.dir = way;
        q.normal = plane;
        q.planed = true;
        rule.Sword(q);
    }
    for (int i = 0; i < 20; ++i, f.nowMs += 12) rule.Step(f, {a, b, c}, &dead);
    int swords = 0, guns = 0;
    for (const Death& d : dead) swords += d.by == By::Sword, guns += d.by == By::Gun && d.handle == 13;
    Check(dead.size() == 3 && swords == 2 && guns == 1, "two by one swing, a third by a gun: " + Num(swords) + " and " + Num(guns));
    // The object was taken away in the very moment of the sword's kill.
    Fight v;
    v.foe.place = {0, 0, 9};
    v.Run(200);
    SwordKill w;
    w.tickMs = v.f.nowMs;
    w.handle = kFoe;
    w.at = {0, 5, 8};
    w.planed = true;
    w.normal = plane;
    w.dir = way;
    v.rule.Sword(w);
    v.foe.gone = true;
    v.Run(100);
    Check(v.dead.size() == 1 && v.dead[0].by == By::Sword, "sword: gone in the moment of its death");
}

void SpeedTests() {
    // A boosting AC, 60 m/s aside; the player boosts too and nothing of that is in it.
    Fight g;
    g.each = [](Fight& x) {
        if (!x.foe.dead) x.foe.place.x += 60 * 0.012f;
    };
    g.Run(600);
    g.Die(kPlayer);
    g.Run(60);
    Check(g.dead.size() == 1 && Near(g.dead[0].speed, {60, 0, 0}, 1.5f), "speed: it went at " + Num(g.dead.empty() ? 0 : g.dead[0].speed.x));
    // In slow motion a second sword's kill: the place moves at 0.3, the enemy at the world's 60.
    Fight s;
    s.f.worldSpeed = 0.3f;
    s.each = [](Fight& x) {
        if (!x.foe.dead) x.foe.place.x += 60 * 0.3f * 0.012f;
    };
    s.Run(600);
    s.Die(kPlayer);
    s.Run(60);
    Check(s.dead.size() == 1 && Near(s.dead[0].speed, {60, 0, 0}, 1.5f), "speed: in slow motion it is the world's: " + Num(s.dead.empty() ? 0 : s.dead[0].speed.x));
    // Put elsewhere just before: no speed.
    Fight t;
    t.Run(600);
    t.foe.place = {500, 0, 80};
    t.Run(36);
    t.Die(kPlayer);
    t.Run(60);
    Check(t.dead.size() == 1 && Len(t.dead[0].speed) < 1, "speed: one that was put elsewhere: " + Num(t.dead.empty() ? 0 : Len(t.dead[0].speed)));
}

void PlaneTests() {
    // A level swing, the AC boosting at 200 m/s ahead and falling: the plane is the swing's all the same.
    const V3 travel{0, -0.5f, 2.8f};
    const float a = 0.2f, b = 0.32f;
    const V3 root0{0.5f, 5, 1}, root1 = root0 + travel + V3{0.05f, 0, 0};
    const V3 tip0 = root0 + V3{std::sin(a), 0, std::cos(a)} * 9, tip1 = root1 + V3{std::sin(b), 0, std::cos(b)} * 9;
    V3 dir, normal;
    Check(PlaneOfTurn(root1, tip1, root0, tip0, &dir, &normal) && std::fabs(normal.y) > 0.999f && dir.x > 0.9f, "a level swing out of a boost: normal " + Num(normal.y));
    Check(!PlaneOfTurn(root0 + travel, tip0 + travel, root0, tip0, &dir, &normal), "a blade that is only carried along cuts no plane");
    Check(!PlaneOfTurn(root0, root0, root0, tip0, &dir, &normal) && !PlaneOfTurn(root0, {NAN, 0, 0}, root0, tip0, &dir, &normal), "no blade");

    // The same blade carried along cuts all the same when it meets somebody (`rules contact`): the plane is its own and that of its way through them.
    const V3 blade = Unit(V3{0.8f, 0.2f, 0.6f});
    Check(PlaneOfWay({3, 0, 150}, blade, false, &dir, &normal) && std::fabs(Len(normal) - 1) < 1e-3f && std::fabs(Dot(normal, blade)) < 1e-3f && std::fabs(Dot(normal, dir)) < 1e-3f &&
              std::fabs(Dot(dir, blade)) < 1e-3f && dir.z > 0.7f,
          "carried through somebody at 150 m/s: a plane, with the blade and its way in it");
    Check(PlaneOfWay(blade * 90, blade, true, &dir, &normal) && Len(normal) == 0 && Dot(dir, blade) > 0.999f, "the point first: no plane, and the way is the blade's");
    Check(!PlaneOfWay({}, blade, false, &dir, &normal) && !PlaneOfWay({0, 0, 90}, {}, false, &dir, &normal) && !PlaneOfWay(blade * 90, blade, false, &dir, &normal) &&
              !PlaneOfWay({NAN, 0, 0}, blade, false, &dir, &normal),
          "its way not known, or along itself: none");
}

void GroundTests() {
    // An AC walks up a slope of 0.2 along x and back, 12 m aside.
    GroundTrail t;
    for (int i = 0; i < 400; ++i) {
        const float x = 0.2f * static_cast<float>(i);
        t.Stand({x, 100 + 0.2f * x, 0});
        t.Stand({80 - x, 100 + 0.2f * (80 - x), 12});
    }
    Check(t.Count() > 40 && t.Count() < 60, "ground: a place every few metres: " + Num(static_cast<double>(t.Count())));
    const V3 origin{40, 108, 6};
    GroundPatch g;
    t.Near(origin, 60, &g.at);
    float h = 0;
    V3 n;
    Check(GroundPatch::Fn(&g, {0, 5, 0}, &h, &n) && std::fabs(h) < 0.15f && std::fabs(n.x + 0.19f) < 0.03f && std::fabs(n.z) < 0.02f, "ground: between two trails: " + Num(h) + ", leaning " + Num(n.x));
    Check(g.Under({12, 9, 3}, &h, &n) && std::fabs(h - 2.4f) < 0.25f, "ground: 12 m up the slope: " + Num(h));
    Check(!g.Under({0, 5, 60}, &h, &n), "ground: where nobody was nothing is known");
    // Feet in one row say nothing of the slope across.
    GroundTrail row;
    for (int i = 0; i < 20; ++i) row.Stand({4.0f * static_cast<float>(i), 0.05f * static_cast<float>(i % 2), 0.3f * static_cast<float>(i % 2)});
    row.Near({40, 0, 0}, 60, &g.at);
    Check(g.Under({0, 2, 8}, &h, &n) && std::fabs(h) < 0.2f && n.y > 0.995f, "ground: beside a single row: level");
    // A bridge 20 m over a road.
    GroundTrail two;
    for (int i = 0; i < 10; ++i) {
        two.Stand({4.0f * static_cast<float>(i), 0, 0});
        two.Stand({20, 20, 4.0f * static_cast<float>(i) - 20});
    }
    two.Near({20, 0, 0}, 60, &g.at);
    Check(g.Under({0.5f, 22, 1}, &h, &n) && std::fabs(h - 20) < 0.3f && n.y > 0.99f, "ground: on the bridge: " + Num(h));
    Check(g.Under({1, 6, 1}, &h, &n) && std::fabs(h) < 0.3f, "ground: under the bridge");
    Check(g.Under({1, 14, 1}, &h, &n) && std::fabs(h) < 0.3f, "ground: just under the bridge it is still the road");
    for (int i = 0; i < 6000; ++i) two.Stand({static_cast<float>(i) * 5, 0, 900});
    two.Stand({NAN, 0, 0});
    Check(two.Count() == GroundTrail::kMost, "ground: the oldest go");

    Fight f;
    f.foe.air = 2;
    f.Run(100);
    f.Die(kPlayer);
    f.Run(100);
    Check(f.dead.size() == 1 && f.dead[0].flying, "ground: killed in the air: said");
}

// ---- Over the game's memory ---------------------------------------------------------------------------------------------------

struct World {
    static constexpr uintptr_t kHeap = 0x2A000000000ull;
    static constexpr uint64_t kWcm = kHeap + 0x1000, kSets = kHeap + 0x10000, kSet = kHeap + 0x10800, kPlaces = kHeap + 0x11000, kFirst = kHeap + 0x20000;
    bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    bridge::AddressTable t;
    bridge::Memory m;
    int count = 0;
    uint64_t player, enemy;

    World() : m(&space, img) {
        space.Add(img.base + 0x4E0F000, 0x1000, true, true, false);
        space.Add(img.base + 0x4CB3000, 0x3000, true, true, false);
        space.Add(kHeap, 0x100000, true, true, false);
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
        player = Add(bridge::rva1900::kPlayerInsVtable, 1, 9000, {0, 0, 0});
        enemy = Add(0x3833BB8, 5, 470, {0, 0, 30});
        space.Put<uint64_t>(kWcm + L::kWorldChrManPlayer, player);
        space.Put<int32_t>(kWcm + L::kWcmSetCount, 1);
        space.Put<uint64_t>(kWcm + L::kWcmSets, kSets);
        space.Put<uint64_t>(kSets, kSet);
        space.Put<uint64_t>(kSet, img.base + 0x3837A18);
        space.Put<int32_t>(kSet + L::kSetCount, 2);
        space.Put<uint64_t>(kSet + L::kSetPlaces, kPlaces);
        space.Put<uint64_t>(kPlaces, player);
        space.Put<uint64_t>(kPlaces + L::kSetPlaceSize, enemy);
        Air(player, 0);
        Air(enemy, 0.5f);
    }
    uint64_t Add(uint32_t vt, uint8_t team, int ap, V3 at) {
        const uint64_t c = kFirst + 0x8000ull * static_cast<uint64_t>(count++);
        const uint64_t table = c + 0x1000, data = c + 0x1400, action = c + 0x1900, stagger = c + 0x1B00, physics = c + 0x2000, ctrl = c + 0x2800, state = c + 0x2A00,
                       entry = c + 0x2B00, effects = c + 0x2C00;
        space.Put<uint64_t>(c + L::kChrEffects, effects);
        space.Put<uint64_t>(c, img.base + vt);
        space.Put<uint64_t>(c + L::kChrHandle, kPlayer + static_cast<uint64_t>(count) - 1);
        space.Put<uint64_t>(c + L::kChrEntry, entry);
        space.Put<uint8_t>(entry + L::kEntryLoad, 4);
        space.Put<uint64_t>(c + L::kChrCtrl, ctrl);
        space.Put<uint64_t>(ctrl + L::kCtrlState, state);
        space.Put<uint8_t>(c + L::kChrTeam, team);
        space.Put<uint64_t>(c + L::kChrLastAttacker, ~0ull);
        space.Put<uint64_t>(c + L::kChrModules, table);
        const struct {
            uint32_t slot;
            uint64_t module;
        } modules[] = {{L::kModuleData, data}, {L::kModuleAction, action}, {L::kModuleStagger, stagger}, {L::kModulePhysics, physics}};
        for (const auto& x : modules) {
            space.Put<uint64_t>(table + x.slot, x.module);
            space.Put<uint64_t>(x.module + L::kModuleChr, c);
        }
        space.Put<uint64_t>(data, img.base + bridge::rva1900::kChrDataVtable);
        space.Put<int32_t>(data + L::kDataAp, ap);
        space.Put<int32_t>(data + L::kDataApMax, ap);
        space.Put<uint32_t>(physics + L::kPhysicsStateMatch, 9);
        const float p[3] = {at.x, at.y, at.z};
        for (int i = 0; i < 3; ++i) space.Put<float>(physics + L::kPhysicsPos + i * 4ull, p[i]);
        return c;
    }
    void Air(uint64_t c, float s) {
        space.Put<float>(c + 0x2000 + L::kPhysicsAirTime, s);
        space.Put<uint8_t>(c + 0x2000 + L::kPhysicsTouches, s > 0 ? 0 : 1);
    }
    void Ap(uint64_t c, int ap) { space.Put<int32_t>(c + 0x1400 + L::kDataAp, ap); }
};

void ReaderTests() {
    for (const int how : {0, 1, 2, 3}) {
        World w;
        DeathReader reader;
        DeathRule rule;
        DeathFrame f;
        f.nowMs = 1000;
        std::vector<DeathLook> looks;
        std::vector<Death> dead;
        auto run = [&](int ms) {
            for (const uint64_t end = f.nowMs + static_cast<uint64_t>(ms); f.nowMs < end; f.nowMs += 12) {
                Check(reader.Look(w.m, w.t, 400, &f, &looks), "memory: in play");
                rule.Step(f, looks, &dead);
            }
        };
        run(400);
        Check(looks.size() == 1 && looks[0].handle == kFoe && looks[0].ap == 470 && !looks[0].dead && f.player == kPlayer && Near(looks[0].place, {0, 0, 30}),
              "memory: the enemy is seen, the player is not one");
        // Only the player touches the ground: that is the only ground known.
        Check(reader.trail.Count() == 1 && looks[0].air == 0.5f, "memory: who stands on the ground, and who flies: " + Num(static_cast<double>(reader.trail.Count())));
        // Carried by something (a lift, a scene) is not standing.
        w.space.Put<float>(w.enemy + 0x2000 + L::kPhysicsAirTime, 0);
        run(240);
        Check(reader.trail.Count() == 1, "memory: one that is carried says nothing of the ground");
        const auto before = w.space.regions[2].bytes;
        run(24);
        Check(w.space.regions[2].bytes == before, "memory: nothing is written");
        // How the game takes one down: who hit it, then the AP, then the bit.
        w.space.Put<uint64_t>(w.enemy + L::kChrLastAttacker, how == 1 ? kOther : kPlayer);
        w.Ap(w.enemy, 0);
        w.space.Put<uint8_t>(w.enemy + L::kChrDying, 1);
        if (how == 2) w.space.Put<uint8_t>(w.enemy + 0x1400 + L::kDataFlags, L::kDataCannotDie);  // its AP comes back
        if (how == 3) w.space.Put<uint8_t>(w.enemy + L::kChrTeam, 3);                              // an ally
        const uint64_t at = f.nowMs;
        run(200);
        Check(dead.size() == 1 && dead[0].handle == kFoe && dead[0].tickMs <= at + 12, "memory: the death is seen at the next look, once");
        if (!dead.empty()) Check(dead[0].by == (how == 0 ? By::Gun : By::Other), "memory: by the player's gun only when it was: case " + Num(how));
        if (how == 0 && !dead.empty()) {
            Check(dead[0].strength == 1, "memory: 470 AP by one shot is a strong one");
            w.Ap(w.enemy, 470);
            w.space.Put<uint8_t>(w.enemy + L::kChrDying, 0);
            f.nowMs += 12;
            reader.Look(w.m, w.t, 400, &f, &looks);
            rule.Step(f, looks, &dead);
            Check(rule.Risen().size() == 1 && rule.Risen()[0] == kFoe, "memory: its AP comes back: said");
        }
        w.space.Put<uint64_t>(w.kWcm + L::kWorldChrManPlayer, 0);
        Check(!reader.Look(w.m, w.t, 400, &f, &looks) && looks.empty(), "memory: no player, no play");
    }
}

}  // namespace

int main() {
    OwnSlashTests();
    GunTests();
    OtherTests();
    SwordTests();
    SpeedTests();
    PlaneTests();
    GroundTests();
    ReaderTests();
    std::printf(bridgetest::g_failures ? "\n%d FAILED\n" : "\nall ok\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
