// Manual reloads, the picture without a GPU (docs/RELOAD.md "The magazine and its well"): the shapes closed and turned
// outward (src/reload/MagMesh.h), the wells and the words (WellMath.h), what falls, the sparks, both eyes' projection
// and the light (MagMotion.h), which magazines a frame shows (MagScene.h), the weapons' bones over a fake memory
// (WeaponBones.h). The drawing itself: magazine_draw_selftest. Run:
//   build\bin\magazine_selftest.exe
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "bridge_fake.h"
#include "reload/MagMesh.h"
#include "reload/MagMotion.h"
#include "reload/MagScene.h"
#include "reload/WeaponBones.h"
#include "reload/WellMath.h"

using bridgetest::Check;
using namespace rv::reload;
using rv::camwrite::Cross;
using rv::camwrite::Dot;
using rv::camwrite::Len;
using rv::stereo::Quat;

namespace {

bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool Near(V3 a, V3 b, float eps = 1e-3f) { return Len(a - b) <= eps; }
bool Right(const Place& p) {  // unit, square, turning the game's way
    return p.ok && Near(Len(p.x), 1) && Near(Len(p.y), 1) && Near(Len(p.z), 1) && Near(Cross(p.x, p.y), p.z) && Near(Cross(p.y, p.z), p.x);
}
Quat Turned(V3 axis, float deg) {
    const float h = deg * 0.008726646f, s = std::sin(h);
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(h)};
}
V3 P(const MagVertex& v) { return {v.p[0], v.p[1], v.p[2]}; }
V3 N(const MagVertex& v) { return {v.n[0], v.n[1], v.n[2]}; }

// ---- The shapes ------------------------------------------------------------------------------------------------------

void Shapes() {
    for (int s = 0; s < kShapes; ++s) {
        if (static_cast<Shape>(s) == Shape::Halo || static_cast<Shape>(s) == Shape::Plate) continue;  // a flat square; a plain box
        const Mesh m = MakeMesh(static_cast<Shape>(s));
        const std::string name = ShapeText(static_cast<Shape>(s));
        Check(!m.v.empty() && m.v.size() % 3 == 0, (name + ": has triangles").c_str());
        // Closed: every edge is walked as often one way as the other.
        using Key = std::tuple<int, int, int>;
        auto key = [](V3 p) {
            return Key{static_cast<int>(std::lround(p.x * 20000)), static_cast<int>(std::lround(p.y * 20000)),
                       static_cast<int>(std::lround(p.z * 20000))};
        };
        std::map<std::pair<Key, Key>, int> edges;
        // The pieces: triangles that share corners.
        std::map<Key, int> corner;
        std::vector<int> up;
        auto root = [&](int i) {
            while (up[static_cast<size_t>(i)] != i) i = up[static_cast<size_t>(i)];
            return i;
        };
        bool normals = true, thin = false;
        for (size_t i = 0; i < m.v.size(); i += 3) {
            const V3 a = P(m.v[i]), b = P(m.v[i + 1]), c = P(m.v[i + 2]);
            const V3 out = Cross(b - a, c - a);
            if (Len(out) < 1e-9f) thin = true;
            for (size_t k = 0; k < 3; ++k) {
                const V3 n = N(m.v[i + k]);
                normals = normals && Near(Len(n), 1, 0.01f) && Dot(n, out) > 0.5f * Len(out);
                ++edges[{key(P(m.v[i + k])), key(P(m.v[i + (k + 1) % 3]))}];
                const auto [at, fresh] = corner.emplace(key(P(m.v[i + k])), static_cast<int>(up.size()));
                if (fresh) up.push_back(at->second);
            }
            const int ra = root(corner[key(a)]), rb = root(corner[key(b)]);
            up[static_cast<size_t>(rb)] = ra;
            up[static_cast<size_t>(root(corner[key(c)]))] = root(ra);
        }
        bool closed = true;
        for (const auto& [e, n] : edges) {
            const auto back = edges.find({e.second, e.first});
            closed = closed && back != edges.end() && back->second == n;
        }
        std::map<int, double> volume;
        for (size_t i = 0; i < m.v.size(); i += 3) {
            const V3 a = P(m.v[i]), b = P(m.v[i + 1]), c = P(m.v[i + 2]);
            volume[root(corner[key(a)])] += static_cast<double>(Dot(a, Cross(b, c))) / 6;
        }
        bool outward = true;
        for (const auto& [piece, v] : volume) outward = outward && v > 0;
        Check(closed, (name + ": closed, no holes").c_str());
        Check(outward, (name + ": every piece has its outside out (" + std::to_string(volume.size()) + " pieces)").c_str());
        Check(normals && !thin, (name + ": the normals point out with the triangles, none is a line").c_str());
        std::printf("      %s: %d triangles, x %.2f..%.2f, y %.2f..%.2f, z %.2f..%.2f m\n", name.c_str(), m.Triangles(), m.low.x, m.high.x,
                    m.low.y, m.high.y, m.low.z, m.high.z);
        if (static_cast<Shape>(s) == Shape::Spark) continue;
        // Its outline: the same, a little larger on every side.
        const Mesh o = MakeMesh(static_cast<Shape>(s), 0.05f);
        Check(o.v.size() == m.v.size() && Near(o.high - m.high, V3{0.05f, 0.05f, 0.05f}, 0.012f) && Near(m.low - o.low, V3{0.05f, 0.05f, 0.05f}, 0.012f),
              (name + ": its outline is 5 cm larger all round").c_str());
        const V3 size = m.high - m.low;
        Check(m.high.z >= 0 && m.high.z < 0.12f && size.z > 0.6f && size.z < 1.5f && m.low.z < -0.55f,
              (name + ": hangs from its mouth, the length of a mech's magazine").c_str());
        Check(size.x < 0.70f && size.y < 1.4f && m.Triangles() < 1500, (name + ": no wider than it should be, and cheap").c_str());
    }
    const Mesh box = MakeMesh(Shape::Box);
    Check(box.high.y - box.low.y > (box.high.x - box.low.x) * 2.5f, "box: longer along the barrel (y) than across");
    int lit = 0;
    for (const MagVertex& v : box.v) lit += v.metal > 1.5f && v.c[0] > v.c[1] * 2.5f && v.c[1] > v.c[2] * 5;
    Check(lit > 100, "box: orange marks that shine by themselves");

    Ammo a;
    a.ok = true;
    a.feed = Feed::Magazine;
    auto shape = [&](int size) {
        a.magazineSize = size;
        return LookOf(a).shape;
    };
    Check(shape(6) == Shape::Short && shape(30) == Shape::Box && shape(120) == Shape::Drum && shape(1) == Shape::Shell,
          "the shape by what the magazine holds");
    a.feed = Feed::Single;
    Check(LookOf(a).shape == Shape::Shell && LookOf(Ammo{}).shape == Shape::Box, "a single shot is a shell; not read, a plain box");
}

// ---- The words -------------------------------------------------------------------------------------------------------

void Words() {
    PictureParse p = ParsePicture("");
    Check(p.errors.empty() && !p.config.show && !p.config.off && p.config.sparks && p.config.old, "no words: the defaults");
    p = ParsePicture("\xEF\xBB\xBFmesh show\r\nMESH Test 6 # near\r\nmesh drum\nmesh size 1.5\nmesh light 0.5\nmesh cost\nmesh lag -1\nmesh noold\n");
    Check(p.errors.empty() && p.config.show && Near(p.config.test, 6) && p.config.shape == static_cast<int>(Shape::Drum) &&
              Near(p.config.size, 1.5f) && Near(p.config.light, 0.5f) && p.config.cost && p.config.lag == -1 && !p.config.old,
          "the picture's words, any case, with a comment and a UTF-8 mark");
    p = ParsePicture("hold on\nhold 8 3\nhold test 4\nhold off\nsim\nsound 0.5\narm off\nheight 180\n");
    Check(p.errors.empty() && !p.config.off, "the other parts' words are left alone, both forms of `hold` too");
    Check(ParsePicture("off\nmesh show\n").config.off && ParsePicture("mesh off").config.off, "`off` is everybody's word");
    p = ParsePicture("mesh\nmesh purple\nmesh size 99\nwell 1 2\nwell 1 2 x\nwell id 0 1 2 3\nmesh lag 9\nwell 99 0 0\n");
    Check(p.errors.size() == 8, "what cannot be is said, line by line");
    p = ParsePicture("well 0.1 0.5 0.7 10 90 1.2\nwell left -0.1 0.4 0.6\nwell id 1234 0 1 2\n");
    const PictureConfig& c = p.config;
    Check(p.errors.empty() && Near(c.Find(Arm::Right, 7).up, 0.5f) && Near(c.Find(Arm::Right, 7).size, 1.2f) &&
              Near(c.Find(Arm::Left, 7).right, -0.1f) && Near(c.Find(Arm::Left, 1234).forward, 2) && Near(c.Find(Arm::Right, 1234).up, 1),
          "a well: for every weapon, for an arm, for one weapon; the nearer one wins");
    Check(std::string(c.Source(Arm::Left, 1234)).find("own line") != std::string::npos &&
              std::string(PictureConfig{}.Source(Arm::Left, 1234)).find("GUESS") != std::string::npos,
          "where a well's numbers come from, for the log");
}

// ---- Places ----------------------------------------------------------------------------------------------------------

void Wells() {
    Xf bone;  // as at rest: +X ahead is only a name here
    bone.t = {1, 2, 3};
    const Gun r = GunOf(bone, Arm::Right), l = GunOf(bone, Arm::Left);
    Check(r.ok && Near(r.forward, {1, 0, 0}) && Near(r.up, {0, 1, 0}) && Near(Cross(r.right, r.up), r.forward),
          "a right gun: its barrel is its bone's +X, its top +Y");
    Check(l.ok && Near(l.forward, {1, 0, 0}) && Near(l.up, {0, -1, 0}) && Near(Cross(l.right, l.up), l.forward),
          "a left gun: the same barrel, its top -Y");
    Well w;
    w.right = 0.1f;
    w.up = 0.5f;
    w.forward = 0.7f;
    w.tilt = 0;
    for (const Gun& g : {r, l}) {
        const Place p = WellPlace(g, w);
        Check(Right(p) && Near(p.z, g.up) && Near(p.y, g.forward) &&
                  Near(p.pos, g.grip + g.right * 0.1f + g.up * 0.5f + g.forward * 0.7f),
              "a well: straight up into the gun, y along the barrel");
        const Well back = NumbersOf(g, p.pos);
        Check(Near(back.right, 0.1f) && Near(back.up, 0.5f) && Near(back.forward, 0.7f), "... and its numbers again from the place");
    }
    w.tilt = 20;
    Place p = WellPlace(r, w);
    Check(Right(p) && Dot(p.z * -1.0f, r.forward) > 0.3f && Dot(p.z, r.up) > 0.9f, "tilted: the magazine's foot leans forward");
    w.tilt = 0;
    w.roll = 90;
    p = WellPlace(r, w);
    Check(Right(p) && Near(p.z, r.right) && Near(p.y, r.forward), "rolled 90: it goes in from the weapon's left");
    Check(!GunOf(Xf{{0, 0, 0}, {0, 1, 0}, {0, 0, 1}, {}}, Arm::Right).ok, "a bone without a direction is no gun");

    Place bent;
    bent.ok = true;
    bent.z = {0, 0, 2};
    bent.y = {0.1f, 1, 0.3f};
    bent.x = {-1, 0, 0};
    Check(Right(Straight(bent)) && Near(Straight(bent).z, {0, 0, 1}), "a place that is off or mirrored is put straight");
    bent.y = {0, 0, 1};
    Check(Right(Straight(bent)), "... also when its y lies along its z");
    bent.z = {};
    Check(!Straight(bent).ok && !Straight(Place{}).ok, "... and is none without a z");
    const Xf at = rv::body::FromQs({{5, 6, 7}, Turned({0.6f, 0.8f, 0}, 70), {1, 1, 1}});
    p = WellPlace(r, w);
    const Place there = Through(p, at), again = Back(there, at);
    Check(Right(there) && Near(again.pos, p.pos) && Near(again.z, p.z) && Near(again.x, p.x), "into another space and back");

    ByFrame<int> by;
    by.Put(100, 1);
    by.Put(101, 2);
    by.Put(103, 4);
    int off = -1;
    Check(*by.At(101, 4, &off) == 2 && off == 0 && *by.At(102, 4, &off) == 2 && off == 1 && !by.At(99, 4) && !by.At(108, 4) &&
              by.Newest() == 103,
          "a frame's own value, else one a few frames older, never a newer one");
    by.Put(117, 9);
    Check(!by.At(101, 0) && *by.At(117, 0) == 9, "old frames make room");
}

// ---- Falling, sparks ---------------------------------------------------------------------------------------------------

void Moves() {
    Place from;
    from.ok = true;
    from.pos = {10, 20, 30};
    const V3 middle{0, 0, -0.5f};
    const Falling f = Drop(from, {50, 0, 0}, Look{}, middle, true, 3);
    Check(f.on && Near(FallAt(f, 0).pos, from.pos), "a falling magazine begins where it was");
    const Place later = FallAt(f, 1.0f);
    Check(Right(later) && later.pos.x > 48 && later.pos.y < 17 && Len(later.z - from.z) > 0.2f, "it keeps the AC's speed, falls and tumbles");
    Check(Dot(f.velocity - V3{50, 0, 0}, from.z) < -2, "thrown out: against the way in");
    // No steps: the centre is on one parabola whatever is asked for.
    const V3 c0 = PointOf(from, middle), c1 = PointOf(later, middle);
    Check(Near(c1, c0 + f.velocity - V3{0, 0.5f * kGravity, 0}, 0.01f), "it turns about its middle");
    Check(!FallAt(f, -0.01f).ok && !FallAt(f, kFallGone + 0.01f).ok && Near(FallSolid(1.0f), 1) && FallSolid(1.8f) < 0.9f &&
              Near(FallSolid(kFallGone), 0),
          "not there before, faded out after two seconds");
    const Falling g = Drop(from, {}, Look{}, middle, false, 4);
    Check(Len(g.velocity) < 0.5f, "let go of: it only falls");

    int alive = 0;
    bool right = true;
    for (int i = 0; i < kSparks; ++i) {
        Place p;
        float length = 0, bright = 0;
        if (!Spark(from, 5, i, 0.05f, &p, &length, &bright)) continue;
        ++alive;
        right = right && Right(p) && length > 0.02f && length < 0.4f && bright > 0 && Len(p.pos - from.pos) < 1.5f;
    }
    Place p;
    float length, bright;
    Check(alive == kSparks && right && !Spark(from, 5, 0, kSparkLife, &p, &length, &bright) && !Spark(from, 5, 0, -0.1f, &p, &length, &bright),
          "ten sparks from the rim, out within a third of a second");
}

// ---- Both eyes -----------------------------------------------------------------------------------------------------------

void Eyes() {
    // The camera turned and moved: rows right, up, forward, place.
    const Xf cam = rv::body::FromQs({{100, 20, -40}, Turned({0, 1, 0}, 35), {1, 1, 1}});
    const float world[16] = {cam.r0.x, cam.r0.y, cam.r0.z, 0, cam.r1.x, cam.r1.y, cam.r1.z, 0,
                             cam.r2.x, cam.r2.y, cam.r2.z, 0, cam.t.x,  cam.t.y,  cam.t.z,  1};
    const float shift = 0.53f, p00 = 0.9f, p11 = 1.0f;
    const Eye left = MakeEye(world, 0, p00, p11), right = MakeEye(world, shift, p00, p11);
    const V3 point = cam.t + cam.r2 * 5.0f + cam.r0 * 0.4f + cam.r1 * -0.3f;
    const V3 a = ToView(left, point), b = ToView(right, point);
    Check(Near(a, {0.4f, -0.3f, 5}, 2e-3f) && Near(a.z, b.z) && Near(a.x - b.x, shift), "both eyes: the same depth, apart by the eyes' distance");
    OnScreen l, r;
    Check(Project(left, point, 0.5f, 2000, 1800, &l) && Project(right, point, 0.5f, 2000, 1800, &r) && Near(l.y, r.y, 0.01f) &&
              Near(l.x - r.x, shift * p00 / 5 * 1000, 0.1f) && Near(l.x, (0.4f * p00 / 5 * 0.5f + 0.5f) * 2000, 0.2f) && l.y > 900,
          "on screen: level, further left in the right eye by its distance over the depth");
    Check(!Project(left, cam.t - cam.r2 * 3.0f, 0.5f, 2000, 1800, &l) && !Project(left, cam.t + cam.r2 + cam.r0 * 50.0f, 0.5f, 2000, 1800, &l),
          "behind or beside: not in the picture");

    const DepthLens d;
    Check(Near(DepthOf(d, 1), 1, 1e-4f) && DepthOf(d, 10) > DepthOf(d, 20) && Near(MetresOf(d, DepthOf(d, 37)), 37, 0.05f) &&
              MetresOf(d, 0) > 9000,
          "the game's depth: near 1, far 0, and back to metres");
    const DepthLens near = LensFrom(-0.00001f, 0.1f), bad = LensFrom(0, 0);
    Check(Near(near.b, 0.1f) && Near(bad.b, d.b) && Near(LensFrom(NAN, 1).b, d.b), "the frame's own lens when it is one");

    uint32_t x = 0, y = 0;
    OnScreen s;
    s.x = 500;
    s.y = 400;
    s.rx = s.ry = 50;
    int in = 0;
    for (int i = 0; i < kRing; ++i)
        if (PatchAt(s, i, 1000, 800, &x, &y) && std::hypot(static_cast<float>(x) - 500, static_cast<float>(y) - 400) > 50) ++in;
    s.x = 5;
    int part = 0;
    for (int i = 0; i < kRing; ++i) part += PatchAt(s, i, 1000, 800, &x, &y);
    Check(in == kRing && part > 0 && part < kRing, "the light is read around the thing, and only inside the picture");

    std::array<V3, kRing> rgb;
    std::array<bool, kRing> have;
    have.fill(true);
    rgb.fill({0.1f, 0.1f, 0.1f});
    const Light dark = LightOf(rgb, have);
    rgb.fill({0.6f, 0.6f, 0.6f});
    const Light bright = LightOf(rgb, have);
    rgb.fill({0.2f, 0.2f, 0.2f});
    rgb[0] = rgb[5] = {0.9f, 0.9f, 0.9f};  // the two on the right
    const Light side = LightOf(rgb, have);
    Check(dark.colour.x < 0.2f && bright.colour.x > 1 && Near(dark.from, bright.from), "dark around it, dark; bright, bright");
    Check(side.from.x > bright.from.x + 0.1f && Near(Len(side.from), 1), "the light comes from the brighter side");
    have.fill(false);
    Check(Near(LightOf(rgb, have).colour, Light{}.colour), "nothing read: a plain light");
    const Light mid = Ease(dark, bright, 0.25f);
    Check(mid.colour.x > dark.colour.x && mid.colour.x < bright.colour.x && Near(Ease(dark, bright, 0).colour, dark.colour), "it changes slowly");
}

// ---- The scene's depth ----------------------------------------------------------------------------------------------------

void Depths() {
    std::vector<rv::nstereo::Transition> t = {{10, 0xFFFFFFFF, 1, 16}, {10, 1, 16, 32}, {11, 0, 4, 128}, {10, 0, 16, 128}, {10, 1, 32, 16}};
    uint32_t state = 77;
    Check(LastState(t, 10, &state) && state == 128 && LastState(t, 11, &state) && state == 128 && !LastState(t, 12, &state) && state == 128,
          "the state a depth target was left in: its depth, not its stencil; none when nobody says");
    DepthVote v;
    for (int i = 0; i < 50; ++i) v.Bound(7, 1);
    v.Bound(8, 5);
    v.Bound(9, 0);
    Check(v.Best() == 8, "the scene's depth: the one drawn with several targets");
    DepthVote sum;
    v.Each([&](uint64_t r, int n) { sum.Add(r, n); });
    Check(sum.Best() == 8, "... over all lists");
    v.Clear();
    Check(v.Best() == 0, "... none");
    Check(PictureShaped(2560, 1440, 2560, 1440) && PictureShaped(1707, 960, 2560, 1440) && !PictureShaped(2048, 2048, 2560, 1440) &&
              !PictureShaped(640, 360, 2560, 1440) && !PictureShaped(0, 0, 2560, 1440),
          "a depth target of the picture's shape, also a lower render size; no shadow map");
}

// ---- What a frame shows ------------------------------------------------------------------------------------------------------

BodyIn BodyAt(uint64_t frame, V3 pos, float yaw = 0) {
    BodyIn b;
    b.frame = frame;
    b.at = static_cast<double>(frame) / 100.0;
    b.placed = true;
    b.pos = pos;
    b.turn = Turned({0, 1, 0}, yaw);
    for (int i = 0; i < kArms; ++i) {
        b.haveWeapon[i] = true;
        b.weapon[i].r0 = {0, 0, -1};  // the barrel along the model's front
        b.weapon[i].r1 = {0, i ? 1.0f : -1.0f, 0};
        b.weapon[i].r2 = Cross(b.weapon[i].r0, b.weapon[i].r1);
        b.weapon[i].t = {i ? -2.0f : 2.0f, 6, -2};
    }
    return b;
}

// The quick reload: the magazine goes into the weapon of the hand that has it, and with that gun, not the other.
void OwnGun() {
    const PictureConfig c;
    Scene s;
    DrawItem it[kMostItems];
    Scene::Seen seen;
    Place well;
    for (uint64_t f = 100; f < 110; ++f) s.Step(BodyAt(f, {10, 0, 0}), c);
    s.WellOf(Arm::Left, rv::body::FromQs({{10, 0, 0}, Quat{}, {1, 1, 1}}), &well);
    BodyIn b = BodyAt(110, {10, 0, 0});
    b.haveFlow = true;
    b.flow.stage = Stage::Seating;
    b.flow.hand = Arm::Left;
    b.flow.own = true;
    b.flow.magazine = well;
    b.flow.magazine.pos = well.pos - well.z * 0.4f;
    b.weapon[0].t = b.weapon[0].t + V3{0, 0.5f, 0};
    s.Step(b, c);
    const int n = s.Items(110, c, Sight{}, 0, it, kMostItems, &seen);
    Check(n == 1 && Near(it[0].at.pos, well.pos - well.z * 0.4f + V3{0, 0.5f, 0}, 0.01f), "the quick reload: up into the gun that is at the hip");
    // `well bone`: the learned plan's well, for the weapon it was learned from.
    {
        PictureConfig bone;
        bone.useBone = true;
        Scene t;
        Ammo a;
        a.ok = true;
        a.weapon = 77;
        t.SetAmmo(Arm::Right, a);
        Well w;
        w.right = 0.3f;
        w.up = 0.1f;
        w.forward = 2;
        w.roll = 90;
        t.SetPlan(Arm::Right, 77, w);
        t.Step(BodyAt(120, {0, 0, 0}), c);
        const Place plain = t.WellNow(Arm::Right);
        t.Step(BodyAt(121, {0, 0, 0}), bone);
        const Place by = t.WellNow(Arm::Right), want = WellPlace(t.GunNow(Arm::Right), w);
        Check(Near(by.pos, want.pos) && Near(by.z, want.z) && Len(plain.pos - by.pos) > 0.2f && t.FromBone(Arm::Right) && !t.FromBone(Arm::Left),
              "`well bone`: the well its plan has learned; without the word the numbers");
        a.weapon = 78;
        t.SetAmmo(Arm::Right, a);
        t.Step(BodyAt(122, {0, 0, 0}), bone);
        Check(Near(t.WellNow(Arm::Right).pos, plain.pos) && !t.FromBone(Arm::Right), "... and never another weapon's");
    }
    // Just off the hip it is the body's still, and a gun that moves does not take it along.
    b.haveRacks = true;
    b.racks.onGun = 0;
    b.frame = 111;
    b.weapon[0].t = b.weapon[0].t + V3{0, 0.5f, 0};
    s.WellOf(Arm::Left, rv::body::FromQs({{10, 0, 0}, Quat{}, {1, 1, 1}}), &well);
    b.flow.magazine = well;
    b.weapon[0].t = b.weapon[0].t + V3{0.3f, 0, 0};
    s.Step(b, c);
    Check(s.Items(111, c, Sight{}, 0, it, kMostItems, &seen) == 1 && Near(it[0].at.pos, well.pos, 0.01f), "... but not while it still comes from the hip");
}

// The magazines at the hips: in sight for eyes that look down for them, and only then; their light.
void Hips() {
    const RackWords words;
    constexpr float kDown = 175 * (0.936f - 0.530f) - 14.7f - 5.0f, kBack = 5, kScale = 0.0819f;  // ReloadConfig.h's hips
    Scene s;
    PictureConfig c;
    BodyIn b = BodyAt(300, {10, 0, 0});
    b.haveRacks = true;
    for (int i = 0; i < 2; ++i) {
        const RackPose at = RackAt(words, kDown, kBack, i);
        Check(Near(Len(at.into), 1) && Near(Len(at.along), 1) && Near(Dot(at.into, at.along), 0) && at.into.y > 0.8f && at.into.z > 0.3f &&
                  at.into.x * at.mouth.x < 0 && (i ? at.mouth.x > 0 : at.mouth.x < 0),
              "at its own hip, the mouth up, a little ahead and toward the eyes");
        Place p;
        p.ok = true;
        p.pos = at.mouth * kScale;
        p.z = at.into;
        p.y = at.along;
        b.racks.side[i].at = Straight(p);
        b.racks.side[i].weapon = i ? Arm::Left : Arm::Right;
        b.racks.side[i].solid = 1;
        b.racks.side[i].glow = 0.6f;
    }
    s.Step(b, c);
    DrawItem it[kMostItems];
    Scene::Seen seen;
    const Xf ac = rv::body::FromQs({b.pos, b.turn, V3{1, 1, 1}});
    // The game's picture: 0.898 up and down from its middle, 1.597 to the sides (run71).
    auto look = [&](float down, float aside) {
        const Quat q = rv::vrik::QMul(Turned({0, 1, 0}, aside), Turned({1, 0, 0}, down));
        const Xf turn = rv::body::FromQs({{}, q, V3{1, 1, 1}});
        Xf eye = turn;
        eye.t = rv::body::ApplyDir(turn, V3{0, 14.7f, 10.5f} * kScale);  // over the neck, before it
        Sight sight;
        sight.camera = rv::body::Compose(eye, ac);
        sight.tanH = 1.597f;
        sight.tanV = 0.898f;
        sight.eyes = 0.5f;
        return s.Items(300, c, sight, 0, it, kMostItems, &seen);
    };
    bool ahead = true;
    for (float down = -40; down <= 5; down += 5)
        for (float aside = -60; aside <= 60; aside += 20) ahead = ahead && look(down, aside) == 0;
    Check(ahead, "never in the picture while looking ahead or up: nothing is drawn, nothing is paid for");
    Check(look(45, 0) == 6 && seen.racks == 2 && seen.things == 2, "both in the picture for eyes 45 degrees down");
    bool layers = true;
    for (int i = 0; i < 6; ++i)
        layers = layers && it[i].layer == (i % 3 == 0 ? Layer::Glow : i % 3 == 1 ? Layer::Itself : Layer::Outline) && it[i].hidden > 0.3f && Near(it[i].glow, 0.6f) &&
                 it[i].light == kLightShown && Right(it[i].at);
    Check(layers, "each: the glow, the magazine, then its outline; faintly there behind the AC's own body");
    Check(look(50, 0) == 6, "... and further down");
    b.racks.side[0].solid = 0;
    b.racks.side[1].glow = 0;
    b.frame = 301;
    s.Step(b, c);
    const Xf up = rv::body::FromQs({V3{0, 1.2f, 0}, Turned({1, 0, 0}, 60), V3{1, 1, 1}});
    Sight sight;
    sight.camera = rv::body::Compose(up, ac);
    Check(s.Items(301, c, sight, 0, it, kMostItems, &seen) == 1 && it[0].layer == Layer::Itself, "one taken, the other not glowing: a plain one");

    RackLights lights;
    Racks out;
    const bool none[2] = {}, right[2] = {false, true}, both[2] = {true, true};
    const float far_[2] = {}, near_[2] = {1, 0};
    for (int k = 0; k < 90; ++k) lights.Step(none, far_, RackShow::Need, 1 / 90.0f, &out);
    Check(out.side[0].solid == 0 && out.side[1].solid == 0, "nothing needed: no magazine at the hips");
    float low = 1, high = 0;
    for (int k = 0; k < 400; ++k) {
        lights.Step(right, far_, RackShow::Need, 1 / 90.0f, &out);
        if (k < 60) continue;
        low = std::min(low, out.side[0].glow);
        high = std::max(high, out.side[0].glow);
    }
    Check(out.side[0].solid == 1 && out.side[1].solid == 1 && out.side[0].weapon == Arm::Right && out.side[1].weapon == Arm::Right,
          "the right gun needs one: one for it at either hip");
    Check(Near(low, kRackLow, 0.03f) && Near(high, kRackHigh, 0.03f), "... pulsing");
    for (int k = 0; k < 40; ++k) lights.Step(right, near_, RackShow::Need, 1 / 90.0f, &out);
    low = out.side[0].glow;
    lights.Step(right, near_, RackShow::Need, 0.8f, &out);
    Check(low > 0.99f && out.side[0].glow > 0.99f && out.side[1].glow < 0.8f, "a hand there: steady, and brighter than the other");
    lights.Taken(0);
    lights.Step(none, far_, RackShow::Need, 1 / 90.0f, &out);
    Check(out.side[0].solid == 0 && out.side[1].solid > 0.9f, "taken: gone from that hip at once, the other fades");
    for (int k = 0; k < 90; ++k) lights.Step(none, far_, RackShow::Need, 1 / 90.0f, &out);
    Check(out.side[1].solid == 0, "... and is gone");
    for (int k = 0; k < 90; ++k) lights.Step(both, far_, RackShow::Need, 1 / 90.0f, &out);
    Check(out.side[0].weapon == Arm::Right && out.side[1].weapon == Arm::Left, "both guns need one: at each hip the one for the other hand's gun");
    for (int k = 0; k < 90; ++k) lights.Step(none, far_, RackShow::Always, 1 / 90.0f, &out);
    Check(out.side[0].solid == 1 && out.side[0].glow == 0, "`rack always`: there, but not glowing");
    lights.Step(both, far_, RackShow::Off, 1 / 90.0f, &out);
    Check(out.side[0].solid == 0 && out.side[1].solid == 0, "`rack off`: never");
}

// The rifle 10020100 as run72's log and csv have it: its cover is bone 6, which goes 0.46 m ahead and 0.25 up as it opens. In
// run71's picture the open cover lies from 0.6 behind the grip to 2.3 ahead of it, 0.9 to 1.17 over it.
Xf InGun(V3 at) { return rv::body::FromQs({at, Turned({0, 1, 0}, 90), V3{1, 1, 1}}); }
PartNow Cover(float open, Arm arm = Arm::Right) {
    const float up = arm == Arm::Left ? -1.0f : 1.0f;
    PartNow p;
    p.ok = true;
    p.step.bone = 6;
    p.step.kind = PartKind::Press;
    p.step.shut = InGun({0.052f, 0.549f * up, 0});
    p.step.open = InGun({0.517f, 0.794f * up, 0});
    p.step.touch = p.step.open.t;
    p.step.travel = 0.526f;
    p.reach = 1.479f;
    p.bone = InGun(p.step.shut.t + (p.step.open.t - p.step.shut.t) * open);
    return p;
}

void Parts() {
    PictureConfig c;
    auto spans = [&](const PartNow& p, Arm arm, V3* low, V3* high) {
        const PartBox box = c.BoxOf(10020100, p.step, p.reach);
        const Place at = PlateAt(p, arm, box);
        const V3 s = PlateSize(box) * 0.5f;
        *low = *high = at.pos;
        for (int k = 0; k < 8; ++k) {
            const V3 q = at.pos + at.x * (k & 1 ? s.x : -s.x) + at.y * (k & 2 ? s.y : -s.y) + at.z * (k & 4 ? s.z : -s.z);
            *low = {std::min(low->x, q.x), std::min(low->y, q.y), std::min(low->z, q.z)};
            *high = {std::max(high->x, q.x), std::max(high->y, q.y), std::max(high->z, q.z)};
        }
        return at;
    };
    V3 low, high;
    Place at = spans(Cover(1), Arm::Right, &low, &high);
    std::printf("      the rifle's open cover: %.2f to %.2f ahead of the grip, %.2f to %.2f over it, %.2f to %.2f across\n", low.x, high.x, low.y, high.y, low.z, high.z);
    Check(Right(at) && Near(low.x, -0.6f, 0.06f) && Near(high.x, 2.32f, 0.06f) && Near(low.y, 0.9f, 0.05f) && Near(high.y, 1.17f, 0.05f) && Near(high.z, 0.17f, 0.02f),
          "round the rifle's open cover, where run71's picture has it");
    const V3 was = at.pos;
    at = PlateAt(Cover(0.5f), Arm::Right, kPartBoxes[0].box);
    Check(Near(at.pos, was + V3{-0.2325f, -0.1225f, 0}), "half pressed: half its way with it");
    PartNow kicked = Cover(1);
    kicked.bone.t = kicked.bone.t + V3{-0.27f, 0, 0};
    Check(Near(PlateAt(kicked, Arm::Right, kPartBoxes[0].box).pos, was + V3{-0.27f, 0, 0}), "... and with the bone wherever the game puts it");
    at = spans(Cover(1, Arm::Left), Arm::Left, &low, &high);
    Check(Right(at) && Near(high.y, -0.9f, 0.05f) && Near(low.y, -1.17f, 0.05f), "a left arm's gun, whose up is down: on the same side of it");
    const PartBox other = c.BoxOf(77, Cover(1).step, 1.479f);
    Check(Near(other.length, 2.94f, 0.05f) && Near(other.ahead, 0.34f, 0.01f), "another weapon's: twice the reach of its bones, which is the rifle's by measure");
    PartStep bolt = Cover(1).step;
    bolt.bone = 5;
    bolt.shut = InGun({0.22f, 0.56f, -0.02f});
    bolt.open = InGun({-0.23f, 0.56f, -0.02f});
    bolt.touch = bolt.open.t;
    const PartBox slides = c.BoxOf(10020100, bolt, 1.479f);
    bolt.kind = PartKind::Pull;
    Check(slides.length < 0.7f && c.BoxOf(10020100, bolt, 1.479f).length < 0.7f, "the rifle's bolt, pressed or pulled: a small plate where the hand meets it, not the cover's");
    // A lid that swings: the plate turns with it.
    PartNow lid = Cover(0);
    lid.step.open = rv::body::FromQs({lid.step.shut.t, rv::vrik::QMul(Turned({0, 0, 1}, 40), Turned({0, 1, 0}, 90)), V3{1, 1, 1}});
    lid.step.touch = lid.step.open.t + rv::vrik::Rot(Turned({0, 0, 1}, 40), V3{0.6f, 0, 0});
    lid.bone = lid.step.open;
    at = PlateAt(lid, Arm::Right, GuessBox(lid.step, 1.0f));
    Check(Right(at) && Near(at.y, V3{std::cos(0.698f), std::sin(0.698f), 0}, 0.01f), "a lid on its hinge: along it, at its angle");
    PartNow far = Cover(1);
    far.bone.t = {30, 0, 0};
    PartNow none = Cover(1);
    none.ok = false;
    Check(!PlateAt(far, Arm::Right, kPartBoxes[0].box).ok && !PlateAt(none, Arm::Right, kPartBoxes[0].box).ok, "a bone that is nowhere near, or not known: nothing");

    // Through the scene: glow, hole, outline, with the gun and the AC of this very frame.
    Scene s;
    BodyIn b = BodyAt(300, {10, 0, 0});
    b.haveRacks = b.haveWeapon[1] = true;
    b.weapon[1] = rv::body::FromQs({V3{0.5f, 0.2f, 1.0f}, Turned({0, 1, 0}, -90), V3{1, 1, 1}});  // the barrel ahead
    b.part[1] = Cover(1);
    b.racks.part[1].at = 0;
    b.racks.part[1].weapon = 10020100;
    b.racks.part[1].solid = 1;
    b.racks.part[1].glow = 0.8f;
    s.Step(b, c);
    const Xf ac = rv::body::FromQs({b.pos, b.turn, V3{1, 1, 1}});
    DrawItem it[kMostItems];
    Scene::Seen seen;
    Sight sight;
    Xf eye = rv::body::FromQs({V3{0, 1.2f, -1.0f}, Quat{}, V3{1, 1, 1}});
    sight.camera = rv::body::Compose(eye, ac);
    sight.tanH = 1.597f;
    sight.tanV = 0.898f;
    int n = s.Items(300, c, sight, 0, it, kMostItems, &seen);
    Check(n == 3 && seen.parts == 1 && seen.things == 0 && seen.racks == 0 && it[0].layer == Layer::Hole && it[1].layer == Layer::Glow && it[2].layer == Layer::Outline,
          "in the picture: a hole where the game has its part, then a glow and an outline round it");
    bool good = n == 3;
    for (int k = 0; k < n; ++k) good = good && Right(it[k].at) && Near(it[k].glow, 0.8f) && it[k].hidden > 0.3f;
    const V3 want = rv::body::Apply(ac, rv::body::Apply(b.weapon[1], was));
    Check(good && Near(it[0].at.pos, want, 0.01f) && Near(it[2].scale - it[0].scale, V3{2 * kPartLine, 2 * kPartLine, 2 * kPartLine}) && Near(it[0].scale.y, 2.94f),
          "... on the gun where the arms have it now, the outline as wide on every side");
    b.frame = 301;
    b.weapon[1].t = b.weapon[1].t + V3{0.3f, 0.1f, 0};
    s.Step(b, c);
    n = s.Items(301, c, sight, 0, it, kMostItems, &seen);
    Check(n == 3 && Near(it[0].at.pos, want + rv::body::ApplyDir(ac, V3{0.3f, 0.1f, 0}), 0.01f), "... frame by frame");
    c.partGlow = false;
    b.frame = 302;
    s.Step(b, c);
    Check(s.Items(302, c, sight, 0, it, kMostItems, &seen) == 0, "`part_glow off`: nothing");
    c.partGlow = true;
    b.part[1].ok = false;
    b.frame = 303;
    s.Step(b, c);
    Check(s.Items(303, c, sight, 0, it, kMostItems, &seen) == 0, "its bone not read, or no plan: nothing, and no wrong hint");
    b.part[1] = Cover(1);
    b.racks.part[1] = PartLight{};
    b.frame = 304;
    s.Step(b, c);
    Check(s.Items(304, c, sight, 0, it, kMostItems, &seen) == 0, "shut: gone");

    // The light.
    PartLights lights;
    PartLight out[2];
    const uint32_t weapon[2] = {0, 10020100};
    const bool no[2] = {}, on[2] = {false, true};
    const float away[2] = {-1, 40}, close[2] = {-1, 9};
    int turn[2] = {-1, -1};
    lights.Step(turn, weapon, away, no, 0, 1 / 90.0f, out);
    Check(out[0].at < 0 && out[1].at < 0 && out[1].solid == 0, "no part's turn: none glows");
    turn[1] = 0;
    for (int k = 0; k < 14; ++k) lights.Step(turn, weapon, away, no, 0, 1 / 90.0f, out);
    Check(out[1].solid == 1 && out[1].at == 0 && out[1].weapon == 10020100 && Near(out[1].glow, kPartLow) && out[0].at < 0 && kPartLow >= kRackHigh - 0.03f,
          "its turn: there within 0.15 s, at its dullest as bright as a magazine that waits");
    for (int k = 0; k < 20; ++k) lights.Step(turn, weapon, close, no, 0, 1 / 90.0f, out);
    const float nearly = out[1].glow;
    for (int k = 0; k < 20; ++k) lights.Step(turn, weapon, close, on, 0, 1 / 90.0f, out);
    Check(nearly > 0.95f && out[1].glow == 1, "the palm near: brighter; on it: as bright as it gets");
    turn[1] = 1;
    lights.Step(turn, weapon, away, no, 0, 1 / 90.0f, out);
    Check(out[1].at == 1 && out[1].solid < 0.2f && out[1].glow < 0.8f, "the next part begins anew");
    turn[1] = -1;
    lights.Step(turn, weapon, away, no, 0, 1 / 90.0f, out);
    Check(out[1].solid == 0 && out[1].at < 0, "the last one shut: gone at once");

    const PictureParse p = ParsePicture("part_box 1 0.5 0.4\npart_box id 10020100 2 0.3 0.2 0.1 -0.1\npart_glow off\n");
    const PartBox mine = p.config.BoxOf(10020100, bolt, 1), all = p.config.BoxOf(5, bolt, 1);
    Check(p.errors.empty() && !p.config.partGlow && Near(mine.length, 2) && Near(mine.out, -0.1f) && Near(all.length, 1) && Near(all.wide, 0.5f), "the words: every weapon's plate, one weapon's, off");
    const PictureParse bad = ParsePicture("part_box 1 2\npart_box id 0 1 1 1\npart_box 1 1 0\npart_glow maybe\npart_box\n");
    Check(bad.errors.size() == 5 && bad.config.partGlow && bad.config.partBox.length == 0, "... and what is not one is told and changes nothing");
}

void Frames() {
    PictureConfig c;
    Scene s;
    DrawItem it[kMostItems];
    Scene::Seen seen;
    const Xf cam;
    Place well;
    Check(!s.WellOf(Arm::Right, Xf{}, &well) && !well.ok && *s.NoWell(Arm::Right), "nothing solved yet: no well, and why");
    for (uint64_t f = 100; f < 110; ++f) s.Step(BodyAt(f, {static_cast<float>(f) * 0.7f, 0, 0}, 90), c);
    // The hands ask with the AC where THEY have it.
    const Xf ac = rv::body::FromQs({{500, 0, 0}, Turned({0, 1, 0}, 90), {1, 1, 1}});
    Check(s.WellOf(Arm::Right, ac, &well) && Right(well) && well.pos.x > 490 && Near(well.z.y, std::cos(8 * 0.0174533f), 0.01f) && !*s.NoWell(Arm::Right),
          "the well for the hands: with the AC's place they give, going up into the gun");
    Check(s.Items(109, c, Sight{cam}, 0, it, kMostItems, &seen) == 0 && seen.body, "nothing in the hand: nothing drawn");
    PictureConfig show = c;
    show.show = true;
    s.Step(BodyAt(110, {77, 0, 0}, 90), show);
    int n = s.Items(110, show, Sight{cam}, 0, it, kMostItems, &seen);
    bool ok = n == 4;
    for (int i = 0; i < n; ++i) ok = ok && Right(it[i].at) && std::fabs(it[i].at.pos.x - 77) < 8 && it[i].at.pos.y > 4 && it[i].at.pos.y < 9;
    Check(ok, "`mesh show`: one in each well and one beside each hand, on the AC of that frame");
    n = s.Items(105, show, Sight{cam}, 0, it, kMostItems, &seen);
    Check(n == 4 && std::fabs(it[0].at.pos.x - 73.5f) < 8 && seen.late == 0, "an image from five frames ago: that frame's AC");
    s.Items(112, show, Sight{cam}, 0, it, kMostItems, &seen);
    Check(seen.body && seen.late == 2 && s.Items(140, show, Sight{cam}, 0, it, kMostItems, &seen) == 0 && !seen.body,
          "a frame missed: one just before it; none for long: nothing");
    PictureConfig off = show;
    off.off = true;
    PictureConfig test;
    test.test = 4;
    Check(s.Items(110, off, Sight{cam}, 0, it, kMostItems, &seen) == 0 && s.Items(5, test, Sight{cam}, 1, it, kMostItems, &seen) == 1 &&
              Near(it[0].at.pos.z, 4, 0.01f) && Right(it[0].at),
          "`mesh off`: none; `mesh test`: one ahead of the camera, without any body");

    // A magazine on its way: the hands give it in the world of their own frame.
    BodyIn b = BodyAt(120, {10, 0, 0});
    b.haveFlow = true;
    b.flow.stage = Stage::InHand;
    b.flow.hand = Arm::Left;
    b.flow.magazine.ok = true;
    b.flow.magazine.pos = {12, 5, -3};
    b.flow.magazine.z = {0, 1, 0};
    b.flow.magazine.y = {0, 0, 1};
    s.Step(b, c);
    n = s.Items(120, c, Sight{cam}, 0, it, kMostItems, &seen);
    Check(n == 1 && Near(it[0].at.pos, {12, 5, -3}, 0.01f) && Right(it[0].at) && Near(it[0].at.z, {0, 1, 0}), "in the hand: where the hands say");

    // Seating, with the gun moved since the hands asked: the magazine goes with the gun.
    const Xf here = rv::body::FromQs({{10, 0, 0}, Quat{}, {1, 1, 1}});
    s.WellOf(Arm::Right, here, &well);
    b.frame = 121;
    b.at = 1.21;
    b.flow.stage = Stage::Seating;
    b.flow.magazine = well;
    b.flow.magazine.pos = well.pos - well.z * 0.4f;
    b.weapon[1].t = b.weapon[1].t + V3{0, 0.5f, 0};
    s.Step(b, c);
    n = s.Items(121, c, Sight{cam}, 0, it, kMostItems, &seen);
    Check(n == 1 && Near(it[0].at.pos, well.pos - well.z * 0.4f + V3{0, 0.5f, 0}, 0.01f), "on the well's line: it moves with the gun, not a frame behind");
    // The hands' own made-up well (`sim`): nobody asked us, so it stays where they have it.
    b.frame = 122;
    b.at = 1.22;
    s.Step(b, c);
    n = s.Items(122, c, Sight{cam}, 0, it, kMostItems, &seen);
    Check(n == 1 && Near(it[0].at.pos, b.flow.magazine.pos, 0.01f), "with `sim`: drawn where the hands' own well has it");

    // Seated: gone from the hand, sparks at the well.
    Ammo ammo[kArms];
    ammo[1].ok = true;
    ammo[1].weapon = 42;
    ammo[1].feed = Feed::Magazine;
    ammo[1].magazineSize = 150;
    Flow e;
    e.event = Event::Seated;
    e.eventWeapon = Arm::Right;
    s.Happened(e, ammo, 1.23);
    b.frame = 123;
    b.at = 1.23;
    b.flow = Flow{};
    s.Step(b, c);
    b.frame = 124;
    b.at = 1.24;
    s.Step(b, c);
    n = s.Items(124, c, Sight{cam}, 0, it, kMostItems, &seen);
    ok = n == kSparks && seen.things == 0;
    for (int i = 0; i < n; ++i) ok = ok && it[i].shape == Shape::Spark && it[i].shines > 0 && Right(it[i].at) && Len(it[i].at.pos - well.pos) < 1.5f;
    Check(ok && s.WeaponNow(Arm::Right) == 42, "seated: the magazine is the gun's own again, with sparks");
    PictureConfig quiet;
    quiet.sparks = false;
    Check(s.Items(124, quiet, Sight{cam}, 0, it, kMostItems, &seen) == 0, "`mesh nosparks`");

    // The old one out, and one let go: both fall, in the world, by the image's own time.
    e.event = Event::OldOut;
    s.Happened(e, ammo, 2.0);
    b = BodyAt(200, {10, 0, 0});
    s.Step(b, c);
    e.event = Event::Dropped;
    e.magazine.ok = true;
    e.magazine.pos = {0, 9, 0};
    s.Happened(e, ammo, 2.0999);  // a moment before its frame was solved, as in the game
    s.Step(BodyAt(210, {10, 0, 0}), c);
    s.Step(BodyAt(212, {10, 0, 0}), c);
    n = s.Items(212, c, Sight{cam}, 0, it, kMostItems, &seen);
    Check(n == 2 && it[0].shape == Shape::Drum && s.Fell() == 2 && Near(it[0].solid, 1), "the old one falls out, the dropped one from the hand");
    const float y212 = it[1].at.pos.y;
    n = s.Items(210, c, Sight{cam}, 0, it, kMostItems, &seen);
    // `pos` is its mouth, which swings about its middle as it tumbles: near where it was let go, either way.
    Check(n == 2 && Near(it[1].at.pos, {0, 9, 0}, 0.005f) && std::fabs(y212 - 9) > 0.001f && std::fabs(y212 - 9) < 0.08f,
          "an earlier image shows it where it was then: no steps, no jumps");
    s.Step(BodyAt(430, {10, 0, 0}), c);
    Check(s.Items(430, c, Sight{cam}, 0, it, kMostItems, &seen) == 0, "... and they are gone after two seconds");
    PictureConfig noold;
    noold.old = false;
    e.event = Event::OldOut;
    s.Happened(e, ammo, 4.31);
    s.Step(BodyAt(431, {10, 0, 0}), noold);
    Check(s.Items(431, noold, Sight{cam}, 0, it, kMostItems, &seen) == 0, "`mesh noold`: only the game's own falls");

    // The AC's place missed for a frame: events wait for it.
    s.Happened(e, ammo, 4.32);
    BodyIn lost = BodyAt(432, {});
    lost.placed = false;
    s.Step(lost, c);
    Check(s.Items(432, c, Sight{cam}, 0, it, 0, &seen) == 0 && !s.WellOf(Arm::Left, here, &well) && s.Fell() == 2, "no place: no well, nothing drawn");
    s.Step(BodyAt(433, {10, 0, 0}), c);
    Check(s.Fell() == 3, "... and what happened then is not lost");

    // The weapon's own bone.
    PictureConfig bone;
    bone.useBone = true;
    s.SetBone(Arm::Right, true, {0.5f, 0.2f, 0});
    b = BodyAt(440, {0, 0, 0});
    s.Step(b, bone);
    Check(Near(s.WellNow(Arm::Right).pos, rv::body::Apply(b.weapon[1], {0.5f, 0.2f, 0})) && Right(s.WellNow(Arm::Right)),
          "`well bone`: the well at the weapon's own magazine bone");

    // Too many things: never past the end.
    PictureConfig all = show;
    all.test = 4;
    for (int i = 0; i < 9; ++i) s.Happened(e, ammo, 4.45);
    s.Happened([] { Flow x; x.event = Event::Seated; return x; }(), ammo, 4.45);
    s.Step(BodyAt(445, {}), all);
    Check(s.Items(445, all, Sight{cam}, 0, it, 6, &seen) == 6, "never more than there is room for");
}

// ---- The weapons' own bones ---------------------------------------------------------------------------------------------------

void Bones() {
    Check(MagazineName("Magazine_00") && MagazineName("R_Mag") && MagazineName("WeaponMag") && MagazineName("MagOut01") &&
              MagazineName("#1#P[WP_1820]_Mag") && MagazineName("ShellEject"),
          "names that speak of a magazine");
    Check(!MagazineName("Magnet") && !MagazineName("Damage_00") && !MagazineName("ImageRoot") && !MagazineName("Barrel"), "names that do not");
    Check(ModelIn("CSPartsModelIns(WP_R_1820).chrDecoAnimData") == "WP_R_1820" && ModelIn("AM_R_1000").empty() && SideOfModel("WP_L_4610") == 0 &&
              SideOfModel("WP_A_9900") == -1,
          "a weapon's model out of a name");

    // One skeleton as Havok has it (tests/body_find_selftest.cpp), with a pose in the shape the player's has.
    const rv::bridge::ImageLayout img = bridgetest::Ac6Layout();
    bridgetest::FakeSpace space;
    space.Add(img.base + 0x3800000, 0x600000, true, false, false);
    const uint64_t heap = 0x2A000000000ull, vt = img.base + 0x3DD5F00;
    space.Add(heap, 0x10000, true, true, false);
    rv::bridge::Memory m(&space, img);
    uint64_t next = heap + 0x100;
    auto alloc = [&](size_t n) {
        const uint64_t a = next;
        next += (n + 0x3F) & ~0x3Full;
        return a;
    };
    auto str = [&](const char* s) {
        const uint64_t a = alloc(std::strlen(s) + 1);
        for (size_t i = 0; i <= std::strlen(s); ++i) space.Put<char>(a + i, s[i]);
        return a;
    };
    auto qs = [&](uint64_t at, V3 t) {
        const float f[12] = {t.x, t.y, t.z, 0, 0, 0, 0, 1, 1, 1, 1, 0};
        for (int i = 0; i < 12; ++i) space.Put<float>(at + static_cast<uint64_t>(i) * 4, f[i]);
    };
    auto array = [&](uint64_t at, uint64_t data, int32_t n) {
        space.Put<uint64_t>(at, data);
        space.Put<int32_t>(at + 8, n);
        space.Put<uint32_t>(at + 12, 0x80000000u | static_cast<uint32_t>(n));
    };
    const char* names[] = {"Root", "Body", "Magazine"};
    const V3 rest[] = {{0, 0, 0}, {0.5f, 0, 0}, {0.2f, -0.3f, 0}};
    const uint64_t skel = alloc(0x100), parents = alloc(8), bones = alloc(48), ref = alloc(3 * 48), pose = alloc(0x100), model = alloc(3 * 48);
    space.Put<uint64_t>(skel, vt);
    space.Put<uint64_t>(skel + 0x10, str("WP_R_1820"));
    for (int i = 0; i < 3; ++i) {
        space.Put<int16_t>(parents + static_cast<uint64_t>(i) * 2, static_cast<int16_t>(i - 1));
        space.Put<uint64_t>(bones + static_cast<uint64_t>(i) * 16, str(names[i]));
        qs(ref + static_cast<uint64_t>(i) * 48, rest[i]);
        qs(model + static_cast<uint64_t>(i) * 48, {static_cast<float>(i), 7, 0});
    }
    array(skel + 0x18, parents, 3);
    array(skel + 0x28, bones, 3);
    array(skel + 0x38, ref, 3);
    space.Put<uint64_t>(pose + 0x60, skel);
    array(pose + 0x78, model, 3);
    WeaponRig r;
    const bool ok = RigFrom(m, skel, vt, pose, "", &r);
    Check(ok && r.model == "WP_R_1820" && r.side == 1 && r.magazine == 2 && r.rest.size() == 3 && Near(r.rest[2].t, {0.7f, -0.3f, 0}) &&
              r.now.size() == 3 && Near(r.now[2].t, {2, 7, 0}),
          "a weapon's skeleton: its bones, the magazine's place at rest and now");
    if (ok) std::printf("      %s\n", BoneLine(r, 2).c_str());
    Check(ok && BoneLine(r, 2).find("a magazine?") != std::string::npos && BoneLine(r, 1).find("a magazine?") == std::string::npos,
          "the log's line marks it");
    WeaponRig none;
    Check(!RigFrom(m, skel + 8, vt, 0, "", &none) && RigFrom(m, skel, vt, 0, "", &none) && none.now.empty(), "no skeleton: refused; no pose: said");
}

}  // namespace

int main() {
    Shapes();
    Words();
    Wells();
    Moves();
    Eyes();
    Depths();
    OwnGun();
    Hips();
    Parts();
    Frames();
    Bones();
    std::printf(bridgetest::g_failures ? "%d FAILED\n" : "all passed\n", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
