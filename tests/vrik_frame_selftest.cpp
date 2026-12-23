// M3, the VRIK body: one answer per game frame (src/body/VrikFrame.h): the game's pose taken whole, the chest
// under the head, both arms, the answer put back. The replay at the end plays run51's failure (2026-12-22, "the
// hands and arms spin like crazy"): a game that blends in the same arrays, torn looks at random moments, a body
// that faces away from the view, hands crossing and arms going straight; it runs the first build's way through
// the same replay too, to show that the replay is hard enough. Run:
//   build\bin\vrik_frame_selftest.exe [rubiconvr_hand_trace.csv]     (a run's recorded hands against the same moving AC)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "body/VrikFrame.h"

using namespace rv::vrik;
using rv::stereo::Pose;

namespace {
int g_failures = 0;
bool g_flips = false;  // a second argument: every snap of a bone is printed
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
void CheckUnder(double value, double most, const char* what) {
    std::printf("%s: %s: %.2f (under %.2f)\n", value < most ? "ok  " : "FAIL", what, value, most);
    if (!(value < most)) ++g_failures;
}
bool Near(V3 a, V3 b, float eps = 1e-3f) { return Len(a - b) < eps; }
float Deg(float rad) { return rad / kRad; }

// An AC's upper body with the real one's names, order, arm lengths and axes (run51's probe lines): the model
// looks along -Z with its left at +X, the arm's bones run along their own X, the elbow's hinge is their own Y.
struct AcRig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> model, rest;  // rest: parent-relative
    int Add(const std::string& name, const char* parent, V3 t, Quat q = {}) {
        int p = -1;
        for (size_t i = 0; parent && i < names.size(); ++i)
            if (names[i] == parent) p = static_cast<int>(i);
        Qs x;
        x.t = t;
        x.q = q;
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(p));
        model.push_back(x);
        rest.push_back(p >= 0 ? LocalFromModel(model[p], x) : x);
        return static_cast<int>(names.size()) - 1;
    }
};

AcRig MakeAc() {
    AcRig r;
    r.Add("Master", nullptr, {});
    r.Add("Root", "Master", {});
    r.Add("Pelvis", "Root", {0, 4.6f, 0});
    for (const char* s : {"L_", "R_"}) {
        const float x = s[0] == 'L' ? 1.0f : -1.0f;
        r.Add(std::string(s) + "Thigh", "Pelvis", {x, 4.4f, 0});
        r.Add(std::string(s) + "Calf", (std::string(s) + "Thigh").c_str(), {x, 2.4f, -0.3f});
        r.Add(std::string(s) + "Foot", (std::string(s) + "Calf").c_str(), {x, 0.4f, 0});
    }
    r.Add("Root_Rot_XYZ", "Root", {0, 4.8f, 0});
    r.Add("BD_Root", "Root_Rot_XYZ", {0, 4.8f, 0});
    r.Add("Spine", "BD_Root", {0, 5.0f, 0.1f}, AxisAngle({1, 0, 0}, 0.05f));
    r.Add("SpineLink", "Spine", {0, 6.0f, 0.1f});
    r.Add("Spine1", "SpineLink", {0, 7.2f, 0.2f});
    r.Add("Neck", "Spine1", {0, 8.5f, 0.1f});
    r.Add("Head", "Neck", {0, 8.9f, -0.1f});
    for (int side = 0; side < 2; ++side) {
        const std::string p = side == 0 ? "L_" : "R_";
        const float x = side == 0 ? 1.0f : -1.0f;
        auto at = [&](float px, float py, float pz) { return V3{x * px, py, pz}; };
        const V3 s = at(2.31f, 8.52f, 0.40f);
        const V3 u = UnitOr(at(0.838f, -2.378f, 0.609f), {}), f = UnitOr(at(0.69f, -0.95f, -1.97f), {});
        const V3 e = s + u * 2.594f, w = e + f * 2.320f;
        const V3 h = UnitOr(Cross(u, f), {});
        const Quat qu = FromAxes(u, h, Cross(u, h)), qf = FromAxes(f, h, Cross(f, h));
        r.Add(p + "Clavicle", "Spine1", at(1.657f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add(p + "ArmJoint", (p + "Clavicle").c_str(), at(1.667f, 8.506f, 0.405f), AxisAngle({0, 0, 1}, x * 0.1f));
        r.Add("Root_" + p + "UpperArm", (p + "ArmJoint").c_str(), s);
        r.Add(p + "UpperArm", ("Root_" + p + "UpperArm").c_str(), s, qu);
        r.Add(p + "ForeArm", (p + "UpperArm").c_str(), e, qf);
        r.Add(p + "Elbow", (p + "ForeArm").c_str(), e, qf);
        r.Add(p + "ForeArmTwist", (p + "ForeArm").c_str(), e + f * 1.1f, qf);
        r.Add(p + "Wrist", (p + "ForeArm").c_str(), w, qf);
        r.Add("Root_" + p + "Hand", (p + "Wrist").c_str(), w, qf);
        r.Add(p + "Hand", ("Root_" + p + "Hand").c_str(), w, qf);
        const V3 along = UnitOr(at(0.25f, -0.39f, -0.88f), {});
        V3 across = at(-0.25f, 0.80f, -0.55f);
        across = UnitOr(across - along * Dot(across, along), {});
        for (int k = 0; k < 5; ++k) {
            const V3 root = w + along * (k == 0 ? 0.2f : 0.66f) + across * (k == 0 ? 0.3f : 0.2f * (2 - k));
            const std::string name = p + "Finger" + std::to_string(k);
            r.Add(name, (p + "Hand").c_str(), root, qf);
            r.Add(name + "1", name.c_str(), root + along * 0.227f, qf);
            r.Add(name + "2", (name + "1").c_str(), root + along * 0.454f, qf);
        }
        r.Add(p + "Weapon_00", (p + "Hand").c_str(), w + along * 0.3f, qf);
        r.Add(p + "UpArmTwist", (p + "UpperArm").c_str(), s + u * 1.2f, qu);
    }
    return r;
}

std::vector<Qs> Composed(const std::vector<Qs>& local, const std::vector<int16_t>& parents) {
    std::vector<Qs> m(local.size());
    for (int i = 0; i < static_cast<int>(local.size()); ++i) ModelFromLocal(local, parents, i, &m[i]);
    return m;
}
std::vector<uint8_t> Bytes(const std::vector<Qs>& pose) {
    std::vector<uint8_t> b(pose.size() * kQs, 0);
    for (size_t i = 0; i < pose.size(); ++i) StoreQs(b.data() + i * kQs, pose[i]);
    return b;
}
// The game half way through its blend: every number a weighted sum.
std::vector<Qs> Weighted(std::vector<Qs> pose, float w) {
    for (Qs& x : pose) {
        x.t = x.t * w;
        x.q = {x.q.x * w, x.q.y * w, x.q.z * w, x.q.w * w};
        x.s = x.s * w;
    }
    return pose;
}

// ---- Our longer arm left standing a little changed (run65, run80, run81) ----
// The arms' lengths as they are left in the pose: a forearm `fore` and a wrist `wrist` metres on, and the shoulder joints `joint` further out.
GamePose Standing(const BodyRig& rig, const AcRig& ac, float fore, float wrist, V3 joint = {}) {
    GamePose g;
    g.ok = true;
    g.local = ac.rest;
    for (int side = 0; side < 2; ++side) {
        const int f = rig.arm[side].fore, w = rig.arm[side].wrist, j = rig.jointTree[side].front();
        g.local[f].t = g.local[f].t * (fore / Len(g.local[f].t));
        g.local[w].t = g.local[w].t * (wrist / Len(g.local[w].t));
        g.local[j].t = g.local[j].t + joint;
    }
    g.model = Composed(g.local, ac.parents);
    return g;
}
float ForeOf(const BodyRig& rig, const GamePose& g) { return Len(g.local[rig.arm[0].fore].t); }

void ShiftedOffsets(const BodyRig& rig, const AcRig& ac, Config c) {
    c.freeReach = false;
    c.armLength = 1.1f;
    c.armStretch = 0;
    constexpr float kOwn = 2.594f, kOwnW = 2.320f, kLong = 2.8534f, kLongW = 2.552f;
    // `looks` looks at the same arm, ours written after each: how long the upper arm is taken to be after that.
    auto after = [&](ArmOffsets* o, float fore, float wrist, int looks, double from, V3 joint = {}, V3 jointOurs = {}) {
        GamePose g;
        for (int i = 0; i < looks; ++i) {
            g = Standing(rig, ac, fore, wrist, joint);
            o->Hold(rig, c, from + i / 120.0, &g);
            o->Told(rig, Standing(rig, ac, kLong, kLongW, jointOurs).model);
        }
        return g;
    };
    {
        ArmOffsets o;
        after(&o, kOwn, kOwnW, 10, 0);
        bool held = true;
        for (int looks : {60, 61, 600, 6000}) held &= std::fabs(ForeOf(rig, after(&o, 2.860f, 2.558f, looks, 1)) - kOwn) < 1e-3f;
        Check(held, "run65: 2.853 m written, 2.860 left standing, for 60 looks and for thousands: the arm is 2.594 m");
    }
    for (float off : {1.05f, 1.03f, 0.97f}) {
        ArmOffsets o;
        after(&o, kOwn, kOwnW, 10, 0);
        const float real = kLong * off, before = ForeOf(rig, after(&o, real, kLongW * off, ArmOffsets::kLongLooks - 1, 1)), now = ForeOf(rig, after(&o, real, kLongW * off, 1, 2));
        std::printf("      a part %.0f %% off ours: %.3f m, then %.3f\n", (off - 1) * 100, before, now);
        Check(std::fabs(before - kOwn) < 1e-3f && std::fabs(now - real) < 1e-3f, "a real part that long is believed after 60 looks, as before");
    }
    {
        ArmOffsets o;
        after(&o, kOwn, kOwnW, 10, 0);
        o.Reset();
        GamePose g = Standing(rig, ac, kLong, kLongW);
        o.Hold(rig, c, 1, &g);
        const float exact = ForeOf(rig, g);
        o.Reset();
        g = Standing(rig, ac, 2.860f, 2.558f);
        o.Hold(rig, c, 2, &g);
        Check(std::fabs(exact - kOwn) < 1e-3f && std::fabs(ForeOf(rig, g) - kOwn) < 1e-3f, "the AC found again with ours in it, to the byte or changed: the first look ends at the rest length");
    }
    {
        // An arm of its own length, not the skeleton's: the fade out writes ever less of the tenth.
        ArmOffsets o;
        GamePose g;
        for (int i = 0; i < 10; ++i) {
            g = Standing(rig, ac, 2.9f, 2.6f);
            o.Hold(rig, c, i / 120.0, &g);
            o.Told(rig, Standing(rig, ac, 2.9f * 1.1f, 2.6f * 1.1f).model);
        }
        for (int i = 29; i > 0; --i) o.Told(rig, Standing(rig, ac, 2.9f * (1 + 0.1f * i / 30), 2.6f * (1 + 0.1f * i / 30)).model);
        o.Reset();
        g = Standing(rig, ac, 2.9f, 2.6f);
        o.Hold(rig, c, 1, &g);
        Check(std::fabs(ForeOf(rig, g) - 2.9f) < 1e-3f, "after a fade out the first look at an arm of its own length is the game's, not ours");
    }
    {
        // The shoulder joint, 0.3 m out by us and left there a little changed: it may not take that for its own place.
        ArmOffsets o;
        const V3 give{0.2f, 0.05f, -0.2f};
        const int j = rig.jointTree[0].front();
        after(&o, kOwn, kOwnW, 10, 0);
        const GamePose g = after(&o, kOwn, kOwnW, 600, 1, give * (1 / 0.998f), give);
        Check(Len(g.local[j].t - ac.rest[j].t) < 1e-3f, "the shoulder joint left 0.3 m out, a little changed: its own place stays");
        const V3 other{0.0f, 0.06f, 0.0f};
        const GamePose h = after(&o, kOwn, kOwnW, ArmOffsets::kLongLooks + 1, 9, other, give);
        Check(Len(h.local[j].t - ac.rest[j].t - other) < 1e-3f, "... and another place of the game's is still believed");
    }
    {
        // All of it in a circle: what the arm is made of is what we left there, over 0.998 as in run65.
        ArmOffsets o;
        GamePose g = Standing(rig, ac, kOwn, kOwnW);
        float most = 0;
        for (int i = 0; i < 2400; ++i) {
            o.Hold(rig, c, i / 120.0, &g);
            const float fore = ForeOf(rig, g) * 1.1f, wrist = Len(g.local[rig.arm[0].wrist].t) * 1.1f;
            most = std::max(most, fore / kOwn);
            o.Told(rig, Standing(rig, ac, fore, wrist).model);
            g = Standing(rig, ac, fore / 0.998f, wrist / 0.998f);
        }
        std::printf("      twenty seconds of ours left standing over 0.998: the upper arm x%.3f at most\n", most);
        Check(most < 1.101f, "... it stays a tenth longer and never grows on top of itself");
    }
}

// ---- The player, OpenXR LOCAL ----
Quat XrYaw(float rightDeg) { return AxisAngle({0, 1, 0}, -rightDeg * kRad); }
// A grip pose whose open fingers point along `fingers` with the thumb side along `thumb` (LOCAL).
Quat GripTurn(V3 fingers, V3 thumb) {
    V3 f[3];
    if (!MakeFrame(fingers, thumb, f)) return {};
    const V3 y = f[0] * -1.0f, z = f[1] * -1.0f;
    return FromAxes(Cross(y, z), y, z);
}

struct Player {
    Pose ref, head, grip[2];
    Player() {
        ref.p = head.p = {0, 1.7f, 0};
        for (int s = 0; s < 2; ++s) {
            grip[s].p = {s == 0 ? -0.22f : 0.22f, 1.38f, -0.32f};
            grip[s].q = GripTurn({0, 0, -1}, {0, 1, 0});
        }
    }
};

SolveInput In(const Player& p, const GamePose* pose, double now, float yawRad) {
    SolveInput in;
    in.now = now;
    in.pose = pose;
    in.haveView = in.haveHead = true;
    in.yawRad = yawRad;
    in.ref = p.ref;
    in.head = p.head;
    for (int s = 0; s < 2; ++s) {
        in.hand[s] = true;
        in.grip[s] = p.grip[s];
    }
    return in;
}

float ChestYaw(const BodyRig& r, const std::vector<Qs>& m) {
    const V3 f = Rot(QMul(m[r.chest].q, QConj(r.restModel[r.chest].q)), r.front);
    return std::atan2(f.x, f.z);
}
Quat InView(float yawRad, Quat q) { return QMul(QConj(AxisAngle({0, 1, 0}, yawRad)), q); }
V3 ToView(float yawRad, V3 v) { return Rot(QConj(AxisAngle({0, 1, 0}, yawRad)), v); }

GamePose Whole(const BodyRig& rig, const std::vector<Qs>& local, double at) {
    GamePose g;
    g.ok = true;
    g.at = at;
    g.local = local;
    g.model = Composed(local, rig.parents);
    return g;
}
// The point of the posed arm that stands for the player's hand.
V3 SeenPoint(const BodyRig& rig, int side, const Config& c, const std::vector<Qs>& m) {
    const Qs& hand = m[rig.arm[side].hand];
    return c.handPalm ? hand.t + Rot(hand.q, rig.palm[side]) : hand.t;
}

// An AC that boosts, turns, leans, crouches and swings its chest, and the camera at its eyes as the camera write makes it
// (acEyes::EyeBase: the REST pose's head on the AC's matrix, eye_up, eye_forward, then the head's own movement). How far
// off, in degrees and seen from that camera, the posed hand bone is from the player's real hand.
struct Outside {
    float worst = 0, mean = 0;
    float goal = 0;        // the same for the goal the arm was solved for, in reach or not
    float worstM = 0;      // and in AC metres
    float most = 0;        // the longest arm, times the game's
    double at = 0;
    float barrel = 0;      // the barrel off the controller's ray, deg (the filter off)
    float muchLonger = 0;  // the share of hands whose arm grew by more than a tenth
    float off1 = 0, off10 = 0;  // ... and that were more than 1 cm and 10 cm off
    float give = 0, lean = 0;   // the farthest the shoulder went, and the chest, deg
    float bone = 0;        // the most one bone turned in a frame, deg
    int samples = 0;       // hands compared
    int limited = 0;       // ... with the wrist's limit holding the gun off the controller's ray,
    float limitedBy = 0;   // ... by this much at most, deg
    int flips[4] = {};     // frames in which upper arm, forearm, wrist, hand turned over 20 deg more than the player's hand did
    float flip[4] = {};    // ... and the most of it, deg
    double flipAt[4] = {};
    float input = 0;       // the most the player's own hand turned in a frame, deg
    float lateMean = 0, late = 0;  // the hand off, deg, when last frame's answer is drawn on this frame's body (`at pose`)
    float told = 0;        // the report's own point on the hand against the test's, metres (the arm trace uses it)
    float front = 0;       // the AC's front off the player's view, deg, at most
    int tooFar = 0;        // hands no arm reaches (past 0.75 m from the player's shoulder: a controller put down)
};
enum class Body { Violent, Standing, Boosting };
Player SmoothHands(float t) {
    Player p;
    p.head.p = {0.10f * std::sin(t * 1.3f), 1.7f + 0.05f * std::sin(t * 2.1f), 0.08f * std::sin(t * 0.9f)};
    p.head.q = QMul(XrYaw(30 * std::sin(t * 0.7f)), AxisAngle({1, 0, 0}, 0.4f * std::sin(t * 1.7f)));
    for (int s = 0; s < 2; ++s) {
        const float x = s == 0 ? -1.0f : 1.0f;
        p.grip[s].p = {p.head.p.x + x * (0.2f + 0.08f * std::sin(t * 1.9f + s)), p.head.p.y - 0.3f + 0.08f * std::sin(t * 2.3f + s),
                       p.head.p.z - 0.33f + 0.05f * std::sin(t * 1.1f)};
        p.grip[s].q = QMul(XrYaw(20 * std::sin(t * 1.7f + s)), GripTurn({0, 0, -1}, {0, 1, 0}));
    }
    return p;
}
// A run's own hands (rubiconvr_hand_trace.csv: every headset frame, the head, each hand's place and aim), by time.
struct Recorded {
    std::vector<float> t;
    std::vector<Player> p;
    bool Load(const char* path) {
        FILE* f = nullptr;
        if (fopen_s(&f, path, "r") != 0 || !f) return false;
        char line[1024];
        double first = 0;
        while (std::fgets(line, sizeof(line), f)) {
            double v[31];
            int n = 0;
            for (char* at = line; n < 31; ++n) {
                char* end = nullptr;
                v[n] = std::strtod(at, &end);
                if (end == at) break;
                at = *end == ',' ? end + 1 : end;
            }
            if (n < 31 || static_cast<int>(v[9]) != 15 || static_cast<int>(v[20]) != 15) continue;
            if (t.empty()) first = v[1];
            Player x;
            auto pose = [&](int from) { return Pose{{static_cast<float>(v[from + 3]), static_cast<float>(v[from + 4]), static_cast<float>(v[from + 5]), static_cast<float>(v[from + 6])},
                                                    {static_cast<float>(v[from]), static_cast<float>(v[from + 1]), static_cast<float>(v[from + 2])}}; };
            x.head = pose(2);
            x.grip[0] = pose(10);
            x.grip[1] = pose(21);
            x.ref.p = p.empty() ? x.head.p : p[0].ref.p;
            x.ref.q = p.empty() ? rv::camwrite::XrYawOnly(x.head.q) : p[0].ref.q;
            t.push_back(static_cast<float>((v[1] - first) / 1e9));
            p.push_back(x);
        }
        std::fclose(f);
        return p.size() > 100;
    }
    Player operator()(float at) const {
        const size_t i = static_cast<size_t>(std::lower_bound(t.begin(), t.end(), at) - t.begin());
        return p[std::min(i, p.size() - 1)];
    }
};
template <class Hands>
Outside SeenFromTheEye(const BodyRig& rig, const Config& base, bool camera, Hands&& hands, float seconds = 20, Body body = Body::Violent) {
    constexpr int kHz = 90;
    Config c = base;
    c.eyeCamera = camera;
    BodySolver solver;
    std::vector<Qs> m;
    SolveReport r;
    Outside o;
    int n = 0;
    float scale = 0;
    std::vector<Qs> before;
    Quat turnWas[2][4], handWas[2];
    bool haveWas = false;
    const int root = rig.parents[rig.spine];
    V3 place{100, 50, -30};
    for (int i = 0; i < static_cast<int>(seconds * kHz); ++i) {
        const float t = i / static_cast<float>(kHz);
        // The AC in the world: 300 m/s, turning up to 200 deg/s, leaning up to 20 deg.
        place = place + V3{300.0f * std::sin(t * 0.8f), 40.0f * std::sin(t * 3.0f), 300.0f * std::cos(t * 0.8f)} * (1.0f / kHz);
        const float bodyYaw = 1.3f * std::sin(t * 2.6f);
        const Quat turn = body != Body::Violent ? AxisAngle({0, 1, 0}, bodyYaw * 0.3f) : QNorm(QMul(AxisAngle({0, 1, 0}, bodyYaw), QMul(AxisAngle({1, 0, 0}, 0.35f * std::sin(t * 2.2f)), AxisAngle({0, 0, 1}, 0.25f * std::sin(t * 3.1f)))));
        const rv::body::Xf at = rv::body::FromQs({place, turn, V3{1, 1, 1}});
        const float viewYaw = kPi + 0.5f * std::sin(t * 0.5f);  // the AC's back is its +Z: the player looks the way it faces
        // Its animation: the body drops up to 3 m in a quarter of a second, the chest swings and nods.
        std::vector<Qs> local = rig.restLocal;
        const float drop = body == Body::Standing ? 0.28f : body == Body::Boosting ? 1.7f : 1.5f - 1.5f * std::cos(std::min(std::fmod(t, 2.0f), 0.5f) * 4 * kPi);
        local[root].t.y -= drop;
        if (body == Body::Violent)
            local[rig.spine].q = QNorm(QMul(local[rig.spine].q, QMul(AxisAngle({0, 1, 0}, 0.3f * std::sin(t * 7)), AxisAngle({1, 0, 0}, 0.25f * std::sin(t * 9)))));
        const GamePose pose = Whole(rig, local, t);
        const Player p = hands(t);
        SolveInput in = In(p, &pose, t, 0);
        for (int s = 0; s < 2; ++s) {
            in.aiming[s] = true;
            in.aim[s] = p.grip[s];
        }
        const V3 back = rv::body::ApplyDir(at, {0, 0, 1});
        const float yaw = std::atan2(back.x, back.z);
        in.yawRad = WrapPi(viewYaw - yaw);
        in.lean = QNorm(QMul(QConj(turn), AxisAngle({0, 1, 0}, yaw)));
        in.eyeForward = 1.0f;
        // The camera.
        MapSettings view;
        view.yawRad = viewYaw;
        const V3 moved = BaseToModel(rv::camwrite::InStartFrame(p.ref, rv::stereo::Sub(p.head.p, p.ref.p)), view);
        const V3 eye = rv::body::Apply(at, rig.restModel[rig.head].t) + V3{0, 0.35f, 0} + BaseToModel({0, 0, 1.0f}, view) + moved;
        in.haveEye = true;
        in.eye = EyeInModel(at, eye);
        before = m;
        if (!solver.Step(rig, c, in, &m, &r) || t < 1) continue;
        for (int s = 0; s < 2; ++s) {
            const int b[4] = {rig.arm[s].upper, rig.arm[s].fore, rig.arm[s].wrist, rig.arm[s].hand};
            const float given = Deg(QAngle(handWas[s], p.grip[s].q));
            if (haveWas) o.input = std::max(o.input, given);
            for (int k = 0; k < 4; ++k) {
                const Quat now = InView(in.yawRad, m[b[k]].q);
                const float over = Deg(QAngle(turnWas[s][k], now)) - given;
                if (haveWas && over > 20) {
                    ++o.flips[k];
                    if (g_flips)
                        std::printf("         FLIP t %.2f side %d part %d over %.0f | shoulder to hand %.2f m, elbow %.0f deg, arm x%.2f, give %.2f, bend %.0f%s, drop %.2f\n", t, s, k, over,
                                    Len(r.arm[s].solved.grip - r.arm[s].solved.shoulder), r.arm[s].solved.elbowDeg, r.arm[s].longer, r.arm[s].give, r.arm[s].bendDeg,
                                    r.arm[s].limited ? " LIMITED" : "", drop);
                }
                if (haveWas && over > o.flip[k]) {
                    o.flip[k] = over;
                    o.flipAt[k] = t;
                }
                turnWas[s][k] = now;
            }
            handWas[s] = p.grip[s].q;
        }
        haveWas = true;
        o.front = std::max(o.front, std::fabs(r.frontDeg));
        o.bone = std::max(o.bone, r.spinDeg);
        o.lean = std::max(o.lean, r.leanDeg);
        for (int s = 0; s < 2; ++s) {
            scale = r.arm[s].scale;
            const V3 fromHead = rv::camwrite::InStartFrame(Pose{rv::camwrite::XrYawOnly(p.head.q), {}}, rv::stereo::Sub(p.grip[s].p, p.head.p));
            if (Len(fromHead - V3{s == 0 ? -0.18f : 0.18f, -0.22f, -0.08f}) > 0.75f) {
                ++o.tooFar;
                continue;
            }
            const V3 real = BaseToModel(rv::camwrite::InStartFrame(p.ref, rv::stereo::Sub(p.grip[s].p, p.head.p)), view) * scale;
            const V3 drawn = rv::body::Apply(at, SeenPoint(rig, s, c, m)) - eye;
            const float deg = Deg(std::atan2(Len(Cross(real, drawn)), Dot(real, drawn)));
            o.mean += deg;
            const V3 old = rv::body::Apply(at, SeenPoint(rig, s, c, before)) - eye;
            const float lag = Deg(std::atan2(Len(Cross(real, old)), Dot(real, old)));
            o.lateMean += lag;
            o.late = std::max(o.late, lag);
            const V3 aim = rv::body::Apply(at, r.arm[s].palm) - eye;
            o.goal = std::max(o.goal, Deg(std::atan2(Len(Cross(real, aim)), Dot(real, aim))));
            ++n;
            const Qs& bone = m[rig.arm[s].hand];
            o.told = std::max(o.told, Len(bone.t + Rot(bone.q, r.arm[s].palmInHand) - SeenPoint(rig, s, c, m)));
            const float off = Len(real - drawn);
            o.worstM = std::max(o.worstM, off);
            o.off1 += off > 0.01f;
            o.off10 += off > 0.1f;
            o.muchLonger += r.arm[s].longer > c.armLength * 1.1f;
            o.give = std::max(o.give, std::fabs(r.arm[s].give));
            if (r.arm[s].limited) {
                ++o.limited;
                o.limitedBy = std::max(o.limitedBy, r.arm[s].offDeg);
            } else o.barrel = std::max(o.barrel, r.arm[s].offDeg);
            o.most = std::max(o.most, r.arm[s].longer);
            if (deg > o.worst) {
                o.worst = deg;
                o.at = t;
            }
        }
    }
    o.samples = n;
    for (float* x : {&o.lateMean, &o.mean, &o.off1, &o.off10, &o.muchLonger}) *x /= static_cast<float>(std::max(n, 1));
    return o;
}

// ---- The weight of a held weapon (body/WeaponWeight.h, docs/WEAPON-WEIGHT.md), through the whole solve ----
HandGoal g_told[2];  // what the reloads were told of each hand
V3 g_pullBy;
void WeaponWeight(const BodyRig& rig, const AcRig& ac, Config c) {
    c.aimOffset[0][0] = c.aimOffset[1][0] = -22;  // as it ships
    const rv::heft::Config off = rv::heft::ParseConfig("off").config, heavy = rv::heft::ParseConfig("heavy").config, still = rv::heft::ParseConfig("off\nsteady on").config;
    // Both hands wave their guns about while the AC boosts and turns; `share`: how heavy the guns are.
    const auto input = [&](const GamePose* pose, float t, bool wave, const rv::heft::Config* feel, float share) {
        Player p = SmoothHands(wave ? t : 0.3f);
        SolveInput in = In(p, pose, t, kPi + (wave ? 0.0f : 2.0f * std::sin(t * 1.5f)));
        for (int s = 0; s < 2; ++s) {
            in.aiming[s] = true;
            in.aim[s] = p.grip[s];
            if (wave) in.aim[s].q = QMul(XrYaw(60 * std::sin(t * 9 + s)), in.aim[s].q);
            if (wave) in.grip[s].q = QMul(XrYaw(60 * std::sin(t * 9 + s)), in.grip[s].q);
            in.load[s].share = share;
        }
        in.feel = feel;
        in.handClock = t;
        in.pullGoal = [](int side, HandGoal* goal) {
            g_told[side] = *goal;
            if (side == 0) goal->grip = goal->grip + g_pullBy;
        };
        return in;
    };
    BodySolver plain, silent, gun;
    std::vector<Qs> a, b, m;
    SolveReport ra, rb, r;
    bool same = true, posed = true;
    float trail = 0, apart = 0, palm = 0, miss = 0, shot = 0, told = 0, toldTurn = 0;
    g_pullBy = {};
    for (int i = 0; i < 360; ++i) {
        const float t = i / 72.0f;
        const GamePose pose = Whole(rig, ac.rest, t);
        plain.Step(rig, c, input(&pose, t, true, nullptr, 1), &a, &ra);
        const HandGoal real[2] = {g_told[0], g_told[1]};
        silent.Step(rig, c, input(&pose, t, true, &off, 0), &b, &rb);
        same &= a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(Qs)) == 0;
        const bool on = gun.Step(rig, c, input(&pose, t, true, &heavy, 1), &m, &r);
        if (t < 1) continue;
        posed &= on;
        for (int s = 0; s < 2; ++s) {
            const SolveInput in = input(&pose, t, true, &heavy, 1);
            const Quat ray = rv::aim::BarrelToModel(rv::aim::AskedBarrel(in.ref, in.aim[s], c.aimOffset[s]), [&] { MapSettings k; k.yawRad = in.yawRad; return k; }(), in.lean);
            const float behind = AngleBetween(r.arm[s].barrel, Rot(ray, {1, 0, 0})) / kRad;
            trail = std::max(trail, r.arm[s].trailDeg);
            apart = std::max(apart, behind - r.arm[s].trailDeg);
            palm = std::max(palm, Len(r.arm[s].palm - ra.arm[s].palm));
            miss = std::max(miss, Len(SeenPoint(rig, s, c, m) - r.arm[s].palm));
            const Quat weapon = QMul(m[rig.arm[s].weapon].q, rv::aim::BarrelInBone(c.barrel, c.barrelUp, s));
            const V3 drawn = Rot(weapon, {1, 0, 0});
            shot = std::max(shot, std::atan2(Len(Cross(r.arm[s].barrel, drawn)), Dot(r.arm[s].barrel, drawn)) / kRad);
            // The bone's place hangs on the turn of the hand about its palm: the real hand's in both.
            told = std::max(told, Len(g_told[s].grip - real[s].grip));
            toldTurn = std::max(toldTurn, AngleBetween(g_told[s].fingers, real[s].fingers) / kRad);
        }
    }
    Check(same, "weight: off: the whole body bit for bit as before");
    std::printf("      heavy guns waved about at up to 540 deg/s: up to %.1f deg behind the hands\n", trail);
    Check(posed && trail > 6 && trail < 12, "weight: they trail, and no further than they may");
    CheckUnder(apart, 0.45, "... by what the report says, and the steadying's leash, deg");
    CheckUnder(palm, 0.012, "... the gun's grip stays on the pilot's hand, AC metres");
    CheckUnder(miss, 0.02, "... and the drawn gun's grip is there: no gap, AC metres");
    CheckUnder(shot, 0.02, "... the shot's direction is the drawn barrel's, deg");
    CheckUnder(told, 0.02, "... the reloads are told where the real hand is, AC metres");
    CheckUnder(toldTurn, 0.3, "... and how it is turned, deg");
    // A magazine well pulls: by as much as before, whatever the gun weighs.
    g_pullBy = {-0.4f, 0.3f, 0};
    for (int i = 360; i < 380; ++i) {
        const float t = i / 72.0f;
        const GamePose pose = Whole(rig, ac.rest, t);
        plain.Step(rig, c, input(&pose, t, true, nullptr, 1), &a, &ra);
        gun.Step(rig, c, input(&pose, t, true, &heavy, 1), &m, &r);
    }
    Check(Near(r.arm[0].palm, ra.arm[0].palm, 0.015f), "... and a pull to a magazine well is as long as before");
    g_pullBy = {};
    // The hands still; the AC turns under them by the stick, the body lock or a boost: no weight in that.
    BodySolver turned;
    float swung = 0, view = 0;
    V3 first[2];
    for (int i = 0; i < 288; ++i) {
        const float t = i / 72.0f;
        const GamePose pose = Whole(rig, ac.rest, t);
        SolveInput in = input(&pose, t, false, &heavy, 1);
        turned.Step(rig, c, in, &m, &r);
        for (int s = 0; s < 2; ++s) {
            if (i == 72) first[s] = r.arm[s].viewBarrel;
            if (i < 72) continue;
            swung = std::max(swung, r.arm[s].trailDeg);
            view = std::max(view, AngleBetween(first[s], r.arm[s].viewBarrel) / kRad);
        }
    }
    CheckUnder(std::max(swung, view), 0.05, "weight: the AC turns at up to 170 deg/s under still hands: the guns stand still before the pilot, deg");
    // Steady hands alone, and a hand lost for a moment and for long.
    BodySolver calm;
    float off1 = 0, jump = 0;
    Quat before;
    bool have = false;
    for (int i = 0; i < 720; ++i) {
        const float t = i / 72.0f;
        const GamePose pose = Whole(rig, ac.rest, t);
        SolveInput in = input(&pose, t, true, &still, 0);
        const bool gone = (t > 3 && t < 3.1f) || (t > 5 && t < 6);
        in.hand[1] = !gone;
        in.aiming[1] = !gone;
        if (!calm.Step(rig, c, in, &m, &r)) continue;
        off1 = std::max(off1, r.arm[1].trailDeg);
        const Quat now = m[rig.arm[1].hand].q;
        if (have && t > 1 && t < 5) jump = std::max(jump, Deg(QAngle(before, now)));
        before = now;
        have = true;
    }
    Check(off1 == 0 && r.arm[1].posed && std::isfinite(m[rig.arm[1].hand].q.w), "steady hands alone: nothing trails, and a lost hand comes back");
    std::printf("      waved at up to 540 deg/s, lost for 0.1 s in between: the hand turned by at most %.1f deg in one frame\n", jump);
}

V3 in_eye(const BodyRig& rig) { return rig.restModel[rig.head].t + V3{0, 0.35f, -1.0f}; }
}  // namespace

int main(int argc, char** argv) {
    g_flips = argc > 2;
    const AcRig ac = MakeAc();
    const BodyRig rig = MakeBodyRig(ac.names, ac.parents, ac.rest);
    const Config defaults = ParseConfig("arms on\nat pose\naim_offset 0 0 0\narm_length 1\narm_stretch 0\n").config;
    auto bone = [&](const char* name) { return FindBone(ac.names, name); };

    // ---- The skeleton's facts ----
    {
        Check(rig.Usable() && rig.spine == bone("Spine") && rig.chest == bone("Spine1"), "the chest turns at Spine, the shoulders ride Spine1");
        bool legs = false;
        for (int b : rig.torsoTree) legs = legs || IsUnder(ac.parents, b, bone("Pelvis"));
        Check(!legs && static_cast<int>(rig.torsoTree.size()) == static_cast<int>(ac.names.size()) - 11, "everything above the waist turns with it, no leg does");
        Check(Near(rig.front, {0, 0, -1}) && std::fabs(std::fabs(rig.frontYaw) - kPi) < 1e-4f, "left at +X, right at -X: the model looks along -Z");
        Check(Near(rig.hinge[0], {0, 1, 0}) && Near(rig.hinge[1], {0, 1, 0}), "the elbow's hinge is the upper arm's own +Y on both sides");
        std::vector<std::string> other = ac.names;
        other[bone("Spine")] = "Waist";
        const BodyRig r2 = MakeBodyRig(other, ac.parents, ac.rest);
        Check(r2.spine == bone("BD_Root"), "without a bone called Spine: the body part's root");
        std::vector<int16_t> loop = ac.parents;
        loop[1] = 5;
        Check(!MakeBodyRig(ac.names, loop, ac.rest).Usable(), "parents in a loop: not usable");
    }

    // ---- Angles without rounding ----
    {
        bool none = true;
        for (int i = 0; i < 200; ++i) {
            Quat q = AxisAngle({std::sin(i * 1.7f), std::cos(i * 0.9f), std::sin(i * 0.3f)}, i * 0.1f);
            const float s = 1.0f - 1e-6f * (i % 7);  // as a game's normalise leaves it
            q = {q.x * s, q.y * s, q.z * s, q.w * s};
            none = none && QAngle(q, q) < 1e-6f;
        }
        Check(none, "a rotation is 0 from itself, whatever its rounding (acos of the dot product said up to 0.2 deg)");
        std::vector<Qs> next = ac.model;
        TurnSubtree(&next, ac.parents, bone("R_UpperArm"), AxisAngle({0, 0, 1}, 60 * kRad));
        std::vector<Qs> base = ac.model;
        for (Qs& x : base) x.q = {x.q.x * 0.999997f, x.q.y * 0.999997f, x.q.z * 0.999997f, x.q.w * 0.999997f};
        next = base;
        TurnSubtree(&next, ac.parents, bone("R_UpperArm"), AxisAngle({0, 0, 1}, 60 * kRad));
        const Plan p = PlanWrites(base, &ac.rest, next, ac.parents, Space::Both);
        Check(p.ok && p.modelBones == static_cast<int>(rig.armTree[1].size()) && p.localBones == 1,
              "one arm turned: its bones are written and not one of the body's (run51 wrote 57 for 27)");
    }

    // ---- The game's pose, whole or not at all ----
    {
        const std::vector<uint8_t> local = Bytes(ac.rest), model = Bytes(ac.model);
        Ledger none;
        GamePose g;
        Check(TakePose(rig, model, local, none, nullptr, &g) && g.ok && Diff(g.model[bone("L_Hand")], ac.model[bone("L_Hand")]).metres < 1e-3f,
              "a whole pose is taken");
        GamePose t;
        Check(!TakePose(rig, Bytes(Weighted(ac.model, 0.022f)), Bytes(Weighted(ac.rest, 0.022f)), none, &g, &t) && !t.ok && t.why[0],
              "run51's half-blended pose (everything times 0.022): torn");
        Check(!TakePose(rig, Bytes(Weighted(ac.model, 0.97f)), Bytes(Weighted(ac.rest, 0.97f)), none, &g, &t), "97 % of the way through the blend: still torn");
        Check(!TakePose(rig, Bytes(Composed(Weighted(ac.rest, 1), ac.parents)), Bytes(ac.model), none, &g, &t), "an array that is not this model's local one: refused");
        // run58: the sum of the weights not divided out yet, but the quaternions already unit length.
        for (float w : {1.5f, 3.0f, 11.777f}) {
            std::vector<Qs> sum = ac.rest, moved = ac.rest;
            for (Qs& x : sum) {
                x.t = x.t * w;
                x.s = x.s * w;
            }
            for (Qs& x : moved) x.t = x.t * w;
            Check(!TakePose(rig, Bytes(Composed(sum, ac.parents)), Bytes(sum), none, &g, &t), "a blend with unit quaternions and a summed scale: torn");
            Check(!TakePose(rig, Bytes(Composed(moved, ac.parents)), Bytes(moved), none, &g, &t), "... and one with only its places summed: torn");
        }
        {
            // Eight looks in ten are torn while the hands move: the answer is new every frame all the same, at the right size.
            BodySolver s2;
            GamePose last = g;
            Player pl;
            std::vector<Qs> out;
            SolveReport rr;
            std::vector<Qs> sum = ac.rest;
            for (Qs& x : sum) {
                x.t = x.t * 11.777f;
                x.s = x.s * 11.777f;
            }
            int fresh = 0;
            V3 before{};
            bool sized = true;
            float spin = 0;
            for (int i = 0; i < 240; ++i) {
                const double now = i / 120.0;
                GamePose look;
                look.at = now;
                const bool bad = i % 5 != 0;
                if (TakePose(rig, bad ? Bytes(Composed(sum, ac.parents)) : model, bad ? Bytes(sum) : local, none, &last, &look)) last = look;
                pl.grip[0].p.x = pl.grip[1].p.x = 0.1f + 0.15f * std::sin(static_cast<float>(now) * 6.0f);
                const bool ok = s2.Step(rig, defaults, In(pl, &last, now, kPi), &out, &rr);
                if (i > 60) {
                    const V3 hand = out[bone("L_Hand")].t;
                    if (ok && Len(hand - before) > 1e-4f) ++fresh;
                    sized = sized && std::fabs(rr.arm[0].scale - 4.914f / 0.6f) < 0.01f;
                    spin = std::max(spin, rr.spinDeg);
                    before = hand;
                }
            }
            Check(fresh >= 170 && sized && spin < 4.0f, "four looks in five torn: the arms still move every frame, at their own size, without a jump");
        }
        std::vector<Qs> oneBad = ac.rest;
        oneBad[bone("R_ForeArm")] = Weighted({oneBad[bone("R_ForeArm")]}, 0.6f)[0];
        Check(!TakePose(rig, model, Bytes(oneBad), none, &g, &t) && t.bone == bone("R_ForeArm"), "one forearm half-blended: torn, and the bone is named");
        // Another arm part: longer than the skeleton's rest arm, and the arm still reaches the hand.
        std::vector<Qs> longer = ac.rest;
        for (const char* b : {"L_ForeArm", "R_ForeArm", "L_Wrist", "R_Wrist"}) longer[bone(b)].t = longer[bone(b)].t * 1.25f;
        longer[bone("Root_Rot_XYZ")].t.y += 0.8f;
        Check(TakePose(rig, Bytes(Composed(longer, ac.parents)), Bytes(longer), none, &g, &t), "arms a quarter longer on a taller body than the rest pose's: a whole pose");
        BodySolver far;
        std::vector<Qs> lm;
        SolveReport lr;
        for (int i = 0; i < 90; ++i) {
            t.at = i / 90.0;
            far.Step(rig, defaults, In(Player{}, &t, t.at, kPi), &lm, &lr);
        }
        Check(lr.arm[0].miss < 0.05f && std::fabs(lr.arm[0].solved.l1 - 2.594f * 1.25f) < 1e-3f && std::fabs(lr.arm[0].scale - 4.914f * 1.25f / 0.6f) < 0.01f,
              "... solved with its own lengths and scale");
        // arm_length and arm_stretch: a hand out of reach. The game's arm misses it, a longer one by less, and one that
        // stretches reaches it; near the body nothing stretches.
        {
            Check(TakePose(rig, model, local, none, &g, &t), "the game's own pose again");
            Player out;
            for (int k = 0; k < 2; ++k) out.grip[k].p.z -= 0.25f;
            auto settle = [&](float length, float stretch, const Player& who, std::vector<Qs>* pose) {
                Config c = defaults;
                c.freeReach = false;
                c.handPalm = false;
                c.armLength = length;
                c.armStretch = stretch;
                BodySolver solver;
                SolveReport rep;
                for (int i = 0; i < 90; ++i) {
                    t.at = i / 90.0;
                    solver.Step(rig, c, In(who, &t, t.at, kPi), pose, &rep);
                }
                return rep;
            };
            std::vector<Qs> pa, pb, pc, pn;
            const SolveReport a = settle(1.0f, 0.0f, out, &pa), b = settle(1.1f, 0.0f, out, &pb), c = settle(1.1f, 0.12f, out, &pc);
            const SolveReport near1 = settle(1.1f, 0.12f, Player{}, &pn);
            std::printf("      a hand 25 cm further out: misses %.2f m as the game's arm, %.2f m at 1.1, %.2f m at 1.1 with 0.12 of stretch (arm x%.3f); "
                        "the usual pose: arm x%.3f, miss %.3f m\n",
                        a.arm[1].miss, b.arm[1].miss, c.arm[1].miss, c.arm[1].longer, near1.arm[1].longer, near1.arm[1].miss);
            Check(a.arm[1].longer == 1.0f && b.arm[1].longer == 1.1f && c.arm[1].longer > 1.1f && c.arm[1].longer <= 1.1f * 1.12f + 1e-4f,
                  "the arm: as it is, a tenth longer, and stretched no further than asked");
            Check(b.arm[1].miss < a.arm[1].miss - 0.2f && c.arm[1].miss < b.arm[1].miss - 0.1f, "... each reaches further than the one before");
            const int up = rig.arm[1].upper, fore = rig.arm[1].fore, wrist = rig.arm[1].wrist;
            Check(std::fabs(Len(pc[fore].t - pc[up].t) - 2.594f * c.arm[1].longer) < 2e-3f &&
                      std::fabs(Len(pc[wrist].t - pc[fore].t) - 2.320f * c.arm[1].longer) < 2e-3f,
                  "... both its bones by the same share, in the pose itself");
            const Plan w = PlanWrites(t.model, &t.local, pc, rig.parents, Space::Both);
            Check(w.ok, "... and the pose can be written");
        }
        // Run64: the game wrote only the arm's turns and left our longer places, so the next look took them for its own
        // and the arm grew again on top of itself. The arm must stay at what was asked for, frame after frame.
        {
            const int fore = rig.arm[1].fore, wrist = rig.arm[1].wrist, up = rig.arm[1].upper;
            auto play = [&](bool hold, float length, float stretch, float* most, float* least) {
                Config c = defaults;
                c.freeReach = false;
                c.armLength = length;
                c.armStretch = stretch;
                BodySolver solver;
                ArmOffsets offsets;
                SolveReport rep;
                std::vector<Qs> pose, memLocal = ac.rest, memModel = ac.model;
                GamePose last, now;
                *most = 0;
                *least = 1e9f;
                for (int i = 0; i < 240; ++i) {
                    if (!TakePose(rig, Bytes(memModel), Bytes(memLocal), none, i ? &last : nullptr, &now)) return false;
                    now.at = i / 120.0;
                    if (hold) offsets.Hold(rig, c, now.at, &now);
                    last = now;
                    if (!solver.Step(rig, c, In(Player{}, &last, last.at, kPi), &pose, &rep)) continue;
                    if (i >= 60) {
                        const float fur = Len(pose[fore].t - pose[up].t) / 2.594f;
                        *most = std::max(*most, fur);
                        *least = std::min(*least, fur);
                    }
                    // The game's next pose: its own turns, and in two frames of three our places left in both arms.
                    memLocal = ac.rest;
                    if (i % 3)
                        for (int side = 0; side < 2; ++side)
                            for (int b2 : {rig.arm[side].fore, rig.arm[side].wrist})
                                memLocal[b2].t = LocalFromModel(pose[rig.parents[b2]], pose[b2]).t;
                    memModel = Composed(memLocal, ac.parents);
                }
                return true;
            };
            float most = 0, least = 0, was = 0, wasLeast = 0;
            Check(play(false, 1.1f, 0.0f, &was, &wasLeast), "(as it was in run64)");
            Check(play(true, 1.1f, 0.0f, &most, &least), "our longer places left in the game's pose");
            std::printf("      our places left in the pose: the upper arm x%.3f to x%.3f before the fix, x%.3f to x%.3f now\n", wasLeast, was, least, most);
            Check(was > 1.2f, "... made the arm longer on top of itself before");
            Check(std::fabs(most - 1.1f) < 2e-3f && std::fabs(least - 1.1f) < 2e-3f, "... and leave it exactly a tenth longer now");
            Check(play(true, 1.0f, 0.12f, &most, &least) && least > 0.999f && most < 1.1201f, "... and stretched no further than asked");
            // `reach free`: the shoulder joint's place is moved too, any way, and left in the pose the same.
            {
                Config c = defaults;
                BodySolver solver;
                ArmOffsets offsets;
                SolveReport rep;
                std::vector<Qs> pose, memLocal = ac.rest, memModel = ac.model;
                GamePose last, now;
                const int joint = rig.jointTree[1].front();
                Player far1;
                far1.grip[1].p = {0.45f, 1.75f, -0.5f};
                float worst = 0, give = 0;
                bool taken = true;
                for (int i = 0; i < 240; ++i) {
                    taken = taken && TakePose(rig, Bytes(memModel), Bytes(memLocal), none, i ? &last : nullptr, &now);
                    now.at = i / 120.0;
                    offsets.Hold(rig, c, now.at, &now);
                    last = now;
                    if (!solver.Step(rig, c, In(far1, &last, last.at, kPi), &pose, &rep)) continue;
                    if (i < 90) continue;
                    give = rep.arm[1].give;
                    worst = std::max({worst, rep.arm[1].miss, std::fabs(Len(last.local[joint].t - ac.rest[joint].t))});
                    memLocal = ac.rest;
                    if (i % 3)
                        for (int side = 0; side < 2; ++side)
                            for (int b2 : {rig.jointTree[side].front(), rig.arm[side].fore, rig.arm[side].wrist})
                                memLocal[b2].t = LocalFromModel(pose[rig.parents[b2]], pose[b2]).t;
                    memModel = Composed(memLocal, ac.parents);
                }
                Check(taken && give > 0.1f, "a far hand moves the shoulder joint along");
                CheckUnder(worst, 0.002, "... and our place left in the pose does not add to itself, metres");
            }
            // Another part: a longer arm of the game's own is believed once nothing of ours is in the pose any more.
            ArmOffsets offsets;
            Config c = defaults;
            c.freeReach = false;
            GamePose own;
            Check(TakePose(rig, model, local, none, nullptr, &own), "(the game's pose)");
            const GamePose shortArm = own;
            offsets.Hold(rig, c, 0, &own);
            c.armLength = 1.1f;
            std::vector<Qs> bigger = ac.rest;
            for (int b2 : {fore, wrist}) bigger[b2].t = bigger[b2].t * 1.25f;
            GamePose big;
            Check(TakePose(rig, Bytes(Composed(bigger, ac.parents)), Bytes(bigger), none, nullptr, &big), "(a longer one)");
            GamePose look = big;
            Check(offsets.Hold(rig, c, 0.1, &look) && Diff(look.model[wrist], shortArm.model[wrist]).metres < 1e-3f,
                  "while the arm is made longer, a longer look is ours");
            c.armLength = 1.0f;
            for (int i = 0; i < 20; ++i) {
                look = big;
                offsets.Hold(rig, c, 2.0 + i / 120.0, &look);
            }
            Check(Diff(look.model[wrist], big.model[wrist]).metres < 1e-4f, "... and a second after that it is the game's");
        }
        ShiftedOffsets(rig, ac, defaults);
        WeaponWeight(rig, ac, defaults);
        std::vector<Qs> parked = ac.model;
        parked[bone("L_Weapon_00")].t = parked[bone("L_Weapon_00")].t + V3{0, 4.5f, 0};
        Check(TakePose(rig, Bytes(parked), local, none, &g, &t) && Near(t.model[bone("L_Weapon_00")].t, parked[bone("L_Weapon_00")].t),
              "a weapon bone the game placed in the model array alone keeps its place");
        // Bones that hold ours: the game's come from the ledger.
        Solution s;
        const char* why = "";
        std::vector<Qs> posed = g.model;
        TurnSubtree(&posed, ac.parents, bone("L_UpperArm"), AxisAngle({1, 0, 0}, 1.0f));
        Check(MakeSolution(rig, g, posed, 7, 0, &s, &why) && s.frame == 7 && s.bones == rig.n, "an answer from a posed body");
        std::vector<uint8_t> mem[kArrays] = {local, model}, read[kArrays] = {local, model};
        Ledger l;
        auto write = [&](Array a, int first, const uint8_t* bytes, int count) {
            std::memcpy(mem[static_cast<int>(a)].data() + first * kQs, bytes, count * kQs);
            return true;
        };
        Applied d = ApplySolution(s, Space::Both, read, &l, nullptr, write);
        Check(d.model == static_cast<int>(rig.armTree[0].size()) && d.local == 1 && !d.refused, "written: the arm's bones in the model array, the one turned bone in the local one");
        Check(mem[0] == read[0] && mem[1] == read[1], "what was read is brought up to date with what was written");
        bool rest = true;
        for (int i = 0; i < rig.n; ++i)
            if (!IsUnder(ac.parents, i, bone("L_UpperArm"))) rest = rest && std::memcmp(mem[1].data() + i * kQs, model.data() + i * kQs, kQs) == 0;
        Check(rest, "not a byte of the rest of the body is touched");
        d = ApplySolution(s, Space::Both, read, &l, nullptr, write);
        Check(!d.model && !d.local && d.same == static_cast<int>(rig.armTree[0].size()) + 1, "the same answer again: nothing to write");
        Check(TakePose(rig, mem[1], mem[0], l, &g, &t) && Diff(t.model[bone("L_Hand")], ac.model[bone("L_Hand")]).metres < 1e-3f,
              "our own bytes in the arrays: the game's pose all the same");
        // The game blends over ours; we write over its half-blended bone; the ledger must not learn that value.
        const std::vector<uint8_t> half = Bytes(Weighted(ac.rest, 0.3f));
        read[0] = mem[0] = half;
        l.Look(Array::Local, Hook::Pose, read[0].data(), static_cast<size_t>(rig.n));
        ApplySolution(s, Space::Local, read, &l, nullptr, write);
        const Kept* k = l.Live(Array::Local, bone("L_UpperArm"));
        Check(k && k->sane && WholeQs(rv::body::LoadQs(k->game)), "a half-blended value written over does not replace the game's last whole one");
        read[0] = local;
        read[1] = model;
        l.Clear();
        d = ApplySolution(s, Space::Both, read, &l, nullptr, [](Array, int, const uint8_t*, int) { return false; });
        Check(!d.model && !d.local && d.refused == static_cast<int>(rig.armTree[0].size()) + 1 && l.All().empty() && read[1] == model, "a refused write is counted and enters no ledger");
    }

    // ---- Which way the player's hands go ----
    {
        // The AC faces where the player looks: its physics body's yaw is then the view's + 180 (run51).
        const float view = 85 * kRad, body = (85 - 180) * kRad;
        const float yaw = WrapPi(view - body);
        const Player p;
        const GamePose g = Whole(rig, ac.rest, 0);
        BodySolver s;
        std::vector<Qs> m;
        SolveReport r;
        GamePose now = g;
        for (int i = 0; i < 90; ++i) {
            now.at = i / 90.0;
            s.Step(rig, defaults, In(p, &now, now.at, yaw), &m, &r);
        }
        Check(r.arm[0].posed && r.arm[1].posed && r.arm[0].fade == 1 && r.torsoFade == 1, "both arms and the chest come in");
        Check(r.arm[0].goal.grip.z < -1 && r.arm[1].goal.grip.z < -1, "hands held out in front are in front of the chest (-Z)");
        Check(r.arm[0].goal.grip.x > 1 && r.arm[1].goal.grip.x < -1, "the left hand on the AC's left (+X), the right on its right");
        CheckUnder(std::max(r.arm[0].miss, r.arm[1].miss), 0.02, "the hands are on their goals, metres off");
        CheckUnder(std::fabs(r.twistDeg), 0.5, "an AC that faces the view: the chest is not turned, deg");
        CheckUnder(r.spinDeg, 0.05, "a still player: no bone turns, deg per frame");
        {
            BodySolver e;
            SolveInput in = In(p, &now, 0, yaw);
            const V3 before = r.arm[0].goal.grip;
            for (int i = 0; i < 90; ++i) {
                in.now = now.at = i / 90.0;
                in.eyeForward = 0.5f;
                e.Step(rig, defaults, in, &m, &r);
            }
            Check(Near(r.arm[0].goal.grip - before, {0, 0, -0.5f}, 0.01f), "the camera half a metre ahead of the head bone: the hands go with it");
            BodySolver o;
            for (int i = 0; i < 90; ++i) {
                in.now = now.at = i / 90.0;
                in.eyeForward = -10;
                o.Step(rig, defaults, in, &m, &r);
            }
            Check(Near(r.arm[0].goal.grip, before, 0.01f), "... but not back to a camera that looks at the AC from 10 m behind");
        }
        {
            // A reload by hand draws the left hand to a magazine well (reload/Reload.h): the arm is solved for that.
            BodySolver e;
            SolveInput in = In(p, &now, 0, yaw);
            in.pullGoal = [](int side, HandGoal* goal) {
                if (side == 0) goal->grip = goal->grip + V3{-0.4f, 0.3f, 0};
            };
            const V3 left = r.arm[0].goal.grip, right = r.arm[1].goal.grip;
            for (int i = 0; i < 90; ++i) {
                in.now = now.at = i / 90.0;
                e.Step(rig, defaults, in, &m, &r);
            }
            Check(Near(r.arm[0].goal.grip - left, {-0.4f, 0.3f, 0}, 0.01f) && Near(r.arm[1].goal.grip, right, 0.01f) && r.arm[0].miss < 0.02f,
                  "a goal drawn aside: that hand goes there, the other stays");
        }
        // Neutral: the grip held as the rest hand lies gives the rest hand.
        Player n = p;
        for (int side = 0; side < 2; ++side) {
            V3 f, x;
            HandAxes(rig.restModel, rig.arm[side], &f, &x);
            const V3 fv = ToView(yaw, f), xv = ToView(yaw, x);
            n.grip[side].q = GripTurn({fv.x, fv.y, -fv.z}, {xv.x, xv.y, -xv.z});
        }
        Config still = defaults;
        still.torso = false;
        BodySolver s2;
        for (int i = 0; i < 90; ++i) {
            now.at = i / 90.0;
            s2.Step(rig, still, In(n, &now, now.at, yaw), &m, &r);
        }
        for (int side = 0; side < 2; ++side)
            CheckUnder(Deg(QAngle(m[rig.arm[side].hand].q, rig.restModel[rig.arm[side].hand].q)), 0.1,
                       side == 0 ? "a neutral left grip: the AC's left hand as it lies at rest, deg off" : "... and the right");
        // The offset word, mirrored.
        Config turned = still;
        turned.wristOffset[1] = 30;
        BodySolver s3;
        for (int i = 0; i < 90; ++i) {
            now.at = i / 90.0;
            s3.Step(rig, turned, In(n, &now, now.at, yaw), &m, &r);
        }
        for (int side = 0; side < 2; ++side)
            Check(std::fabs(Deg(QAngle(m[rig.arm[side].hand].q, rig.restModel[rig.arm[side].hand].q)) - 30) < 0.2f, "wrist_offset 0 30 0 turns the hand by 30 deg");
    }

    // ---- The chest under the head ----
    {
        const Player p;
        GamePose now = Whole(rig, ac.rest, 0);
        std::vector<Qs> m;
        SolveReport r;
        // `front`: where the body's front is in the view, degrees to the right.
        auto yawFor = [&](float front) { return WrapPi(rig.frontYaw - front * kRad); };
        BodySolver s;
        double t = 0;
        Config limited = defaults;  // the stop at `torso_limit`; by default there is none (180)
        limited.torsoLimitDeg = 100;
        auto run = [&](float front, int frames) {
            float most = 0;
            for (int i = 0; i < frames; ++i) {
                t += 1 / 90.0;
                now.at = t;
                s.Step(rig, limited, In(p, &now, t, yawFor(front)), &m, &r);
                most = std::max(most, r.spinDeg);
            }
            return most;
        };
        auto chest = [&](float front) { return Deg(WrapPi(ChestYaw(rig, m) - yawFor(front))); };
        run(-60, 120);
        CheckUnder(std::fabs(chest(-60)), 1, "the body's front 60 deg off the view: the chest is square under the head, deg off");
        Check(r.arm[0].miss < 0.02f && r.arm[1].miss < 0.02f, "... and both hands are on the player's");
        const V3 hand0 = ToView(yawFor(-60), m[rig.arm[0].hand].t);
        const float snap = run(20, 1);  // the game turns the body 80 deg under the view in one frame
        const V3 hand1 = ToView(yawFor(20), m[rig.arm[0].hand].t);
        CheckUnder(snap, 6, "the game snaps the body 80 deg round: the most a posed bone turns in the view that frame (its lean goes with the body), deg");
        CheckUnder(Len(hand1 - hand0), 0.2, "... and the hand stays where the player has it, metres");
        run(150, 180);
        Check(std::fabs(std::fabs(r.twistDeg) - 100) < 0.5f, "150 deg off: the chest stops at torso_limit (100)");
        CheckUnder(std::max(r.arm[0].miss, r.arm[1].miss), 1.0, "... and the arms reach for the rest of it, metres off");
        const float before = r.twistDeg;
        const float past = run(-175, 60);
        Check(r.twistDeg * before > 0, "5 deg past straight behind: the chest stays on its side");
        CheckUnder(past, 8, "... and nothing jumps, deg per frame");
        const float over = run(-140, 180);
        Check(r.twistDeg * before < 0 && std::fabs(std::fabs(r.twistDeg) - 100) < 0.5f, "40 deg past it: the chest comes round the front to the other side");
        CheckUnder(over, 9, "... at its own speed, deg per frame");
        Config off = defaults;
        off.torso = false;
        BodySolver s2;
        for (int i = 0; i < 60; ++i) s2.Step(rig, off, In(p, &(now.at = 100 + i / 90.0, now), 100 + i / 90.0, yawFor(-60)), &m, &r);
        Check(Diff(m[rig.chest], now.model[rig.chest]).radians == 0 && r.torsoFade == 0, "torso off: the chest is the game's, bit for bit");
        // `upper still` (run74: the arm was moved about by the first shot and by every turn): the game leans and swings its chest, jerks
        // both collars at each shot and rolls what carries it all. In the view neither the chest nor a collar turns, the hands stay.
        for (const bool still : {true, false}) {
            Config c = defaults;
            c.upperStill = still;
            BodySolver s3;
            const int over = rig.parents[rig.spine];
            float chestMost = 0, collarMost = 0, handMost = 0, lengths = 0, told = 0;
            Quat chest0, collar0[2];
            V3 hand3[2];
            for (int i = 0; i < 360; ++i) {
                const float at = i / 90.0f;
                std::vector<Qs> l = ac.rest;
                auto turnBy = [&](int b, V3 axis, float deg) { l[b].q = QNorm(QMul(l[b].q, AxisAngle(axis, deg * kRad))); };
                if (i >= 90) {
                    turnBy(over, {1, 0, 0}, 12 * std::sin(at * 5));
                    turnBy(rig.spine, {0, 0, 1}, 15 * std::sin(at * 7));
                    for (int side = 0; side < 2; ++side) turnBy(rig.arm[side].clavicle, {0, 1, 0}, i % 20 < 4 ? 14.0f : 0.0f);
                    l[rig.arm[0].clavicle].t = l[rig.arm[0].clavicle].t * 1.1f;  // other parts than the rest pose's: their length stays
                }
                now = Whole(rig, l, 300 + at);
                const float yaw = yawFor(30 * std::sin(at * 3));
                SolveInput in = In(p, &now, 300 + at, yaw);
                in.haveEye = true;  // measured from the camera, as in play: it stands still in the view, the game's Head bone does not
                in.eye = Rot(AxisAngle({0, 1, 0}, yaw), {0, rig.restModel[rig.head].t.y, 0});
                if (!s3.Step(rig, c, in, &m, &r)) continue;
                const Quat chestNow = InView(yaw, m[rig.chest].q), collars[2] = {InView(yaw, m[rig.arm[0].clavicle].q), InView(yaw, m[rig.arm[1].clavicle].q)};
                const V3 hands[2] = {ToView(yaw, m[rig.arm[0].hand].t), ToView(yaw, m[rig.arm[1].hand].t)};
                if (i == 89) {
                    chest0 = chestNow;
                    for (int side = 0; side < 2; ++side) collar0[side] = collars[side], hand3[side] = hands[side];
                }
                if (i < 90) continue;
                chestMost = std::max(chestMost, Deg(QAngle(chest0, chestNow)));
                for (int side = 0; side < 2; ++side) {
                    collarMost = std::max(collarMost, Deg(QAngle(collar0[side], collars[side])));
                    handMost = std::max(handMost, Len(hands[side] - hand3[side]));
                }
                const int collar = rig.arm[0].clavicle;
                lengths = std::max(lengths, std::fabs(Len(m[collar].t - m[rig.parents[collar]].t) - Len(now.model[collar].t - now.model[rig.parents[collar]].t)));
                told = std::max(told, r.gameLeanDeg);
            }
            if (still) {
                CheckUnder(chestMost, 1.0, "the game leans, swings and rolls its chest: the player's stands still in the view, deg");
                CheckUnder(collarMost, 1.0, "... and so do both shoulders through every shot, deg");
                CheckUnder(lengths, 0.001, "... with the bones as long as this AC's parts have them, metres");
                Check(told > 15, "... and the log is told how far the game would have leaned it");
            } else {
                Check(chestMost > 10 && collarMost > 10, "`upper game`: both go with the game's animation, as before");
            }
            CheckUnder(handMost, 0.05, "... the hands on the player's all the while, metres");
        }
        now = Whole(rig, ac.rest, 0);
        // The head: a glance moves no shoulder; a turned player does; looking down is not a turn.
        TorsoFollow f;
        const TorsoLimits l;
        for (int i = 0; i < 90; ++i) f.Step(0, 0, 1 / 90.0f, l);
        for (int i = 0; i < 20; ++i) f.Step(15 * kRad, 0, 1 / 90.0f, l);
        CheckUnder(Deg(std::fabs(f.twist)), 3, "a 15 deg glance for a fifth of a second moves the chest, deg");
        for (int i = 0; i < 600; ++i) f.Step(70 * kRad, 0, 1 / 90.0f, l);
        CheckUnder(std::fabs(Deg(f.twist) - 70), 1.5, "a player turned 70 deg for good: the chest comes along, deg off");
        Player down;
        down.head.q = QMul(XrYaw(25), AxisAngle({1, 0, 0}, -88 * kRad));
        float yaw = 0;
        Check(HeadYaw(down.ref, down.head, &yaw) && std::fabs(Deg(yaw) - 25) < 0.5f, "looking straight down at the chest: the head's yaw still reads 25 deg");
        TorsoLimits turret = l;
        turret.limit = kPi;
        TorsoFollow round;
        float most = 0, last = 0;
        for (int i = 0; i < 900; ++i) {
            const float front = WrapPi(-i * 0.8f * kRad);
            const float now2 = WrapPi(round.Step(0, front, 1 / 90.0f, turret) + front);
            if (i) most = std::max(most, std::fabs(WrapPi(now2 - last)));
            last = now2;
        }
        CheckUnder(Deg(most), 0.1, "torso_limit 180: the body turns twice round under a chest that stays put, deg per frame");
    }

    // ---- The arm: straight, folded, and all round ----
    {
        const GamePose g = Whole(rig, ac.rest, 0);
        const float yaw = kPi;
        auto sweep = [&](auto path, float seconds, const char* what, double most) {
            BodySolver s;
            GamePose now = g;
            std::vector<Qs> m;
            SolveReport r;
            Player p;
            float worst = 0;
            int slowed = 0;
            for (int i = 0; i < static_cast<int>(seconds * 90) + 60; ++i) {
                const float t = std::max(0.0f, (i - 60) / 90.0f);
                path(t, &p);
                now.at = i / 90.0;
                s.Step(rig, defaults, In(p, &now, now.at, yaw), &m, &r);
                if (i > 60) {
                    worst = std::max(worst, r.spinDeg);
                    slowed += r.slowed;
                }
            }
            CheckUnder(worst, most, what);
            return slowed;
        };
        // 1 m/s of a player's hand is 8 m/s of the AC's.
        const int a = sweep([](float t, Player* p) {
            const float d = 0.35f + 0.3f * std::sin(t * 3.0f);  // 5 cm to 65 cm from the shoulder's height, 0.9 m/s
            p->grip[0].p = {-0.2f, 1.45f, -d};
            p->grip[1].p = {0.2f, 1.45f, -0.7f + d};
        }, 8, "arms going straight and folding again at 0.9 m/s: the most one bone turns, deg per frame", 7);
        Check(a == 0, "... without the speed limit's help");
        const int b = sweep([](float t, Player* p) {
            for (int s = 0; s < 2; ++s) {
                const float x = 0.3f * std::sin(t * 2.2f + s * kPi);
                p->grip[s].p = {x, 1.35f + 0.1f * std::sin(t * 3.1f + s), -0.3f - 0.05f * s};
            }
        }, 8, "hands crossing in front of the chest at 0.7 m/s", 6);
        Check(b == 0, "... without the speed limit's help");
        const int c = sweep([](float t, Player* p) {
            for (int s = 0; s < 2; ++s) {  // round a circle that passes along the elbow hint's own direction, both ways
                const float x = s == 0 ? -1.0f : 1.0f, k = t * 1.6f;
                p->grip[s].p = {x * (0.2f + 0.2f * std::cos(k)), 1.45f + 0.4f * std::sin(k), -0.2f - 0.25f * std::cos(k + 1)};
            }
        }, 12, "hands all the way up, out, down and back at 0.7 m/s", 6);
        Check(c == 0, "... without the speed limit's help");
        // The snap at a straight arm, in numbers.
        const float whole = 4.914f, soft = kSoftShare * whole;
        CheckUnder(SoftReach(whole * 3, whole, soft), whole + 1e-4, "a reach never passes the arm's length, metres");
        Check(SoftReach(3, whole, soft) == 3 && SoftReach(whole - soft, whole, soft) == whole - soft, "... and is untouched until close to it");
    }

    // ---- One eye: the hand is seen where the player's is, whatever the AC does ----
    {
        const Outside o = SeenFromTheEye(rig, defaults, true, SmoothHands), was = SeenFromTheEye(rig, defaults, false, SmoothHands);
        std::printf("      (the Head bone's guess in the same boosts, landings and leans: the goal up to %.1f deg off)\n", was.goal);
        Config lagless = defaults;
        lagless.steadyHz = 0;
        lagless.armLength = 1.1f;
        auto tell = [](const char* what, const Outside& x) {
            std::printf("      %s: the hand off the player's by up to %.2f deg, %.3f m; over 1 cm in %.1f %% and over 10 cm in %.1f %%; the arm up to x%.2f (a tenth "
                        "longer or more in %.1f %%), the shoulder %.2f m, the chest %.1f deg; barrel off by %.2f deg; one bone's most turn %.1f deg; %d too far\n",
                        what, x.worst, x.worstM, 100 * x.off1, 100 * x.off10, x.most, 100 * x.muchLonger, x.give, x.lean, x.barrel, x.bone, x.tooFar);
            std::printf("         the wrist's limit held the gun off the ray in %d hands, by up to %.0f deg\n", x.limited, x.limitedBy);
            std::printf("         %d hands compared; the player's own hand turned %.1f deg in a frame at most; turns over 20 deg beyond that: upper %d (%.0f at %.2f s), fore %d "
                        "(%.0f at %.2f s), wrist %d (%.0f at %.2f s), hand %d (%.0f at %.2f s); drawn a frame late: %.2f deg off on average, %.1f at most\n",
                        x.samples, x.input, x.flips[0], x.flip[0], x.flipAt[0], x.flips[1], x.flip[1], x.flipAt[1], x.flips[2], x.flip[2], x.flipAt[2], x.flips[3],
                        x.flip[3], x.flipAt[3], x.lateMean, x.late);
        };
        const Outside hand = SeenFromTheEye(rig, lagless, true, SmoothHands);
        tell("reach free", hand);
        CheckUnder(hand.worst, 0.2, "the HAND itself, off the player's own direction as seen from the eye, deg");
        CheckUnder(hand.worstM, 0.01, "... and off his place, metres");
        CheckUnder(hand.barrel, 0.1, "... and the barrel off the controller's ray, deg");
        CheckUnder(hand.told, 0.001, "... and the report names the point that is there, for the arm trace, metres");
        CheckUnder(hand.front, 120, "... with the AC facing the player's way (turned by up to 74 + 29 deg), deg");
        {
            // Everywhere a person's hand can be, one place after the other, the body still: near, far, high, low, behind.
            BodySolver solver;
            GamePose now = Whole(rig, ac.rest, 0);
            std::vector<Qs> m;
            SolveReport r;
            float worst = 0, most = 0, spin = 0;
            V3 where{};
            int places = 0, frame = 0;
            for (float x = -0.35f; x <= 0.75f; x += 0.05f) {
                for (float y = -0.75f; y <= 0.4f; y += 0.05f) {
                    for (float z = -0.7f; z <= 0.25f; z += 0.05f) {
                        const float d = Len(V3{x - 0.18f, y + 0.22f, z - 0.08f});
                        if (d > 0.7f || d < 0.08f || Len(V3{x, y, z}) < 0.12f) continue;
                        Player p;
                        p.grip[1].p = {x, 1.7f + y, z};
                        p.grip[0].p = {-x, 1.7f + y, z};
                        for (int k = 0; k < (places ? 1 : 60); ++k) {
                            now.at = ++frame / 90.0;
                            SolveInput in = In(p, &now, now.at, kPi);
                            in.haveEye = true;
                            in.eye = rig.restModel[rig.head].t + V3{0, 0.35f, -1.0f};
                            in.eyeForward = 1;
                            for (int s = 0; s < 2; ++s) {
                                in.aiming[s] = true;
                                in.aim[s] = Pose{Quat{}, p.grip[s].p};
                            }
                            solver.Step(rig, lagless, in, &m, &r);
                        }
                        ++places;
                        for (int s = 0; s < 2; ++s) {
                            most = std::max(most, r.arm[s].longer);
                            spin = std::max(spin, r.spinDeg);
                            const float off = Len(SeenPoint(rig, s, lagless, m) - (in_eye(rig) + V3{p.grip[s].p.x * -r.arm[s].scale, y * r.arm[s].scale, z * r.arm[s].scale}));
                            if (off > worst) {
                                worst = off;
                                where = {x, y, z};
                            }
                        }
                    }
                }
            }
            std::printf("      %d places from 8 to 70 cm round the shoulder: the arm up to x%.2f; the worst at (%.2f,%.2f,%.2f) from the head\n", places, most, where.x, where.y, where.z);
            CheckUnder(worst, 0.01, "the hand is on every one of them, metres off");
        }
        if (argc > 1) {
            Recorded rec;
            Check(rec.Load(argv[1]), "a run's recorded hands are read");
            if (!rec.p.empty()) {
                const float all = rec.t.back();
                Config eased = lagless;
                eased.freeReach = false;
                eased.armStretch = 0.12f;
                for (Body body : {Body::Standing, Body::Boosting, Body::Violent}) {
                    const char* name = body == Body::Standing ? "standing" : body == Body::Boosting ? "boosting" : "violent";
                    std::printf("      -- %s, %.0f s of recorded hands\n", name, all);
                    tell("reach eased", SeenFromTheEye(rig, eased, true, rec, all, body));
                    const Outside x = SeenFromTheEye(rig, lagless, true, rec, all, body);
                    tell("reach free ", x);
                    CheckUnder(x.worst, 0.2, "recorded hands: the hand off the player's direction, deg");
                    CheckUnder(x.worstM, 0.01, "... and off his place, metres");
                    CheckUnder(x.front, 120, "... with the AC facing the player's way, deg");
                }
            }
        }
        CheckUnder(o.goal, 0.2, "300 m/s, the body turning, leaning and dropping 3 m: the goal off the player's own direction, deg");
        Check(was.goal > 10, "... which the Head bone's guess missed by far (run70: 1.3 m too low at the median, 4.3 at most)");
    }

    // ---- Coming in, going out: by time ----
    {
        for (int hz : {40, 120}) {
            TimedFade f;
            double t = 0;
            const float dt = 1.0f / hz;
            for (int i = 0; i < hz / 8; ++i) f.Step(true, t += dt, dt);
            Check(std::fabs(f.f - 0.5f) < 0.06f, "an eighth of a second in: half way, at 40 and at 120 solves a second");
            for (int i = 0; i < hz; ++i) f.Step(true, t += dt, dt);
            for (int i = 0; i < hz * 24 / 100; ++i) f.Step(false, t += dt, dt);
            Check(f.f == 1, "lost for 0.24 s: nothing changes");
            f.Step(true, t += dt, dt);
            Check(f.f == 1, "... and back: nothing changed");
            for (int i = 0; i < hz * 3 / 8; ++i) f.Step(false, t += dt, dt);
            Check(f.f > 0.35f && f.f < 0.65f, "lost for 3/8 s: half way out");
            for (int i = 0; i < hz / 4; ++i) f.Step(false, t += dt, dt);
            Check(f.f == 0, "lost for 5/8 s: out");
        }
        // The first hundredths of a fade: the arm leaves from where the game holds it.
        const float yaw = kPi;
        GamePose now = Whole(rig, ac.rest, 0);
        BodySolver s;
        std::vector<Qs> m;
        SolveReport r;
        Player p;
        Config fast = defaults;
        fast.jointSpeed = 0;
        s.Step(rig, fast, In(p, &now, 0, yaw), &m, &r);
        now.at = 0.001;
        Check(s.Step(rig, fast, In(p, &now, 0.001, yaw), &m, &r) && r.arm[0].fade < 0.01f, "a thousandth of a second in");
        CheckUnder(Deg(QAngle(m[rig.arm[0].upper].q, now.model[rig.arm[0].upper].q)), 1, "... the upper arm is still the game's, deg off");
        std::vector<Qs> old = now.model;
        ArmGoal g;
        ModelAxes ax;
        AxesFromShoulders(old[rig.arm[0].upper].t, old[rig.arm[1].upper].t, &ax);
        g.grip = {0, 7, -3};
        g.pole = ElbowPole(ax, 0, 0.5f, 0.8f, 0.35f);
        g.weight = 0.004f;
        SolveArm(&old, rig.parents, rig.arm[0], g, defaults.limits);
        const float jump = Deg(QAngle(old[rig.arm[0].upper].q, now.model[rig.arm[0].upper].q));
        std::printf("      (the first build's fade: the upper arm turned %.0f deg at a weight of 0.004, and every reset did it again)\n", jump);
        Check(jump > 5, "the first build's fade began with a jump");
    }

    // ---- run51 again ----
    {
        constexpr int kHz = 90, kSeconds = 40;
        auto animation = [&](double t) {
            std::vector<Qs> l = ac.rest;
            auto turn = [&](const char* name, V3 axis, float deg) { l[bone(name)].q = QNorm(QMul(l[bone(name)].q, AxisAngle(axis, deg * kRad))); };
            const float walk = static_cast<float>(t * 2 * kPi * 1.1);
            l[bone("Root")].t.y += 0.15f * std::sin(walk * 2);
            turn("Spine", {0, 1, 0}, 6 * std::sin(walk));
            turn("Spine", {1, 0, 0}, 4 * std::sin(walk * 0.5f));
            turn("L_UpperArm", {0, 1, 0}, 14 * std::sin(walk));
            turn("R_UpperArm", {0, 1, 0}, -14 * std::sin(walk));
            turn("L_ForeArm", {0, 1, 0}, 9 * std::sin(walk + 1));
            turn("R_ForeArm", {0, 1, 0}, 9 * std::sin(walk + 2));
            return l;
        };
        // The body's front in the view: drifts 100 deg either way, then on round behind, as a standing AC's does.
        auto front = [](double t) { return static_cast<float>(t < 20 ? 100 * std::sin(t * 0.6) : 100 * std::sin(12.0) + (t - 20) * 18); };
        auto player = [](double td) {
            const float t = static_cast<float>(td);
            Player p;
            p.head.q = XrYaw(25 * std::sin(t * 0.7f));
            for (int s = 0; s < 2; ++s) {
                const float x = s == 0 ? -1.0f : 1.0f;
                const float straight = 0.5f + 0.5f * std::sin(t * 0.9f + s);           // to 0.7 m: past the AC's reach
                p.grip[s].p = {x * 0.2f * std::cos(t * 1.3f + s), 1.35f + 0.25f * std::sin(t * 1.1f + 2 * s), -0.2f - 0.5f * straight};
                p.grip[s].q = QMul(XrYaw(30 * std::sin(t * 1.7f + s)), QMul(GripTurn({0, 0, -1}, {0, 1, 0}), AxisAngle({0, 1, 0}, 0.6f * std::sin(t * 1.9f))));
            }
            return p;
        };
        const int slots[7] = {rig.spine, rig.arm[0].upper, rig.arm[0].fore, rig.arm[0].wrist, rig.arm[1].upper, rig.arm[1].fore, rig.arm[1].wrist};
        struct Outcome {
            double worst = 0;
            int slot = 0, over10 = 0;
            double at = 0;
            int torn = 0, resets = 0, slowed = 0, notOurs = 0;
            float leastFade = 1;
        };
        // `now`: this build; else the first build's way (solved at every write of the game's, from the arrays).
        auto replay = [&](bool current) {
            Outcome o;
            std::mt19937 rng(51);
            auto chance = [&](double p) { return std::uniform_real_distribution<double>(0, 1)(rng) < p; };
            std::vector<uint8_t> mem[kArrays] = {Bytes(ac.rest), Bytes(ac.model)};
            Ledger ledger;
            BodySolver solver;
            GamePose pose;
            Solution answer;
            Config c = defaults;
            float fade[2] = {};
            double t = 0;
            float yaw = 0;
            Player p;
            Quat seen[7];
            bool have = false;
            auto write = [&](Array a, int first, const uint8_t* bytes, int count) {
                std::memcpy(mem[static_cast<int>(a)].data() + first * kQs, bytes, count * kQs);
                return true;
            };
            auto look = [&](std::vector<uint8_t> read[kArrays]) {
                for (int a = 0; a < kArrays; ++a) {
                    read[a] = mem[a];
                    ledger.Look(static_cast<Array>(a), Hook::Pose, read[a].data(), static_cast<size_t>(rig.n));
                }
            };
            auto poseHook = [&] {
                std::vector<uint8_t> read[kArrays];
                look(read);
                std::vector<Kept> stale;
                if (current) {
                    if (answer.bones) ApplySolution(answer, Space::Both, read, &ledger, &stale, write);
                    return;
                }
                std::vector<Qs> base[kArrays];
                for (int a = 0; a < kArrays; ++a) {
                    for (int i = 0; i < rig.n; ++i) {
                        const uint8_t* kept = ledger.GameBytes(static_cast<Array>(a), i);
                        base[a].push_back(rv::body::LoadQs(kept ? kept : read[a].data() + i * kQs));
                    }
                }
                bool sane = true;
                for (int side = 0; side < 2; ++side)
                    for (int b : rig.armTree[side]) sane = sane && rv::body::PlausibleQs(base[1][b]);
                if (!sane) {
                    for (const Kept& k : ledger.All())
                        if (k.live) write(k.array, k.bone, k.game, 1);
                    ledger.Clear();
                    fade[0] = fade[1] = 0;
                    ++o.resets;
                    return;
                }
                std::vector<Qs> next = base[1];
                ModelAxes ax;
                AxesFromShoulders(next[rig.arm[0].upper].t, next[rig.arm[1].upper].t, &ax);
                for (int side = 0; side < 2; ++side) {
                    fade[side] = std::min(1.0f, fade[side] + 4.0f / (3 * kHz));
                    MapSettings map;
                    map.scale = 4.914f / 0.6f;
                    map.yawRad = yaw;
                    const HandGoal h = MapHand(p.ref, p.head, p.grip[side], base[1][rig.head].t, side, map);
                    ArmGoal g;
                    g.grip = h.grip;
                    g.haveHand = true;
                    g.fingers = h.fingers;
                    g.thumb = h.thumb;
                    g.pole = ElbowPole(ax, side, 0.5f, 0.8f, 0.35f);
                    g.weight = fade[side];
                    SolveArm(&next, rig.parents, rig.arm[side], g, c.limits);
                }
                const Plan plan = PlanWrites(base[1], &base[0], next, rig.parents, Space::Both);
                for (const BoneWrite& w : plan.writes) {
                    uint8_t* cur = mem[static_cast<int>(w.array)].data() + w.bone * kQs;
                    uint8_t ours[kQs];
                    std::memcpy(ours, cur, kQs);
                    StoreQs(ours, w.value);
                    ledger.Wrote(w.array, w.bone, ours, cur);
                    std::memcpy(cur, ours, kQs);
                }
                ledger.Batch(Array::Local);
                ledger.Batch(Array::Model);
            };
            for (int frame = 0; frame < kHz * kSeconds; ++frame) {
                t = frame / static_cast<double>(kHz);
                p = player(t);
                yaw = WrapPi(rig.frontYaw - front(t) * kRad);
                // The game's animation, in the arrays themselves: a first sample, a half-done array, the pose.
                const std::vector<Qs> local = animation(t), model = Composed(local, rig.parents);
                const std::vector<uint8_t> part[kArrays] = {Bytes(Weighted(local, 0.35f)), Bytes(Weighted(model, 0.35f))};
                const std::vector<uint8_t> done[kArrays] = {Bytes(local), Bytes(model)};
                for (int a = 0; a < kArrays; ++a) mem[a] = part[a];
                if (chance(0.3)) poseHook();
                const size_t cut = (rng() % static_cast<uint32_t>(rig.n)) * kQs;
                for (int a = 0; a < kArrays; ++a) std::memcpy(mem[a].data(), done[a].data(), cut);
                if (chance(0.3)) poseHook();
                for (int a = 0; a < kArrays; ++a) mem[a] = done[a];
                poseHook();
                // The frame is drawn from the arrays as they are now.
                const bool warm = t > 1.0;  // the first fade in is the player's own
                for (int k = 0; k < 7; ++k) {
                    const Quat q = InView(yaw, rv::body::LoadQs(mem[1].data() + slots[k] * kQs).q);
                    if (have && warm) {
                        const double deg = Deg(QAngle(seen[k], q));
                        o.over10 += deg > 10;
                        if (deg > o.worst) {
                            o.worst = deg;
                            o.slot = k;
                            o.at = t;
                        }
                    }
                    seen[k] = q;
                }
                have = true;
                if (!current) {
                    if (warm) o.leastFade = std::min({o.leastFade, fade[0], fade[1]});
                    continue;
                }
                if (warm && std::memcmp(mem[1].data() + rig.arm[0].hand * kQs, Bytes({answer.solved[rig.arm[0].hand]}).data(), kQs) != 0) ++o.notOurs;
                // The camera write: one look in twenty is torn, and once 15 in a row (a sixth of a second).
                std::vector<uint8_t> read[kArrays];
                look(read);
                if (chance(0.05) || (frame > 1000 && frame < 1015)) {
                    for (int a = 0; a < kArrays; ++a) std::memcpy(read[a].data() + cut, part[a].data() + cut, part[a].size() - cut);
                    if (cut > part[0].size() / 2)
                        for (int a = 0; a < kArrays; ++a) read[a] = part[a];
                    Ledger none;
                    GamePose got;
                    if (TakePose(rig, read[1], read[0], none, &pose, &got)) Check(false, "a torn look was taken for a pose");
                    ++o.torn;
                } else {
                    GamePose got;
                    got.at = t;
                    got.frame = static_cast<uint64_t>(frame);
                    if (TakePose(rig, read[1], read[0], ledger, &pose, &got)) pose = got;
                    else ++o.resets;
                }
                std::vector<Qs> posed;
                SolveReport r;
                const char* why = "";
                if (solver.Step(rig, c, In(p, &pose, t, yaw), &posed, &r)) {
                    if (!MakeSolution(rig, pose, posed, static_cast<uint64_t>(frame), 0, &answer, &why)) ++o.resets;
                    std::vector<Kept> stale;
                    look(read);
                    ApplySolution(answer, Space::Both, read, &ledger, &stale, write);
                }
                if (warm) {
                    o.leastFade = std::min({o.leastFade, r.arm[0].fade, r.arm[1].fade, r.torsoFade});
                    o.slowed += r.slowed;
                }
            }
            return o;
        };
        const Outcome old = replay(false), now = replay(true);
        std::printf("      (the first build in this replay: %.0f deg in one frame, %d turns over 10 deg, %d resets in %d s, the fade down to %.2f)\n",
                    old.worst, old.over10, old.resets, kSeconds, old.leastFade);
        std::printf("      (this build: %.1f deg in one frame (%s at %.1f s), %d torn looks, %d bones held back by the speed limit)\n", now.worst,
                    ac.names[slots[now.slot]].c_str(), now.at, now.torn, now.slowed);
        Check(old.worst > 25 && old.resets > 1000 && old.leastFade < 0.1f, "the replay does what run51 did: resets nearly every frame, the arms thrown about");
        CheckUnder(now.worst, 8, "this build in the same replay: the most any posed bone turns between two drawn frames, deg");
        Check(now.torn > 100 && now.resets == 0 && now.leastFade == 1, "torn looks are skipped: no fade moves, no answer is dropped");
        Check(now.notOurs == 0, "every drawn frame has the kept answer's bytes");
    }

    // ---- run81: standing on uneven ground, the arms went to the game's and back ----
    //
    // The game sets the feet down in the model array alone, and the hips with them (run78's probe: 0.65 m). 20 s of an AC that
    // stands so, 72 frames a second, a player who holds both hands still.
    {
        constexpr int kHz = 72, kSeconds = 20;
        constexpr float kDrop = 0.3f;
        // The real skeleton has 133 bones and more of them above the hips than this test's: legs and hips are under a tenth of it.
        AcRig full = MakeAc();
        for (int i = 0; i < 40; ++i) full.Add("Armour" + std::to_string(i), "Spine1", {0.1f * (i - 20), 8.0f, 0.5f});
        const BodyRig wide = MakeBodyRig(full.names, full.parents, full.rest);
        struct Outcome {
            int torn = 0, back = 0, let = 0;  // looks refused; how often the fade turned round; frames that are not all the player's
            float leastFade = 1, handMoved = 0, hipsOff = 0;
        };
        auto stand = [&](bool footing, bool slope, bool blend) {
            Outcome o;
            std::vector<uint8_t> mem[kArrays] = {Bytes(full.rest), Bytes(full.model)};
            Ledger ledger;
            BodySolver solver;
            GamePose pose;
            Solution answer;
            Player p;
            float last = 1;
            int way = 0;
            V3 hand{};
            bool have = false;
            auto write = [&](Array a, int first, const uint8_t* bytes, int count) {
                std::memcpy(mem[static_cast<int>(a)].data() + first * kQs, bytes, count * kQs);
                return true;
            };
            auto look = [&](std::vector<uint8_t> read[kArrays]) {
                for (int a = 0; a < kArrays; ++a) {
                    read[a] = mem[a];
                    ledger.Look(static_cast<Array>(a), Hook::Pose, read[a].data(), static_cast<size_t>(wide.n));
                }
            };
            for (int frame = 0; frame < kHz * kSeconds; ++frame) {
                const double t = frame / static_cast<double>(kHz);
                std::vector<Qs> local = full.rest;
                local[bone("Spine")].t.y += 0.05f * std::sin(static_cast<float>(t) * 2);  // it breathes
                std::vector<Qs> model = Composed(local, wide.parents);
                if (slope) {
                    for (int i = 0; i < wide.n; ++i)
                        if (i != bone("Master") && i != bone("Root")) model[i].t.y -= kDrop;  // the hips lower, and all they carry
                    for (const char* leg : {"L_Thigh", "L_Calf", "L_Foot", "R_Thigh", "R_Calf", "R_Foot"}) {
                        Qs& x = model[bone(leg)];
                        x.q = QNorm(QMul(x.q, AxisAngle({1, 0, 0}, (leg[2] == 'C' ? -24.0f : 12.0f) * kRad)));
                        x.t.y += leg[2] == 'F' ? kDrop : 0;
                    }
                }
                mem[0] = Bytes(blend && frame % 5 == 0 ? Weighted(local, 0.35f) : local);  // (a real torn look, one in five)
                mem[1] = Bytes(blend && frame % 5 == 0 ? Weighted(model, 0.35f) : model);
                std::vector<uint8_t> read[kArrays];
                std::vector<Kept> stale;
                look(read);
                if (answer.bones) ApplySolution(answer, Space::Both, read, &ledger, &stale, write);
                look(read);
                GamePose got;
                got.at = t;
                got.frame = static_cast<uint64_t>(frame);
                if (TakePose(wide, read[1], read[0], ledger, &pose, &got, footing)) {
                    pose = got;
                    if (frame > 0) o.hipsOff = std::max(o.hipsOff, Len(pose.model[bone("BD_Root")].t - model[bone("BD_Root")].t));
                } else {
                    ++o.torn;
                }
                std::vector<Qs> posed;
                SolveReport r;
                const char* why = "";
                if (solver.Step(wide, defaults, In(p, &pose, t, wide.frontYaw), &posed, &r)) {
                    if (MakeSolution(wide, pose, posed, static_cast<uint64_t>(frame), 0, &answer, &why)) {
                        look(read);
                        ApplySolution(answer, Space::Both, read, &ledger, &stale, write);
                    }
                } else {
                    answer = Solution{};  // the fade is out: the game's own arms
                }
                if (t < 2) continue;  // (the first fade in)
                const float fade = r.arm[0].fade;
                if (fade != last) {
                    const int now = fade > last ? 1 : -1;
                    o.back += now != way;
                    way = now;
                }
                last = fade;
                o.leastFade = std::min({o.leastFade, fade, r.arm[1].fade, r.torsoFade});
                o.let += fade < 0.98f;
                const V3 drawn = rv::body::LoadQs(mem[1].data() + wide.arm[1].hand * kQs).t;
                if (have) o.handMoved = std::max(o.handMoved, Len(drawn - hand));
                else hand = drawn;
                have = true;
            }
            return o;
        };
        const Outcome before = stand(false, true, false), after = stand(true, true, false), flat = stand(true, false, false), blends = stand(true, true, true);
        std::printf("      (20 s on uneven ground, before: %d looks refused, the fade turned round %d times down to %.2f, the hand up to %.2f m from its place; "
                    "now: %d, %d, %.2f, %.2f m; on flat ground %.2f m)\n",
                    before.torn, before.back, before.leastFade, before.handMoved, after.torn, after.back, after.leastFade, after.handMoved,
                    flat.handMoved);
        Check(before.back >= 10 && before.leastFade < 0.1f && before.handMoved > 1, "`footing off` does what run81 did: the arms go to the game's and back, over and over");
        Check(after.torn == 0 && after.back == 0 && after.leastFade == 1 && after.let == 0, "now: no look is refused, the arms stay the player's all the time");
        CheckUnder(after.handMoved, flat.handMoved + 0.01, "... a hand held still stands as still as on flat ground, m");
        CheckUnder(after.hipsOff, 1e-3, "... and the chest is carried by the hips as they are drawn, m off");
        Check(flat.torn == 0 && flat.back == 0 && flat.leastFade == 1, "on flat ground nothing changes");
        Check(blends.torn > 200 && blends.back == 0 && blends.leastFade == 1, "a look that is really torn is still refused there, and moves no fade");

        // On flat ground the two ways take the very same pose.
        GamePose a, b;
        const Ledger none;
        const std::vector<uint8_t> local = Bytes(full.rest), model = Bytes(full.model);
        Check(TakePose(wide, model, local, none, nullptr, &a, false) && TakePose(wide, model, local, none, nullptr, &b, true) && b.apart == 0 && b.hipsApart == 0 &&
                  Bytes(a.local) == Bytes(b.local) && Bytes(a.model) == Bytes(b.model),
              "two arrays that are one pose give the same pose either way, to the byte");
    }

    // ---- The new words ----
    {
        ConfigParse p = ParseConfig("arms on\n");
        Check(p.config.torso && p.config.torsoLimitDeg == 180 && p.config.torsoSmooth == 0.15f && p.config.torsoSlackDeg == 20 &&
                  p.config.jointSpeed == 900 && p.config.write && p.errors.empty(),
              "arms on alone: the chest follows, limit 100 deg, 900 deg/s");
        Check(p.config.footing && !ParseConfig("arms on\nfooting off\n").config.footing && ParseConfig("arms on\nfooting off\n").errors.empty(),
              "footing on by itself, `footing off` by the word");
        p = ParseConfig("arms on\nat none\ntorso off\ntorso_limit 60\ntorso_smooth 0.3\ntorso_slack 5\njoint_speed 0\nwrist_offset 10 -20 30\n");
        Check(!p.config.write && p.config.Writes() && !p.config.torso && p.config.torsoLimitDeg == 60 && p.config.torsoSmooth == 0.3f &&
                  p.config.torsoSlackDeg == 5 && p.config.jointSpeed == 0 && p.config.wristOffset[0] == 10 && p.config.wristOffset[1] == -20 &&
                  p.config.wristOffset[2] == 30 && p.errors.empty() && p.notes.find("only published") != std::string::npos,
              "every new word, and `at none`: solved, not written");
        p = ParseConfig("arms on\nupper game\n");
        Check(ParseConfig("arms on\n").config.upperStill && !p.config.upperStill && p.errors.empty() && !ParseConfig("arms on\nupper half\n").errors.empty(), "upper still by itself, `upper game` by the word");
        p = ParseConfig("arms on\ntorso_limit 200\nwrist_offset 1 2\njoint_speed -4\ntorso maybe\nat none\nat pose\n");
        Check(p.config.torso && p.config.torsoLimitDeg == 180 && p.config.wristOffset[0] == 0 && p.config.jointSpeed == 900 && p.config.write &&
                  p.config.at == Hook::Pose && p.errors.find("line 2") != std::string::npos && p.errors.find("line 3") != std::string::npos &&
                  p.errors.find("line 4") != std::string::npos && p.errors.find("line 5") != std::string::npos,
              "words that make no sense change nothing and are named");
        Check(p.notes.find("fingers off") != std::string::npos && p.notes.find("NOTE") == std::string::npos, "the note is whole (nothing cut off)");
        p = ParseConfig("arms on\n");
        Check(p.config.eyeCamera && p.config.freeReach && p.config.handPalm && !p.config.wristLimitSet, "arms on alone: the camera's eye, a free reach, the grip in the palm");
        p = ParseConfig("arms on\neye bone\nreach eased\nhand wrist\nshoulder_give 0.2\nchest_lean 0\nwrist_limit 90\n");
        Check(!p.config.eyeCamera && !p.config.freeReach && !p.config.handPalm && p.config.shoulderGive == 0.2f && p.config.chestLeanDeg == 0 &&
                  p.config.wristLimitSet && p.config.wristLimitDeg == 90 && p.errors.empty(),
              "... and each the old way by one word");
        p = ParseConfig("arms on\neye nose\nreach far\nhand foot\nshoulder_give 3\nchest_lean 90\nwrist_limit 300\n");
        Check(p.config.eyeCamera && p.config.freeReach && p.config.handPalm && p.config.shoulderGive == 0.45f && p.config.chestLeanDeg == 10 && !p.config.wristLimitSet &&
                  p.errors.find("line 2") != std::string::npos && p.errors.find("line 7") != std::string::npos,
              "words that make no sense change none of them");
        p = ParseConfig("arms on\nyaw_offset 180\n");
        Check(p.notes.find("behind the AC") != std::string::npos, "run51's yaw_offset 180 is called out");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
