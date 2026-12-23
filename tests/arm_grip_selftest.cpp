// The hold (src/body/ArmGrip.h, docs/VRIK-V1-BUILD.md 14): a gun stays in its hand and on its ray whatever the game does with its own
// arms under it. The replay plays what runs 81 to 89 showed (2026-12-23, "as it fires it sends the weapon to the left and breaks
// bones"): a game that fires on the move, writes only some of the arm's bones again, keeps the places it finds, and holds the weapon
// another way meanwhile. It runs the way it was until run89 (`grip game`) through the same replay, to show the replay is hard enough.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "body/ArmGrip.h"
#include "body/FacingNow.h"
#include "body/WaistNow.h"
#include "legged_acs.h"

using namespace rv::vrik;
using rv::stereo::Pose;

namespace {
int g_failures = 0;
bool g_tell = false;  // a second argument: every picture whose arm is not where its own solve has it
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const char* what) {
    std::printf("%s: %s: %.4f (under %.4f)\n", value < most ? "ok  " : "FAIL", what, value, most);
    if (!(value < most)) ++g_failures;
}

// What the game does while it fires.
enum class Fire {
    Whole,      // writes every bone again, its own hold unchanged
    Some,       // writes the bones the arm is aimed with again, and what hangs on them only now and then: what runs 85, 88 and 89 counted in
                // every second with shots in it (27 of 27: 24 to 48 looks a second at a model array partly written again; without shots: 0)
    Left,       // ... and once in the burst makes its local array from the model one while that holds ours, and leaves what comes of it
    Blend,      // another hold of the weapon, over ten frames: 0.5 m and 30 deg away
    Jump,       // ... from one frame to the next
    Half,       // a blend that is not done: a hundredth short, in every number
};

struct Player {
    Pose ref, head, grip[2], aim[2];
};
Quat Yaw(float deg) { return AxisAngle({0, 1, 0}, deg * kRad); }
// Two hands that hold their guns out ahead and move a little, as in a burst; `still`: not at all.
Player HandsAt(float t, bool still) {
    Player p;
    const float s = still ? 0.0f : 1.0f;
    p.ref.p = p.head.p = {0, 1.7f, 0};
    p.head.q = Yaw(8 * s * std::sin(t * 1.1f));
    for (int k = 0; k < 2; ++k) {
        const float x = k == 0 ? -1.0f : 1.0f;
        p.grip[k].p = {x * 0.2f + 0.04f * s * std::sin(t * 1.7f + k), 1.45f + 0.04f * s * std::sin(t * 2.3f), -0.35f};
        p.grip[k].q = QMul(Yaw(12 * s * std::sin(t * 1.3f + k)), AxisAngle({1, 0, 0}, (0.2f + 0.1f * s * std::sin(t * 0.9f)) ));
        p.aim[k] = p.grip[k];
    }
    return p;
}

struct Off {
    float gunM = 0, gunDeg = 0;   // the drawn weapon from the first frame's place in the drawn hand
    float finger = 0;             // the farthest a finger's bone lies from its place on the bone it hangs from, metres
    float ray = 0;                // the drawn barrel from the controller's ray, deg
    float palm = 0;               // the drawn gun's grip from the player's hand, metres
    float helper = 0;             // the most the wrist's helper (a sword hangs on it) turned on the forearm in one frame, deg
    float step = 0;               // the most the gun moved against the player's hand from one picture to the next, metres
    int refused = 0, torn = 0;
};

// The made-up AC, with the helpers a sword or the armour hangs on. Another one while `g_made` says so: as many bones as run90's four legs and
// tank had in play, its parts' before the arms' (so that those have the numbers over 255).
struct Made {
    rv::legs::Kind kind = rv::legs::Kind::Two;
    size_t bones = 0;
};
Made g_made;
rv::legged::Ac MakeAc() {
    rv::legged::Ac a = rv::legged::Make(g_made.kind, g_made.bones ? rv::legged::Near(g_made.kind) : rv::legged::Shape{}, g_made.bones ? g_made.bones - 4 : 0, g_made.bones > 0);
    for (const char* p : {"L_", "R_"}) {
        const Qs w = a.model[a.Find(std::string(p) + "Wrist")], u = a.model[a.Find(std::string(p) + "UpperArm")];
        a.Add(std::string(p) + "HandTwist", std::string(p) + "ForeArm", w.t, w.q);
        a.Add(std::string(p) + "UpArmTwist", std::string(p) + "UpperArm", u.t + Rot(u.q, {1.2f, 0, 0}), u.q);
    }
    return a;
}

struct Stage {
    rv::legged::Ac ac = MakeAc();
    BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    Config c;
    std::vector<uint8_t> mem[kArrays];
    Ledger ledger;
    ArmOffsets offsets;
    ArmGrip grip;
    BodySolver solver;
    GamePose last, look;
    Solution answer;
    SolveReport rep;
    std::vector<Qs> posed;
    rv::heft::Config feel;
    float share = 0;              // how heavy the guns are
    int weapon[2] = {20010000, 10020100};
    bool still = false;
    float walk = 0;               // the AC walks: the game's arms swing
    float hips = 0;               // ... and its hips are turned so far under the chest, deg (its facing is held while it fires)
    float made = 0, madeDeg = 0;  // the gun as the game makes it from the local array, off the pilot's hand: the most, metres; its turn off the solved one
    V3 other;                     // the right weapon is held elsewhere in the hand, by the game itself
    float raise = 0.25f;          // how far the game's arms go up to shoot
    double now = 0;
    int frame = 0, refused = 0, torn = 0;
    float firing = 0;             // how far the game has raised its arms to shoot
    GripSeen seen[2];

    explicit Stage(const char* words) {
        c = ParseConfig(std::string("arms on\nat pose\n") + words).config;
        mem[0] = rv::legged::Bytes(ac.rest);
        mem[1] = rv::legged::Bytes(rv::legged::Composed(ac.rest, ac.parents));
    }
    std::vector<Qs> Read(Array a) const {
        std::vector<Qs> v(static_cast<size_t>(rig.n));
        for (int i = 0; i < rig.n; ++i) v[i] = rv::body::LoadQs(mem[static_cast<int>(a)].data() + i * kQs);
        return v;
    }
    void Write(Array a, int bone, const Qs& x) { StoreQs(mem[static_cast<int>(a)].data() + bone * kQs, x); }

    // The game's own pose of this frame: it walks, and raises its arms toward what it aims at.
    std::vector<Qs> Game(bool fire, Fire how, int shots) {
        const float t = static_cast<float>(now);
        firing += std::clamp((fire ? 1.0f : 0.0f) - firing, -0.05f, 0.1f);
        std::vector<Qs> l = ac.rest;
        const auto turn = [&](const std::string& n, V3 axis, float rad) {
            const int b = ac.Find(n);
            if (b >= 0) l[b].q = QNorm(QMul(l[b].q, AxisAngle(axis, rad)));
        };
        turn("Root_Rot_XYZ", {0, 1, 0}, hips * kRad);
        turn("Spine", {0, 1, 0}, walk * 0.08f * std::sin(t * 5));
        for (int s = 0; s < 2; ++s) {
            const std::string p = s == 0 ? "L_" : "R_";
            const float x = s == 0 ? 1.0f : -1.0f;
            turn(p + "UpperArm", {0, 1, 0}, walk * 0.08f * std::sin(t * 5 + s) + raise * firing);
            turn(p + "UpperArm", {0, 0, 1}, x * walk * 0.06f * std::sin(t * 2.6f));
            turn(p + "ForeArm", {0, 1, 0}, -raise * firing + walk * 0.05f * std::sin(t * 5 + 1));
            turn(p + "Hand", {0, 1, 0}, 0.1f * firing);
            turn(p + "HandTwist", {1, 0, 0}, 0.3f + 0.4f * firing * std::sin(t * 60));  // the recoil, in the wrist's helper
            for (int k = 0; k < 5; ++k) turn(p + "Finger" + std::to_string(k), {0, 0, 1}, 0.9f);  // closed round the grip
            const int gun = rig.arm[s].weapon;
            if (s == 1) l[gun].t = l[gun].t + other;
            const float another = !fire ? 0.0f : how == Fire::Jump ? 1.0f : how == Fire::Blend ? std::min(shots / 10.0f, 1.0f) : 0.0f;
            l[gun].t = l[gun].t + V3{0.1f, -0.2f, 0.45f * x} * another;
            l[gun].q = QNorm(QMul(l[gun].q, AxisAngle({0, 1, 0.3f}, 0.52f * another)));
        }
        return l;
    }
    // It goes into the arrays. The places are left as they are found, as the game mostly does; `part`: only the bones the arm is aimed with.
    void GameWrites(const std::vector<Qs>& game, bool part, float weight, bool places) {
        for (int i : rig.order) {
            const int p = ac.parents[i];
            Qs l = game[i];
            if (!places && weight == 1 && rig.need[i] == 1) l.t = Read1(Array::Local, i).t;
            if (left && rig.inHand[i]) l = Read1(Array::Local, i);
            if (weight != 1) l.t = l.t * weight, l.q = {l.q.x * weight, l.q.y * weight, l.q.z * weight, l.q.w * weight}, l.s = l.s * weight;
            Write(Array::Local, i, l);
            const bool hangs = part && ((!rig.inHand.empty() && rig.inHand[i]) || Loose(i));
            if (!hangs) Write(Array::Model, i, p >= 0 ? Mul(Read1(Array::Model, p), l) : l);
        }
    }
    // The game takes its local array from the model one: a hand that is ours by now, and a weapon that is not yet.
    void Mix(const std::vector<Qs>& game) {
        const std::vector<Qs> m = rv::legged::Composed(game, ac.parents);
        for (int i = 0; i < rig.n; ++i)
            if (rig.inHand[i] && !rig.inHand[ac.parents[i]]) Write(Array::Local, i, LocalFromModel(Read1(Array::Model, ac.parents[i]), m[i]));
        left = true;
    }
    bool left = false;
    Qs Read1(Array a, int i) const { return rv::body::LoadQs(mem[static_cast<int>(a)].data() + i * kQs); }
    bool Loose(int i) const {  // not on the way from the shoulder to the hand
        for (int s = 0; s < 2; ++s)
            if (!IsUnder(ac.parents, rig.arm[s].hand, i) && std::find(rig.loose[s].begin(), rig.loose[s].end(), i) != rig.loose[s].end()) return true;
        return false;
    }
    void Apply() {
        if (!answer.bones) return;
        std::vector<Kept> stale;
        ApplySolution(answer, Space::Both, mem, &ledger, &stale, [](Array, int, const uint8_t*, int) { return true; });
        for (const Kept& k : stale)
            if (k.sane) std::memcpy(mem[static_cast<int>(k.array)].data() + static_cast<size_t>(k.bone) * kQs, k.game, kQs);
    }
    void Look(Hook hook) {
        for (int a = 0; a < kArrays; ++a) ledger.Look(static_cast<Array>(a), hook, mem[a].data(), static_cast<size_t>(rig.n));
    }

    // One frame: the game's writes with our thread behind them, the camera, the solve, and the picture of what stands there then.
    void Frame(bool fire, Fire how, int shots, Off* off) {
        now += 1 / 72.0;
        ++frame;
        const std::vector<Qs> game = Game(fire, how, shots);
        const bool some = fire && (how == Fire::Some || how == Fire::Left);
        if (fire && how == Fire::Left && shots == 100) Mix(game);
        GameWrites(game, some && shots % 12 != 0, fire && how == Fire::Half ? 0.996f : 1.0f, how != Fire::Left && (shots % 40 == 0 || !answer.bones));
        Look(Hook::Pose);  // the pose thread puts ours back
        if (Qs at; c.waistDrawn && HipsNow(rig, mem[0].data(), mem[0].size(), &at)) StandOn(rig, at, &answer);
        Apply();
        if (Qs gun; answer.bones && rep.arm[1].fade >= 1 && MadeOf(rig, mem[0].data(), mem[0].size(), rig.arm[1].weapon, &gun)) {
            made = std::max(made, Len(gun.t - rep.arm[1].palm));
            madeDeg = std::max(madeDeg, Deg(QAngle(gun.q, answer.solved[rig.arm[1].weapon].q)));
        }
        Look(Hook::Camera);
        look.at = now;
        for (int s = 0; s < 2; ++s) LookAtGrip(rig, s, grip, Read(Array::Model), &seen[s]);
        if (TakePose(rig, mem[1], mem[0], ledger, last.ok ? &last : nullptr, &look, c.footing, !c.gripFixed)) {
            offsets.Hold(rig, c, now, &look);
            if (c.gripFixed)
                for (int s = 0; s < 2; ++s) grip.Hold(rig, s, {weapon[s], !fire && firing <= 0}, ledger, now, &look);
            std::swap(last, look);
        } else {
            ++torn;
            if (!last.ok) return;
        }
        const Player p = HandsAt(static_cast<float>(now), still);
        SolveInput in;
        in.now = now;
        in.pose = &last;
        in.haveView = in.haveHead = in.haveEye = true;
        in.yawRad = kPi;
        in.ref = p.ref;
        in.head = p.head;
        in.eye = rig.restModel[rig.head].t + V3{0, 0.35f, -1.0f};
        for (int s = 0; s < 2; ++s) {
            in.hand[s] = in.aiming[s] = true;
            in.grip[s] = p.grip[s];
            in.aim[s] = p.aim[s];
            in.load[s].share = share;
        }
        if (share > 0) in.feel = &feel;
        in.handClock = now;
        if (!solver.Step(rig, c, in, &posed, &rep)) return;
        const char* why = "";
        if (!MakeSolution(rig, last, posed, static_cast<uint64_t>(frame), 0, &answer, &why)) {
            ++refused;
        }
        offsets.Told(rig, posed);
        Apply();
        if (!off || !(rep.arm[1].fade >= 1)) return;
        // The picture: the model array as it stands.
        const std::vector<Qs> m = Read(Array::Model);
        for (int s = 0; s < 2; ++s) {
            const ArmBones& a = rig.arm[s];
            const Qs held = LocalFromModel(m[a.hand], m[a.weapon]);
            const QsDiff d = Diff(held, ac.rest[a.weapon]);
            off->gunM = std::max(off->gunM, d.metres);
            off->gunDeg = std::max(off->gunDeg, Deg(d.radians));
            for (int f = 0; f < kFingers; ++f)
                for (int j = 0; j < kFingerJoints; ++j) {
                    const int b = a.finger[f][j];
                    if (b >= 0) off->finger = std::max(off->finger, Len(LocalFromModel(m[ac.parents[b]], m[b]).t - ac.rest[b].t));
                }
            MapSettings map;
            map.yawRad = in.yawRad;
            Quat ask = rv::aim::BarrelToModel(rv::aim::AskedBarrel(in.ref, in.aim[s], c.aimOffset[s]), map, in.lean);
            const V3 barrel = Rot(QMul(m[a.weapon].q, rv::aim::BarrelInBone(c.barrel, c.barrelUp, s)), {1, 0, 0});
            const int twist = ac.Find(s == 0 ? "L_HandTwist" : "R_HandTwist");
            const Quat turned = LocalFromModel(m[a.fore], m[twist]).q;
            if (haveAt) off->helper = std::max(off->helper, Deg(QAngle(turned, twistWas[s])));
            twistWas[s] = turned;
            off->ray = std::max(off->ray, Deg(AngleBetween(barrel, Rot(ask, {1, 0, 0}))));
            const V3 at = m[a.weapon].t - rep.arm[s].palm;
            off->palm = std::max(off->palm, Len(at));
            if (haveAt) off->step = std::max(off->step, Len(at - was[s]));
            was[s] = at;
        }
        haveAt = true;
        off->refused = refused;
        off->torn = torn;
    }
    static float Deg(float rad) { return rad / kRad; }
    V3 was[2];
    Quat twistWas[2];
    bool haveAt = false;
};

// Three seconds calm, a burst of three seconds, two more seconds calm. The worst in the burst and after it.
struct Played {
    Off calm, burst, after;
    bool learned = false;
};
Played Play(Stage* s, Fire how, bool walking = true, bool fromStart = false) {
    Played p;
    s->walk = 0;
    int f = 0;
    if (!fromStart) {
        for (int i = 0; i < 216; ++i, ++f) s->Frame(false, how, i, i > 60 ? &p.calm : nullptr);
    } else {
        for (int i = 0; i < 30; ++i, ++f) s->Frame(true, how, i, nullptr);  // (the arms come in)
    }
    p.learned = s->grip.Learned(1);
    s->walk = walking ? 1.0f : 0.0f;
    for (int i = 0; i < 216; ++i, ++f) s->Frame(true, how, i, &p.burst);
    for (int i = 0; i < 144; ++i, ++f) s->Frame(false, how, i, &p.after);
    return p;
}
void Say(const char* what, const Off& o) {
    std::printf("      %-26s gun %.3f m %.1f deg from its place in the hand, a finger %.3f m, the barrel %.2f deg off the ray, the grip %.3f m off the pilot's hand, "
                "in one frame %.3f m; refused %d torn %d\n",
                what, o.gunM, o.gunDeg, o.finger, o.ray, o.palm, o.step, o.refused, o.torn);
}

// The picture draws last frame's answer on the body and before the eyes of this frame. How far its arms then stand from where a solve
// for this very frame has them: the shoulder, the elbow, the wrist and the hand seen from the eye, metres, the hand's and the gun's turn,
// deg, and how far the drawn grip is from the pilot's hand, deg.
struct Moment {
    Quat body;           // the AC's rotation
    float view = kPi;    // the view base's yaw in the world, radians
    Player player;
    V3 eye;              // from the AC's place, world axes
    double now = 0;
};
struct Shifted {
    double places = 0, elbow = 0, turns = 0, seen = 0;  // the most
    int off = 0, pictures = 0, again = 0;    // pictures with the grip over a quarter of a degree off; solved again
};
// The eyes: the AC's head as its body stands, and a metre ahead of it by the way the pilot looks (acEyes::EyeBase; run91's trace).
V3 HeadAt(const BodyRig& rig) { return {rig.restModel[rig.head].t.x, 0, rig.restModel[rig.head].t.z}; }
V3 EyesAhead(const BodyRig& rig, Quat body, float view) {
    MapSettings ahead;
    ahead.yawRad = view;
    return V3{0, rig.restModel[rig.head].t.y + 0.35f, 0} + Rot(body, HeadAt(rig)) + BaseToModel({0, 0, 1.0f}, ahead);
}
template <class At>
Shifted Drawn(const rv::legged::Ac& ac, bool drawn, int frames, At&& at) {
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    const Config c = ParseConfig("arms on\nat pose\n").config;
    BodySolver solver, before;
    FacingWatch watch;
    SolveInput in;
    std::vector<Qs> m, now;
    SolveReport r;
    GamePose pose;
    pose.ok = true;
    pose.local = ac.rest;
    pose.model = rv::legged::Composed(ac.rest, ac.parents);
    Shifted o;
    double was = 0;
    for (int i = 0; i < frames; ++i) {
        const Moment f = at(i);
        if (drawn && i > 0) {  // the game has turned the body for this frame; its camera comes a millisecond later
            Facing to;
            float off = 0;
            if (watch.Turned(f.body, true, &to, &off)) {
                BodySolver again = before;
                SolveInput turned = in;
                Face(c, rig.frontYaw, HeadAt(rig), watch.SolvedFor(), to, &turned);
                SolveReport rr;
                again.Step(rig, c, turned, &m, &rr);
                ++o.again;
            }
        }
        const std::vector<Qs> picture = m;
        in = SolveInput{};
        in.now = pose.at = f.now;
        in.pose = &pose;
        in.haveView = in.haveHead = in.haveEye = true;
        in.ref = f.player.ref;
        in.head = f.player.head;
        in.eye = Rot(QConj(f.body), f.eye);
        for (int s = 0; s < 2; ++s) {
            in.hand[s] = in.aiming[s] = true;
            in.grip[s] = f.player.grip[s];
            in.aim[s] = f.player.aim[s];
        }
        Face(c, rig.frontYaw, HeadAt(rig), {f.body, f.view}, {f.body, f.view}, &in);
        watch.Solved({f.body, f.view});
        before = solver;
        solver.Step(rig, c, in, &m, &r);
        const bool gap = f.now - was > 0.05;  // (a trace has pauses)
        was = f.now;
        if (i < 60 || picture.empty() || gap) continue;
        ++o.pictures;
        MapSettings map;
        map.yawRad = f.view;
        map.scale = r.arm[0].scale;
        double most = 0;
        for (int s = 0; s < 2; ++s) {
            const ArmBones& a = rig.arm[s];
            for (int b : {a.upper, a.fore, a.wrist, a.hand, a.weapon}) {
                const double d = Len(picture[b].t - m[b].t);
                if (d > 1e-3 && drawn && g_tell) std::printf("        frame %d %s %.4f m, shoulder gives %.3f, lean %.2f\n", i, ac.names[b].c_str(), d, r.arm[s].give, r.leanDeg);
                (b == a.fore ? o.elbow : o.places) = std::max(b == a.fore ? o.elbow : o.places, d);
            }
            for (int b : {a.hand, a.weapon}) o.turns = std::max(o.turns, static_cast<double>(QAngle(picture[b].q, m[b].q) / kRad));
            const V3 grip = Rot(f.body, picture[a.weapon].t) - f.eye, mine = Rot(f.body, r.arm[s].palm) - f.eye;
            most = std::max(most, static_cast<double>(AngleBetween(grip, mine) / kRad));
        }
        o.seen = std::max(o.seen, most);
        o.off += most > 0.25;
    }
    return o;
}
// The hands still, the body and the view turned so far.
Moment Still(const BodyRig& rig, int i, float body, float view) {
    Moment m;
    m.now = i / 72.0;
    m.body = Yaw(body);
    m.view = WrapPi(kPi + view * kRad);
    m.player = HandsAt(1.0f, true);
    m.eye = EyesAhead(rig, m.body, m.view);
    return m;
}
void Say(const char* what, const Shifted& o) {
    std::printf("      %-22s shoulder and hand up to %.4f m, the elbow %.4f m, the hand's turn %.3f deg from this frame's own; the gun up to %.2f deg beside the pilot's hand, %d of %d pictures over a quarter of a degree; solved again %d times\n",
                what, o.places, o.elbow, o.turns, o.seen, o.off, o.pictures, o.again);
}

// A run's own trace (rubiconvr_arm_trace.csv, docs/ARM-TRUTH.md): its facings, eyes, head and hands, frame by frame.
bool Traced(const char* path, std::vector<Moment>* out) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "r") != 0 || !f) return false;
    std::vector<char> line(1 << 14);
    std::vector<std::string> names;
    int col[40];
    const char* want[40] = {"qpc", "ref_x", "ref_y", "ref_z", "ref_qx", "ref_qy", "ref_qz", "ref_qw", "head_x", "head_y", "head_z", "head_qx", "head_qy", "head_qz", "head_qw",
                            "eye_x", "eye_y", "eye_z", "ac_x", "ac_y", "ac_z", "ac_qx", "ac_qy", "ac_qz", "ac_qw", "view_yaw", "l_used_x", "l_used_y", "l_used_z", "l_aim_qx", "l_aim_qy",
                            "l_aim_qz", "l_aim_qw", "r_used_x", "r_used_y", "r_used_z", "r_aim_qx", "r_aim_qy", "r_aim_qz", "r_aim_qw"};
    double first = 0;
    while (std::fgets(line.data(), static_cast<int>(line.size()), f)) {
        if (line[0] == '#') continue;
        std::vector<std::string> v(1);
        for (const char* p = line.data(); *p && *p != '\n' && *p != '\r'; ++p)
            if (*p == ',') v.push_back({});
            else v.back() += *p;
        if (names.empty()) {
            names = v;
            for (int i = 0; i < 40; ++i) {
                col[i] = static_cast<int>(std::find(names.begin(), names.end(), want[i]) - names.begin());
                if (col[i] == static_cast<int>(names.size())) {
                    std::fclose(f);
                    return false;
                }
            }
            continue;
        }
        if (v.size() < names.size()) continue;
        double qpc = std::atof(v[static_cast<size_t>(col[0])].c_str());
        float x[40];
        for (int i = 1; i < 40; ++i) x[i] = static_cast<float>(std::atof(v[static_cast<size_t>(col[i])].c_str()));
        const auto turn = [&](int i) { return QNorm({x[i], x[i + 1], x[i + 2], x[i + 3]}); };
        if (out->empty()) first = qpc;
        Moment m;
        m.now = (qpc - first) / 1e7;
        m.player.ref = Pose{turn(4), {x[1], x[2], x[3]}};
        m.player.head = Pose{turn(11), {x[8], x[9], x[10]}};
        // The eye's place is absolute and large there: the difference first, in double.
        m.eye = {static_cast<float>(std::atof(v[static_cast<size_t>(col[15])].c_str()) - std::atof(v[static_cast<size_t>(col[18])].c_str())),
                 static_cast<float>(std::atof(v[static_cast<size_t>(col[16])].c_str()) - std::atof(v[static_cast<size_t>(col[19])].c_str())),
                 static_cast<float>(std::atof(v[static_cast<size_t>(col[17])].c_str()) - std::atof(v[static_cast<size_t>(col[20])].c_str()))};
        m.body = turn(21);
        m.view = x[25];
        m.player.grip[0].p = m.player.aim[0].p = {x[26], x[27], x[28]};
        m.player.grip[1].p = m.player.aim[1].p = {x[33], x[34], x[35]};
        m.player.grip[0].q = m.player.aim[0].q = turn(29);
        m.player.grip[1].q = m.player.aim[1].q = turn(36);
        out->push_back(m);
    }
    std::fclose(f);
    return out->size() > 100;
}
}  // namespace

int main(int argc, char** argv) {
    g_tell = argc > 2;
    {
        const Stage s("");
        Check(s.rig.Usable() && s.rig.loose[1].size() > 15 && s.rig.inHand[s.rig.arm[1].weapon] && s.rig.inHand[s.rig.arm[0].finger[2][2]] &&
                  !s.rig.inHand[s.rig.arm[1].hand] && !s.rig.inHand[s.rig.arm[1].fore],
              "the weapon and the fingers hang from the hand, the arm's own bones do not");
        Check(s.c.gripFixed && s.c.facingDrawn && !ParseConfig("arms on\ngrip game\nfacing solved\n").config.gripFixed &&
                  !ParseConfig("arms on\nfacing solved\n").config.facingDrawn && !ParseConfig("grip loose\n").errors.empty(),
              "`grip` and `facing`: on by default, off by a word");
    }
    const auto together = [](const Played& b) {
        const float gun = std::max({b.calm.gunM, b.burst.gunM, b.after.gunM}), finger = std::max({b.calm.finger, b.burst.finger, b.after.finger});
        CheckUnder(gun, 0.002, "the gun from its place in the hand, metres");
        CheckUnder(std::max({b.calm.gunDeg, b.burst.gunDeg, b.after.gunDeg}), 0.1, "... and turned in it, deg");
        CheckUnder(finger, 0.002, "a finger from its place, metres");
        CheckUnder(std::max(b.burst.palm, b.after.palm), 0.01, "the gun's grip off the pilot's hand, metres");
        CheckUnder(std::max(b.burst.step, b.after.step), 0.01, "... and the most it moved there in one frame, metres");
        Check(!b.after.refused, "every answer could be written");
    };
    const struct {
        Fire how;
        const char* name;
        bool moving, breaks;  // the old way comes apart in it
    } kinds[] = {{Fire::Whole, "moving, every bone written again", true, false},
                 {Fire::Some, "standing, only some of them", false, false},
                 {Fire::Some, "moving, only some of them", true, true},
                 {Fire::Left, "moving, a place of neither pose left in the array", true, true},
                 {Fire::Blend, "another hold of the weapon, blended in", true, true},
                 {Fire::Jump, "another hold, in one frame", true, true},
                 {Fire::Half, "a blend a little short", true, false}};
    for (const auto& k : kinds) {
        std::printf("---- the game fires: %s ----\n", k.name);
        Stage was("grip game\n"), is("");
        if (!k.moving) was.raise = is.raise = 0;
        const Played a = Play(&was, k.how, k.moving), b = Play(&is, k.how, k.moving);
        Say("until run89, the burst", a.burst);
        Say("until run89, after it", a.after);
        Say("now, the burst", b.burst);
        Say("now, after it", b.after);
        if (k.breaks) Check(a.burst.gunM > 0.3f, "(the replay is hard enough: the old way takes the gun out of the hand in it)");
        else Check(a.burst.gunM < 0.05f, "(the old way holds here too, as in run89's burst on the spot)");
        if (k.how == Fire::Left) Check(a.after.gunM > 0.3f, "(... and keeps it beside the hand after the last shot, as in runs 81, 85 and 88)");
        Check(b.learned, "the hold is learned in the calm before");
        together(b);
        CheckUnder(std::max(b.burst.ray, b.after.ray), 1.0, "the barrel off the controller's ray, deg");
        CheckUnder(b.burst.helper, 0.1, "what the recoil turns the wrist's helper by, on which a sword hangs, deg a frame");
        // The log must see what the pilot sees.
        const float seen = std::max(was.seen[0].gunM, was.seen[1].gunM), quiet = std::max(is.seen[0].gunM, is.seen[1].gunM);
        if (k.breaks) Check(seen > 0.3f, "the log's look at the drawn hand and gun tells the old fault");
        CheckUnder(quiet, 0.002, "... and says nothing now, metres");
    }
    for (const auto& [kind, bones] : {std::pair{rv::legs::Kind::Four, 264}, std::pair{rv::legs::Kind::Tank, 304}, std::pair{rv::legs::Kind::Tank, kMostBones}}) {
        std::printf("---- %s with %d bones ----\n", rv::legs::KindText(kind), bones);
        g_made = {kind, static_cast<size_t>(bones)};
        for (const Fire how : {Fire::Some, Fire::Left, Fire::Jump}) {
            Stage was("grip game\n"), is("");
            if (how == Fire::Some) Check(is.rig.Usable() && is.rig.n == bones && is.rig.arm[1].finger[4][2] > 255, "(the right hand's bones have numbers over 255)");
            const Played a = Play(&was, how), b = Play(&is, how);
            Say("until run89, the burst", a.burst);
            Say("now, the burst", b.burst);
            Check(a.burst.gunM > 0.3f && b.learned, "(the old way takes the gun out of the hand; now its hold is learned)");
            together(b);
            CheckUnder(std::max(b.burst.ray, b.after.ray), 1.0, "the barrel off the controller's ray, deg");
        }
        const rv::legged::Ac many = MakeAc();
        const BodyRig manyRig = MakeBodyRig(many.names, many.parents, many.rest);
        const Shifted is = Drawn(many, true, 200, [&](int i) { return Still(manyRig, i, 2.5f * i + (i % 50 < 20 ? 91.0f : 0.0f), 0); });
        Check(is.places < 1e-3 && is.seen < 0.05 && is.again > 190, "a facing that turns and snaps to the side: solved again each time, the arms stay where the pilot has them");
        g_made = {};
    }
    for (const auto& [kind, bones] : {std::pair{rv::legs::Kind::Two, 0}, std::pair{rv::legs::Kind::Reverse, 0}, std::pair{rv::legs::Kind::Four, 264}, std::pair{rv::legs::Kind::Tank, 304}}) {
        std::printf("---- the hips turn under the chest while it fires on the move: %s ----\n", rv::legs::KindText(kind));
        g_made = {kind, static_cast<size_t>(bones)};
        float off[2] = {}, turned[2] = {}, calm[2] = {}, model[2] = {};
        for (const bool now : {false, true}) {
            Stage s(now ? "" : "waist solved\n");
            for (int i = 0; i < 200; ++i) s.Frame(false, Fire::Whole, i, nullptr);
            calm[now] = s.made;
            // The stick goes round: four directions, and the hips come after each with a time of 0.08 s: up to 14 degrees in a frame.
            float to = 0;
            s.walk = 1;
            Off o;
            for (int i = 0; i < 400; ++i) {
                if (i % 40 == 0) to -= 90;
                s.hips += (to - s.hips) * (1 - std::exp(-1 / 72.0f / 0.08f));
                s.Frame(true, Fire::Some, i, &o);
            }
            off[now] = s.made;
            turned[now] = s.madeDeg;
            model[now] = o.palm;
        }
        std::printf("      made from the local array the gun stands %.3f m and %.1f deg off the pilot's hand at most for the hips of the solve, %.4f m and %.2f deg for the hips of the frame\n", off[0],
                    turned[0], off[1], turned[1]);
        Check(calm[0] < 0.002f && off[0] > 0.4f && turned[0] > 8, "(the replay shows it: nothing in calm, a swing like run93's as the direction changes)");
        CheckUnder(off[1], 0.02, "for the hips of the frame: the gun stays on the pilot's hand, metres");
        CheckUnder(turned[1], 0.1, "... and is turned as solved, deg");
        CheckUnder(std::max({calm[1], model[0], model[1]}), 0.002, "in the model array it stood right all the time, metres");
    }
    g_made = {};
    {
        // Hips the game is still blending are no hips: the chest keeps the turn it has.
        Stage s("");
        for (int i = 0; i < 100; ++i) s.Frame(false, Fire::Whole, i, nullptr);
        std::vector<uint8_t> half = s.mem[0];
        const int root = s.rig.parents[s.rig.spine];
        Qs x = rv::body::LoadQs(half.data() + root * kQs), at;
        const bool whole = HipsNow(s.rig, half.data(), half.size(), &at);
        x.q = {x.q.x * 0.6f, x.q.y * 0.6f, x.q.z * 0.6f, x.q.w * 0.6f};
        StoreQs(half.data() + root * kQs, x);
        Check(whole && !HipsNow(s.rig, half.data(), half.size(), &at) && !HipsNow(s.rig, half.data(), 48, &at) && !HipsNow(s.rig, nullptr, 0, &at), "hips in the middle of a blend, or an array too short: not taken");
        Check(!ParseConfig("arms on\nwaist solved\n").config.waistDrawn && ParseConfig("arms on\n").config.waistDrawn && !ParseConfig("waist off\n").errors.empty(), "`waist`: drawn by default, as it was by a word");
    }
    {
        std::printf("---- light weapon weight, as it ships ----\n");
        Stage is("");
        is.feel = rv::heft::ParseConfig("light").config;
        is.share = 0.6f;
        const Played b = Play(&is, Fire::Some);
        Say("now, the burst", b.burst);
        together(b);
    }
    {
        std::printf("---- a burst from the first frame on: nothing learned yet ----\n");
        Stage is("");
        Played b = Play(&is, Fire::Some, true, true);
        Check(!b.learned, "no hold is learned while the gun fires");
        b.calm = Off{};
        Say("now, the burst", b.burst);
        together(b);
        for (int i = 0; i < 60; ++i) is.Frame(false, Fire::Whole, i, nullptr);
        is.walk = 0;
        for (int i = 0; i < 60; ++i) is.Frame(false, Fire::Whole, i, nullptr);
        Check(is.grip.Learned(0) && is.grip.Learned(1), "... it is as soon as the hands are calm, on both arms");
    }
    {
        std::printf("---- another weapon, held elsewhere in the hand ----\n");
        Stage is("");
        Play(&is, Fire::Some);
        is.walk = 0;
        is.weapon[1] = 10010100;
        is.other = {0.08f, 0.03f, 0};
        is.Frame(false, Fire::Whole, 0, nullptr);
        Check(!is.grip.Learned(1) && is.grip.Learned(0), "a new weapon in the right hand: its hold is learned anew, the left one's stays");
        for (int i = 0; i < 400; ++i) is.Frame(false, Fire::Whole, i, nullptr);  // (its place is written once in 40 frames, left as ours in the others)
        const QsDiff d = is.grip.FromRest(is.rig, 1);
        Check(is.grip.Learned(1) && std::fabs(d.metres - Len(is.other)) < 1e-3f, "... 0.085 m from the skeleton's own place, as the game holds it");
        Off o;
        for (int i = 0; i < 200; ++i) is.Frame(true, Fire::Some, i, &o);
        CheckUnder(std::fabs(o.gunM - Len(is.other)), 0.002, "... and it stays so in a burst, metres");
        // One the game puts metres away is no hold.
        is.weapon[1] = 10020200;
        is.other = {0, 1.5f, 0};
        for (int i = 0; i < 200; ++i) is.Frame(false, Fire::Whole, i, nullptr);
        Check(is.grip.FromRest(is.rig, 1).metres < 1e-6f, "a weapon 1.5 m from its hand is never a hold: it stays in the hand by the skeleton's own");
    }
    {
        std::printf("---- short bursts and single shots ----\n");
        Stage is("");
        Off o;
        for (int i = 0; i < 200; ++i) is.Frame(false, Fire::Whole, i, nullptr);
        is.walk = 1;
        for (int n = 0; n < 12; ++n) {
            for (int i = 0; i < (n % 2 ? 2 : 14); ++i) is.Frame(true, Fire::Some, i + 1, &o);
            for (int i = 0; i < 20; ++i) is.Frame(false, Fire::Whole, i, &o);
        }
        CheckUnder(std::max(o.gunM, o.finger), 0.002, "a dozen of them on the move: gun and fingers in their places, metres");
        CheckUnder(o.step, 0.01, "... no jump at any first shot, metres");
    }
    {
        std::printf("---- the facing the frame is drawn with ----\n");
        // The hands still, the AC strafing left and right as in run91: its body turns by 2.5 degrees in every frame, and at a change of the stick by up to 63.
        const auto strafe = [](int i) { return 2.5f * static_cast<float>(i % 144 < 72 ? i % 144 : 144 - i % 144); };
        const auto whip = [&](int i) { return strafe(i) + 63.0f * static_cast<float>(i / 40); };
        const auto stick = [](int i) { return 120.0f * std::max(0.0f, i / 72.0f - 1); };
        const std::pair<rv::legs::Kind, const char*> kinds2[] = {{rv::legs::Kind::Two, "two legs"}, {rv::legs::Kind::Reverse, "reverse joints"}, {rv::legs::Kind::Four, "four legs"}, {rv::legs::Kind::Tank, "a tank"}};
        for (const auto& [kind, name] : kinds2) {
            const rv::legged::Ac ac = rv::legged::Make(kind, rv::legged::Near(kind));
            const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
            for (const bool hard : {false, true}) {
                const auto at = [&](int i) { return Still(rig, i, hard ? whip(i) : strafe(i), 0); };
                const Shifted was = Drawn(ac, false, 600, at), is = Drawn(ac, true, 600, at);
                std::printf("      %s, %s\n", name, hard ? "whipped round by 63 deg now and then" : "strafing left and right");
                Say("the last answer", was);
                Say("solved again", is);
                Check(was.seen > (hard ? 40 : 2) && was.off > was.pictures * 9 / 10, "(the replay shows the shift the owner saw: in nearly every picture)");
                CheckUnder(is.places * 1000, 1.0, "the shoulder, wrist, hand and gun are where this frame's own solve has them, mm");
                // (In a whip of 63 degrees the shoulders come to stand elsewhere before the eyes, and the elbow follows them at its own speed.)
                CheckUnder(is.elbow * 1000, hard ? 250.0 : 1.0, "... and the elbow, mm");
                CheckUnder(is.turns, 0.1, "... and turned as there, deg");
                CheckUnder(is.seen, 0.05, "the gun beside the pilot's hand, deg");
            }
        }
        const rv::legged::Ac ac = MakeAc();
        const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
        for (const bool alone : {false, true}) {  // the stick turns the view: with the body, and on the spot
            const auto at = [&](int i) { return Still(rig, i, alone ? 0.0f : stick(i), stick(i)); };
            const Shifted was = Drawn(ac, false, 400, at), is = Drawn(ac, true, 400, at);
            std::printf("      the stick turns the view by 120 deg/s, %s\n", alone ? "the body stands" : "the body with it");
            Say("the last answer", was);
            Say("solved again", is);
            Check(is.off <= 1 && is.seen < 2, alone ? "the arms stay with the pilot but for the turn's first picture (they were beside in all of them)" : "nothing lost but in the turn's first picture");
            Check(alone ? was.off > 300 : was.off == 0, "(as it was)");
        }
        {
            const auto at = [&](int i) { return Still(rig, i, 0, 0); };
            const Shifted is = Drawn(ac, true, 200, at);
            Check(is.again == 0 && is.seen < 0.05, "nothing turns: nothing is solved again");
        }
        {
            // What one more solve costs the pose thread, on the most bones there are.
            const rv::legged::Ac many = rv::legged::Make(rv::legs::Kind::Tank, rv::legged::Near(rv::legs::Kind::Tank), static_cast<size_t>(kMostBones));
            const BodyRig all = MakeBodyRig(many.names, many.parents, many.rest);
            const Config c = ParseConfig("arms on\n").config;
            GamePose pose;
            pose.ok = true;
            pose.local = many.rest;
            pose.model = rv::legged::Composed(many.rest, many.parents);
            BodySolver solver, again;
            std::vector<Qs> m;
            SolveReport rep;
            auto answer = std::make_unique<Solution>();
            const char* why = "";
            const auto from = std::chrono::steady_clock::now();
            constexpr int kTimes = 2000;
            for (int i = 0; i < kTimes; ++i) {
                const Moment f = Still(all, i, 2.5f * i, 0);
                SolveInput in;
                in.now = pose.at = f.now;
                in.pose = &pose;
                in.haveView = in.haveHead = in.haveEye = true;
                in.ref = f.player.ref;
                in.head = f.player.head;
                in.eye = Rot(QConj(f.body), f.eye);
                for (int s = 0; s < 2; ++s) in.hand[s] = in.aiming[s] = true, in.grip[s] = f.player.grip[s], in.aim[s] = f.player.aim[s];
                Face(c, all.frontYaw, HeadAt(all), {f.body, f.view}, {f.body, f.view}, &in);
                again = solver;
                solver.Step(all, c, in, &m, &rep);
                MakeSolution(all, pose, m, static_cast<uint64_t>(i), 0, answer.get(), &why);
            }
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count() / kTimes;
            std::printf("      a solve and its answer, %d bones: %.0f us\n", all.n, us);
        }
        std::vector<Moment> run;
        if (argc > 1) {
            if (Traced(argv[1], &run)) {
                const int all = static_cast<int>(run.size());
                // Its facings alone: the hands and the head held still.
                const auto facings = [&](int i) {
                    Moment m = Still(rig, 0, 0, 0);
                    const Moment& t = run[static_cast<size_t>(i)];
                    m.now = t.now, m.body = t.body, m.view = t.view;
                    m.eye = EyesAhead(rig, m.body, m.view);
                    return m;
                };
                const auto moved = [&](int i) { return run[static_cast<size_t>(i)]; };
                const Shifted was = Drawn(ac, false, all, facings), is = Drawn(ac, true, all, facings);
                std::printf("      %s: the facings of its %d frames, hands and head held still\n", argv[1], all);
                Say("the last answer", was);
                Say("solved again", is);
                CheckUnder(is.places * 1000, 1.0, "the shoulder, wrist, hand and gun are where each frame's own solve has them, mm");
                CheckUnder(is.seen, 0.1, "the gun beside the pilot's hand, deg");
                std::printf("      the same with the hands and the head as they moved (their own frame's lateness is the hand lead's: docs/HAND-LEAD.md)\n");
                Say("the last answer", Drawn(ac, false, all, moved));
                Say("solved again", Drawn(ac, true, all, moved));
            } else {
                Check(false, "the trace could be read");
            }
        }
    }
    std::printf("%s\n", g_failures ? "FAILED" : "all ok");
    return g_failures ? 1 : 0;
}
