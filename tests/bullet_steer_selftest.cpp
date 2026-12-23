// `bend flight` (src/aim/BulletSteer.h, src/bridge/BulletFlight.h, docs/AIM-ASSIST.md 7): the curve, hits with it and with the bend at the muzzle over the shots of the
// logs, both hands, and the memory's rules, over a small game that moves bullets in fake memory as the real one does (+0x690D80). Run:
//   build\bin\bullet_steer_selftest.exe
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <vector>

#include "aim/AimConfig.h"
#include "aim/BulletSteer.h"
#include "bridge/Status.h"
#include "bridge_fake.h"

using namespace rv;
using namespace rv::shots;
using namespace rv::bridge;
using bridgetest::Check;

namespace {

V3 Toward(float yawDeg, float pitchDeg = 0) {
    const float y = yawDeg / kDegPerRad, p = pitchDeg / kDegPerRad;
    return {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
}
constexpr V3 kGun{0, 5, 0};
AssistSettings On() {
    AssistSettings s;
    s.on = true;
    return s;
}
AssistEnemy Enemy(uint64_t handle, V3 at, V3 velocity = {}) {
    AssistEnemy e;
    e.handle = handle;
    e.body.at = at;
    e.velocity = velocity;
    return e;
}
// Between two places of a bullet: how near it came to the body's axis, less its radius (a hit: under 0).
float Beside(V3 a, V3 b, const AssistBody& body) {
    float least = 1e9f;
    V3 low, high;
    detail::Axis(body, &low, &high);
    for (int i = 0; i <= 8; ++i) {
        const V3 p = a + (b - a) * (i / 8.0f);
        least = std::min(least, Len(p - V3{low.x, std::clamp(p.y, low.y, high.y), low.z}) - body.radius);
    }
    return least;
}

// ---- The curve by itself ----------------------------------------------------------------------------------------------------

struct Curve {
    bool hit = false;
    float turned = 0, sharpest = 0, back = 0, most = 0;  // degrees: in all, a metre, turned back, off the barrel at the most
    float along10 = 0;                                   // metres beside the barrel's line after 10 m
    bool same = true;                                    // its speed is, bit for bit, what it left with
};
// One shot at an enemy, the bullet turned once a frame. `muzzle`: bent at the muzzle instead, as before.
Curve Fire(V3 ray, AssistEnemy e, float speed, bool muzzle, float hz = 72, const AssistSettings& s = On(), const std::function<void(AssistEnemy&, float)>& moves = {}) {
    Curve c;
    AssistHand hand;
    const Bend b = hand.Step(kGun, ray, &e, 1, 0, speed, s);
    FlightGoal goal;
    if (hand.Held() == e.handle) goal = GoalOf(kGun, ray, e, speed, s);
    const V3 born = muzzle ? b.dir : ray;
    V3 p = kGun, v = born * speed;
    const V3 v0 = v;
    bool over = muzzle || !goal.who;
    const float dt = 1 / hz;
    for (float t = 0; t < 3 && Len(p - kGun) < 700; t += dt) {
        const V3 was = p;
        p = p + v * dt;
        if (moves) moves(e, dt);
        else e.body.at = e.body.at + e.velocity * dt;
        if (Beside(was, p, e.body) < 0) c.hit = true;
        if (const V3 d = p - kGun; Len(d) < 14) c.along10 = Len(d - ray * Dot(d, ray));
        if (c.hit) break;
        if (over) continue;
        const FlightTurn turn = TurnToward(p, v, speed * dt, GoalNow(goal, e, p, v), born);
        if (turn.over) {
            over = true;
            continue;
        }
        const float off = AngleDeg(born, v), then = AngleDeg(born, turn.speed);
        c.back = std::max(c.back, off - then);
        c.turned += AngleDeg(v, turn.speed);
        c.sharpest = std::max(c.sharpest, turn.byDeg / (speed * dt));
        c.most = std::max(c.most, then);
        v = turn.speed;
    }
    c.same = !std::memcmp(&v, &v0, sizeof(v));
    return c;
}

void CurveTests() {
    std::printf("---- the curve\n");
    bool hits = true, gentle = true, never = true, straight = true, near10 = true;
    for (float metres : {50.0f, 150.0f, 400.0f})
        for (float speed : {300.0f, 530.0f, 700.0f}) {
            Curve worst;
            for (float beside : {0.0f, 2.0f, 5.0f}) {  // degrees beside its body
                const float half = std::asin(3.5f / metres) * kDegPerRad;
                const Curve c = Fire(Toward(beside ? half + beside : 0), Enemy(7, {0, 0, metres}), speed, false);
                hits &= c.hit;
                gentle &= c.sharpest <= kMostTurnPerMetre + 1e-4f;
                never &= c.back < 0.01f;
                near10 &= c.along10 < 0.35f;
                if (!beside) straight &= c.same;
                if (c.turned > worst.turned) worst = c;
            }
            std::printf("      5 deg beside it, %3.0f m, %3.0f m/s: turned %.1f deg in all, %.3f a metre at the sharpest, %.2f m beside the barrel's line at the first look\n", metres, speed, worst.turned, worst.sharpest, worst.along10);
        }
    Check(hits, "within the first angle it arrives, at 50, 150 and 400 m, at 300, 530 and 700 m/s");
    Check(gentle && never, "never more sharply than the limit, and never back again");
    Check(straight, "a gun that points at the enemy: its bullet is not touched, to the bit");
    Check(near10, "it leaves along the barrel: at most 0.35 m off its line after 10 m");
    const Curve far = Fire(Toward(20), Enemy(7, {0, 0, 150}), 530, false), none = Fire(Toward(3), Enemy(7, {0, 0, -150}), 530, false);
    Check(far.same && none.same && !far.hit, "an enemy too far beside, or behind: dead straight");
    bool moving = true, still = true;
    for (float yaw : {0.0f, 60.0f, 90.0f, 180.0f, 270.0f})
        for (float hz : {36.0f, 72.0f, 120.0f}) {
            const Curve c = Fire(Toward(3), Enemy(7, {0, 0, 150}, Toward(yaw) * 80.0f), 530, false, hz);
            moving &= c.hit;
            still &= c.back < 0.3f && c.sharpest <= kMostTurnPerMetre + 1e-4f;
        }
    Check(moving && still, "an enemy that flies on at 80 m/s any way: hit, at 36, 72 and 120 frames a second");
    // The turns in one frame are the way's, not the look's: TurnToward with nonsense changes nothing.
    const V3 v{0, 0, 500};
    const auto same = [&](const FlightTurn& t) { return !std::memcmp(&t.speed, &v, sizeof(v)); };
    Check(same(TurnToward({NAN, 0, 0}, v, 7, {0, 0, 100}, {0, 0, 1})) && same(TurnToward({}, v, 0, {9, 0, 100}, {0, 0, 1})) && TurnToward({}, v, 7, {0, 0, -100}, {0, 0, 1}).over &&
              TurnToward({}, v, 7, {0, 0, 5}, {0, 0, 1}).over,
          "no numbers, no step: nothing; there, or past it: over");
    const FlightTurn keep = TurnToward({}, Toward(5) * 500.0f, 7, Toward(0) * 200.0f, Toward(0));
    const FlightTurn on = TurnToward({}, Toward(5) * 500.0f, 7, Toward(9) * 200.0f, Toward(0));
    Check(!(keep.byDeg > 0) && on.byDeg > 0 && std::fabs(Len(on.speed) - 500) < 0.01f, "what it has turned it keeps; on the same way it turns on, as fast as before");
}

// ---- Does it hit as often? ----------------------------------------------------------------------------------------------------

// Runs 82 to 90 (2026-12-22 and 23): each second with shots that got help: metres to the enemy, tenths of a degree the hand was off its body, shots.
constexpr int kLogged[][3] = {
    {156,20,2},{188,42,10},{162,21,2},{374,34,3},{170,0,9},{144,52,10},{60,33,9},{76,0,6},{224,8,4},{174,0,3},{110,0,2},{112,85,4},{163,0,1},{164,6,5},{174,112,1},{214,84,1},{183,100,10},{300,81,4},
    {158,0,1},{243,14,1},{66,0,3},{38,14,2},{74,76,1},{110,9,8},{85,0,6},{87,28,1},{52,0,3},{258,99,10},{126,57,1},{67,102,2},{205,0,2},{188,2,10},{124,5,7},{146,0,3},{180,1,7},{185,6,10},
    {145,14,2},{280,63,3},{111,26,3},{158,12,1},{99,0,6},{59,30,10},{79,73,10},{387,83,3},{335,35,2},{234,0,3},{181,99,2},{145,0,3},{131,11,5},{237,11,5},{176,24,10},{133,24,10},{168,21,5},{275,8,5},
    {352,38,7},{235,36,10},{166,0,10},{135,118,1},{53,0,9},{78,40,6},{160,55,6},{91,41,4},{308,0,1},{244,21,6},{204,13,8},{154,93,10},{341,0,1},{399,0,3},{242,0,1},{206,0,2},{161,80,1},{215,7,1},
    {140,30,5},{131,0,3},{150,0,2},{40,0,1},{285,57,6},{57,37,1},{119,0,2},{386,24,6},{336,0,10},{309,10,6},{348,67,2},{211,4,5},{246,36,3},{188,0,2},{194,14,7},{183,0,2},{337,97,1},{227,21,1},
    {189,67,2},{109,67,2},{66,58,2},{133,37,1},{369,28,2},{185,74,1},{116,5,1},{219,52,1},{316,31,1},{285,18,1},{236,38,1},{155,20,1}};

enum class Way { Hand, Muzzle, Flight };
// Every logged shot twenty times, the hand off to any side, at an enemy that stands, keeps its way at `fly` m/s, or swerves (a new way every 0.6 s).
float LoggedHits(Way way, float fly, bool swerves, float speed, bool mirrored = false, float* turned = nullptr, float* sharp = nullptr) {
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> round(0, 360);
    int hits = 0, shots = 0;
    float sum = 0;
    const float x = mirrored ? -1.0f : 1.0f;
    for (const auto& l : kLogged)
        for (int i = 0; i < l[2] * 20; ++i) {
            const float metres = static_cast<float>(l[0]), side = round(rng) / kDegPerRad, half = l[1] ? std::asin(3.5f / metres) * kDegPerRad : 0, off = half + l[1] / 10.0f;
            V3 ray = Toward(off * std::cos(side), off * std::sin(side) * (l[1] ? 1.0f : 0.0f));
            const float to = round(rng);
            V3 flies = Toward(to) * fly;
            ray.x *= x, flies.x *= x;
            AssistEnemy e = Enemy(7, {0, 0, metres}, flies);
            float next = 0.3f;
            const auto swerve = [&](AssistEnemy& n, float dt) {
                n.body.at = n.body.at + n.velocity * dt;
                if ((next -= dt) > 0) return;
                next = 0.6f;
                n.velocity = Toward(round(rng)) * fly;
                n.velocity.x *= x;
            };
            AssistSettings s = On();
            if (way == Way::Hand) s.fullDeg = 0, s.noneDeg = 0.0001f;
            const Curve c = Fire(ray, e, speed, way != Way::Flight, 72, s, swerves ? std::function<void(AssistEnemy&, float)>(swerve) : nullptr);
            hits += c.hit;
            ++shots;
            sum += c.turned;
            if (sharp) *sharp = std::max(*sharp, c.sharpest);
        }
    if (turned) *turned = sum / static_cast<float>(shots);
    return 100.0f * hits / static_cast<float>(shots);
}

void HitTests() {
    std::printf("---- the shots of runs 82 to 90, made up from their distances and angles: hits in a hundred by hand / bent at the muzzle / turned on the way\n");
    bool asMany = true, alike = true;
    for (float speed : {300.0f, 530.0f, 700.0f})
        for (int k = 0; k < 4; ++k) {
            const float fly = k == 0 ? 0.0f : k == 1 ? 40.0f : 80.0f;
            const bool swerves = k == 3;
            float turned = 0, sharp = 0;
            const float a = LoggedHits(Way::Hand, fly, swerves, speed), b = LoggedHits(Way::Muzzle, fly, swerves, speed), c = LoggedHits(Way::Flight, fly, swerves, speed, false, &turned, &sharp);
            std::printf("      %3.0f m/s, the enemy %s %2.0f m/s: %3.0f / %3.0f / %3.0f   (turned %.1f deg in all on average, %.2f a metre at the sharpest)\n", speed, k == 0 ? "stands,        " : swerves ? "swerves at     " : "keeps its way at", fly, a, b, c, turned, sharp);
            asMany &= c >= b - 0.5f && c >= a - 0.5f;
            alike &= std::fabs(LoggedHits(Way::Flight, fly, swerves, speed, true) - c) < 0.6f;
        }
    Check(asMany, "turned on the way: as many as bent at the muzzle, or more, whatever the enemy does");
    Check(alike, "the left hand and the right one, mirrored: the same");
}

// ---- A small game of bullets ------------------------------------------------------------------------------------------------------

struct Game {
    static constexpr uintptr_t kHeap = 0x2A000000000ull, kPool = 0x2B000000000ull;
    static constexpr uint64_t kMgr = kHeap + 0x100, kPlayer = kHeap + 0x1000, kRow = kHeap + 0x3000, kStates = kHeap + 0x4000, kMe = 0x0001001E11223344ull, kFoe = 0x0001001E99999999ull;
    ImageLayout img = bridgetest::Ac6Layout();
    struct Space : bridgetest::FakeSpace {
        std::function<void()> before;  // runs just before the next swap: the game's own thread
        int swaps = 0;
        bool RawSwap64(uintptr_t a, uint64_t was, uint64_t now64, uint64_t* seen) override {
            ++swaps;
            if (before) {
                const auto f = before;
                before = nullptr;
                f();
            }
            return FakeSpace::RawSwap64(a, was, now64, seen);
        }
    } space;
    AddressTable t;
    Memory m;
    std::vector<int> live;  // the newest first

    Game() : m(&space, img) {
        space.Add(img.base + 0x4E09000, 0x1000, true, true, false);
        space.Add(kHeap, 0x8000, true, true, false);
        space.Add(kPool, static_cast<size_t>(layout::kPoolCount) * layout::kBulletSize, true, true, false);
        t.knownBuild = true;
        t.base = img.base;
        for (int i = 0; i < kAddrCount; ++i) t.at[i] = {AddrState::Ok, Defs()[i].rva, ""};
        space.Put<uint64_t>(img.base + rva1900::kBulletManager, kMgr);
        space.Put<uint64_t>(kMgr, kPool);
        const int32_t states[6] = {1, 2, 4, 5, 5, 5};
        space.Put(kStates, states);
        for (uint32_t i = 0; i < layout::kPoolCount; ++i) {
            space.Put<uint64_t>(At(static_cast<int>(i)), img.base + rva1900::kBulletInsVtable);
            space.Put<uint64_t>(At(static_cast<int>(i)) + 8, ((0xC000ull | 1) << 14) | i);
        }
    }
    static uint64_t At(int i) { return kPool + static_cast<uint64_t>(i) * layout::kBulletSize; }
    template <class T>
    T Get(uint64_t a) {
        T v{};
        std::memcpy(&v, space.Find(a)->bytes.data() + (a - space.Find(a)->base), sizeof(T));
        return v;
    }
    uint64_t Handle(int i) { return Get<uint64_t>(At(i) + 8); }
    V3 Speed(int i) { return Get<V3>(At(i) + 0x80); }
    V3 Place(int i) { return Get<V3>(At(i) + 0x30); }
    void Link() {
        space.Put<uint64_t>(kMgr + 8, live.empty() ? 0 : At(live[0]));
        for (size_t k = 0; k < live.size(); ++k) space.Put<uint64_t>(At(live[k]) + 0x128, k + 1 < live.size() ? At(live[k + 1]) : 0);
    }
    void Shoot(int i, V3 from, V3 v, int slot, uint64_t owner = kMe, int homing = 0, V3 carried = {}) {
        const uint64_t a = At(i);
        space.Put(a + 0x10, from);
        space.Put(a + 0x20, from);
        space.Put(a + 0x30, from);
        space.Put(a + 0x60, v);
        space.Put(a + 0x70, carried);
        for (uint32_t off : {0x80u, 0xA0u}) space.Put(a + off, v + carried);
        space.Put<uint64_t>(a + 0x110, kStates);
        space.Put<uint32_t>(a + 0x194, 1);
        space.Put<float>(a + 0x1A0, 0);
        space.Put<uint8_t>(a + 0x22C, 9);
        space.Put<uint64_t>(a + 0x2F8, kRow + (homing ? 0x400 : 0) + 1);  // (a row need not start on 8 bytes)
        space.Put<int16_t>(kRow + 0x400 + 1 + 0x92, static_cast<int16_t>(homing ? homing : 0));
        space.Put<uint64_t>(a + 0xCE0, owner);
        space.Put<uint8_t>(a + 0x12F8, static_cast<uint8_t>(slot));
        live.insert(live.begin(), i);
        Link();
    }
    // It ends, and its place gets its next handle.
    void End(int i) {
        const uint64_t h = Handle(i);
        space.Put<uint64_t>(At(i) + 8, (h & 0x3FFF) | (((((h >> 14) & 0x3FFF) + 1) & 0x3FFF) << 14) | (h & 0xFFFFFFFFF0000000ull));
        space.Put<uint8_t>(At(i) + 0x22C, 8);
        live.erase(std::find(live.begin(), live.end(), i));
        Link();
    }
    void Frame(float dt) {
        for (int i : live) {
            const uint64_t a = At(i);
            const V3 v = Speed(i), p = Place(i);
            space.Put<float>(a + 0x1A0, Get<float>(a + 0x1A0) + dt);
            space.Put(a + 0xA0, v);
            space.Put(a + 0x20, p);
            space.Put(a + 0x30, p + v * dt);
        }
    }
    LiveBullets Bullets() { return LiveBullets::Find(m, t); }
    std::vector<uint8_t> Bytes(int i) {
        const auto* r = space.Find(kPool);
        const auto at = r->bytes.begin() + static_cast<ptrdiff_t>(i) * layout::kBulletSize;
        return {at, at + layout::kBulletSize};
    }
};

// Our side of it: one hand's ray, the enemies, and a look every 2 ms.
struct Us {
    BulletSteer steer;
    FlightStats st;
    std::vector<AssistEnemy> enemies;
    uint64_t now = 100000;
    int weapon = 5;
    void Aim(int side, V3 origin, V3 ray) {
        AssistHand hand;
        hand.Step(origin, ray, enemies.data(), static_cast<int>(enemies.size()), 0, 530, On());
        FlightGoal goal;
        for (const AssistEnemy& e : enemies)
            if (e.handle == hand.Held()) goal = GoalOf(origin, ray, e, 530, On());
        steer.Weapon(side, weapon);
        steer.Aimed(side, origin, ray, goal, now);
    }
    void Look(Game& g, bool write = true) {
        now += 2;
        steer.Tick(g.Bullets(), Game::kMe, enemies.data(), static_cast<int>(enemies.size()), now, write, &st);
    }
    // Frames of the game with seven looks each.
    void Run(Game& g, int frames, bool write = true, const std::function<void(int)>& each = {}) {
        for (int f = 0; f < frames; ++f) {
            g.Frame(1 / 72.0f);
            for (AssistEnemy& e : enemies) e.body.at = e.body.at + e.velocity * (1 / 72.0f);
            if (each) each(f);
            for (int i = 0; i < 7; ++i) Look(g, write);
        }
    }
};

const V3 kRight{0.6f, 5, 0}, kLeft{-0.6f, 5, 0};

void GameTests() {
    std::printf("---- a small game of bullets\n");
    const V3 ray = Toward(4);
    {
        Game g;
        Us us;
        us.enemies = {Enemy(77, {0, 0, 150})};
        us.Aim(1, kRight, ray);
        g.Shoot(9, kRight, ray * 530.0f, 1);
        us.steer.Fired(1, 1, us.now);
        us.Look(g);
        Check(us.st.followed[1] == 0 && g.space.swaps == 0, "a bullet that has not flown a frame yet: not touched");
        float least = 1e9f;
        V3 last = g.Place(9);
        us.Run(g, 24, true, [&](int f) {
            least = std::min(least, Beside(last, g.Place(9), us.enemies[0].body));
            last = g.Place(9);
            if (const V3 a = g.Get<V3>(g.At(9) + 0xA0), b = g.Get<V3>(g.At(9) + 0x60); f == 0) Check(!std::memcmp(&a, &b, 12), "... and its first frame is along the barrel, to the bit");
        });
        std::printf("      followed %u, written %u, taken %u, not %u, moved %u, refused %u, odd %u, others %u, live %d, %.2f m beside\n", us.st.followed[1], us.st.writes, us.st.obeyed, us.st.ignored, us.st.moved, us.st.refused, us.st.odd, us.st.others, us.steer.Live(), least);
        Check(least < 0, "one shot, 4 deg beside: it arrives in the enemy");
        Check(us.st.followed[1] == 1 && us.st.writes > 5 && us.st.writes <= 24 && us.st.ignored == 0 && us.st.obeyed > 5 && us.st.obeyed <= us.st.writes, "one turn a frame at the most, and each found taken in the next");
        Check(std::fabs(Len(g.Speed(9)) - 530) < 0.05f && g.Get<V3>(g.At(9) + 0x60).z == (ray * 530.0f).z, "as fast as it left; nothing but its speed's direction was written");
    }
    {
        // Both hands at ten a second for two seconds, mirrored; and what is not ours.
        Game g;
        Us us;
        us.enemies = {Enemy(77, {0, 0, 170})};
        const V3 mirror = Toward(-4);
        int hitL = 0, hitR = 0, next = 0;
        float apart = 0;
        const auto others = [&] { g.Shoot(500, {5, 9, 0}, Toward(3) * 530.0f, 2), g.Shoot(501, {-5, 9, 0}, Toward(3) * 530.0f, 3), g.Shoot(502, {0, 5, 150}, Toward(180) * 530.0f, 1, Game::kFoe); };
        others();
        std::vector<int> left, right;
        std::vector<V3> was(1024);
        const auto keep500 = g.Bytes(500), keep501 = g.Bytes(501), keep502 = g.Bytes(502);
        for (int f = 0; f < 170; ++f) {
            us.Aim(0, kLeft, mirror);
            us.Aim(1, kRight, ray);
            if (f % 7 == 0 && f < 144) {
                g.Shoot(next, kLeft, mirror * 530.0f, 0), left.push_back(next), was[next++] = kLeft;
                g.Shoot(next, kRight, ray * 530.0f, 1), right.push_back(next), was[next++] = kRight;
                us.steer.Fired(0, 1, us.now), us.steer.Fired(1, 1, us.now);
            }
            g.Frame(1 / 72.0f);
            for (auto* hand : {&left, &right})
                for (size_t k = 0; k < hand->size();) {
                    const int i = (*hand)[k];
                    if (hand == &left) {
                        const V3 a = g.Place(i), b = g.Place(i + 1);
                        apart = std::max(apart, Len(V3{-a.x, a.y, a.z} - b));
                    }
                    const bool in = Beside(was[i], g.Place(i), us.enemies[0].body) < 0;
                    was[i] = g.Place(i);
                    if (in) ++(hand == &left ? hitL : hitR);
                    if (in || g.Place(i).z > 400) {
                        if (hand == &right && in) g.End(i), g.End(i - 1), hand->erase(hand->begin() + static_cast<ptrdiff_t>(k));
                        else if (in) hand->erase(hand->begin() + static_cast<ptrdiff_t>(k));
                        else ++k;
                    } else {
                        ++k;
                    }
                }
            for (int i = 0; i < 7; ++i) us.Look(g);
        }
        std::printf("      both hands, ten a second for two seconds: %d and %d of %zu hit, the two mirrored within %.3f m; %u turns written\n", hitL, hitR, static_cast<size_t>(next / 2), apart, us.st.writes);
        Check(hitL == next / 2 && hitR == next / 2 && apart < 0.02f, "both hands at ten a second: every bullet arrives, left and right mirrored");
        const auto touched = [&](int i, const std::vector<uint8_t>& keep) { return std::memcmp(g.Bytes(i).data() + 0x80, keep.data() + 0x80, 16) != 0; };
        Check(!touched(500, keep500) && !touched(501, keep501) && !touched(502, keep502), "the shoulders' bullets and an enemy's: not a bit of theirs is written");
    }
    {
        Game g;
        Us us;  // nobody there
        us.Aim(1, kRight, ray);
        g.Shoot(3, kRight, ray * 530.0f, 1);
        us.steer.Fired(1, 1, us.now);
        us.Run(g, 30);
        const V3 v = ray * 530.0f, now = g.Speed(3);
        Check(!std::memcmp(&v, &now, 12) && g.space.swaps == 0, "nobody there: dead straight, nothing written");
        us.enemies = {Enemy(77, {20, 0, 220})};
        us.Run(g, 5);
        Check(g.space.swaps == 0, "... and an enemy that comes after it left does not draw it");
    }
    {
        Game g;
        Us us;
        us.enemies = {Enemy(77, {0, 0, 200})};
        us.Aim(1, kRight, ray);
        g.Shoot(4, kRight, ray * 530.0f, 1);
        us.steer.Fired(1, 1, us.now);
        us.Run(g, 8, false);
        const V3 v = ray * 530.0f, now = g.Speed(4);
        Check(!std::memcmp(&v, &now, 12) && g.space.swaps == 0 && us.st.followed[1] == 1 && us.st.writes == 0, "`bend probe`: followed and counted, nothing written");
        us.Run(g, 3);
        const int n = g.space.swaps;
        for (int i = 0; i < 50; ++i) us.Look(g);
        Check(n > 0 && g.space.swaps == n, "the game stands still (the pause): nothing written");
        us.enemies.clear();
        us.Run(g, 6);
        Check(g.space.swaps == n && us.steer.Following() == 0, "the enemy is dead: the bullet flies straight on, and is let go");
    }
    {
        // Fired while boosting at 90 m/s: with the AC's speed on it (runs 77 and 78 look like it), and without; bent at the muzzle it would pass by.
        bool both = true;
        for (float x : {-90.0f, 90.0f}) {
            Game g;
            Us us;
            us.enemies = {Enemy(77, {0, 0, 170})};
            us.Aim(1, kRight, ray);
            g.Shoot(9, kRight, ray * 530.0f, 1, Game::kMe, 0, {x, 0, 0});
            us.steer.Fired(1, 1, us.now);
            float least = 1e9f;
            V3 last = kRight;
            us.Run(g, 26, true, [&](int) { least = std::min(least, Beside(last, g.Place(9), us.enemies[0].body)), last = g.Place(9); });
            both &= least < 0;
        }
        Check(both, "a bullet that carries the AC's own 90 m/s sideways along: it arrives all the same");
    }
    {
        // Its pattern.
        const AssistEnemy e = Enemy(77, {0, 0, 100});
        const FlightGoal goal = GoalOf(kGun, ray, e, 500, On());
        float most = 0;
        for (float a : {-3.0f, -1.5f, 1.5f, 3.0f}) {
            const FlightGoal p = ForPellet(goal, ray, Toward(4 + a, a / 2));
            const V3 to = e.body.at + p.off - kGun;
            most = std::max(most, std::fabs(AngleDeg(to, goal.want) - AngleDeg(Toward(4 + a, a / 2), ray)));
        }
        Check(most < 0.15f, "a shotgun's pellets arrive as far apart as they left");
    }
}

void MemoryTests() {
    std::printf("---- the memory's rules\n");
    const V3 ray = Toward(4);
    const auto begin = [&](Game& g, Us& us, int homing = 0, float speed = 530, uint64_t owner = Game::kMe) {
        us.enemies = {Enemy(77, {0, 0, 200})};
        us.Aim(1, kRight, ray);
        g.Shoot(6, kRight, ray * speed, 1, owner, homing);
        us.steer.Fired(1, 1, us.now);
        us.Run(g, 3);
    };
    {
        Game g;
        Us us;
        begin(g, us);
        const uint64_t old = g.Handle(6);
        FlyingBullet b;
        Check(g.Bullets().Read(g.At(6), old, &b) && b.flies, "a flying bullet, read whole");
        const V3 turn = Toward(1) * 530.0f;
        const float to[3] = {turn.x, turn.y, turn.z};
        g.End(6);
        const int n = g.space.swaps;
        const auto ended = g.Bytes(6);
        Check(!g.Bullets().Read(g.At(6), old, &b) && g.Bullets().Steer(b, to) == LiveBullets::Turn::Gone && g.space.swaps == n && g.Bytes(6) == ended, "it is over: its old handle fits nothing, and nothing is written");
        g.Shoot(6, kLeft, Toward(-30) * 300.0f, 1, Game::kFoe);
        g.Frame(1 / 72.0f);
        const auto next = g.Bytes(6);
        us.Run(g, 3);
        Check(!std::memcmp(next.data() + 0x80, g.Bytes(6).data() + 0x80, 16) && us.steer.Following() == 0, "its place has another's bullet: that one is not touched");
    }
    {
        // The game's own thread, between our last look and the write.
        Game g;
        Us us;
        begin(g, us);
        FlyingBullet b;
        const V3 turn = Toward(1) * 530.0f, theirs = Toward(-20) * 420.0f;
        const float to[3] = {turn.x, turn.y, turn.z};
        g.Bullets().Read(g.At(6), g.Handle(6), &b);
        g.space.before = [&] { g.End(6), g.Shoot(6, kLeft, theirs, 1, Game::kFoe); };
        const bool moved = g.Bullets().Steer(b, to) == LiveBullets::Turn::Moved;
        const V3 now = g.Speed(6);
        Check(moved && !std::memcmp(&now, &theirs, 12), "ended and used again in that very moment: the swap does not take, the new bullet keeps its speed");
        const float faster[3] = {turn.x * 2, turn.y * 2, turn.z * 2}, none[3] = {NAN, 0, 0};
        g.Bullets().Read(g.At(6), g.Handle(6), &b);
        Check(g.Bullets().Steer(b, faster) == LiveBullets::Turn::Refused && g.Bullets().Steer(b, none) == LiveBullets::Turn::Refused, "another length, or no number: refused");
        b.address += 0x10;
        Check(g.Bullets().Steer(b, to) == LiveBullets::Turn::Refused, "an address that is no place of the pool: refused");
    }
    {
        Game g;
        Us us;
        begin(g, us);
        const int n = g.space.swaps;
        us.steer.Reset();  // the gate shut: a menu, a scene, loading, death
        us.Run(g, 5);
        Check(n > 0 && g.space.swaps == n, "let go: no write after it, though the bullet flies on");
    }
    {
        Game g;
        Us us;
        begin(g, us);
        const int n = g.space.swaps;
        g.space.Put<uint64_t>(g.img.base + rva1900::kBulletManager, 0);
        us.Run(g, 2);
        Check(us.steer.Following() == 0 && g.space.swaps == n, "the manager is gone (loading): nothing is held");
    }
    {
        Game a, b, c;
        Us ua, ub, uc;
        begin(a, ua, 60);
        begin(b, ub, 0, 60);
        begin(c, uc, 0, 530, Game::kFoe);
        const char* why = "";
        Check(a.space.swaps == 0 && !ua.steer.Can(1, &why) && std::strstr(why, "home"), "a bullet that homes by itself: the game's, and its weapon is helped at the muzzle");
        Check(b.space.swaps == 0 && !ub.steer.Can(1), "a slow one: the same");
        Check(c.space.swaps == 0 && uc.st.followed[1] == 0 && uc.steer.Can(0) && uc.steer.Can(1), "another's shot out of a right arm: not ours");
        uc.steer.Fired(1, 12, uc.now);
        Check(!uc.steer.Can(1) && uc.steer.Can(0), "twelve shots without a bullet of ours (a beam): that hand is helped at the muzzle ...");
        uc.steer.Weapon(1, 6);
        Check(uc.steer.Can(1), "... until another weapon is in it");
        ua.weapon = 6;
        ua.Aim(1, kRight, ray);
        Check(ua.steer.Can(1), "... and so with one that homes");
    }
    {
        // Not from our matrix: the game's own aim.
        Game g;
        Us us;
        us.enemies = {Enemy(77, {0, 0, 200})};
        us.Aim(1, kRight, ray);
        g.Shoot(6, kRight + V3{0, 0, 3}, ray * 530.0f, 1);
        g.Shoot(7, kRight, Toward(30) * 530.0f, 1);
        us.steer.Fired(1, 2, us.now);
        us.Run(g, 5);
        Check(g.space.swaps == 0 && us.st.others == 2, "a shot that did not leave where and as our matrix said: left alone");
    }
    {
        // Something else moves it, and a game that does not take the turns.
        Game g;
        Us us;
        us.enemies = {Enemy(77, {0, 0, 200})};
        us.Aim(1, kRight, ray);
        g.Shoot(6, kRight, ray * 530.0f, 1);
        us.steer.Fired(1, 1, us.now);
        us.Run(g, 5, true, [&](int f) { g.space.Put(g.At(6) + 0x30, kRight + V3{0, static_cast<float>(f), 0}); });
        Check(g.space.swaps == 0 && us.st.odd == 1, "one that does not fly along its own speed (a beam, a drone): left alone");
        Game h;
        Us uh;
        uh.enemies = {Enemy(77, {0, 0, 300})};
        for (int k = 0; k < 6; ++k) {
            uh.Aim(1, kRight, ray);
            h.Shoot(20 + k, kRight, ray * 530.0f, 1);
            uh.steer.Fired(1, 1, uh.now);
            uh.Run(h, 6, true, [&](int) {
                for (int i : h.live) h.space.Put(h.At(i) + 0x80, ray * 530.0f);  // it writes its own again each frame
            });
        }
        Check(uh.steer.Broken() && !uh.steer.Can(0) && !uh.steer.Can(1) && uh.st.ignored < 40, "a game that does not take the turns: off for good after a dozen, and the muzzle again");
    }
    {
        Game g;
        Us us;
        begin(g, us);
        g.space.Put<uint64_t>(Game::kMgr + 8, Game::kHeap + 0x5000);  // a list that leads nowhere
        us.Aim(1, kRight, ray);
        us.steer.Fired(1, 1, us.now);
        us.Look(g);
        Check(us.steer.Live() == -1, "a list of bullets that is not one: said");
        g.Link();
        g.space.Put<uint64_t>(g.At(6) + 0x128, g.At(6));  // in a ring
        us.Look(g);
        Check(us.steer.Live() == -1, "... and one that never ends is given up");
        BulletSteer::Fact f = us.steer.TakeFact();
        Check(f.have && f.weapon == 5 && f.side == 1 && f.homing == 0 && std::fabs(f.flown - f.says) < 0.1f && f.startOff < 0.01f && f.wayOff < 0.1f && !us.steer.TakeFact().have, "a weapon's first bullets are told, once each");
    }
    {
        AddressTable t;
        t.knownBuild = true;
        for (int i = 0; i < kAddrCount; ++i) t.at[i] = {AddrState::Ok, Defs()[i].rva, ""};
        const bool known = (Available(t, Defs()) & Bit(Feature::ShotWrite)) != 0;
        t.knownBuild = false;
        Check(known && !(Available(t, Defs()) & Bit(Feature::ShotWrite)), "the write needs the known build");
    }
}

void WordTests() {
    std::printf("---- the words\n");
    const char* base = "aim slots\nassist 5 12\nshoulder reticle\n";
    const auto with = [&](const char* more) { return ParseConfig(std::string(base) + more); };
    const ConfigParse none = with(""), flight = with("bend flight"), off = with("bend off"), probe = with("bend probe"), back = with("bend flight\nbend muzzle"), bad = with("bend sideways\nbend\nbend flight 3");
    Check(none.config.bend == BendBy::Muzzle && !none.config.Follows() && none.notes.find("at the muzzle") != std::string::npos, "without a word: at the muzzle, as before");
    Check(flight.config.bend == BendBy::Flight && flight.config.Follows() && flight.errors.empty() && flight.notes.find("ALONG THE BARREL") != std::string::npos, "bend flight");
    Check(off.config.bend == BendBy::Off && !off.config.Follows() && off.errors.empty() && off.config.assist.on, "bend off: the arms get none, the shoulders theirs");
    Check(probe.config.bendProbe && probe.config.bend == BendBy::Muzzle && probe.config.Follows() && !with("bend probe\nbend probe off").config.bendProbe, "bend probe, and off again");
    Check(back.config.bend == BendBy::Muzzle && bad.config.bend == BendBy::Muzzle && bad.errors.find("line 4") != std::string::npos && bad.errors.find("line 6") != std::string::npos, "the last one counts; a slip is named and changes nothing");
    Check(!ParseConfig("bend flight").config.Follows() && !ParseConfig("aim slots\nbend flight").config.Follows() && !with("bend flight\ntest 30").config.Follows(), "nothing to turn without `aim slots` and `assist`, or with the test ray");
}

}  // namespace

int main() {
    CurveTests();
    HitTests();
    GameTests();
    MemoryTests();
    WordTests();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "passed", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
