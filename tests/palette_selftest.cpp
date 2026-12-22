// The AC's bones as drawn (src/body/PaletteMath.h, docs/BONE-PALETTE.md): the entry layouts, palettes found in a
// block of constants, the match standing still and the one while the AC moves (whatever the bind is), the bone
// order recovered, what must NOT match (identities, repeated matrices, props, another mech, the camera), the
// rewrite against the pose solved directly, the pose picked, the ledger and the switch file. Run:
//   build\bin\palette_selftest.exe
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "body/PaletteMath.h"
#include "body/VrikMath.h"

using namespace rv::palette;
using rv::stereo::Quat;
namespace camwrite = rv::camwrite;
namespace vrik = rv::vrik;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    uint32_t Next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 16);
    }
    float Range(float a, float b) { return a + (b - a) * (static_cast<float>(Next() & 0xFFFFFF) / 16777216.0f); }
    int Below(int n) { return static_cast<int>(Next() % static_cast<uint32_t>(n)); }
    V3 Dir() { return vrik::UnitOr({Range(-1, 1), Range(-1, 1), Range(-1, 1)}, V3{0, 1, 0}); }
};

Quat Turn(V3 axis, float deg) { return vrik::AxisAngle(axis, deg / kDeg); }
Xf Rigid(Quat q, V3 t) {
    Qs x;
    x.q = q;
    x.t = t;
    return rv::body::FromQs(x);
}

// ---- An AC of 64 bones: the names the code looks for, and helpers -------------------------------------------------

struct Rig {
    std::vector<std::string> names;
    std::vector<int16_t> parents;
    std::vector<Qs> rest;  // parent-relative
    std::vector<Xf> refInv;
    int Add(const char* name, int parent, V3 t, Quat q = {}) {
        Qs x;
        x.t = t;
        x.q = q;
        names.push_back(name);
        parents.push_back(static_cast<int16_t>(parent));
        rest.push_back(x);
        return static_cast<int>(names.size()) - 1;
    }
    int Find(const char* n) const { return vrik::FindBone(names, n); }
    int N() const { return static_cast<int>(names.size()); }
};

Rig MakeRig() {
    Rig r;
    Rng rng(7);
    const int root = r.Add("Master", -1, {});
    const int pelvis = r.Add("Pelvis", root, {0, 4.5f, 0});
    for (int side = 0; side < 2; ++side) {
        const float x = side ? -1.0f : 1.0f;
        const std::string p = side ? "R_" : "L_";
        const int thigh = r.Add((p + "Thigh").c_str(), pelvis, {x * 0.9f, -0.2f, 0}, Turn({0, 0, 1}, x * 170));
        const int calf = r.Add((p + "Calf").c_str(), thigh, {0, 2.0f, 0.1f}, Turn({1, 0, 0}, 25));
        r.Add((p + "Foot").c_str(), calf, {0, 2.1f, 0}, Turn({1, 0, 0}, -80));
    }
    const int spine = r.Add("Spine1", pelvis, {0, 2.6f, 0}, Turn({1, 0, 0}, 3));
    const int neck = r.Add("Neck", spine, {0, 2.2f, 0.1f}, Turn({1, 0, 0}, -8));
    const int head = r.Add("Head", neck, {0, 0.4f, 0}, Turn({1, 0, 0}, 5));
    r.Add("Head_Antenna", head, {0.2f, 0.5f, 0}, Turn({0, 0, 1}, 12));
    for (int side = 0; side < 2; ++side) {
        const float x = side ? -1.0f : 1.0f;
        const std::string p = side ? "R_" : "L_";
        const int clav = r.Add((p + "Clavicle").c_str(), spine, {x * 1.6f, 1.5f, 0.4f}, Turn({0, 1, 0}, side ? 180.0f : 0.0f));
        const int joint = r.Add((p + "ArmJoint").c_str(), clav, {0.01f, 0, 0});
        const int upper = r.Add((p + "UpperArm").c_str(), joint, {0.65f, 0, 0}, Turn({0, 0, 1}, -70));
        r.Add((p + "UpArmTwist").c_str(), upper, {0.8f, 0, 0}, Turn({1, 0, 0}, 20));
        const int fore = r.Add((p + "ForeArm").c_str(), upper, {2.594f, 0, 0}, Turn({0, 1, 0}, -40));
        r.Add((p + "Elbow").c_str(), fore, {0, 0.1f, 0}, Turn({0, 0, 1}, 45));
        const int wrist = r.Add((p + "Wrist").c_str(), fore, {2.32f, 0, 0}, Turn({1, 0, 0}, 30));
        const int hand = r.Add((p + "Hand").c_str(), wrist, {0.1f, 0, 0}, Turn({0, 1, 0}, 10));
        for (int f = 0; f < 5; ++f) {
            int at = hand;
            for (int j = 0; j < 3; ++j) {
                char name[24];
                if (j) std::snprintf(name, sizeof(name), "%sFinger%d%d", p.c_str(), f, j);
                else std::snprintf(name, sizeof(name), "%sFinger%d", p.c_str(), f);
                at = r.Add(name, at, {0.25f, 0.1f * (f - 2), 0}, Turn(rng.Dir(), rng.Range(5, 40)));
            }
        }
        r.Add((p + "Weapon_00").c_str(), hand, {0.57f, -0.2f, 0.17f}, Turn({0, 1, 0}, 90));
    }
    std::vector<Qs> model(r.rest.size());
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(r.rest, r.parents, i, &model[i]);
        r.refInv.push_back(Inverse(rv::body::FromQs(model[i])));
    }
    return r;
}

// A pose: every joint turned from its rest by up to `amount` degrees (the fingers only when `fingers`), at a place.
struct Posed {
    std::vector<Qs> model;
    std::shared_ptr<Pose> pose;
};
Posed MakePose(const Rig& r, uint64_t seed, float amount, V3 at, float yaw, bool fingers = true) {
    Rng rng(seed);
    std::vector<Qs> local = r.rest;
    for (int i = 0; i < r.N(); ++i) {
        const bool finger = r.names[i].find("Finger") != std::string::npos;
        const float deg = rng.Range(-amount, amount);
        const V3 axis = rng.Dir();
        if (finger && !fingers) continue;
        local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn(axis, deg)));
    }
    Posed p;
    p.model.resize(local.size());
    p.pose = std::make_shared<Pose>();
    p.pose->frame = seed;
    p.pose->n = r.N();
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(local, r.parents, i, &p.model[i]);
        p.pose->model[i] = rv::body::FromQs(p.model[i]);
    }
    p.pose->world = Rigid(Turn({0, 1, 0}, yaw), at);
    p.pose->hasCam = true;
    p.pose->cam = at + V3{3, 9, -4};
    return p;
}

// A part: the bones its palette follows, and its own bind for each.
struct PartOf {
    std::vector<int> bones;
    std::vector<Xf> ib;
};
std::vector<Xf> Entries(const PartOf& part, const Pose& p, Space space, const Xf& found = Xf{}) {
    std::vector<Xf> e;
    const Xf v = SpaceXf(space, p, found);
    for (size_t i = 0; i < part.bones.size(); ++i) e.push_back(Predict(part.ib[i], p.model[part.bones[i]], v));
    return e;
}
PartOf RestPart(const Rig& r, std::vector<int> bones) {
    PartOf p;
    p.bones = bones;
    for (int b : bones) p.ib.push_back(r.refInv[b]);
    return p;
}
PartOf OwnBind(const Rig&, std::vector<int> bones, uint64_t seed) {
    PartOf p;
    p.bones = bones;
    Rng rng(seed);
    for (size_t i = 0; i < bones.size(); ++i)
        p.ib.push_back(Rigid(Turn(rng.Dir(), rng.Range(10, 170)), {rng.Range(-3, 3), rng.Range(-3, 3), rng.Range(-3, 3)}));
    return p;
}
std::vector<int> ArmBonesOf(const Rig& r) {
    std::vector<int> b;
    for (int i = 0; i < r.N(); ++i)
        if (r.names[i].find("L_") == 0 && r.names[i].find("Thigh") == std::string::npos &&
            r.names[i].find("Calf") == std::string::npos && r.names[i].find("Foot") == std::string::npos)
            b.push_back(i);
    // Not in the skeleton's order: the palette has an order of its own.
    for (size_t i = 0; i + 3 < b.size(); i += 3) std::swap(b[i], b[i + 2]);
    return b;
}
std::vector<int> CoreBonesOf(const Rig& r) {
    return {r.Find("Spine1"), r.Find("L_Clavicle"), r.Find("Pelvis"), r.Find("R_Clavicle"), r.Find("Neck"), r.Find("L_UpperArm")};
}

void PutEntry(std::vector<float>* f, size_t byteOff, Layout l, const Xf& x) {
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Pack(x, l, m);
    std::memcpy(reinterpret_cast<uint8_t*>(f->data()) + byteOff, m, FloatsOf(l) * 4);
}

// ---- The tests ---------------------------------------------------------------------------------------------------------

void TestLayouts() {
    Rng rng(3);
    bool pack = true, inverse = true, mirrored = true, chain = true;
    for (int i = 0; i < 200; ++i) {
        const Xf x = Rigid(Turn(rng.Dir(), rng.Range(0, 180)), {rng.Range(-300, 300), rng.Range(-20, 40), rng.Range(-300, 300)});
        for (int l = 0; l < static_cast<int>(Layout::Count); ++l) {
            float m[16] = {9, 9, 9, 0, 9, 9, 9, 0, 9, 9, 9, 0, 0, 0, 0, 1};
            if (static_cast<Layout>(l) == Layout::Cols4) m[12] = m[13] = m[14] = 0;
            Pack(x, static_cast<Layout>(l), m);
            Xf y;
            pack &= LoadEntry(m, 16, static_cast<Layout>(l), &y) && Close(x, y, 1e-9f, 1e-4f);
        }
        inverse &= Close(Mul(x, Inverse(x)), Xf{}, 1e-6f, 1e-3f);
        Xf mir = x;
        mir.r0 = mir.r0 * -1.0f;
        mirrored &= RigidAxes(mir) && Close(Mul(Inverse(mir), mir), Xf{}, 1e-6f, 1e-3f) && AxesF2(mir, x) >= 3.9f;
        // The meaning of the order: a point through child, then parent.
        const Xf p = Rigid(Turn(rng.Dir(), 40), rng.Dir() * 5.0f);
        const V3 v = rng.Dir() * 2.0f;
        chain &= camwrite::Len(rv::body::Apply(Mul(x, p), v) - rv::body::Apply(p, rv::body::Apply(x, v))) < 1e-3f;
    }
    Check(pack, "each layout: packed, read back and recognised");
    Check(inverse, "the inverse of a transform");
    Check(mirrored, "a mirrored transform is rigid, and 4 away from a turn");
    Check(chain, "Mul(child, parent): first the child, then the parent");
    Check(std::fabs(DegOfF2(F2OfDeg(1.5f)) - 1.5f) < 0.02f && std::fabs(DegOfF2(F2OfDeg(90)) - 90) < 0.1f, "degrees and squared distance");
    // By hand: a column-vector float3x4 has T in its fourth column.
    const Xf x = Rigid(Turn({0, 1, 0}, 90), {1, 2, 3});
    float m[12];
    Pack(x, Layout::Cols3, m);
    Check(m[3] == 1 && m[7] == 2 && m[11] == 3 && Near(m[2], x.r2.x) && Near(m[8], x.r0.z), "a 3x4 of column vectors, by hand");
}

void TestTheory(const Rig& r) {
    // A vertex skinned through the palette lands where the bone carries it.
    const Posed p = MakePose(r, 11, 30, {120, 4, -60}, 35);
    const int fore = r.Find("L_ForeArm");
    const Xf v = SpaceXf(Space::WorldTurned, *p.pose, Xf{});
    const V3 inBone{0.4f, -0.2f, 0.1f};
    const V3 bind = rv::body::Apply(Inverse(r.refInv[fore]), inBone);
    const V3 drawn = rv::body::Apply(Predict(r.refInv[fore], p.pose->model[fore], v), bind);
    const V3 model = p.model[fore].t + vrik::Rot(p.model[fore].q, inBone);
    const V3 world = V3{120, 4, -60} + vrik::Rot(Turn({0, 1, 0}, 35), V3{-model.x, model.y, -model.z});
    Check(camwrite::Len(drawn - world) < 1e-3f, "a vertex through its entry: the bone, half a turn, the AC's place");
}

void TestRuns(const Rig& r) {
    const Posed p = MakePose(r, 12, 30, {50, 3, 80}, 120);
    const PartOf arm = RestPart(r, ArmBonesOf(r));
    const std::vector<Xf> e = Entries(arm, *p.pose, Space::WorldTurned);
    struct Case {
        Layout l;
        uint32_t stride;
        const char* what;
    };
    for (const Case& c : {Case{Layout::Cols3, 0x30, "3x4 column vectors, every 0x30"}, Case{Layout::Cols3, 0x40, "3x4 column vectors, every 0x40"},
                          Case{Layout::Cols4, 0x40, "4x4 column vectors"}, Case{Layout::Rows4, 0x40, "4x4 row vectors"},
                          Case{Layout::Rows3, 0x30, "4x3 packed row vectors"}}) {
        std::vector<float> f(4096);
        Rng rng(5);
        for (float& v : f) v = rng.Range(-40, 40);
        const size_t off = 0x90;
        for (size_t i = 0; i < e.size(); ++i) {
            if (c.stride == 0x40 && c.l == Layout::Cols3) {  // something else after each
                float other[4] = {0.5f, 2, 3, 4};
                std::memcpy(reinterpret_cast<uint8_t*>(f.data()) + off + i * 0x40 + 0x30, other, 16);
            }
            PutEntry(&f, off + i * c.stride, c.l, e[i]);
        }
        std::vector<Run> runs;
        FindRuns(f.data(), f.size(), 3, 8, &runs);
        std::vector<Xf> got;
        if (!runs.empty()) LoadRun(f.data(), f.size(), runs[0], &got);
        bool same = got.size() == e.size();
        for (size_t i = 0; same && i < e.size(); ++i) same = Close(got[i], e[i], 1e-7f, 1e-3f);
        Check(runs.size() == 1 && runs[0].off == off && runs[0].layout == c.l && runs[0].stride == c.stride && same, c.what);
    }
    std::vector<float> noise(65536);
    Rng rng(99);
    for (float& v : noise) v = rng.Range(-1, 1);
    std::vector<Run> runs;
    FindRuns(noise.data(), noise.size(), 1, 100, &runs);
    Check(runs.empty(), "noise has no rigid matrix");
}

void TestStatic(const Rig& r) {
    const Posed p = MakePose(r, 21, 25, {-232, 6, -64}, 77);
    const Xf none;
    const PartOf arm = RestPart(r, ArmBonesOf(r));
    bool spaces = true, order = true, others = true;
    for (int s = 0; s < kSpaces; ++s) {
        const Space space = static_cast<Space>(s);
        if (space == Space::Found) continue;
        const std::vector<Xf> e = Entries(arm, *p.pose, space);
        const StaticMatch m = MatchStaticAny(e, *p.pose, r.refInv.data(), none, false);
        const int n = static_cast<int>(e.size());
        spaces &= m.space == space && m.Exact(n) && m.matched == n;
        for (size_t i = 0; i < arm.bones.size(); ++i) order &= m.bone[i] == arm.bones[i] && m.set[i].Has(arm.bones[i]);
        for (int o = 0; o < kSpaces; ++o) {
            if (o == s || static_cast<Space>(o) == Space::Found) continue;
            // Two spaces that differ by the camera's place only turn alike: their places tell.
            others &= !MatchStatic(e, *p.pose, r.refInv.data(), static_cast<Space>(o), none).Exact(n);
        }
    }
    Check(spaces, "standing still, the rest pose for the bind: each space is recognised");
    Check(order, "... and every entry's bone, in the palette's own order");
    Check(others, "... and no other space fits");

    // A part modelled away from the assembled rest pose, not turned: the turns fit, the places do not.
    PartOf away = arm;
    for (Xf& ib : away.ib) ib = Mul(Rigid({}, {-1.7f, -8.8f, -0.4f}), ib);
    const std::vector<Xf> e = Entries(away, *p.pose, Space::WorldTurned);
    const StaticMatch m = MatchStaticAny(e, *p.pose, r.refInv.data(), none, false);
    Check(m.space == Space::WorldTurned && m.Turns(static_cast<int>(e.size())) && !m.Exact(static_cast<int>(e.size())),
          "a part modelled elsewhere: its turns fit, its places do not");
    const Learned l = LearnStatic(e, Run{0, Layout::Cols3, 0x30, static_cast<int>(e.size())}, m, *p.pose, r.refInv.data(), none);
    Check(std::fabs(l.bindMetres - camwrite::Len(V3{-1.7f, -8.8f, -0.4f})) < 0.05f && l.bindDeg < 0.2f,
          "... and how far its bind lies from the rest pose is measured");

    // What must not match.
    auto quietly = [&](const std::vector<Xf>& x) {
        const StaticMatch q = MatchStaticAny(x, *p.pose, r.refInv.data(), none, false);
        return !q.Turns(static_cast<int>(x.size())) && !q.Exact(static_cast<int>(x.size()));
    };
    Check(quietly(std::vector<Xf>(40, Xf{})), "40 identities: not a palette");
    Check(quietly(std::vector<Xf>(40, Entries(arm, *p.pose, Space::WorldTurned)[3])), "one bone's matrix 40 times: not a palette");
    std::vector<Xf> two;
    for (int i = 0; i < 40; ++i) two.push_back(Entries(arm, *p.pose, Space::WorldTurned)[i % 3]);
    Check(quietly(two), "three bones' matrices over and over: not a palette");
    std::vector<Xf> props;
    Rng rng(4);
    for (int i = 0; i < 60; ++i) props.push_back(Rigid(Turn({0, 1, 0}, rng.Range(0, 360)), {rng.Range(-240, -220), 0, rng.Range(-70, -50)}));
    Check(quietly(props), "60 props around the AC: not a palette");
    const Posed enemy = MakePose(r, 22, 25, {-200, 6, -40}, -20);
    Check(quietly(Entries(arm, *enemy.pose, Space::WorldTurned)), "another mech with the same skeleton: not the AC's palette");

    // A space nobody thought of: the AC tilted against its module.
    const Xf turn = Rigid(Turn(rng.Dir(), 63), {});
    const std::vector<Xf> odd = Entries(arm, *p.pose, Space::Found, turn);
    Xf found;
    Check(quietly(odd), "the model turned some other way: none of the known spaces");
    const int votes = RecoverSpace(odd, *p.pose, r.refInv.data(), &found);
    Check(votes >= 10 && AxesF2(found, turn) < F2OfDeg(1.0f), "... and the turn is recovered from the entries' votes");
    const StaticMatch f = MatchStatic(odd, *p.pose, r.refInv.data(), Space::Found, found);
    Check(f.Exact(static_cast<int>(odd.size())), "... after which the run fits exactly");
    Xf no;
    Check(RecoverSpace(props, *p.pose, r.refInv.data(), &no) * 10 < 24 * 8, "props vote for nothing");
}

struct Followed {
    Track::Verdict verdict = Track::Verdict::Watching;
    Space space = Space::Count;
    Learned learned;
    Track track;
    int looks = 0;
};
// Plays `frames` through a track as the running module does: the space first, then every entry.
template <class F>
Followed Follow(const Rig& r, const std::vector<Posed>& frames, F&& entriesOf, int lag = 0, bool slow = true) {
    Followed out;
    const Xf none;
    size_t start = static_cast<size_t>(lag);
    out.track.Start(entriesOf(start - lag), frames[start - lag].pose, Space::Count);
    (void)slow;
    for (size_t i = start + 1; i < frames.size(); ++i) {
        std::shared_ptr<const Pose> poses[3];
        int n = 0;
        for (size_t k = 0; k < 3 && k <= i; ++k) poses[n++] = frames[i - k].pose;
        const std::vector<Xf> e = entriesOf(i - lag);
        out.track.Look(e, poses, n, none, false);
        ++out.looks;
        Space s = Space::Count;
        const Track::Verdict v = out.track.Judge(&s);
        if (v == Track::Verdict::Space) {
            out.space = s;
            out.track.Start(e, frames[i - lag].pose, s);
            continue;
        }
        out.verdict = v;
        if (v == Track::Verdict::No) return out;
    }
    if (out.verdict == Track::Verdict::Ac)
        out.learned = LearnMoving(out.track, Run{0, Layout::Cols3, 0x30, out.track.Entries()}, r.refInv.data(), none);
    return out;
}

std::vector<Posed> Walk(const Rig& r, int n, uint64_t seed, V3 from, bool fingers) {
    std::vector<Posed> f;
    for (int i = 0; i < n; ++i)
        f.push_back(MakePose(r, seed + i, 14, from + V3{0.6f * i, 0.02f * i, 0.3f * i}, 20.0f + 6.0f * i, fingers));
    return f;
}

void TestMoving(const Rig& r) {
    const std::vector<Posed> walk = Walk(r, 30, 100, {-232, 6, -64}, true);
    const PartOf arm = OwnBind(r, ArmBonesOf(r), 31);
    bool spaces = true, order = true, binds = true;
    for (Space s : {Space::World, Space::WorldTurned, Space::WorldMirrorX, Space::WorldMirrorZ, Space::Model, Space::CamTurned}) {
        const Followed f = Follow(r, walk, [&](size_t i) { return Entries(arm, *walk[i].pose, s); });
        spaces &= f.verdict == Track::Verdict::Ac && f.space == s;
        if (f.verdict != Track::Verdict::Ac) continue;
        for (size_t i = 0; i < arm.bones.size(); ++i) {
            order &= f.learned.bone[i] == arm.bones[i] && f.learned.how[i] == How::Sure;
            binds &= Close(f.learned.ib[i], arm.ib[i], 1e-4f, 0.01f);
        }
    }
    Check(spaces, "moving, a bind of the part's own (nothing fits standing still): the space is found");
    Check(order, "... and every entry's bone");
    Check(binds, "... and every inverse bind");

    const Followed late = Follow(r, walk, [&](size_t i) { return Entries(arm, *walk[i].pose, Space::WorldTurned); }, 1);
    bool lateOrder = late.verdict == Track::Verdict::Ac;
    for (size_t i = 0; lateOrder && i < arm.bones.size(); ++i) lateOrder = late.learned.bone[i] == arm.bones[i];
    Check(lateOrder, "a palette made from the pose before the newest: the same");

    // Fingers that never move against the hand: any of them will do, and all of them are kept.
    const std::vector<Posed> stiff = Walk(r, 30, 300, {10, 6, 5}, false);
    const Followed s = Follow(r, stiff, [&](size_t i) { return Entries(arm, *stiff[i].pose, Space::WorldTurned); });
    bool kept = s.verdict == Track::Verdict::Ac;
    int tied = 0;
    for (size_t i = 0; kept && i < arm.bones.size(); ++i) {
        kept = s.learned.set[i].Has(arm.bones[i]);
        tied += s.learned.set[i].Count() > 1;
    }
    Check(kept && tied >= 15, "fingers stiff in the hand: each entry keeps the set of bones that moved as one");

    // What must be refused while the AC moves.
    const Followed prop = Follow(r, walk, [&](size_t) { return Entries(arm, *walk[4].pose, Space::WorldTurned); });
    Check(prop.verdict == Track::Verdict::No, "matrices that stay while the AC moves: refused");
    const std::vector<Posed> other = Walk(r, 30, 900, {-225, 6, -60}, true);
    const Followed enemy = Follow(r, walk, [&](size_t i) { return Entries(arm, *other[i].pose, Space::WorldTurned); });
    Check(enemy.verdict == Track::Verdict::No, "another mech walking beside the AC: refused");
    const Followed ids = Follow(r, walk, [&](size_t) { return std::vector<Xf>(20, Xf{}); });
    Check(ids.verdict == Track::Verdict::No, "identities: refused");

    // Standing still proves nothing.
    std::vector<Posed> still(20, walk[0]);
    const Followed idle = Follow(r, still, [&](size_t) { return Entries(arm, *walk[0].pose, Space::WorldTurned); });
    Check(idle.verdict == Track::Verdict::Watching && idle.track.Looks() == 0, "the AC standing still: no look counts");
    // Walking with stiff joints: the AC's, but not which way the model is turned.
    std::vector<Posed> glide;
    for (int i = 0; i < 25; ++i) {
        Posed g = MakePose(r, 100, 14, V3{0.8f * i, 6, 0}, 10.0f * i);
        glide.push_back(g);
    }
    const Followed g = Follow(r, glide, [&](size_t i) { return Entries(arm, *glide[i].pose, Space::WorldTurned); });
    Check(g.verdict == Track::Verdict::Watching && g.track.Followers(Space::WorldTurned) == g.track.Watched(),
          "gliding with stiff joints: followed, but the space stays open");

    // What a hand holds: rigid with the weapon bone, one piece of it spinning.
    PartOf gun = OwnBind(r, std::vector<int>(6, r.Find("L_Weapon_00")), 77);
    const Followed w = Follow(r, walk, [&](size_t i) {
        std::vector<Xf> e = Entries(gun, *walk[i].pose, Space::WorldTurned);
        const Xf spin = Rigid(Turn({0, 0, 1}, 47.0f * static_cast<float>(i)), {});
        e[4] = Mul(Mul(gun.ib[4], spin), Mul(walk[i].pose->model[gun.bones[4]], SpaceXf(Space::WorldTurned, *walk[i].pose, Xf{})));
        return e;
    });
    bool held = w.verdict == Track::Verdict::Ac;
    const BoneGroups groups = GroupBones(r.names, r.parents);
    for (int i = 0; held && i < 6; ++i) held = groups.hand[w.learned.bone[i]] == 1 && (i == 4 ? w.learned.how[i] == How::Loose : w.learned.how[i] == How::Sure);
    Check(held && std::strcmp(NamePart(w.learned, groups).name, "a hand or what it holds") == 0,
          "a weapon: on the hand, its spinning barrel carried along");
}

Moves RaiseRight(const Rig& r, const Posed& p, std::vector<Qs>* solved) {
    *solved = p.model;
    vrik::TurnSubtree(solved, r.parents, r.Find("R_UpperArm"), Turn({0, 0, 1}, 60), true);
    Moves m;
    MakeMoves(p.model.data(), solved->data(), r.N(), &m);
    return m;
}

void TestRewrite(const Rig& r) {
    const std::vector<Posed> walk = Walk(r, 30, 100, {-232, 6, -64}, true);
    std::vector<int> all;
    for (int i = 0; i < r.N(); ++i) all.push_back(i);
    const PartOf body = OwnBind(r, all, 5);
    const Followed f = Follow(r, walk, [&](size_t i) { return Entries(body, *walk[i].pose, Space::WorldTurned); });
    Check(f.verdict == Track::Verdict::Ac, "a palette of every bone is learned");
    if (f.verdict != Track::Verdict::Ac) return;
    const Learned& l = f.learned;
    Check(l.nTests == 4, "four entries say where the AC is");

    // The drawn frame: a pose of the walk, the AC a little further than the module said (interpolated).
    const Posed& at = walk[20];
    std::vector<Qs> solved;
    const Moves m = RaiseRight(r, at, &solved);
    Pose drawn = *at.pose;
    drawn.world.t = drawn.world.t + V3{0.31f, 0.05f, -0.22f};
    const std::vector<Xf> e = Entries(body, drawn, Space::WorldTurned);
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = e[l.tests[k]];
    Fit fits[4];
    for (int k = 0; k < 4; ++k) fits[k] = FitSpace(l, test, *walk[22 - k].pose, Xf{});
    const int k = PickPose(fits, 4);
    Check(k == 2, "the pose the palette was made from is picked out of four");
    Check(k == 2 && fits[k].metres < 0.02f && std::fabs(fits[k].offV - camwrite::Len(V3{0.31f, 0.05f, -0.22f})) < 0.02f,
          "... with the AC's own place in that frame");
    if (k != 2) return;
    bool same = true, right = true, untouched = true, alike = true;
    const Xf v = SpaceXf(Space::WorldTurned, drawn, Xf{});
    const int under = r.Find("R_UpperArm");
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        const bool moves = Under(r.parents, i, under);
        right &= (m.on[b] != 0) == moves;
        alike &= SameMove(l.set[i], b, m);
        const Xf out = m.on[b] ? MoveEntry(e[i], fits[k].v, m.d[b]) : e[i];
        const Xf want = Predict(body.ib[i], rv::body::FromQs(solved[i]), v);
        same &= Close(out, want, 1e-4f, 0.02f);
        if (!moves) untouched &= std::memcmp(&out, &e[i], sizeof(Xf)) == 0;
    }
    Check(right, "the right arm's bones move, no other");
    Check(same, "every entry rewritten is the one the raised pose would have given");
    Check(untouched, "the other entries stay bit for bit");
    Check(alike, "no entry is torn between two bones that move differently");

    // Written on top of itself it would turn twice; from the game's bytes it does not.
    const int hand = r.Find("R_Hand");
    const Xf once = MoveEntry(e[hand], fits[k].v, m.d[hand]), twice = MoveEntry(once, fits[k].v, m.d[hand]);
    Check(!Close(once, twice, F2OfDeg(20), 0.5f), "twice is not once (why the ledger keeps the game's bytes)");

    // A palette none of the poses made: nothing is written.
    const Posed strange = MakePose(r, 5000, 40, {-200, 6, -64}, 10);
    const std::vector<Xf> bad = Entries(body, *strange.pose, Space::WorldTurned);
    for (int t = 0; t < l.nTests; ++t) test[t] = bad[l.tests[t]];
    for (int q = 0; q < 4; ++q) fits[q] = FitSpace(l, test, *walk[22 - q].pose, Xf{});
    Check(PickPose(fits, 4) == -1, "a palette of another pose or mech: no pose fits, nothing is written");

    // Standing still: every pose fits, the newest is taken.
    for (int t = 0; t < l.nTests; ++t) test[t] = Entries(body, *at.pose, Space::WorldTurned)[l.tests[t]];
    for (int q = 0; q < 4; ++q) fits[q] = FitSpace(l, test, *at.pose, Xf{});
    Check(PickPose(fits, 4) == 0, "standing still: the newest pose");

    // The head: onto the neck, no area.
    const Xf c = CollapseEntry(fits[0].v, at.model[r.Find("Neck")].t);
    const V3 neck = rv::body::Apply(SpaceXf(Space::WorldTurned, *at.pose, Xf{}), at.model[r.Find("Neck")].t);
    Check(camwrite::Len(rv::body::Apply(c, {1, 2, 3}) - neck) < 0.02f && camwrite::Len(rv::body::Apply(c, {-4, 0, 9}) - neck) < 0.02f &&
              Writable(c),
          "a hidden head: every vertex on the neck");
    Xf broken = c;
    broken.t.x = NAN;
    Check(!Writable(broken), "a value that is not a number is never written");
    std::vector<Qs> nan = at.model;
    nan[hand].q.x = NAN;
    Moves none;
    MakeMoves(at.model.data(), nan.data(), r.N(), &none);
    Check(!none.ok, "a broken solve gives no moves");
}

void TestParts(const Rig& r) {
    const BoneGroups g = GroupBones(r.names, r.parents);
    Check(g.arm[r.Find("L_UpArmTwist")] == 1 && g.arm[r.Find("R_Finger42")] == 2 && !g.arm[r.Find("L_ArmJoint")] &&
              g.hand[r.Find("R_Weapon_00")] == 2 && g.head[r.Find("Head_Antenna")] && !g.head[r.Find("Spine1")] && g.leg[r.Find("R_Foot")] &&
              g.neck == r.Find("Neck"),
          "the bones' groups");
    auto partOf = [&](std::vector<int> bones, uint64_t also) {
        Learned l;
        l.count = static_cast<int>(bones.size());
        for (int b : bones) {
            l.bone.push_back(static_cast<int16_t>(b));
            BoneSet s;
            s.Add(b);
            if (also) s.Add(static_cast<int>(also));
            l.set.push_back(s);
        }
        l.how.assign(bones.size(), How::Sure);
        return NamePart(l, g);
    };
    const std::vector<int> head = {r.Find("Neck"), r.Find("Head"), r.Find("Head_Antenna")};
    Check(partOf(head, 0).Head(), "a palette of head bones only is the head's");
    Check(!partOf(head, static_cast<uint64_t>(r.Find("Spine1"))).Head(), "... not while the chest fits it as well");
    Check(std::strcmp(partOf(CoreBonesOf(r), 0).name, "the core") == 0, "the core");
    Check(std::strcmp(partOf(ArmBonesOf(r), 0).name, "an arm") == 0, "an arm");
}

void TestNear(const Rig& r) {
    const Posed p = MakePose(r, 41, 20, {-232, 6, -64}, 10);
    Check(NearAc(Entries(OwnBind(r, ArmBonesOf(r), 3), *p.pose, Space::WorldTurned), *p.pose), "the AC's own palette is near the AC");
    const Posed far = MakePose(r, 41, 20, {-180, 6, -64}, 10);
    Check(!NearAc(Entries(RestPart(r, ArmBonesOf(r)), *far.pose, Space::WorldTurned), *p.pose), "a mech 50 m away is not");
    Pose q = *p.pose;
    q.speed = 0.1f;
    Check(Quiet(q), "still");
    q.speed = 3;
    Check(!Quiet(q) && Slow(q), "walking");
    q.speed = 40;
    Check(!Slow(q), "boosting: no look");
}

void TestLedger() {
    Ledger l;
    const float game[12] = {1, 2, 3}, ours[12] = {4, 5, 6};
    Written* w = l.Take(0x1000, 10, 3, 12);
    Ledger::Add(w, 7, game, ours);
    Ledger::Add(w, 9, ours, game);
    w = l.Find(0x1000);
    Check(w && w->present == 10 && w->palette == 3 && Ledger::Index(*w, 9) == 1 && Ledger::Index(*w, 8) == -1 && w->game[0] == 1 &&
              w->ours[12] == 1,
          "the ledger keeps the game's bytes and ours");
    l.Take(0x2000, 14, 3, 12);
    l.Take(0x1000, 15, 3, 12);
    Check(l.Size() == 2 && l.Find(0x1000)->entry.empty(), "taken again: emptied");
    l.Age(20, 5);
    Check(l.Size() == 1 && !l.Find(0x2000) && l.Find(0x1000), "what is old is forgotten");
    l.Take(0x3000, 21, 1, 16);
    l.Drop(0x1000);
    Check(l.Size() == 1 && l.Find(0x3000) && !l.Find(0x1000), "and a record is used again");
}

void TestConfig() {
    ConfigParse p = ParseConfig("");
    Check(!p.config.Any() && p.errors.empty(), "an empty file: off");
    p = ParseConfig("learn");
    Check(p.config.learn && !p.config.Writes() && p.config.Any(), "learn: read-only");
    p = ParseConfig("arms test\nhide head   # the view only\r\n");
    Check(p.config.arms && p.config.test && p.config.hide && !p.config.hideDraws && p.config.Writes() && p.errors.empty(), "arms test, hide head");
    p = ParseConfig("ARMS\nhide head draws");
    Check(p.config.arms && !p.config.test && p.config.hideDraws, "arms from the VRIK body; hide head draws");
    p = ParseConfig("arms off hide head shadows sweep list");
    Check(!p.config.arms && p.config.hideShadows && p.config.sweep && p.config.list, "arms off, hide head shadows, sweep, list");
    p = ParseConfig("hide arms\nbones");
    Check(!p.config.hide && p.errors.find("'bones'") != std::string::npos, "what is not a word is said");
}

}  // namespace

int main() {
    const Rig r = MakeRig();
    std::printf("the rig: %d bones\n", r.N());
    TestLayouts();
    TestTheory(r);
    TestRuns(r);
    TestStatic(r);
    TestMoving(r);
    TestRewrite(r);
    TestParts(r);
    TestNear(r);
    TestLedger();
    TestConfig();
    std::printf("palette_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
