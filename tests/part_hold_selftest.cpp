// A weapon's own parts, held where the player has them (src/reload/PartHold.h, docs/RELOAD-PARTS.md "The hold"): the words,
// the places between shut and open, the bones as they should be, and one arm's hold against a made-up game that animates
// its gun in a fake memory, in each of the ways the game may do that. Run:
//   build\bin\part_hold_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "bridge_fake.h"
#include "common/Exiting.h"
#include "reload/PartHold.h"

using bridgetest::Check;
using namespace rv::reload;
using namespace rv::reload::parthold;
namespace vrik = rv::vrik;
namespace body = rv::body;
namespace br = rv::bridge;
using vrik::kRad;

namespace {

using parthold::Gun;  // not the picture's (WellMath.h), which the plan's header brings along

bool Near(V3 a, V3 b, float eps = 1e-3f) { return vrik::Len(a - b) < eps; }
bool Near(const Qs& a, const Qs& b, float eps = 1e-3f) { return Near(a.t, b.t, eps) && Near(a.s, b.s, eps) && vrik::QAngle(a.q, b.q) < eps; }
Qs At(float x, float y, float z, Quat q = {}) { return Qs{{x, y, z}, q, {1, 1, 1}}; }

// ---- The made-up gun: a body, a cover hinged behind its own bone's place with a handle on it, the cover's other half on the
// body, a magazine with a round in it, its twin, and a bolt --------------------------------------------------------------------

enum Bone { Root, Body, Cover, Handle, Half, Magazine, Round, Twin, Bolt, kBones };
const std::vector<int16_t> kParents = {-1, Root, Body, Cover, Body, Body, Magazine, Body, Body};

std::vector<Qs> HomeLocal() {
    return {At(0, 0, 0),           At(0.2f, 0.1f, 0, vrik::AxisAngle({0, 0, 1}, 0.1f)), At(0.8f, 0.3f, 0),
            At(0.2f, 0.05f, 0.1f), At(0.8f, 0.25f, 0.1f),                             At(1.6f, -0.3f, 0),
            At(0, 0.1f, 0),        At(1.4f, -0.3f, 0),                                At(0.5f, 0.2f, 0.2f)};
}
std::vector<Qs> ModelOf(const std::vector<Qs>& local) {
    std::vector<Qs> m(local.size());
    for (size_t i = 0; i < local.size(); ++i) m[i] = kParents[i] < 0 ? local[i] : vrik::Mul(m[kParents[i]], local[i]);
    return m;
}

// The cover's way: up 0.4 m and swung open by 30 degrees, in model space.
Qs CoverOpen() {
    const Qs shut = ModelOf(HomeLocal())[Cover];
    Qs open = shut;
    open.t = open.t + V3{-0.1f, 0.4f, 0};
    open.q = vrik::QNorm(vrik::QMul(vrik::AxisAngle({0, 0, 1}, 30 * kRad), shut.q));
    return open;
}

WeaponPlan Plan() {
    const std::vector<Qs> home = ModelOf(HomeLocal());
    WeaponPlan p;
    p.ok = true;
    p.weapon = 10020100;
    p.magazineBone = Magazine;
    p.magazineIn = body::FromQs(home[Magazine]);
    p.magazineWith = 1ull << Twin;
    p.parts = 1;
    p.part[0].bone = Cover;
    p.part[0].kind = PartKind::Press;
    p.part[0].shut = body::FromQs(home[Cover]);
    p.part[0].open = body::FromQs(CoverOpen());
    p.part[0].with = 1ull << Half;
    p.seconds = 1.5f;
    return p;
}
Gun TheGun() { return Gun{kParents, ModelOf(HomeLocal()), Xf{}}; }
Pose HomePose() { return Pose{HomeLocal(), ModelOf(HomeLocal())}; }
Want Hold(float open, bool out = false) {
    Want w;
    w.hold = true;
    w.magazineOut = out;
    w.open[0] = open;
    return w;
}

// ---- The pure parts ---------------------------------------------------------------------------------------------------------

void TestWords() {
    ConfigParse p = ParseConfig("on\nhold on\nmesh show\n");
    Check(p.config.on && p.config.write && !p.config.test && !p.config.inside && p.errors.empty(), "words: a file that says nothing of parts holds them");
    p = ParseConfig("\xEF\xBB\xBFparts test\n");
    Check(p.config.test && !p.config.testNow && p.config.testBone == -1 && p.errors.empty(), "words: parts test");
    p = ParseConfig("Parts TEST now bone 7 0.4 # the cover\n");
    Check(p.config.test && p.config.testNow && p.config.testBone == 7 && std::fabs(p.config.testUp - 0.4f) < 1e-6f, "words: parts test now bone 7 0.4");
    p = ParseConfig("parts test now bone 0 0.4 hide 5\n");
    Check(p.config.testNow && p.config.testBone == 0 && p.config.testHide == 5 && p.errors.empty(), "words: parts test now bone 0 0.4 hide 5");
    p = ParseConfig("parts test hide 5\n");
    Check(p.config.test && p.config.testBone == -1 && p.config.testHide == 5 && p.errors.empty(), "words: parts test hide 5");
    p = ParseConfig("parts test bone 7 0.4\nparts test off\n");
    Check(!p.config.test && p.errors.empty(), "words: parts test off");
    bool all = true;
    for (const char* bad : {"parts test bone 7", "parts test bone 64 1", "parts test bone x 1", "parts test bone 3 9", "parts test 7", "parts hide away",
                            "parts write 3", "parts test hide", "parts test hide 64", "parts test hide 3 4", "parts test hide 3 bone 2 1"})
        all &= !ParseConfig(bad).config.test && !ParseConfig(bad).errors.empty();
    Check(all, "words: eleven wrong ones are named and do nothing");
    p = ParseConfig("parts off\nparts test\n");
    Check(!p.config.on && !p.config.test, "words: parts off beats the trial");
    Check(!ParseConfig("off\n").config.on, "words: the whole feature's off is ours too");
    p = ParseConfig("parts reach 30\nparts log on\n");
    Check(p.errors.empty() && p.config.on, "words: other parts' words are left alone");
    p = ParseConfig("parts hide inside\nparts write off\n");
    Check(p.config.inside && !p.config.write, "words: hide inside, write off");
}

void TestWant() {
    PartsWanted w;
    w.hold[1] = true;
    w.weapon[1] = 5;
    w.open[1][0] = 1.7f;
    w.open[1][1] = std::nanf("");
    w.tickMs = 1000;
    const Want a = WantOf(w, 1, 5, 1200);
    Check(a.hold && a.open[0] == 1 && a.open[1] == 0, "want: this weapon's, fresh, its shares kept between 0 and 1");
    Check(!WantOf(w, 0, 5, 1200).hold && !WantOf(w, 1, 6, 1200).hold && !WantOf(w, 1, 0, 1200).hold && !WantOf(w, 2, 5, 1200).hold,
          "want: not the other arm's, not another weapon's");
    Check(WantOf(w, 1, 5, 1250).hold && !WantOf(w, 1, 5, 1251).hold, "want: older than a quarter of a second is none");
}

void TestBetween() {
    const Qs shut = At(1, 0.3f, 0), up = At(1, 0.7f, 0);
    Check(Near(Between(shut, up, 0.25f), At(1, 0.4f, 0)), "between: a part that slides goes along the line");
    // A lid about a hinge a metre behind its bone, with a slide along the hinge.
    const V3 hinge{0, 0.3f, 0};
    auto swung = [&](float deg, float slide) {
        const Quat q = vrik::AxisAngle({0, 0, 1}, deg * kRad);
        Qs x = shut;
        x.t = hinge + vrik::Rot(q, shut.t - hinge) + V3{0, 0, slide};
        x.q = q;
        return x;
    };
    bool good = true;
    for (float k : {0.0f, 0.1f, 0.5f, 0.9f, 1.0f}) good &= Near(Between(shut, swung(80, 0.2f), k), swung(80 * k, 0.2f * k), 2e-3f);
    Check(good, "between: a lid swings round its hinge, with its slide, and stands where the game has it at both ends");
    good = true;
    for (float k : {0.25f, 0.5f, 0.75f}) good &= Near(Between(swung(-60, 0), shut, k), swung(-60 * (1 - k), 0), 2e-3f);
    Check(good, "between: the other way round too");
    Check(Near(Between(shut, swung(80, 0), 7), swung(80, 0)) && Near(Between(shut, swung(80, 0), -7), shut), "between: never past either end");
}

void TestPosed() {
    const WeaponPlan plan = Plan();
    const Gun gun = TheGun();
    const Pose home = HomePose();
    Answer a = Posed(plan, Hold(1), gun, home, 1);
    Check(a.ok && Near(a.pose.model[Cover], CoverOpen()), "posed: the cover stands open where the game had it");
    Check(Near(a.pose.model[Handle], vrik::Mul(CoverOpen(), HomeLocal()[Handle])), "posed: its handle rides along");
    const Qs way = vrik::Mul(CoverOpen(), vrik::Inverse(gun.home[Cover]));
    Check(Near(a.pose.model[Half], vrik::Mul(way, gun.home[Half])), "posed: the cover's other half moves as one with it");
    Check(a.moved[Cover] == (kMovedModel | kMovedLocal) && a.moved[Handle] == kMovedModel && a.moved[Half] == (kMovedModel | kMovedLocal) &&
              !a.moved[Root] && !a.moved[Body] && !a.moved[Bolt],
          "posed: only what moves is marked, and a rider only in the model array");
    Check(Near(a.pose.model[Bolt], home.model[Bolt]) && Near(a.pose.model[Magazine], home.model[Magazine]), "posed: the rest of the gun is the game's");
    bool same = true;
    for (int i = 0; i < kBones; ++i) {
        const Qs want = kParents[i] < 0 ? a.pose.local[i] : vrik::Mul(a.pose.model[kParents[i]], a.pose.local[i]);
        same &= Near(want, a.pose.model[i], 1e-4f);
    }
    Check(same, "posed: both arrays say the same");

    a = Posed(plan, Hold(0), gun, home, 1);
    Check(a.ok && Near(a.pose.model[Cover], gun.home[Cover]), "posed: a part at 0 is shut");
    // The game plays its own reload meanwhile: the body kicks, the cover and the magazine are anywhere.
    Pose busy = home;
    busy.local[Body] = At(0.1f, 0.15f, 0, vrik::AxisAngle({0, 0, 1}, 0.3f));
    busy.local[Cover] = At(0.3f, 0.9f, 0);
    busy.local[Magazine] = At(1.6f, -2, 0.5f, vrik::AxisAngle({1, 0, 0}, 1));
    busy.model = ModelOf(busy.local);
    WeaponPlan still = plan;  // the rack is another part: the cover is nobody's, and the game's reload must not open it
    still.part[0].bone = Bolt;
    still.part[0].with = 0;
    still.part[0].shut = body::FromQs(gun.home[Bolt]);
    still.part[0].open = still.part[0].shut;
    still.part[0].open.t = still.part[0].open.t + V3{-0.3f, 0, 0};
    still.still = 1ull << Cover;
    a = Posed(still, Hold(0.5f), gun, busy, 1);
    Check(a.ok && Near(a.pose.model[Cover], vrik::Mul(busy.model[Body], HomeLocal()[Cover])) && a.pose.model[Bolt].t.x < vrik::Mul(busy.model[Body], HomeLocal()[Bolt]).t.x - 0.1f,
          "posed: a part nobody works is held at home while the rack is drawn");
    a = Posed(plan, Hold(0.5f), gun, busy, 1);
    const Qs half = Between(gun.home[Cover], CoverOpen(), 0.5f);
    Check(a.ok && Near(a.pose.model[Cover], vrik::Mul(busy.model[Body], vrik::LocalFromModel(gun.home[Body], half))),
          "posed: the held cover rides with the gun's body as the game moves it, whatever the game does with the cover");
    Check(Near(a.pose.model[Magazine], vrik::Mul(busy.model[Body], HomeLocal()[Magazine])), "posed: a magazine that is in stays in");

    a = Posed(plan, Hold(1, true), gun, busy, 0.01f);
    bool gone = a.ok;
    for (int i : {Magazine, Round, Twin}) gone &= std::fabs(a.pose.model[i].s.x - kGone) < 1e-3f && body::PlausibleQs(a.pose.model[i]);
    Check(gone, "posed: the magazine out: it, the round in it and its twin are next to nothing at once, and still sound bones");
    Check(Near(a.pose.model[Magazine].t, vrik::Mul(busy.model[Body], HomeLocal()[Magazine]).t), "posed: ... at the magazine's own place in the gun");
    a = Posed(plan, Hold(1, true), gun, home, 1, true);
    Check(a.ok && Near(a.pose.model[Magazine].t, gun.home[Magazine].t + V3{0, kInside, 0}) && Near(a.pose.model[Magazine].s, V3{1, 1, 1}),
          "posed: hide inside: pushed on the way it goes in, its size kept");

    a = Posed(plan, Hold(1), gun, home, 0.5f);
    Check(a.ok && a.pose.model[Cover].t.y > gun.home[Cover].t.y + 0.1f && a.pose.model[Cover].t.y < CoverOpen().t.y - 0.1f, "posed: half eased is half way");

    // The plan in the weapon bone's frame, turned and moved against the model's own space.
    Gun turned = gun;
    turned.toWeapon = body::FromQs(At(0.3f, -0.2f, 0.1f, vrik::AxisAngle({0.3f, 1, 0}, 1.1f)));
    WeaponPlan there = plan;
    there.part[0].shut = body::Compose(plan.part[0].shut, turned.toWeapon);
    there.part[0].open = body::Compose(plan.part[0].open, turned.toWeapon);
    there.magazineIn = body::Compose(plan.magazineIn, turned.toWeapon);
    a = Posed(there, Hold(0.7f, true), turned, home, 1);
    const Answer b = Posed(plan, Hold(0.7f, true), gun, home, 1);
    Check(a.ok && Near(a.pose.model[Cover], b.pose.model[Cover]) && Near(a.pose.model[Half], b.pose.model[Half]) &&
              Near(a.pose.model[Magazine], b.pose.model[Magazine]),
          "posed: a plan in another frame than the model's comes back the same");

    WeaponPlan bad = plan;
    bad.ok = false;
    Check(!Posed(bad, Hold(1), gun, home, 1).ok, "posed: no plan, no hold");
    bad = plan;
    bad.part[0].bone = kBones;
    Check(!Posed(bad, Hold(1), gun, home, 1).ok, "posed: a bone the gun has not");
    bad = plan;
    bad.part[0].open.t.y = 30;
    Check(!Posed(bad, Hold(1), gun, home, 1).ok, "posed: a plan that throws the part away");
    bad = plan;
    bad.magazineBone = kBones + 3;
    Check(!Posed(bad, Hold(1), gun, home, 1).ok, "posed: a magazine the gun has not");
    bad = plan;
    bad.parts = 0;
    bad.magazineBone = -1;
    bad.magazineWith = 0;
    Check(!Posed(bad, Hold(1), gun, home, 1).ok, "posed: a plan that holds nothing");
    Gun odd = gun;
    odd.parents[Cover] = Bolt;
    Check(!Posed(plan, Hold(1), odd, home, 1).ok, "posed: a skeleton whose parents come later is left alone");
    Pose shrunk = home;
    shrunk.local[Handle].s = {0, 0, 0};
    shrunk.model = ModelOf(shrunk.local);
    Check(Posed(plan, Hold(1), gun, shrunk, 1).ok, "posed: a bone the game itself has shrunk to nothing rides along");
}

// What the draw data's writer would do with the same answer.
void TestChange() {
    const Answer a = Posed(Plan(), Hold(1, true), TheGun(), HomePose(), 1);
    HeldPose h;
    h.bones = kBones;
    for (int i = 0; i < kBones; ++i) h.game[i] = HomePose().model[i], h.posed[i] = a.pose.model[i];
    const Xf bind = body::InvRigid(body::FromQs(At(0.4f, 0.2f, 0.7f, vrik::AxisAngle({1, 2, 3}, 0.8f))));
    const Xf world = body::FromQs(At(120, 6, -80, vrik::AxisAngle({0, 1, 0}, 2)));
    bool good = true;
    for (int b : {Cover, Handle, Half, Magazine, Bolt}) {
        const Xf entry = body::Compose(body::Compose(bind, body::FromQs(h.game[b])), world);
        const Xf want = body::Compose(body::Compose(bind, body::FromQs(h.posed[b])), world);
        const Xf got = body::Compose(body::Compose(body::Compose(entry, body::InvRigid(world)), Change(h, b)), world);
        good &= Near(got.t, want.t, 2e-3f) && Near(got.r0, want.r0) && Near(got.r1, want.r1) && Near(got.r2, want.r2);
    }
    Check(good, "change: a palette entry times a bone's change is that bone's entry as it should be, bind unknown");
}

// ---- The made-up game -----------------------------------------------------------------------------------------------------------

constexpr uint64_t kHeap = 0x7FF400000000ull, kPlayer = kHeap + 0x100, kPoser = kHeap + 0x1000, kPoseAt = kHeap + 0x2000,
                   kSkeleton = kHeap + 0x3000, kLocalAt = kHeap + 0x4000, kModelAt = kHeap + 0x5000, kPoserVt = 0x143A79088ull,
                   kSkeletonVt = 0x143C00010ull;

struct Game {
    bridgetest::FakeSpace space;
    br::Memory mem;
    watch::Rig rig;
    WeaponPlan plan = Plan();
    ArmParts::In in;
    ArmParts arm;
    std::vector<Qs> local = HomeLocal();  // what its animation has
    double t = 100;
    static inline uint32_t s_worn = 0;  // the weapon that hangs off the player

    Game() {
        space.Add(kHeap, 0x10000, true, true, false);
        mem.Reset(&space, bridgetest::Ac6Layout());
        rig.model = "WP_R_4610";
        rig.names.assign(kBones, "bone");
        rig.parents = kParents;
        for (const Qs& q : ModelOf(HomeLocal())) rig.rest.push_back(body::FromQs(q));
        space.Put(kPoser, kPoserVt);
        space.Put(kPoser + watch::kPoserPose, uint64_t{kPoseAt});
        space.Put(kPoseAt + watch::kPoseSkeleton, uint64_t{kSkeleton});
        space.Put(kSkeleton, kSkeletonVt);
        space.Put(kPoseAt + watch::kPoseLocal, body::HkArray{kLocalAt, kBones, kBones});
        space.Put(kPoseAt + watch::kPoseModel, body::HkArray{kModelAt, kBones, kBones});
        watch::Watched w;
        w.ok = true;
        w.weapon = 10020100;
        w.player = kPlayer;
        w.poser = kPoser;
        w.poserVt = kPoserVt;
        w.pose = kPoseAt;
        w.skeleton = kSkeleton;
        w.local = kLocalAt;
        w.posed = kModelAt;
        w.bones = kBones;
        w.generation = 1;
        w.rig = &rig;
        s_worn = w.weapon;
        in.target = TargetOf(w, kSkeletonVt, [](const watch::Watched& x) { return x.weapon == s_worn; });
        in.rig = &rig;
        in.plan = &plan;
        in.may = true;
        in.player = kPlayer;
        Animate();
    }
    Qs Bone(uint64_t array, int i) {
        uint8_t b[kQs];
        space.RawRead(static_cast<uintptr_t>(array + i * kQs), b, kQs);
        return body::LoadQs(b);
    }
    void SetBone(uint64_t array, int i, const Qs& q) {
        uint8_t b[kQs];
        space.RawRead(static_cast<uintptr_t>(array + i * kQs), b, kQs);
        vrik::StoreQs(b, q);
        space.RawWrite(static_cast<uintptr_t>(array + i * kQs), b, kQs);
    }
    void AnimateLocal() {
        for (int i = 0; i < kBones; ++i) SetBone(kLocalAt, i, local[i]);
    }
    // Its model array made from whatever its local one holds now, ours included; its last digit is not ours.
    void Compose() {
        std::vector<Qs> now;
        for (int i = 0; i < kBones; ++i) now.push_back(Bone(kLocalAt, i));
        std::vector<Qs> m = ModelOf(now);
        for (int i = 0; i < kBones; ++i) {
            m[i].t = m[i].t * 1.000002f;
            SetBone(kModelAt, i, m[i]);
        }
    }
    void Animate() {
        AnimateLocal();
        Compose();
    }
    bool Step(double dt = 0.001) {
        t += dt;
        in.now = t;
        return arm.Step(mem, in);
    }
    void Rest(int ms = 400) {
        in.atRest = true;
        for (int i = 0; i < ms / 4; ++i) Step(0.004);
        in.atRest = false;
    }
    // The picture: which bone is where in the model array.
    bool Shows(int bone, const Qs& at, float eps = 2e-3f) { return Near(Bone(kModelAt, bone), at, eps); }
    bool IsHome(float eps = 1e-4f) {
        const std::vector<Qs> m = ModelOf(local);
        bool good = true;
        for (int i = 0; i < kBones; ++i) good &= Near(Bone(kModelAt, i), m[i], eps) && Near(Bone(kLocalAt, i), local[i], eps);
        return good;
    }
};

// The game writes its pose once a frame, or never; the hold stands, and goes without leaving anything behind.
void TestHold(bool animated) {
    const std::string who = animated ? "hold, a gun animated every frame: " : "hold, a gun that stands still: ";
    Game g;
    g.Rest();
    Check(g.arm.Both() && g.arm.RestSeen() && g.IsHome(), (who + "nothing is written before a hold").c_str());
    g.in.want = Hold(1, true);
    float most = 0;
    V3 last = g.Bone(kModelAt, Cover).t;
    auto run = [&](int ms) {
        for (int i = 0; i < ms; ++i) {
            if (animated && i % 8 == 0) g.Animate();
            g.Step();
            const V3 now = g.Bone(kModelAt, Cover).t;
            most = std::max(most, vrik::Len(now - last));
            last = now;
        }
    };
    if (animated) g.Animate();
    g.Step();
    Check(g.arm.Holds() && std::fabs(g.Bone(kModelAt, Magazine).s.x - kGone) < 1e-3f, (who + "the magazine is out of sight in the first moment").c_str());
    run(150);
    Check(g.Shows(Cover, CoverOpen()) && g.arm.share > 0.999f, (who + "the cover stands open").c_str());
    Check(Near(g.Bone(kLocalAt, Cover), vrik::LocalFromModel(TheGun().home[Body], CoverOpen())), (who + "in the local array as well").c_str());
    Keeper::Counts c = g.arm.TakeCounts();
    Check(animated ? c.takes >= 15 && c.of[kLocalArray] >= 15 : c.takes == 0, (who + "how often the game took it back is counted").c_str());
    // Pressed down in 0.3 s, the magazine put in half way.
    for (int i = 0; i < 300; ++i) {
        g.in.want = Hold(1 - i / 299.0f, i < 150);
        run(1);
    }
    Check(g.Shows(Cover, TheGun().home[Cover]) && g.Shows(Magazine, TheGun().home[Magazine]), (who + "it follows the hand down, and the magazine is back").c_str());
    g.in.want = {};
    run(150);
    Check(!g.arm.Holds() && !g.arm.Live() && g.IsHome(), (who + "let go: the game's own pose, in both arrays").c_str());
    // Let go while it is open: back without a jump.
    g.in.want = Hold(1);
    run(200);
    g.in.want = {};
    run(200);
    Check(!g.arm.Live() && g.IsHome(), (who + "let go while open: the cover goes home").c_str());
    char s[120];
    std::snprintf(s, sizeof(s), "%sno jump: %.1f mm at most in a millisecond", who.c_str(), most * 1000);
    Check(most < 0.012f, s);
    c = g.arm.TakeCounts();
    Check(c.refused == 0, (who + "nothing refused").c_str());
    const std::vector<uint8_t> before = g.space.regions[0].bytes;
    run(animated ? 7 : 50);
    if (!animated) Check(before == g.space.regions[0].bytes, (who + "and nothing is written afterwards").c_str());
}

// The game writes its local array, we come in between, and then it makes its model array out of ours.
void TestMadeFromOurs() {
    Game g;
    g.Rest();
    g.in.want = Hold(1, true);
    for (int i = 0; i < 400; ++i) {
        g.AnimateLocal();
        g.Step(0.0005);
        g.Compose();
        g.Step(0.0005);
        g.Step(0.0005);
    }
    Check(g.Shows(Cover, CoverOpen(), 1e-3f) && g.Shows(Handle, vrik::Mul(CoverOpen(), HomeLocal()[Handle]), 1e-3f) &&
              std::fabs(g.Bone(kModelAt, Round).s.x - kGone) < 1e-3f,
          "made from ours: 400 frames later the cover, its handle and the round stand where they should, not carried further each time");
    bool own = true;
    const std::vector<Qs> home = ModelOf(HomeLocal());
    for (int i = 0; i < kBones; ++i) own &= Near(g.arm.Game().model[i], home[i]);
    Check(own, "made from ours: and the game's own pose is still known, for the draw data's writer");
    // The animation ends there: from now on the gun stands still, and nobody but us will put it right.
    g.in.want = {};
    for (int i = 0; i < 200; ++i) g.Step();
    Check(!g.arm.Live() && g.IsHome(), "made from ours: let go of a gun that stands still by then, it is the game's");
}

// Two looks in three find the game in the middle of its blend.
void TestTorn() {
    Game g;
    g.Rest();
    g.in.want = Hold(1);
    bool good = true;
    for (int i = 0; i < 600; ++i) {
        if (i % 3) {
            for (int b = 0; b < kBones; ++b) {
                Qs x = g.local[b];
                x.t = x.t * 0.4f;
                x.s = x.s * 0.4f;
                g.SetBone(kLocalAt, b, x);
                g.SetBone(kModelAt, b, x);
            }
        } else {
            g.Animate();
        }
        g.Step();
        if (i > 150) good &= g.Shows(Cover, CoverOpen()) && g.Shows(Handle, vrik::Mul(CoverOpen(), HomeLocal()[Handle]));
    }
    Check(good && g.arm.TakeCounts().torn > 300, "torn: half a blend is never taken for the game's pose");
}

void TestLetGo() {
    auto held = [](Game& g) {
        g.Rest();
        g.in.want = Hold(1, true);
        for (int i = 0; i < 200; ++i) g.Step();
        return g.arm.Live() && g.Shows(Cover, CoverOpen());
    };
    {
        Game g;
        const bool was = held(g);
        g.in.may = false;
        g.Step();
        Check(was && !g.arm.Live() && g.IsHome(), "let go: out of play, at once, the game's own values are back");
    }
    {
        Game g;
        const bool was = held(g);
        g.in.player = 0;
        const std::vector<uint8_t> before = g.space.regions[0].bytes;
        g.Step();
        Check(was && !g.arm.Live() && before == g.space.regions[0].bytes, "let go: the player gone, nothing is written any more, not even back");
    }
    const struct {
        const char* what;
        std::function<void(Game&)> breaks;
    } cases[] = {
        {"the weapon model freed (its vtable)", [](Game& g) { g.space.Put(kPoser, uint64_t{0x1234}); }},
        {"another pose in it", [](Game& g) { g.space.Put(kPoser + watch::kPoserPose, uint64_t{kHeap + 0x9000}); }},
        {"another skeleton", [](Game& g) { g.space.Put(kPoseAt + watch::kPoseSkeleton, uint64_t{kHeap + 0x9000}); }},
        {"the skeleton freed", [](Game& g) { g.space.Put(kSkeleton, uint64_t{0}); }},
        {"the bones elsewhere", [](Game& g) { g.space.Put(kPoseAt + watch::kPoseModel, body::HkArray{kHeap + 0x9000, kBones, kBones}); }},
        {"another count of them", [](Game& g) { g.space.Put(kPoseAt + watch::kPoseLocal, body::HkArray{kLocalAt, kBones - 1, kBones}); }},
    };
    for (const auto& c : cases) {
        Game g;
        const bool was = held(g);
        g.Animate();  // it wrote its pose once more, so there would be something to do
        c.breaks(g);
        const std::vector<uint8_t> before = g.space.regions[0].bytes;
        for (int i = 0; i < 300; ++i) g.Step();
        Check(was && before == g.space.regions[0].bytes, (std::string("let go: ") + c.what + ": not one byte is written").c_str());
    }
    {
        Game g;
        const bool was = held(g);
        g.in.target.weapon = g.in.target.seen.weapon = 77;  // another is on its way in, the old one still the player's
        g.in.want = {};
        g.Step();
        Check(was && !g.arm.Live() && g.IsHome(), "let go: another weapon in the arm: the old one's bones are its own again");
    }
    {
        Game g;
        const bool was = held(g);
        g.in.target.weapon = g.in.target.seen.weapon = Game::s_worn = 77;  // the old one is off: it may be freed, and look whole
        g.in.want = {};
        const std::vector<uint8_t> before = g.space.regions[0].bytes;
        for (int i = 0; i < 50; ++i) g.Step();
        Check(was && !g.arm.Live() && before == g.space.regions[0].bytes, "let go: the old weapon off the player: not one byte is written into it");
    }
    {
        Game g;
        const bool was = held(g);
        g.Animate();
        const std::vector<uint8_t> before = g.space.regions[0].bytes;
        rv::exiting::MoveTo(rv::exiting::Phase::Closing);
        for (int i = 0; i < 50; ++i) g.Step();
        const bool quiet = before == g.space.regions[0].bytes;
        rv::exiting::MoveTo(rv::exiting::Phase::Running);
        Check(was && quiet, "let go: the game is closing: nothing is written");
    }
    {
        Game g;
        g.Rest();
        g.in.write = false;
        g.in.want = Hold(1);
        const std::vector<uint8_t> before = g.space.regions[0].bytes;
        for (int i = 0; i < 200; ++i) g.Step();
        Check(g.arm.Holds() && Near(g.arm.Held().pose.model[Cover], CoverOpen()) && before == g.space.regions[0].bytes,
              "parts write off: worked out for the draw data's writer, not written");
    }
    {
        Game g;
        g.Rest();
        g.in.want = Hold(1);
        g.in.plan = nullptr;
        for (int i = 0; i < 200; ++i) g.Step();
        Check(!g.arm.Holds() && g.IsHome(), "no plan: nothing is held");
    }
}

// The watch measures how the gun stands in the hand some seconds after it found it: the same bones, another rig.
void TestLateFrame() {
    Game g;
    g.Rest();
    const Xf hand = body::FromQs(At(0.3f, -0.2f, 0.1f, vrik::AxisAngle({0.3f, 1, 0}, 1.1f)));
    watch::Rig better = g.rig;
    better.toWeapon = hand;
    better.measured = true;
    g.in.rig = &better;
    ++g.in.target.generation;
    g.plan.part[0].shut = body::Compose(g.plan.part[0].shut, hand);
    g.plan.part[0].open = body::Compose(g.plan.part[0].open, hand);
    g.plan.magazineIn = body::Compose(g.plan.magazineIn, hand);
    g.Step();
    Check(g.arm.Knows(&better) && !g.arm.Knows(&g.rig) && g.arm.RestSeen(), "late frame: taken with the same bones, and how it rests is not forgotten");
    g.in.want = Hold(1, true);
    for (int i = 0; i < 200; ++i) g.Step();
    Check(g.Shows(Cover, CoverOpen()) && Near(g.Bone(kModelAt, Magazine).t, TheGun().home[Magazine].t), "late frame: a plan in the hand's frame stands where it should");
    watch::Rig third = g.rig;  // not while something is held
    g.in.rig = &third;
    g.Step();
    Check(g.arm.Knows(&better) && g.Shows(Cover, CoverOpen()), "late frame: never changed in the middle of a hold");
}

// A gun whose local array is nobody's: only the model array is written, and the parts still ride with their parent.
void TestModelOnly() {
    Game g;
    for (int i = 0; i < kBones; ++i) g.SetBone(kLocalAt, i, At(9, 9, static_cast<float>(i)));
    g.Rest();
    g.in.want = Hold(1, true);
    for (int i = 0; i < 200; ++i) g.Step();
    bool untouched = true;
    for (int i = 0; i < kBones; ++i) untouched &= Near(g.Bone(kLocalAt, i), At(9, 9, static_cast<float>(i)));
    Check(!g.arm.Both() && untouched && g.Shows(Cover, CoverOpen()) && g.Shows(Handle, vrik::Mul(CoverOpen(), HomeLocal()[Handle])),
          "model only: a local array that is not this pose's is left alone");
    g.in.want = {};
    for (int i = 0; i < 200; ++i) g.Step();
    const std::vector<Qs> home = ModelOf(HomeLocal());
    bool good = true;
    for (int i = 0; i < kBones; ++i) good &= g.Shows(i, home[i], 1e-4f);
    Check(good, "model only: and it is put back");
}

// ---- The trial ------------------------------------------------------------------------------------------------------------------

void TestTrial() {
    // The game's reload: the cover up and down again, the magazine tumbling out and a new one coming up from below.
    const Gun gun = TheGun();
    Lifted l;
    float share = 0;
    for (int i = 0; i <= 150; ++i) {
        const float s = i / 150.0f;
        std::vector<Qs> local = HomeLocal();
        share = s < 0.4f ? 0 : s < 0.5f ? (s - 0.4f) * 10 : s < 0.75f ? 1 : s < 0.9f ? 1 - (s - 0.75f) / 0.15f : 0;
        local[Cover] = vrik::LocalFromModel(gun.home[Body], Between(gun.home[Cover], CoverOpen(), share));
        const float out = s < 0.2f ? s * 5 : s < 0.7f ? 1.0f : std::max(0.0f, 1 - (s - 0.7f) * 10);
        local[Magazine].t.y -= 1.2f * out;
        local[Magazine].q = vrik::AxisAngle({0, 0, 1}, 1.5f * out);
        local[Body].t.y += 0.2f * std::sin(s * 20);  // the whole gun is swung about: nobody's lift
        l.See(gun, ModelOf(local), {0, 1, 0}, {1, 0, 0});
    }
    Check(l.bone == Cover && Near(l.open, CoverOpen(), 0.02f), "trial: the bone the reload lifts most is the cover, at its highest");
    Check(l.fell == Magazine, "trial: ... and the magazine is what fell out");
    Check(l.metres > 0.35f && l.metres < 0.9f, "trial: ... and by how much");
    Lifted still;
    for (int i = 0; i < 100; ++i) still.See(gun, gun.home, {0, 1, 0}, {1, 0, 0});
    Check(still.bone == -1, "trial: a gun that stands still lifts nothing");

    Trial trial;
    Check(trial.Step(10, false) < 0 && !trial.Runs(), "trial: nothing before the magazine is empty");
    bool good = trial.Step(11, true) == 1 && trial.Step(13.9, false) == 1;
    const float half = trial.Step(14.75, false);
    good &= half > 0.45f && half < 0.55f && trial.Step(15.4, false) > 0 && trial.Step(15.6, false) < 0;
    Check(good, "trial: up for 3 s, down in 1.5, over");
    Check(trial.Step(16, true) < 0 && trial.Step(17.7, true) == 1, "trial: again after two seconds");

    // Through the whole chain, with the plan made for it.
    Game g;
    g.Rest();
    Qs up = g.arm.TheGun().home[Cover];
    up.t.y += 0.4f;
    g.plan = TrialPlan(g.arm.TheGun(), 10020100, Cover, up, -1);
    g.in.want = Hold(1);
    for (int i = 0; i < 200; ++i) {
        if (i % 8 == 0) g.Animate();
        g.Step();
    }
    Check(g.plan.ok && g.Shows(Cover, up) && g.Shows(Magazine, TheGun().home[Magazine]), "trial: `bone N UP` holds that bone up, and nothing else");
    Check(!TrialPlan(g.arm.TheGun(), 1, kBones, up, -1).ok && !TrialPlan(g.arm.TheGun(), 1, -1, up, kBones).ok &&
              !TrialPlan(g.arm.TheGun(), 1, -1, up, -1).ok,
          "trial: a bone the gun has not: no trial");
    // The whole gun lifted by its root, and its magazine hidden.
    Game all;
    all.Rest();
    Qs root = all.arm.TheGun().home[Root];
    root.t.y += 0.4f;
    all.plan = TrialPlan(all.arm.TheGun(), 10020100, Root, root, Magazine);
    all.in.want = Hold(1, true);
    for (int i = 0; i < 200; ++i) {
        if (i % 8 == 0) all.Animate();
        all.Step();
    }
    const std::vector<Qs> rest = ModelOf(HomeLocal());
    bool lifted = true;
    for (int i : {Root, Body, Cover, Handle, Half, Twin, Bolt}) lifted &= Near(all.Bone(kModelAt, i).t, rest[i].t + V3{0, 0.4f, 0}, 2e-3f);
    Check(lifted && std::fabs(all.Bone(kModelAt, Round).s.x - kGone) < 1e-3f,
          "trial: `bone 0 0.4 hide N`: the whole gun goes up, its magazine is out of sight");
    all.in.want = {};
    for (int i = 0; i < 200; ++i) all.Step();
    Check(all.IsHome(), "trial: and it all comes home");
}

}  // namespace

int main() {
    TestWords();
    TestWant();
    TestBetween();
    TestPosed();
    TestChange();
    TestHold(false);
    TestHold(true);
    TestMadeFromOurs();
    TestTorn();
    TestLetGo();
    TestLateFrame();
    TestModelOnly();
    TestTrial();
    std::printf("%s: %d failure(s)\n", bridgetest::g_failures ? "FAILED" : "PASSED", bridgetest::g_failures);
    return bridgetest::g_failures ? 1 : 0;
}
