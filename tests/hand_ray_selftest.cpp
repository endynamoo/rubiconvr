// The gun points where the controller points (docs/HAND-RAY.md): from the controller's aim pose to the barrel in the
// AC's hand (standing, walking, turned at the waist, boosting and leaning), the ray in the game's world against
// transforms built another way, the steadying filter and what it costs, the wrist's limit, and the marks in both
// eyes. The arm is the AC's own: the lengths, the bones' own axes and the weapon bone's place from run51's log. Run:
//   build\bin\hand_ray_selftest.exe
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "aim/AimDots.h"
#include "aim/BarrelAim.h"
#include "aim/HandRayStore.h"
#include "body/VrikFrame.h"

using namespace rv::vrik;
using rv::stereo::Pose;
namespace aim = rv::aim;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const char* what) {
    std::printf("%s: %s: %.3f (under %.3f)\n", value < most ? "ok  " : "FAIL", what, value, most);
    if (!(value < most)) ++g_failures;
}
float Deg(float rad) { return rad / kRad; }
float Apart(V3 a, V3 b) { return Deg(std::atan2(Len(Cross(a, b)), Dot(a, b))); }  // exact near 0, unlike acos

struct AcRig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> model, rest;
    int Add(const std::string& name, const std::string& parent, V3 t, Quat q = {}, bool inParent = false) {
        int p = -1;
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == parent) p = static_cast<int>(i);
        Qs x;
        x.t = t;
        x.q = QNorm(q);
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(p));
        rest.push_back(inParent || p < 0 ? x : LocalFromModel(model[p], x));
        model.push_back(inParent && p >= 0 ? Mul(model[p], x) : x);
        return static_cast<int>(names.size()) - 1;
    }
};

// The hand bones as the game's own animation holds them (run51): the Root_Hand bone undoes the Hand bone, so the hand
// lies along the forearm in every pose but the ones that aim.
Quat IdleHand(int side) { return side == 0 ? Quat{0.740f, -0.079f, -0.595f, 0.304f} : Quat{-0.078f, 0.740f, -0.303f, 0.595f}; }

AcRig MakeAc() {
    AcRig r;
    r.Add("Master", "", {});
    r.Add("Root", "Master", {});
    r.Add("Pelvis", "Root", {0, 4.6f, 0});
    r.Add("BD_Root", "Root", {0, 4.8f, 0});
    r.Add("Spine", "BD_Root", {0, 5.0f, 0.1f}, AxisAngle({1, 0, 0}, 0.05f));
    r.Add("Spine1", "Spine", {0, 7.2f, 0.2f});
    r.Add("Head", "Spine1", {0, 8.9f, -0.1f});
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float x = side == 0 ? 1.0f : -1.0f;
        auto at = [&](float px, float py, float pz) { return V3{x * px, py, pz}; };
        const V3 s = at(2.31f, 8.52f, 0.40f);
        const V3 u = UnitOr(at(0.838f, -2.378f, 0.609f), {}), f = UnitOr(at(0.654f, -1.149f, -1.907f), {});
        const V3 e = s + u * 2.594f, w = e + f * 2.320f;
        const V3 h = UnitOr(Cross(u, f), {}) * (side == 0 ? 1.0f : 1.0f);
        r.Add(p + "Clavicle", "Spine1", at(1.657f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add(p + "ArmJoint", p + "Clavicle", at(1.667f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add("Root_" + p + "UpperArm", p + "ArmJoint", s);
        r.Add(p + "UpperArm", "Root_" + p + "UpperArm", s, FromAxes(u, h, Cross(u, h)));
        r.Add(p + "ForeArm", p + "UpperArm", e, FromAxes(f, h, Cross(f, h)));
        r.Add(p + "Wrist", p + "ForeArm", {2.320f, 0, 0}, side == 0 ? Quat{0.707f, 0, 0, 0.707f} : Quat{-0.707f, 0, 0, 0.707f}, true);
        r.Add("Root_" + p + "Hand", p + "Wrist", {}, QConj(IdleHand(side)), true);
        r.Add(p + "Hand", "Root_" + p + "Hand", {}, IdleHand(side), true);
        const float up = side == 0 ? -1.0f : 1.0f;
        for (int k = 0; k < 5; ++k) {
            const V3 root = k == 0 ? V3{0.25f, up * 0.2f, 0.1f} : V3{0.66f, up * (0.19f - 0.13f * k), 0};
            const std::string name = p + "Finger" + std::to_string(k);
            r.Add(name, p + "Hand", root, {}, true);
            r.Add(name + "1", name, {0.227f, 0, 0}, {}, true);
            r.Add(name + "2", name + "1", {0.227f, 0, 0}, {}, true);
        }
        r.Add(p + "Weapon_00", p + "Hand", {0.573f, up * 0.212f, 0.175f}, {}, true);
    }
    return r;
}

std::vector<Qs> Composed(const std::vector<Qs>& local, const std::vector<int16_t>& parents) {
    std::vector<Qs> m(local.size());
    for (int i = 0; i < static_cast<int>(local.size()); ++i) ModelFromLocal(local, parents, i, &m[i]);
    return m;
}

// A direction of the view base's frame (x right, y up, z ahead) from yaw to the right and pitch up, degrees.
V3 Toward(float yawDeg, float pitchDeg) {
    const float y = yawDeg * kRad, p = pitchDeg * kRad;
    return {std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
}
// A controller held so that its ray goes there, rolled clockwise by `rollDeg` (OpenXR: right-handed, -Z ahead). Built from
// turns about the room's axes, not with the code under test.
Quat XrToward(float yawDeg, float pitchDeg, float rollDeg = 0) {
    return QMul(AxisAngle({0, 1, 0}, -yawDeg * kRad), QMul(AxisAngle({1, 0, 0}, pitchDeg * kRad), AxisAngle({0, 0, 1}, -rollDeg * kRad)));
}

struct Player {
    Pose ref, head, grip[2], aim[2];
    float yaw[2] = {}, pitch[2] = {}, roll[2] = {};
    float refYaw = 0;  // the head's own yaw in LOCAL at the reference
    explicit Player(float refYawDeg = 0) : refYaw(refYawDeg) {
        ref.p = head.p = {0.3f, 1.7f, -0.2f};
        ref.q = head.q = XrToward(refYaw, 0);
        for (int s = 0; s < 2; ++s) Place(s, {s == 0 ? -0.2f : 0.2f, -0.32f, 0.36f});
    }
    // A hand at `from` the head (right, up, ahead of the view base, metres).
    void Place(int s, V3 from) { grip[s].p = rv::stereo::Add(head.p, rv::stereo::Rotate(XrToward(refYaw, 0), {from.x, from.y, -from.z})); }
    void Point(int s, float yawDeg, float pitchDeg, float rollDeg = 0) {
        yaw[s] = yawDeg;
        pitch[s] = pitchDeg;
        roll[s] = rollDeg;
        aim[s].q = QMul(XrToward(refYaw, 0), XrToward(yawDeg, pitchDeg, rollDeg));
        aim[s].p = grip[s].p;
        grip[s].q = QMul(aim[s].q, AxisAngle({1, 0, 0}, 55 * kRad));  // the handle leans back from the ray, as on a real controller
    }
};

// The AC at a moment: how the game animates it, where it stands and how it is turned, and where the player looks.
struct Moment {
    const char* name = "";
    float walk = 0;       // the walk cycle's phase, radians (0: no walk)
    float crouch = 0;     // the boost's: the body 1 m lower, leaning ahead
    float bodyYaw = 180, viewYaw = 0;  // degrees, world; 180 apart: it faces where the player does
    float leanPitch = 0, leanRoll = 0; // the physics body's own tilt
    float aiming = 0;     // the game's own aiming animation in the hands, 0..1
    V3 pos{120, 6, -80};
};
std::vector<Qs> Animated(const AcRig& ac, const Moment& t) {
    std::vector<Qs> l = ac.rest;
    auto b = [&](const char* n) { return FindBone(ac.names, n); };
    if (t.walk != 0) {
        l[b("Root")].t.y += 0.15f * std::sin(2 * t.walk);
        l[b("Spine")].q = QNorm(QMul(l[b("Spine")].q, QMul(AxisAngle({0, 1, 0}, 0.12f * std::sin(t.walk)), AxisAngle({0, 0, 1}, 0.05f * std::cos(t.walk)))));
        l[b("L_UpperArm")].q = QNorm(QMul(l[b("L_UpperArm")].q, AxisAngle({0, 1, 0}, 0.3f * std::sin(t.walk))));
        l[b("R_UpperArm")].q = QNorm(QMul(l[b("R_UpperArm")].q, AxisAngle({0, 1, 0}, -0.3f * std::sin(t.walk))));
    }
    if (t.crouch != 0) {
        l[b("Root")].t.y -= t.crouch;
        l[b("Spine")].q = QNorm(QMul(AxisAngle({1, 0, 0}, -0.35f * t.crouch), l[b("Spine")].q));
    }
    if (t.aiming > 0) {  // the hand bone to the aiming animation's (run51), its parent only part of the way: a bent wrist
        for (int side = 0; side < 2; ++side) {
            const std::string p = side == 0 ? "L_" : "R_";
            const int h = b((p + "Hand").c_str()), root = b(("Root_" + p + "Hand").c_str());
            l[h].q = Nlerp(l[h].q, side == 0 ? Quat{0.707f, 0, -0.707f, 0} : Quat{0, 0.707f, 0, 0.707f}, t.aiming);
            l[root].q = QMul(AxisAngle({0, 0, 1}, 11 * kRad * t.aiming), QConj(l[h].q));
        }
    }
    return l;
}
Quat BodyTurn(const Moment& t) {
    return QMul(AxisAngle({0, 1, 0}, t.bodyYaw * kRad), QMul(AxisAngle({1, 0, 0}, t.leanPitch * kRad), AxisAngle({0, 0, 1}, t.leanRoll * kRad)));
}

SolveInput In(const Player& p, const GamePose* pose, const Moment& t, double now) {
    SolveInput in;
    in.now = now;
    in.pose = pose;
    in.haveView = in.haveHead = true;
    // As body/Vrik.cpp Inputs: the body's yaw is its +Z's.
    const V3 back = Rot(BodyTurn(t), {0, 0, 1});
    const float bodyYaw = std::atan2(back.x, back.z);
    in.yawRad = WrapPi(t.viewYaw * kRad - bodyYaw);
    in.lean = QNorm(QMul(QConj(BodyTurn(t)), AxisAngle({0, 1, 0}, bodyYaw)));
    in.ref = p.ref;
    in.head = p.head;
    for (int s = 0; s < 2; ++s) {
        in.hand[s] = in.aiming[s] = true;
        in.grip[s] = p.grip[s];
        in.aim[s] = p.aim[s];
    }
    return in;
}

struct Run {
    BodySolver solver;
    std::vector<Qs> posed;
    SolveReport rep;
    GamePose pose;
    double now = 0;
    bool Step(const AcRig& ac, const BodyRig& rig, const Config& c, const Player& p, const Moment& t, float dt = 1.0f / 90) {
        now += dt;
        pose.ok = true;
        pose.at = now;
        pose.local = Animated(ac, t);
        pose.model = Composed(pose.local, ac.parents);
        return solver.Step(rig, c, In(p, &pose, t, now), &posed, &rep);
    }
};
// The barrel in the world: what the player sees, from the posed bones through the AC's own matrix, with the axis
// spelled out (the weapon bone's +X).
V3 WorldBarrel(const std::vector<Qs>& posed, int weapon, const Moment& t) { return Rot(BodyTurn(t), Rot(posed[weapon].q, {1, 0, 0})); }
V3 WorldUp(const std::vector<Qs>& posed, int weapon, int side, const Moment& t) {
    return Rot(BodyTurn(t), Rot(posed[weapon].q, {0, side == 0 ? -1.0f : 1.0f, 0}));
}
V3 InWorld(const Moment& t, V3 base) { return Rot(AxisAngle({0, 1, 0}, t.viewYaw * kRad), base); }
}  // namespace

int main() {
    const AcRig ac = MakeAc();
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    Check(rig.Usable(), "the AC's rig is usable");
    const Config c = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\naim_steady off\n").config;
    Check(c.aim && c.wrist, "aim is on with the arms unless the file says otherwise");
    const int weapon[2] = {FindBone(ac.names, "L_Weapon_00"), FindBone(ac.names, "R_Weapon_00")};

    // ---- The rig is the game's ----
    {
        for (int s = 0; s < 2; ++s) {
            const ArmBones& a = rig.arm[s];
            const V3 fore = UnitOr(ac.model[a.wrist].t - ac.model[a.fore].t, {});
            CheckUnder(Apart(Rot(ac.model[weapon[s]].q, {1, 0, 0}), fore), 0.2, s == 0 ? "left: the resting barrel runs along the forearm, as in run51" : "right: the resting barrel runs along the forearm, as in run51");
        }
    }

    // ---- Controller to barrel ----
    const Moment moments[] = {
        {"standing", 0, 0, 180, 0, 0, 0, 0},
        {"the game's own aiming pose underneath", 0, 0, 180, 0, 0, 0, 1},
        {"walking", 1.3f, 0, 178, 0, 0, 0, 0},
        {"turned 70 degrees at the waist", 0, 0, 250, 0, 0, 0, 0.5f},
        {"facing away from the view", 0, 0, 20, 0, 0, 0, 0},
        {"boosting", 0, 1, 170, -35, 0, 0, 1},
        {"boosting, the body itself leaning", 0, 1, 140, -35, 14, -9, 0},
    };
    const float dirs[][3] = {{0, 0, 0}, {-12, 5, 10}, {18, -8, -20}, {-25, 20, 0}, {30, 12, 35}, {5, -30, -45}, {-8, 35, 15}};
    for (const Moment& t : moments) {
        float worst = 0, worstUp = 0, worstMiss = 0, bend = 0;
        for (const auto& d : dirs) {
            Player p(40);
            Run run;
            for (int s = 0; s < 2; ++s) p.Point(s, s == 0 ? -d[0] : d[0], d[1], d[2]);
            bool posed = false;
            for (int i = 0; i < 120; ++i) posed = run.Step(ac, rig, c, p, t);
            for (int s = 0; s < 2 && posed; ++s) {
                const V3 want = InWorld(t, Toward(p.yaw[s], p.pitch[s]));
                worst = std::max(worst, Apart(WorldBarrel(run.posed, weapon[s], t), want));
                // Its upper side: straight up turned with the ray, then rolled clockwise about it.
                const V3 up = InWorld(t, Rot(AxisAngle(Toward(p.yaw[s], p.pitch[s]), -p.roll[s] * kRad), Toward(p.yaw[s], p.pitch[s] + 90)));
                worstUp = std::max(worstUp, Apart(WorldUp(run.posed, weapon[s], s, t), up));
                worstMiss = std::max(worstMiss, run.rep.arm[s].miss);
                bend = std::max(bend, run.rep.arm[s].bendDeg);
            }
            if (!posed) worst = 999;
        }
        std::printf("---- %s (the most wrist bend %.0f deg, the hand at most %.2f m from its goal)\n", t.name, bend, worstMiss);
        CheckUnder(worst, 0.05, "both barrels along their controllers' rays, degrees off at most");
        CheckUnder(worstUp, 0.05, "... and upright with the controllers, degrees");
    }

    // ---- How far the wrist must bend, over the places a hand is held at ----
    {
        const V3 places[] = {{0.2f, -0.32f, 0.36f}, {0.25f, -0.6f, 0.1f}, {0.25f, -0.55f, 0.25f}, {0.15f, -0.2f, 0.25f}, {0.45f, -0.3f, 0.3f},
                             {0.1f, -0.1f, 0.5f}, {-0.1f, -0.35f, 0.35f}, {0.3f, 0.05f, 0.3f}, {0.2f, -0.45f, 0.5f}, {0.35f, -0.7f, 0.0f}};
        const float yaws[] = {-40, -15, 0, 15, 40}, pitches[] = {-35, -10, 0, 15, 40};
        std::vector<float> bends[2];
        int held = 0, count = 0;
        float worst = 0;
        for (int pass = 0; pass < 2; ++pass) {
            Config k = c;
            k.elbowAim = pass == 0 ? 0.0f : c.elbowAim;
            for (float front : {180.0f, 280.0f}) {
                Moment t = moments[0];
                t.bodyYaw = front;
                for (const V3& at : places)
                    for (float y : yaws)
                        for (float pt : pitches) {
                            Player p;
                            Run run;
                            for (int side = 0; side < 2; ++side) {
                                p.Place(side, {side == 0 ? -at.x : at.x, at.y, at.z});
                                p.Point(side, side == 0 ? -y : y, pt);
                            }
                            for (int i = 0; i < 60; ++i) run.Step(ac, rig, k, p, t);
                            bends[pass].push_back(run.rep.arm[1].bendDeg);
                            if (pass == 0) continue;
                            ++count;
                            held += run.rep.arm[1].limited;
                            worst = std::max(worst, run.rep.arm[1].offDeg);
                        }
            }
            std::sort(bends[pass].begin(), bends[pass].end());
        }
        const size_t n = bends[1].size();
        std::printf("---- 10 places of the hand x 25 directions x 2 stances: the wrist bends %.0f deg (median), %.0f (9 in 10), %.0f (most); without "
                    "elbow_aim %.0f, %.0f, %.0f; held short of the ray in %d of %d, by %.1f deg at most\n",
                    bends[1][n / 2], bends[1][n * 9 / 10], bends[1][n - 1], bends[0][n / 2], bends[0][n * 9 / 10], bends[0][n - 1], held, count, worst);
        Check(bends[1][n * 9 / 10] < bends[0][n * 9 / 10] && bends[1][n / 2] < bends[0][n / 2], "the elbow behind the gun spares the wrist");
        Check(held * 25 < count, "the wrist limit is met in fewer than 1 in 25 of them");
        CheckUnder(worst, 10, "... and then the gun stops short by, degrees (an arm hanging straight down, the gun 40 degrees up)");
    }

    // ---- The wrist's limit, smoothly ----
    {
        const V3 fore = UnitOr({0.3f, -0.4f, 0.86f}, {});
        const V3 axis = UnitOr(Cross(fore, {0, 1, 0}), {});
        float last = 0, step = 0, most = 0, lag = 0;
        bool same = true, plane = true;
        for (int i = 0; i <= 1790; ++i) {
            const float deg = 0.1f * static_cast<float>(i);
            const V3 barrel = Rot(AxisAngle(axis, deg * kRad), fore);
            const aim::WristBend b = aim::LimitBend(barrel, fore, 125);
            const V3 now = Rot(b.turn, barrel);
            const float is = Apart(now, fore);
            if (deg <= 104.9f) same = same && Apart(now, barrel) < 0.02f;
            if (i > 0) step = std::max(step, std::fabs(is - last)), lag = std::max(lag, last - is);
            plane = plane && std::fabs(Dot(now, axis)) < 1e-3f;
            most = std::max(most, is);
            last = is;
        }
        Check(same && plane, "inside the limit the barrel is untouched, past it it stays in the plane of the bend");
        Check(most < 125.0f && step < 0.12f && lag < 0.02f, "the limit is never passed, and reached without a jump or a step back");
        Check(aim::LimitBend(fore * -1.0f, fore, 180).deg > 179, "wrist_limit 180: none");
    }

    // ---- The offset, one hand at a time, live ----
    {
        const Config k = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\naim_steady off\naim_offset right 10 -5 90\n").config;
        Player p;
        Run run;
        for (int s = 0; s < 2; ++s) p.Point(s, 0, 0);
        for (int i = 0; i < 60; ++i) run.Step(ac, rig, k, p, moments[0]);
        const V3 r = WorldBarrel(run.posed, weapon[1], moments[0]), l = WorldBarrel(run.posed, weapon[0], moments[0]);
        CheckUnder(Apart(l, {0, 0, 1}), 0.05, "aim_offset right: the left gun stays, degrees");
        Check(std::fabs(Deg(std::asin(r.y)) - 10) < 0.05f && std::fabs(Deg(std::atan2(r.x, r.z)) + 5) < 0.1f, "... the right one points 10 degrees higher and 5 to the left");
        Check(WorldUp(run.posed, weapon[1], 1, moments[0]).x > 0.98f, "... rolled a quarter turn clockwise: its upper side to the right");
        const Config b = ParseConfig("arms on\naim_offset 0 0 0\narm_length 1\narm_stretch 0\nbarrel z -y\n").config;
        const Quat right = aim::BarrelInBone(b.barrel, b.barrelUp, 1), left = aim::BarrelInBone(b.barrel, b.barrelUp, 0);
        Check(Len(Rot(right, {1, 0, 0}) - V3{0, 0, 1}) < 1e-4f && Len(Rot(right, {0, 1, 0}) - V3{0, -1, 0}) < 1e-4f &&
                  Len(Rot(left, {1, 0, 0}) - V3{0, 0, 1}) < 1e-4f && Len(Rot(left, {0, 1, 0}) - V3{0, 1, 0}) < 1e-4f,
              "barrel z -y: the right bone's axes, the left's with Y turned round");
        const Quat own = aim::BarrelInBone(c.barrel, c.barrelUp, 1);
        CheckUnder(Deg(QAngle(own, Quat{})), 0.01, "the default is the right weapon bone's own frame");
        const ConfigParse bad = ParseConfig("arms on\nbarrel x -x\naim_offset 1 2\nmuzzle 1\naim_steady 3\nwrist_limit 5\n");
        Check(bad.config.barrel == 1 && bad.config.aimOffset[1][0] == -22 && bad.errors.find("line 2") != std::string::npos &&
                  bad.errors.find("line 3") != std::string::npos && bad.errors.find("line 4") != std::string::npos &&
                  bad.errors.find("line 5") != std::string::npos && bad.errors.find("line 6") != std::string::npos,
              "half a word is said and ignored");
    }

    // ---- Without an aim pose, and with aim off: the hand as the grip is held, whatever the game does with its own ----
    {
        for (int way = 0; way < 2; ++way) {
            const Config k = way == 0 ? c : ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\naim off\n").config;
            Player p;
            for (int s = 0; s < 2; ++s) p.Point(s, 10, 5);
            V3 fingers[2];
            for (int anim = 0; anim < 2; ++anim) {
                Moment t = moments[anim];
                BodySolver solver;
                GamePose g;
                std::vector<Qs> posed;
                SolveReport rep;
                for (int i = 1; i <= 60; ++i) {
                    g.ok = true;
                    g.at = i / 90.0;
                    g.local = Animated(ac, t);
                    g.model = Composed(g.local, ac.parents);
                    SolveInput in = In(p, &g, t, g.at);
                    if (way == 0) in.aiming[0] = in.aiming[1] = false;
                    solver.Step(rig, k, in, &posed, &rep);
                }
                V3 across;
                HandAxes(posed, rig.arm[1], &fingers[anim], &across);
            }
            CheckUnder(Apart(fingers[0], fingers[1]), 0.1,
                       way == 0 ? "no aim pose: the hand follows the grip, not the game's own bend of the wrist (degrees between two of its animations)"
                                : "aim off: the same");
        }
    }

    // ---- The ray in the world ----
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> any(-1, 1);
        float at = 0, along = 0, view = 0, eyes = 0;
        for (int n = 0; n < 40; ++n) {
            Moment t = moments[n % 7];
            t.pos = {4000 * any(rng), 300 * any(rng), 4000 * any(rng)};
            t.bodyYaw = 180 * any(rng) + 180;
            t.viewYaw = t.bodyYaw + 180 + 60 * any(rng);
            t.leanPitch = 12 * any(rng);
            t.leanRoll = 12 * any(rng);
            Player p(180 * any(rng));
            Run run;
            for (int s = 0; s < 2; ++s) p.Point(s, 30 * any(rng), 25 * any(rng), 40 * any(rng));
            for (int i = 0; i < 90; ++i) run.Step(ac, rig, c, p, t);
            for (int s = 0; s < 2; ++s) {
                const ArmReport& a = run.rep.arm[s];
                // As body/Vrik.cpp PublishRays.
                const V3 o = t.pos + Rot(BodyTurn(t), a.muzzle), d = Rot(BodyTurn(t), a.barrel);
                // The weapon bone's own world matrix, written out as columns, times the muzzle in its frame.
                const Quat w = QMul(BodyTurn(t), run.posed[weapon[s]].q);
                const V3 bone = t.pos + Rot(BodyTurn(t), run.posed[weapon[s]].t);
                const float up = s == 0 ? -1.0f : 1.0f;
                const V3 cx = Rot(w, {1, 0, 0}), cy = Rot(w, {0, 1, 0});
                at = std::max(at, Len(o - (bone + cx * c.muzzle[0] + cy * (up * c.muzzle[1]))));
                along = std::max(along, Apart(d, InWorld(t, Toward(p.yaw[s], p.pitch[s]))));
                // The same ray in the view base's frame: the barrel is the controller's, and the muzzle turned back into
                // the world is as far from the eyes as it is there.
                view = std::max(view, Apart(a.viewBarrel, Toward(p.yaw[s], p.pitch[s])));
                const V3 head = t.pos + Rot(BodyTurn(t), run.pose.model[rig.head].t);
                eyes = std::max(eyes, Len(InWorld(t, a.viewMuzzle) - (o - head)));
            }
        }
        CheckUnder(at, 0.005, "the ray starts at the muzzle of the posed weapon, 4 km out, metres off");
        {
            const V3 m{10, 20, 30}, d = Toward(30, 20);
            const V3 in = aim::ShotStart(m, d, 3.6f, 1.3f), same = aim::ShotStart(m, d, 1.3f, 1.3f), past = aim::ShotStart(m, d, 1.0f, 1.3f);
            Check(std::fabs(Len(m - in) - 2.3f) < 1e-4f && Apart(m - in, d) < 0.05f && Len(same - m) == 0 && Len(past - m) == 0,
                  "the shot starts on the barrel's line, back inside the gun, never past the muzzle");
        }
        CheckUnder(along, 0.05, "... runs along the player's own aim in the world, degrees off");
        CheckUnder(view, 0.05, "... and is the same ray in the player's space, degrees off");
        CheckUnder(eyes, 0.01, "... from the same place against the eyes, metres off");
    }

    // ---- Published, whole, and gone again ----
    {
        aim::HandRay r{};
        Check(!aim::LatestRay(0, &r) && !r.valid && !aim::LatestRay(2, &r) && !aim::LatestRay(-1, &r), "no ray before the first solve");
        aim::HandRay w{};
        w.valid = true;
        w.origin[1] = 7;
        w.dir[2] = 1;
        w.tickMs = GetTickCount64();
        aim::ViewRay v;
        v.valid = 1;
        v.tickMs = w.tickMs;
        for (uint64_t f = 1; f <= 6; ++f) {
            v.frame = f;
            v.headFrame = 100 + f;
            v.origin.x = static_cast<float>(f);
            aim::Publish(1, w, v);
        }
        Check(aim::LatestRay(1, &r) && r.origin[1] == 7 && r.dir[2] == 1 && !aim::LatestRay(0, &r), "the right hand's ray, and only it");
        aim::ViewRay back;
        Check(aim::ViewRayFor(1, 104, 0, &back) && back.origin.x == 4 && aim::ViewRayFor(1, 0, 0, &back) && back.origin.x == 6 &&
                  aim::ViewRayFor(1, 999, 0, &back) && back.origin.x == 6,
              "the mark takes the ray of the image that is shown, the newest when that is not known");
        // Two game frames with one head pose: only the game's frame tells them apart. And frame 9 was drawn without a solve.
        for (uint64_t f = 7; f <= 10; ++f) {
            if (f == 9) continue;
            v.frame = f;
            v.headFrame = 107;
            v.origin.x = static_cast<float>(f);
            aim::Publish(1, w, v);
        }
        Check(aim::ViewRayFor(1, 107, 7, &back) && back.origin.x == 7 && aim::ViewRayFor(1, 107, 8, &back) && back.origin.x == 8 &&
                  aim::ViewRayFor(1, 107, 9, &back) && back.origin.x == 8 && aim::ViewRayFor(1, 107, 10, &back) && back.origin.x == 10,
              "... by the image's own game frame, the last solve before it when it had none");
        // Written `at pose`, an arm is drawn a frame after its solve: the line of frame 8 is solve 7's, or it would lead the gun.
        Check(aim::ViewRayFor(1, 107, 8, &back, 1) && back.origin.x == 7 && aim::ViewRayFor(1, 107, 8, &back, 2) && back.origin.x == 6 &&
                  aim::ViewRayFor(1, 107, 8, &back, 0) && back.origin.x == 8 && aim::ViewRayFor(1, 107, 11, &back, 1) && back.origin.x == 10,
              "... `late`: the solve of the frames before");
        Check(aim::ViewRayFor(1, 104, 1, &back) && back.origin.x == 4, "... a game frame older than all that is kept: by the head pose");
        float m = 0;
        Check(!aim::HitDistance(1, &m), "no hit distance until somebody says one");
        aim::SetHitDistance(1, 143);
        Check(aim::HitDistance(1, &m) && m == 143 && !aim::HitDistance(0, &m), "a hit distance, for that hand");
        v.late = 1;
        for (uint64_t f = 11; f <= 13; ++f) {
            v.frame = f;
            v.origin.x = static_cast<float>(f);
            aim::Publish(1, w, v);
        }
        Check(aim::ViewRayFor(1, 107, 13, &back) && back.origin.x == 12 && aim::ViewRayFor(1, 107, 13, &back, 0) && back.origin.x == 13 &&
                  aim::ViewRayFor(1, 107, 11, &back) && back.origin.x == 10,
              "`late auto`: as each ray says of itself, also across the change");
        w.tickMs -= 300;
        aim::Publish(1, w, v);
        Check(!aim::LatestRay(1, &r), "a ray over a quarter of a second old is none");
        aim::Unpublish();
        Check(!aim::ViewRayFor(1, 0, 0, &back), "unpublished: gone");
    }

    // ---- Steady: the tremor goes, the hand is not followed late ----
    {
        const float hz = Config{}.steadyHz, beta = Config{}.steadyBeta;
        // A hand held still: a 9 Hz tremor of 0.15 degrees and the tracking's own noise.
        std::mt19937 rng(3);
        std::normal_distribution<float> noise(0, 0.03f);
        aim::SteadyTurn f;
        double raw2 = 0, out2 = 0;
        int n = 0;
        for (int i = 0; i < 900; ++i) {
            const float t = i / 90.0f, y = 0.15f * std::sin(2 * kPi * 9 * t) + noise(rng), pt = 0.1f * std::sin(2 * kPi * 8 * t + 1) + noise(rng);
            const Quat in = XrToward(20 + y, 10 + pt);
            const Quat out = f.Step(in, 1.0f / 90, 4, 0.6f);
            if (i < 90) continue;
            raw2 += std::pow(Deg(QAngle(in, XrToward(20, 10))), 2);
            out2 += std::pow(Deg(QAngle(out, XrToward(20, 10))), 2);
            ++n;
        }
        const double raw = std::sqrt(raw2 / n), out = std::sqrt(out2 / n);
        std::printf("---- a still hand's tremor: %.3f deg in, %.3f deg out (rms)\n", raw, out);
        CheckUnder(out, 0.5 * raw, "`aim_steady 4 0.6` (the default until run70): less than half the tremor is left, degrees");
        // The hand as it was measured (runs 69 and 70, held still): 0.3 degrees rms of slow sway, 0.04 of tremor. The sway
        // is the player's own movement: what a filter hides of it is what the gun is late.
        double late2[2] = {};
        for (int k = 0; k < 2; ++k) {
            aim::SteadyTurn s;
            for (int i = 0; i < 1800; ++i) {
                const float t = i / 90.0f;
                const float sway = 0.33f * std::sin(2 * kPi * 1.3f * t) + 0.26f * std::sin(2 * kPi * 2.6f * t + 1);
                const Quat in = XrToward(sway + 0.057f * std::sin(2 * kPi * 9 * t), 0);
                const Quat o = k == 0 ? s.Step(in, 1.0f / 90, 4, 0.6f) : s.Step(in, 1.0f / 90, hz, beta);
                if (i >= 90) late2[k] += std::pow(Deg(QAngle(o, XrToward(sway, 0))), 2) / 1710;
            }
        }
        std::printf("---- the measured hand: the gun is off the hand's own movement by %.3f deg (4 0.6) and %.3f deg (the default)\n",
                    std::sqrt(late2[0]), std::sqrt(late2[1]));
        CheckUnder(std::sqrt(late2[1]), 0.6 * std::sqrt(late2[0]), "the default follows the hand's own movement much closer, degrees");
        CheckUnder(aim::LagMs(0, hz, beta), 16, "... and is never later than this, ms");
        // A steady sweep, at each speed: how late.
        for (float speed : {5.0f, 30.0f, 100.0f, 300.0f}) {
            aim::SteadyTurn g;
            float behind = 0;
            for (int i = 0; i < 270; ++i) {
                const float y = speed * static_cast<float>(i) / 90;
                behind = Deg(QAngle(g.Step(XrToward(y, 0), 1.0f / 90, hz, beta), XrToward(y, 0)));
            }
            const float ms = 1000 * behind / speed;
            std::printf("---- sweeping at %.0f deg/s: %.2f deg behind, %.1f ms (the formula says %.1f)\n", speed, behind, ms, aim::LagMs(speed, hz, beta));
            Check(std::fabs(ms - aim::LagMs(speed, hz, beta)) < 0.7f, "... as the formula says");
            CheckUnder(ms, 8.4, "... within a headset frame at 120 Hz, ms");
        }
        // From still to a flick of 90 degrees in 0.3 s: the furthest behind on the way.
        aim::SteadyTurn g;
        float most = 0;
        for (int i = 0; i < 120; ++i) {
            const float t = std::clamp((i - 60) / 90.0f / 0.3f, 0.0f, 1.0f), y = 90 * t * t * (3 - 2 * t);
            most = std::max(most, Deg(QAngle(g.Step(XrToward(y, 0), 1.0f / 90, hz, beta), XrToward(y, 0))));
        }
        std::printf("---- a flick of 90 deg in 0.3 s from still (up to 450 deg/s): at most %.2f deg behind\n", most);
        CheckUnder(most, 2.0, "a flick is not dragged, degrees");
        g.Step(XrToward(-170, 0), 1.0f / 90, hz, beta);
        CheckUnder(Deg(QAngle(g.q, XrToward(-170, 0))), 0.01, "a jump (a recentre) is taken at once");
        // Through the whole solve: the gun is as steady as the filter.
        const Config k = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\naim_steady 4 0.6\n").config;
        Player p;
        Run run;
        float swing = 0;
        V3 first;
        for (int i = 0; i < 270; ++i) {
            for (int s = 0; s < 2; ++s) p.Point(s, 5 + 0.15f * std::sin(2 * kPi * 9 * i / 90.0f), 3);
            run.Step(ac, rig, k, p, moments[0]);
            if (i == 180) first = WorldBarrel(run.posed, weapon[1], moments[0]);
            if (i > 180) swing = std::max(swing, Apart(WorldBarrel(run.posed, weapon[1], moments[0]), first));
        }
        CheckUnder(swing, 0.16, "the posed gun of a trembling hand (0.3 deg peak to peak) moves, degrees");
    }

    // ---- Moving: the barrel stays on the ray, the elbow does not whip ----
    {
        Player p;
        Run run;
        Moment t = moments[2];
        float worst = 0, spin = 0, elbow = 0;
        V3 lastElbow;
        for (int i = 0; i < 900; ++i) {
            const float s = i / 90.0f;
            t.walk = 6 * s;
            t.bodyYaw = 180 + 60 * std::sin(0.8f * s);
            t.viewYaw = 40 * std::sin(0.5f * s);
            for (int side = 0; side < 2; ++side) {
                const float x = side == 0 ? -1.0f : 1.0f;
                p.Place(side, {x * (0.22f + 0.15f * std::sin(1.1f * s)), -0.35f + 0.2f * std::sin(0.7f * s), 0.32f + 0.12f * std::sin(1.7f * s)});
                p.Point(side, 45 * std::sin(1.3f * s + side), 35 * std::sin(0.9f * s), 30 * std::sin(0.6f * s));
            }
            run.Step(ac, rig, c, p, t);
            if (i < 60) continue;
            for (int side = 0; side < 2; ++side) worst = std::max(worst, Apart(WorldBarrel(run.posed, weapon[side], t), InWorld(t, Toward(p.yaw[side], p.pitch[side]))));
            spin = std::max(spin, run.rep.spinDeg);
            const V3 e = InWorld({"", 0, 0, 0, -t.viewYaw}, Rot(BodyTurn(t), run.posed[rig.arm[1].fore].t));
            if (i > 60) elbow = std::max(elbow, Len(e - lastElbow));
            lastElbow = e;
        }
        CheckUnder(worst, 0.1, "ten seconds of walking, turning and waving the guns: a barrel is off its ray by at most, degrees");
        CheckUnder(spin, 6, "... no bone turns further in one frame than, degrees");
        CheckUnder(elbow, 0.25, "... no elbow moves further in one frame than, metres");
    }

    // ---- The AC turning right round under guns that keep pointing ahead, and the guns going all round ----
    {
        for (int way = 0; way < 2; ++way) {
            Run run;
            Player p;
            Moment t = moments[0];
            float spin = 0, gun = 0, off = 0;
            int held = 0, frames = 0;
            V3 last[2];
            for (int i = 0; i < 1080; ++i) {
                const float s = std::max(0.0f, (i - 60) / 90.0f);
                if (way == 0) t.bodyYaw = 180 + 60 * s;
                for (int side = 0; side < 2; ++side) {
                    const float x = side == 0 ? -1.0f : 1.0f, k = 1.6f * s;
                    if (way == 1) p.Place(side, {x * (0.2f + 0.2f * std::cos(k)), -0.25f + 0.4f * std::sin(k), 0.2f + 0.25f * std::cos(k + 1)});
                    p.Point(side, x * 10, 5);
                }
                run.Step(ac, rig, c, p, t);
                for (int side = 0; side < 2; ++side) {
                    const V3 b = InWorld({"", 0, 0, 0, -t.viewYaw}, WorldBarrel(run.posed, weapon[side], t));
                    if (i > 60) {
                        gun = std::max(gun, Apart(b, last[side]));
                        held += run.rep.arm[side].limited;
                        if (!run.rep.arm[side].limited) off = std::max(off, run.rep.arm[side].offDeg);
                        ++frames;
                    }
                    last[side] = b;
                }
                if (i > 60) spin = std::max(spin, run.rep.spinDeg);
            }
            std::printf("---- %s: a bone turns %.2f deg in one frame at most, the gun %.2f; the wrist limit holds it in %d of %d\n",
                        way == 0 ? "the AC turning at 60 deg/s, nearly twice round" : "hands all the way up, out, down and back", spin, gun, held, frames);
            CheckUnder(off, 0.1, "a gun inside the wrist's limit stays on its ray, degrees off");
            CheckUnder(gun, 6, "... and no gun jumps, degrees per frame");
            CheckUnder(spin, 9, "... nor any bone, degrees per frame");
        }
    }

    // ---- The marks, in both eyes ----
    {
        // Where the game draws a point for an eye: the camera of render/CamWrite.cpp ComposeEye, written out: the head's
        // movement and the eye's offset from the reference, times the eyes' scale, in the view base's frame.
        std::mt19937 rng(11);
        std::uniform_real_distribution<float> any(-1, 1);
        float off = 0, size = 0;
        for (int n = 0; n < 200; ++n) {
            const float scale = n % 3 == 0 ? 1.0f : 0.5f + 4 * std::fabs(any(rng)), metres = 5 + 200 * std::fabs(any(rng));
            aim::ViewRay ray;
            ray.ref.p = {any(rng), 1.6f, any(rng)};
            ray.ref.q = QMul(XrToward(180 * any(rng), 0), XrToward(0, 20 * any(rng)));  // the reference keeps the head's own pitch
            ray.origin = {2 * any(rng), -3, 3};
            ray.dir = Toward(25 * any(rng), 15 * any(rng));
            const V3 target = ray.origin + ray.dir * metres;
            Pose head;
            head.p = rv::stereo::Add(ray.ref.p, {0.2f * any(rng), 0.1f * any(rng), 0.2f * any(rng)});
            head.q = QMul(rv::camwrite::XrYawOnly(ray.ref.q), XrToward(15 * any(rng), 10 * any(rng), 8 * any(rng)));
            const aim::DotPlace d = aim::PlaceDot(ray, head, metres, scale, 0.5f);
            for (int e = 0; e < 2; ++e) {
                Pose eye = head;
                eye.p = rv::stereo::ToParent(head, {e == 0 ? -0.032f : 0.032f, 0, 0});
                // The game's eye in the view base's frame, and the way it looks.
                const V3 at = rv::camwrite::InStartFrame(ray.ref, rv::stereo::Sub(eye.p, ray.ref.p)) * scale;
                const V3 seen = UnitOr(target - at, {});
                // The mark from the player's own eye, carried into the same frame.
                const V3 mark = UnitOr(rv::camwrite::InStartFrame(ray.ref, rv::stereo::Sub(d.pose.p, eye.p)), {});
                off = std::max(off, Apart(seen, mark));
                // And its width, seen from there.
                const rv::stereo::Vec3 half = rv::stereo::Rotate(d.pose.q, {0.5f * d.sizeM * 2 * aim::kMarkRadiusPx / aim::kMarkPx, 0, 0});
                const V3 a = rv::camwrite::FromXr(rv::stereo::Sub(rv::stereo::Add(d.pose.p, half), eye.p)),
                         b = rv::camwrite::FromXr(rv::stereo::Sub(rv::stereo::Sub(d.pose.p, half), eye.p));
                size = std::max(size, std::fabs(Apart(a, b) - 0.5f));
            }
            const rv::stereo::Vec3 z = rv::stereo::Rotate(d.pose.q, {0, 0, 1}), y = rv::stereo::Rotate(d.pose.q, {0, 1, 0});
            const rv::stereo::Vec3 to = rv::stereo::Sub(head.p, d.pose.p);
            if (!(Apart(rv::camwrite::FromXr(z), rv::camwrite::FromXr(to)) < 0.05f) || !(y.y > 0.7f)) off = 999;
        }
        CheckUnder(off, 0.02, "each eye sees the mark where the game draws the point it marks (6DOF head, any scale), degrees off");
        CheckUnder(size, 0.01, "half a degree across at every distance, off by");

        const aim::DotParse p = aim::ParseDots("on\nsize 0.8 # degrees\ndistance 120\ncolour FF0000 00ff00\n");
        Check(p.config.on && p.config.sizeDeg == 0.8f && p.config.distanceM == 120 && p.config.colour[0] == 0xFF0000 && p.config.colour[1] == 0x00FF00 && p.errors.empty(),
              "the dots' words");
        const aim::DotParse none = aim::ParseDots("size 40\ncolour red\nblink\n");
        Check(!none.config.on && none.config.sizeDeg == aim::DotConfig{}.sizeDeg && none.config.distanceM == aim::DotConfig{}.distanceM && none.config.colour[0] == aim::DotConfig{}.colour[0] &&
                  none.errors.find("line 1") != std::string::npos && none.errors.find("line 2") != std::string::npos && none.errors.find("line 3") != std::string::npos,
              "off without `on`; bad words are said and ignored");
        const aim::DotConfig bare = aim::ParseDots("on\n").config;
        Check(bare.on && !bare.dot && bare.lineM == 8 && bare.bright == 0.6f && bare.late == -1, "`on` alone: a short faint line that waits for the gun, no dot");
        const aim::DotConfig words = aim::ParseDots("on\nline 20\nfade 10 20\nblades on\ndot on\nbright 40\nlate 2\n").config;
        Check(words.on && words.lineM == 20 && words.fadeFromDeg == 10 && words.fadeToDeg == 20 && words.blades && words.dot && words.bright == 0.4f && words.late == 2 &&
                  !aim::ParseDots("dot on\ndot off\n").config.dot && aim::ParseDots("late 1\nlate auto\n").config.late == -1 &&
                  aim::ParseDots("line off\nfade off\n").config.lineM == 0 && aim::ParseDots("fade off\n").config.fadeToDeg == 0,
              "the line's and the fading's words");
        const aim::DotConfig plain = aim::ParseDots("on\nplain\n").config;
        Check(plain.on && plain.dot && plain.sizeDeg == 0.5f && plain.distanceM == 60 && plain.lineM == 0 && plain.fadeToDeg == 0 && plain.blades && plain.late == 0,
              "`plain`: as it was before");
        const aim::DotConfig run71 = aim::ParseDots("on\nrun71\n").config;
        Check(run71.on && run71.dot && run71.sizeDeg == 0.35f && run71.distanceM == 130 && run71.lineM == 14 && run71.bright == 1 && run71.fadeToDeg == 60 && run71.late == 0 &&
                  !run71.blades,
              "`run71`: as it was then");
        const aim::DotParse wrong = aim::ParseDots("line\nfade 60 35\ndot maybe\nbright 0\nlate 3\n");
        Check(wrong.config == aim::DotConfig{} && wrong.errors.find("line 1") != std::string::npos && wrong.errors.find("line 2") != std::string::npos &&
                  wrong.errors.find("line 3") != std::string::npos && wrong.errors.find("line 4") != std::string::npos && wrong.errors.find("line 5") != std::string::npos,
              "... and their bad words are said and ignored");
        {   // The line: from the muzzle along the ray, the same line the dot is on, flat to the head.
            float ends = 0, bent = 0, flat = 0;
            for (int n = 0; n < 200; ++n) {
                const float scale = 0.5f + 4 * std::fabs(any(rng));
                aim::ViewRay ray;
                ray.ref.p = {any(rng), 1.6f, any(rng)};
                ray.ref.q = XrToward(180 * any(rng), 0);
                ray.origin = {1 + any(rng), -2, 3};
                ray.dir = Toward(40 * any(rng), 40 * any(rng));
                Pose head;
                head.p = rv::stereo::Add(ray.ref.p, {0.2f * any(rng), 0.1f * any(rng), 0.2f * any(rng)});
                head.q = ray.ref.q;
                const aim::LinePlace l = aim::PlaceLine(ray, head, 14, scale);
                auto game = [&](float along) {
                    const rv::stereo::Vec3 at = rv::stereo::ToParent(l.pose, {0, along * l.lengthM, 0});
                    return rv::camwrite::InStartFrame(ray.ref, rv::stereo::Sub(at, ray.ref.p)) * scale;
                };
                ends = std::max({ends, Len(game(-0.5f) - ray.origin), Len(game(0.5f) - (ray.origin + ray.dir * 14))});
                const aim::DotPlace d = aim::PlaceDot(ray, head, 130, scale, 0.35f);
                const rv::stereo::Vec3 up = rv::stereo::Rotate(l.pose.q, {0, 1, 0}), z = rv::stereo::Rotate(l.pose.q, {0, 0, 1});
                bent = std::max(bent, Apart(rv::camwrite::FromXr(up), rv::camwrite::FromXr(rv::stereo::Sub(d.pose.p, l.pose.p))));
                const rv::stereo::Vec3 to = rv::stereo::Sub(head.p, l.pose.p), across = rv::stereo::Rotate(l.pose.q, {1, 0, 0});
                flat = std::max(flat, std::fabs(across.x * to.x + across.y * to.y + across.z * to.z) / rv::stereo::Length(to));
                if (!(z.x * to.x + z.y * to.y + z.z * to.z > 0)) flat = 9;
            }
            CheckUnder(ends, 0.01, "the line runs from the muzzle to 14 m past it, metres off");
            CheckUnder(bent, 0.05, "... and points at the dot, degrees off");
            CheckUnder(flat, 0.001, "... its flat side to the head");
        }
        {   // The fading.
            aim::DotConfig c;
            aim::ViewRay ray;
            Pose head;
            ray.ref = head;
            bool ok = true;
            float last = 2;
            for (int deg = 0; deg <= 90; deg += 5) {
                ray.dir = Toward(0, static_cast<float>(-deg));
                const float share = aim::Raised(ray, head, c);
                ok = ok && share <= last && (deg > 35 || share > 0.999f) && (deg < 60 || share == 0) && aim::LevelFor(share) == (share < 0.1f ? -1 : aim::LevelFor(share));
                last = share;
            }
            c.fadeToDeg = 0;
            Check(ok && aim::Raised(ray, head, c) == 1, "full while the gun is held where the player looks, gone when it hangs down; `fade off`: never");
            Check(aim::LevelFor(1) == 0 && aim::LevelFor(0.2f) == aim::kLevels - 1 && aim::LevelFor(0.05f) == -1 && aim::LevelShare(0) == 1 &&
                      std::fabs(aim::LevelShare(aim::LevelFor(0.6f)) - 0.6f) < 0.01f,
                  "a strength and its row of the picture");
        }
        bool clear = true, fits = true;
        for (int hand = 0; hand < 2; ++hand)
            for (int i = 0; i < aim::kMarkPx; ++i) {
                for (const aim::Texel& e : {aim::MarkTexel(hand, i, 0, 0xFFFFFF), aim::MarkTexel(hand, i, aim::kMarkPx - 1, 0xFFFFFF), aim::MarkTexel(hand, 0, i, 0xFFFFFF),
                                            aim::MarkTexel(hand, aim::kMarkPx - 1, i, 0xFFFFFF)})
                    clear = clear && e.a == 0 && e.r == 0;
                for (int j = 0; j < aim::kMarkPx; ++j) {
                    const aim::Texel e = aim::MarkTexel(hand, i, j, 0x80FF40);
                    fits = fits && e.r <= e.a + 1e-6f && e.g <= e.a + 1e-6f && e.b <= e.a + 1e-6f && e.a <= 1;
                }
            }
        Check(clear && fits, "both pictures: clear at the edges, premultiplied");
        const uint32_t rgb[2] = {0xFFFFFF, 0x80FF40};
        bool sides = true;
        float most = 0;
        for (int y = 0; y < aim::kAtlasH; ++y)
            for (int x = 0; x < aim::kAtlasW; ++x) {
                const aim::Texel e = aim::AtlasTexel(x, y, rgb);
                const int u = x % aim::kMarkPx, v = y % aim::kMarkPx;
                if (u == 0 || v == 0 || u == aim::kMarkPx - 1 || v == aim::kMarkPx - 1) sides = sides && e.a < 1e-6f;
                sides = sides && e.r <= e.a + 1e-6f && e.g <= e.a + 1e-6f && e.b <= e.a + 1e-6f;
                if (x >= 2 * aim::kMarkPx) most = std::max(most, e.a);
            }
        Check(sides && most > 0.25f && most <= aim::kLineShare, "the whole texture: every square clear at its edges, the lines faint");
        Check(aim::MarkTexel(0, 16, 16, 0xFFFFFF).a == 0 && aim::MarkTexel(1, 16, 16, 0xFFFFFF).a > 0.9f && aim::MarkTexel(0, 24, 16, 0xFFFFFF).r > 0.9f,
              "the left is a ring, the right a dot");
    }

    std::printf("hand_ray_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
