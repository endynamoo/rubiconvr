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

#include "palette_rig.h"

using namespace palettetest;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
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
    const Learned l = LearnStatic(e, Run{0, Layout::Cols3, 0x30, static_cast<int>(e.size())}, m, *p.pose, r.refInv.data(), none, r.parents,
                                  LineToRoot(r.names, r.parents));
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
        out.learned = LearnMoving(out.track, Run{0, Layout::Cols3, 0x30, out.track.Entries()}, r.refInv.data(), none, r.parents,
                                      LineToRoot(r.names, r.parents));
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
    bool same = true, right = true, untouched = true;
    const Xf v = SpaceXf(Space::WorldTurned, drawn, Xf{});
    const int under = r.Find("R_UpperArm");
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        const bool moves = Under(r.parents, i, under);
        right &= (m.on[b] != 0) == moves;
        const Xf out = m.on[b] ? MoveEntry(e[i], fits[k].v, m.d[b]) : e[i];
        const Xf want = Predict(body.ib[i], rv::body::FromQs(solved[i]), v);
        same &= Close(out, want, 1e-4f, 0.02f);
        if (!moves) untouched &= std::memcmp(&out, &e[i], sizeof(Xf)) == 0;
    }
    Check(right, "the right arm's bones move, no other");
    Check(same, "every entry rewritten is the one the raised pose would have given");
    Check(untouched, "the other entries stay bit for bit");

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

    // Another draw of the same part is recognised by its entries; another part, or another mech, is not.
    Check(SamePalette(l, Entries(body, *at.pose, Space::WorldTurned), *at.pose, Xf{}), "the same palette met at another draw: recognised");
    Check(!SamePalette(l, bad, *at.pose, Xf{}) && !SamePalette(l, Entries(OwnBind(r, all, 6), *at.pose, Space::WorldTurned), *at.pose, Xf{}),
          "... another mech's, or a part with other binds: not");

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

// The VRIK body's answer, solved from another frame's pose, in a palette drawn from this one's.
void TestAnswer(const Rig& r) {
    const std::vector<Posed> walk = Walk(r, 30, 100, {-232, 6, -64}, true);
    std::vector<int> all;
    for (int i = 0; i < r.N(); ++i) all.push_back(i);
    const PartOf body = OwnBind(r, all, 5);
    const Followed f = Follow(r, walk, [&](size_t i) { return Entries(body, *walk[i].pose, Space::WorldTurned); });
    if (f.verdict != Track::Verdict::Ac) return Check(false, "the answer's palette is learned");
    const Learned& l = f.learned;
    const int upper = r.Find("L_UpperArm");
    std::vector<Qs> solved = walk[17].model;
    vrik::TurnSubtree(&solved, r.parents, upper, Turn({1, 0, 0}, -50), true);
    std::vector<uint8_t> moved(static_cast<size_t>(r.N()), 0);
    for (int b : vrik::Subtree(r.parents, upper)) moved[b] = 1;

    const Posed& at = walk[20];
    const std::vector<Xf> e = Entries(body, *at.pose, Space::WorldTurned);
    const Xf v = SpaceXf(Space::WorldTurned, *at.pose, Xf{});
    Moves m;
    MovesTo(*at.pose, solved.data(), moved.data(), r.N(), &m);
    bool on = m.ok, placed = true, turned = true;
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        on &= (m.on[b] != 0) == (moved[b] != 0);
        if (!m.on[b]) continue;
        const Xf want = Predict(body.ib[i], rv::body::FromQs(solved[i]), v);
        placed &= Close(PlaceEntry(l.ib[i], m.to[b], v), want, F2OfDeg(1.0f), 0.05f);
        turned &= Close(MoveEntry(e[i], v, m.d[b]), want, 1e-4f, 0.02f);
    }
    Check(on, "an answer moves the bones it says, no other");
    Check(placed, "an arm goes where the answer has it, whatever pose that was solved from (placed)");
    Check(turned, "... and by the change from the drawn frame's own pose, the same");

    // No snapshot is the drawn frame's: the nearest one serves, by the entry nearest the root.
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = e[l.tests[k]];
    Pose off = *at.pose;
    for (int b = 0; b < r.N(); ++b) {  // every bone some degrees and a hand's breadth away
        const Xf shake = Rigid(Turn({0, 1, 0}, b % 2 ? 4.0f : -4.0f), {0.05f, b % 3 ? 0.1f : -0.1f, 0});
        off.model[b] = Mul(shake, off.model[b]);
    }
    Fit fits[2] = {FitSpace(l, test, off, Xf{}), Fit{}};
    Check(!fits[0].ok && fits[0].rough && PickPose(fits, 2) == 0, "a pose a frame or two off is taken when none fits (no flicker)");
    fits[1] = FitSpace(l, test, *at.pose, Xf{});
    Check(fits[1].Exact() && PickPose(fits, 2) == 1, "... and never when one fits");
    const Posed strange = MakePose(r, 5000, 40, {-215, 6, -64}, 10);
    fits[0] = FitSpace(l, test, *strange.pose, Xf{});
    Check(!fits[0].ok && !fits[0].rough, "another AC with the same part is not taken for it");
    const int anchor = AnchorEntry(l, r.parents);
    Check(anchor >= 0 && r.parents[l.bone[anchor]] < 1, "the entry nearest the root says where the AC is");
}

// What run62 showed: helpers that move with their neighbours for as long as one looks, an AC at 40 to 229 m/s, weapons on
// one bone, and other buffers where a palette was.
void TestSortie(const Rig& ac) {
    const std::vector<uint8_t> line = LineToRoot(ac.names, ac.parents);
    // The hand's twist helper turns with the wrist, always; nothing else tells the two apart.
    std::vector<Posed> walk;
    for (int i = 0; i < 30; ++i) {
        std::vector<Qs> local = ac.rest;
        Rng axes(5);
        for (int b = 0; b < ac.N(); ++b) {
            const V3 axis = axes.Dir();
            const bool still = b < 2 || ac.names[b] == "Root" || ac.names[b].starts_with("Offset_") || ac.names[b].starts_with("Root_") ||
                               ac.names[b].starts_with("L_Finger") || ac.names[b].ends_with("HandTwist") || ac.names[b].ends_with("Elbow") || ac.names[b].ends_with("Weapon_00");
            if (!still) local[b].q = vrik::QNorm(vrik::QMul(local[b].q, Turn(axis, 14.0f * std::sin(0.35f * static_cast<float>(i) + axes.Range(0, 6)))));
        }
        for (const char* side : {"L_", "R_"})
            local[ac.Find((std::string(side) + "HandTwist").c_str())].q = local[ac.Find((std::string(side) + "Wrist").c_str())].q;
        Posed p;
        p.model.resize(local.size());
        p.pose = std::make_shared<Pose>();
        p.pose->n = ac.N();
        for (int b = 0; b < ac.N(); ++b) {
            vrik::ModelFromLocal(local, ac.parents, b, &p.model[b]);
            p.pose->model[b] = rv::body::FromQs(p.model[b]);
        }
        p.pose->world = Rigid(Turn({0, 1, 0}, 3.0f * static_cast<float>(i)), V3{0.03f * static_cast<float>(i), 0, 5});
        walk.push_back(p);
    }
    PartOf arm;
    for (const char* n : {"Master", "Root", "Spine1", "L_UpperArm", "L_ForeArm", "L_Wrist", "Root_L_Hand", "L_Hand", "L_Finger1", "R_UpperArm", "R_ForeArm", "R_Wrist",
                          "R_Hand", "R_Finger1"}) {
        arm.bones.push_back(ac.Find(n));
        arm.ib.push_back(Mul(Rigid({}, {0.35f, 0.25f, 0.1f}), ac.refInv[arm.bones.back()]));
    }
    const Followed f = Follow(ac, walk, [&](size_t i) { return Entries(arm, *walk[i].pose, Space::World); });
    Check(f.verdict == Track::Verdict::Ac, "the AC's own arms (133 bones, helpers that always move alike) are learned");
    if (f.verdict != Track::Verdict::Ac) return;
    const Learned& l = f.learned;
    // The player's arm: turned at the shoulder, the elbow and the wrist. Is every entry where its true bone goes?
    std::vector<Qs> solved = walk[17].model;
    for (const char* n : {"L_UpperArm", "L_ForeArm", "L_Wrist", "R_ForeArm", "R_Wrist"})
        vrik::TurnSubtree(&solved, ac.parents, ac.Find(n), Turn({0.6f, 0.8f, 0}, 40), true);
    const Xf at = SpaceXf(Space::World, *walk[17].pose, Xf{});
    bool right = true, tied = false;
    for (int i = 0; i < l.count; ++i) {
        const Xf got = PlaceEntry(l.ib[i], rv::body::FromQs(solved[l.bone[i]]), at), want = Predict(arm.ib[i], rv::body::FromQs(solved[arm.bones[i]]), at);
        const bool good = Close(got, want, F2OfDeg(1.0f), 0.05f);
        if (!good)
            std::printf("      entry %d on %s is taken for %s (%d fit): %.1f deg, %.2f m off\n", i, ac.names[arm.bones[i]].c_str(), ac.names[l.bone[i]].c_str(),
                        l.set[i].Count(), DegOfF2(AxesF2(got, want)), Apart(got, want));
        right &= good;
        tied |= l.set[i].Count() > 1;
    }
    Check(tied && right, "... entries that several bones fit are put on the right one: by the part's own bind, and the wrist before its twist helper");
    Check(l.RestLike(), "... a part modelled a little way from the rest pose");
    const std::vector<std::shared_ptr<const Pose>> some = {walk[21].pose, walk[20].pose, walk[19].pose};
    Check(l.nBones == 4 && Steady(some.data(), 3, l.bone[l.tests[0]]) && !Steady(some.data(), 3, ac.Find("L_Wrist")),
          "its first test entry is on a bone that never moves in the model");

    // Flying: the palette is of a moment no snapshot is of.
    Pose drawn = *walk[25].pose;
    drawn.world.t = V3{40, 3, 90};
    std::vector<Xf> e = Entries(arm, drawn, Space::World);
    Xf test[4];
    for (int k = 0; k < l.nTests; ++k) test[k] = e[l.tests[k]];
    const Fit from = FitSpace(l, test, *walk[3].pose, Xf{});
    Check(from.read && !from.here && Close(from.v, drawn.world, F2OfDeg(0.1f), 0.005f), "the AC's place as drawn, exactly, whatever the snapshot's pose and place");

    // Its way: from snapshot to snapshot, and three frames on.
    std::vector<std::shared_ptr<const Pose>> way;
    for (int k = 0; k < 4; ++k) {
        auto p = std::make_shared<Pose>(*walk[0].pose);
        p->world.t = V3{100.0f - 2.0f * static_cast<float>(k), 0, 0};
        p->speed = 229;
        way.push_back(p);
    }
    auto off = [&](V3 at) { return OffWay(way.data(), 4, Space::World, Xf{}, at); };
    Check(off({97, 0, 0}) < 0.01f && off({106, 0, 0}) < 0.01f && off({88, 0, 0}) < 0.01f, "229 m/s: between two snapshots, or some frames before or behind: on its way");
    Check(OffWay(way.data(), 4, Space::World, Xf{}, {106, 0, 0}, 0.0f) > 5.9f, "... or only between them");
    Check(std::fabs(off({97, 0, 9}) - 9) < 0.01f && off({120, 0, 0}) > 10, "... another AC nine metres beside it, or far ahead: not");

    // A copy of the palette at another draw, met at a moment no snapshot is of; and what is no copy.
    Pose late = *walk[13].pose;
    for (int b = 2, k = 2; b < ac.N(); ++b) {  // (`k`: its number without the parts' own bones: the same moment on every AC)
        if (ac.names[b].rfind("AP_LG_1510", 0) == 0) continue;
        if (ac.names[b] != "Root") late.model[b] = Mul(Rigid(Turn({0, 1, 0}, k % 2 ? 2.0f : -2.0f), {0.02f, k % 3 ? 0.04f : -0.04f, 0}), late.model[b]);
        ++k;
    }
    const std::vector<Xf> copy = Entries(arm, late, Space::World);
    Check(SamePalette(l, copy, *walk[13].pose, Xf{}), "a copy of it at another draw, from another moment: recognised");
    PartOf other = arm;
    std::swap(other.bones[3], other.bones[9]);
    std::swap(other.ib[4], other.ib[10]);
    Check(!SamePalette(l, Entries(other, *walk[13].pose, Space::World), *walk[13].pose, Xf{}), "... the same bones otherwise ordered: not");
    std::vector<Xf> longer = copy;
    longer.resize(20, Xf{});
    Check(SamePalette(l, longer, *walk[13].pose, Xf{}), "... with whatever lies behind it in its buffer: still it");

    // A weapon: every entry on one bone, about an origin of its own.
    PartOf gun = OwnBind(ac, std::vector<int>(7, ac.Find("R_Weapon_00")), 77);
    const Followed g = Follow(ac, walk, [&](size_t i) { return Entries(gun, *walk[i].pose, Space::World); });
    Check(g.verdict == Track::Verdict::Ac && !g.learned.RestLike() && g.learned.nBones == 1 && g.learned.nTests == 4, "a weapon: four of its entries are looked at");
    if (g.verdict != Track::Verdict::Ac) return;
    bool held = true;
    for (int b : g.learned.bone) held &= Under(ac.parents, ac.Find("R_Weapon_00"), b) && line[b];
    Check(held, "... it is put on the hand (which carries what it holds), not on a finger that never moved");
    e = Entries(gun, *walk[25].pose, Space::World);
    for (int k = 0; k < g.learned.nTests; ++k) test[k] = e[g.learned.tests[k]];
    Check(!FitSpace(g.learned, test, *walk[3].pose, Xf{}).alien, "its matrices lie to each other as ever, whatever the pose");
    test[2] = Mul(test[2], Rigid(Turn({0, 1, 0}, 5), {0.2f, 0, 0}));
    Check(FitSpace(g.learned, test, *walk[25].pose, Xf{}).alien, "... another palette's in its place do not");
    test[1].r0 = V3{};
    Check(!FitSpace(g.learned, test, *walk[25].pose, Xf{}).read, "... and what is no matrix at all is told from a pose that does not fit");
}

// The game blends its animations in the pose's own array (run58).
void TestWhole(const Rig& r) {
    const std::vector<uint8_t> line = LineToRoot(r.names, r.parents);
    Check(line[r.Find("R_Hand")] && line[r.Find("R_ForeArm")] && line[r.Find("L_Clavicle")] && line[r.Find("Head")] && line[r.Find("Pelvis")] &&
              !line[r.Find("R_Finger0")] && !line[r.Find("R_Thigh")],
          "the hands and the head down to the root");
    std::vector<Qs> pose = MakePose(r, 9, 20, {}, 0).model;
    Check(WholePose(pose.data(), r.N(), line), "a finished pose");
    std::vector<Qs> half = pose;
    for (Qs& x : half) x.t = x.t * 2.4f, x.s = x.s * 2.4f;
    Check(!WholePose(half.data(), r.N(), line), "every place and scale a sum: half-blended");
    half = pose;
    half[r.Find("L_ForeArm")].s = V3{1.5f, 1.5f, 1.5f};
    Check(!WholePose(half.data(), r.N(), line), "one bone of an arm's line half-blended: not whole");
    half = pose;
    half[r.Find("R_Finger42")].s = V3{0, 0, 0};
    half[r.Find("Head_Antenna")].s = V3{3, 3, 3};
    Check(WholePose(half.data(), r.N(), line), "a scaled finger or two are nothing");
    for (int i = 0; i < r.N(); ++i)
        if (!line[i]) half[i].s = V3{3, 3, 3};
    Check(!WholePose(half.data(), r.N(), line), "... but not every bone beside the line");
}

void TestParts(const Rig& r) {
    const BoneGroups g = GroupBones(r.names, r.parents);
    Check(g.arm[r.Find("L_UpArmTwist")] == 1 && g.arm[r.Find("R_Finger42")] == 2 && !g.arm[r.Find("L_ArmJoint")] &&
              g.hand[r.Find("R_Weapon_00")] == 2 && g.head[r.Find("Head_Antenna")] && !g.head[r.Find("Spine1")] && g.leg[r.Find("R_Foot")] &&
              g.neck == r.Find("Neck"),
          "the bones' groups");
    Check(g.upper[r.Find("Head")] && g.upper[r.Find("R_Weapon_00")] && g.upper[r.Find("Spine1")] && !g.upper[r.Find("Pelvis")] && !g.upper[r.Find("L_Thigh")],
          "the chest and all it carries");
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

// Fingers bent after the snapshot was taken, an entry that follows nothing, and a camera write whose place could not be read.
void TestCarry(const Rig& r) {
    const Posed p = MakePose(r, 9, 14, {10, 0, 20}, 30);
    const BoneGroups g = GroupBones(r.names, r.parents);
    Learned l;
    for (int side = 0; side < 2; ++side)
        for (int b = 0; b < r.N(); ++b)
            if (g.hand[b] == side + 1 || b == r.parents[g.palm[side]]) l.bone.push_back(static_cast<int16_t>(b));
    l.count = static_cast<int>(l.bone.size());
    l.space = Space::WorldTurned;
    l.at.assign(&p.pose->model[0], &p.pose->model[0] + p.pose->n);
    for (int b : l.bone) {
        l.ib.push_back(r.refInv[b]);
        l.how.push_back(How::Sure);
        l.set.push_back(BoneSet{});
        l.set.back().Add(b);
    }
    l.named.assign(l.bone.size(), 1);
    Relate(&l, r.parents);
    const Xf v = SpaceXf(l.space, *p.pose, Xf{});
    Pose bent = *p.pose;
    int finger = -1, other = -1, entryOf = -1;
    for (int i = 0; i < l.count; ++i) {
        const int b = l.bone[i];
        if (finger < 0 && g.finger[b] == 1 && b != g.palm[0]) finger = b, entryOf = i;
        if (g.finger[b] == 2 && b != g.palm[1]) other = b;
    }
    bent.model[finger] = Mul(Rigid(Turn({0, 0, 1}, 40), {}), bent.model[finger]);
    auto entry = [&](int i) { return Predict(l.ib[i], bent.model[l.bone[i]], v); };
    std::vector<Xf> e;
    for (int i = 0; i < l.count; ++i) e.push_back(entry(i));
    const std::vector<uint8_t> on(static_cast<size_t>(r.N()), 1);
    Learned with = l;
    const bool carried = CarryFingers(&with, *p.pose, v, on.data(), r.N(), [&](int i) { return e[i]; }, {}, g.finger, g.palm);
    Relate(&with, r.parents);
    Check(finger >= 0 && other >= 0 && carried && with.how[entryOf] == How::Loose && with.bone[entryOf] == g.palm[0] && with.anchor[entryOf] >= 0 &&
              l.bone[with.anchor[entryOf]] == g.palm[0] && with.Counted(How::Sure) == l.count - 1,
          "a finger bent after the snapshot: it goes with its hand, and nothing else changes");
    int first = 0;
    while (first < l.count && g.finger[l.bone[first]]) ++first;
    std::vector<Xf> arm = e;
    arm[first] = Mul(Rigid(Turn({0, 1, 0}, 40), {}), arm[first]);
    Learned not_ = l;
    Check(first < l.count && !CarryFingers(&not_, *p.pose, v, on.data(), r.N(), [&](int i) { return arm[i]; }, {}, g.finger, g.palm) &&
              not_.Counted(How::Sure) == l.count,
          "an arm's bone that lies elsewhere: not carried, nothing changed");
    // An entry with a finger's name that lies on the wrist: found out. One that is only bent: not asked.
    std::vector<std::pair<int, int>> to;
    NotOfTheHand(l, *p.pose, v, g.finger, g.palm, [&](int i) { return e[i]; }, &to);
    Check(to.empty(), "a bent finger is no other bone");
    Learned named = l;
    int wristEntry = -1;
    for (int i = 0; i < l.count; ++i)
        if (!g.finger[l.bone[i]]) wristEntry = i;
    if (wristEntry >= 0) {
        const int wrist = l.bone[wristEntry], wrong = l.bone[entryOf];
        named.ib[wristEntry] = Mul(Mul(l.ib[wristEntry], l.at[wrist]), Inverse(l.at[wrong]));
        named.bone[wristEntry] = static_cast<int16_t>(wrong);
        named.set[wristEntry].Add(wrong);
        named.set[wristEntry].Add(wrist);
        NotOfTheHand(named, bent, v, g.finger, g.palm, [&](int i) { return e[i]; }, &to);
        Check(to.size() == 1 && to[0].first == wristEntry && to[0].second == wrist, "an entry of the wrist's with a finger's name: found out");
    }
    Learned none = l;
    none.how[entryOf] = How::None;
    none.bone[entryOf] = -1;
    Check(CarryRest(&none, r.parents) && none.Counted(How::None) == 0 && none.how[entryOf] == How::Loose && none.anchor[entryOf] >= 0 &&
              std::abs(none.bone[entryOf]) == l.bone[none.anchor[entryOf]],
          "an entry that follows nothing: carried with one beside it");
    // run72: a bone of the collar's that moved as its neighbour did until a shot. All its entry has to go by is where it lies.
    {
        const int real = r.Find("L_ClavicleLink"), like = r.Find("Offset_R_Clavicle");
        Learned arms;
        for (int b = 0; b < r.N(); ++b)
            if (const std::string& n = r.names[b]; n.rfind("L_", 0) == 0 || n.rfind("R_", 0) == 0 || n.rfind("Offset_", 0) == 0) arms.bone.push_back(static_cast<int16_t>(b));
        arms.count = static_cast<int>(arms.bone.size());
        arms.space = l.space;
        arms.at = l.at;
        int at = -1;
        for (int i = 0; i < arms.count; ++i) {
            const int b = arms.bone[i];
            if (b == real) at = i;
            arms.ib.push_back(r.refInv[b]);
            arms.how.push_back(How::Sure);
            arms.set.push_back(BoneSet{});
            arms.set.back().Add(b);
        }
        arms.named.assign(arms.bone.size(), 1);
        const Learned truth = arms;
        arms.ib[at] = Mul(Mul(r.refInv[real], arms.at[real]), Inverse(arms.at[like]));
        arms.bone[at] = static_cast<int16_t>(like);
        Relate(&arms, r.parents);
        Pose shot = *p.pose;
        for (int b : vrik::Subtree(r.parents, real)) shot.model[b] = Mul(shot.model[b], Mul(Mul(Inverse(Rigid({}, shot.model[real].t)), Rigid(Turn({0, 1, 0}, 11), {})), Rigid({}, shot.model[real].t)));
        std::vector<Xf> drawn;
        for (int i = 0; i < arms.count; ++i) drawn.push_back(Predict(truth.ib[i], shot.model[truth.bone[i]], v));
        auto lies = [&](int i) { return drawn[i]; };
        Learned once = arms, later = arms;
        const int now = ReHome(&once, shot, nullptr, v, on.data(), r.N(), false, lies, r.refInv.data(), r.parents);
        bool all = true;
        for (int i = 0; i < arms.count; ++i) all &= Close(Predict(once.ib[i], shot.model[once.bone[i]], v), drawn[i], F2OfDeg(1.0f), 0.02f);
        std::printf("      %d entries, %d given another bone; entry %d: %s -> %s\n", arms.count, now, at, r.names[like].c_str(), r.names[once.bone[at]].c_str());
        Check(at >= 0 && now == 1 && all && once.bone[at] != like, "an entry with a neighbour's name: at the first shot it gets the bone it lies on, the others keep theirs");
        Check(once.set[at].Has(like), "... and may still have the old one");
        // One that lies on none of the bones it could be keeps its name: one frame is no reason.
        drawn[at] = Mul(Rigid(Turn({1, 0, 0}, 25), {0.4f, 0.3f, 0.2f}), drawn[at]);
        const int then = ReHome(&later, shot, nullptr, v, on.data(), r.N(), false, lies, r.refInv.data(), r.parents);
        Check(then == 0 && later.bone == arms.bone, "... one that lies on none of them keeps its name");
        // A pose that is not the drawn one: most of the entries lie elsewhere, and nothing is changed.
        const Posed else_ = MakePose(r, 31, 60, {10, 0, 20}, 30);
        Learned same = truth;
        Check(ReHome(&same, *else_.pose, nullptr, v, on.data(), r.N(), false, lies, r.refInv.data(), r.parents) == 0 && same.bone == truth.bone,
              "... and of a pose that is another nothing is learned");
        // One that is right but for a hand (the answer before): no name changes.
        Pose turned = shot;
        const int wrist = r.Find("R_Wrist");
        const V3 pivot = turned.model[wrist].t;
        for (int b : vrik::Subtree(r.parents, wrist)) turned.model[b] = Mul(turned.model[b], Mul(Mul(Rigid({}, pivot * -1.0f), Rigid(Turn({0.3f, 0.9f, 0.2f}, 14), {})), Rigid({}, pivot)));
        std::vector<Xf> good;
        for (int i = 0; i < truth.count; ++i) good.push_back(Predict(truth.ib[i], shot.model[truth.bone[i]], v));
        Check(wrist >= 0 && ReHome(&same, turned, nullptr, v, on.data(), r.N(), false, [&](int i) { return good[i]; }, r.refInv.data(), r.parents) == 0 && same.bone == truth.bone,
              "... nor of one that has a hand elsewhere");
    }
    // Both shoulders stood still against the chest in every look: left and right are the same till then but for the order of the entries.
    {
        Learned tied;
        const std::vector<int> bones = {r.Find("L_ClavicleLink"), r.Find("L_ArmJoint"), r.Find("L_UpperArm"), r.Find("R_ClavicleLink"), r.Find("R_ArmJoint"), r.Find("R_UpperArm")};
        for (int b : bones) {
            tied.bone.push_back(static_cast<int16_t>(b));
            tied.ib.push_back(r.refInv[b]);
            tied.how.push_back(How::Sure);
            tied.set.push_back(BoneSet{});
            tied.set.back().Add(b);
        }
        tied.count = static_cast<int>(bones.size());
        for (int i : {1, 4})
            for (int b : {bones[1], bones[4], r.Find("Root_R_UpperArm")}) tied.set[i].Add(b);
        const std::vector<uint8_t> line(static_cast<size_t>(r.N()), 1);
        for (const float turned : {0.0f, 30.0f}) {  // a part bound like the rest pose, and one with an origin of its own
            Learned l2 = tied;
            const Xf own = Rigid(Turn({0, 1, 0}, turned), {0.3f, 0.2f, 0.1f});
            for (Xf& ib : l2.ib) ib = Mul(own, ib);
            NoteBind(&l2, r.refInv.data());
            NameBones(&l2, r.N(), r.refInv.data(), line, [&](int, int b) { return Mul(own, r.refInv[b]); });
            Check(l2.bone[1] == bones[1] && l2.bone[4] > bones[3] && l2.bone[4] < bones[5] && !l2.named[1] && l2.named[0],
                  "a left joint that moved like the right one: named by the entries beside it");
        }
    }
    // Marks 3 m apart, the middle one missing: the place there is between the two, and not taken for one of them.
    Mark marks[3];
    for (int k = 0; k < 3; ++k) {
        marks[k].frame = marks[k].seq = static_cast<uint64_t>(10 - k);
        marks[k].world = p.pose->world;
        marks[k].world.t = marks[k].world.t + V3{3.0f * static_cast<float>(-k), 0, 0};
    }
    const Xf turn = TurnOf(Space::WorldTurned, Xf{});
    const MarkFit at = MarkOf(marks, 3, Space::WorldTurned, Xf{}, Mul(turn, marks[1].world));
    marks[1] = marks[2];
    Xf middle = marks[0].world;
    middle.t = middle.t - V3{3, 0, 0};
    const MarkFit gone = MarkOf(marks, 2, Space::WorldTurned, Xf{}, Mul(turn, middle));
    Check(at.at == 1 && at.last == 1 && at.exact && !at.between && gone.at == 0 && gone.between && !gone.exact, "a camera write's place: exact, or between two when it is missing");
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

void TestFrameCount() {
    using Kind = FrameCount::Kind;
    FrameCount c;
    uint32_t at = 100;
    auto run = [&](const char* frames) {  // P the player's, G the game's, M some of both, - nothing drawn
        for (const char* f = frames; *f; ++f) c.Take(*f == 'P' ? Kind::Player : *f == 'G' ? Kind::Game : *f == 'M' ? Kind::Mixed : Kind::None, at++, "x");
        return static_cast<int>(c.flashes);
    };
    Check(run("GGGGPPP") == 0, "the count: coming on is no flash");
    Check(run("GPPP") == 1 && c.length == 1, "... one frame of the game's is");
    Check(run("MPPMMPP") == 3 && c.length == 2, "... and one or two with some of both");
    Check(run("GGGGGGGGGGP") == 4 && run("GGGGGGGGGGGP") == 4, "... ten frames are, eleven are the arms off");
    Check(run("---PPP") == 4 && run("-G-PPP") == 5, "... frames without the AC are none, unless the game's arms are among them");
    Check(c.player == 18 && c.game == 27 && c.mixed == 3 && c.none == 5, "... and every frame is counted once");
    at += 3;  // (frames nobody saw)
    Check(run("P") == 5, "... frames nobody saw are no flash");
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
    Check(!p.config.HoldsPose(), "arms off: the VRIK body writes the pose as its file says");
    p = ParseConfig("arms");
    Check(!p.config.HoldsPose() && !ParseConfig("learn").config.HoldsPose(), "arms, learn: the VRIK body's own write into the pose goes on");
    p = ParseConfig("arms on\nhold");
    Check(p.config.arms && !p.config.test && p.config.HoldsPose() && p.errors.empty(), "`hold`: it does not");
    p = ParseConfig("arms\npose");
    Check(p.config.arms && !p.config.HoldsPose() && p.errors.empty(), "`pose`, a word of before: nothing is held back");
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
    TestAnswer(r);
    TestSortie(MakeAcRig());
    TestWhole(r);
    TestParts(r);
    TestNear(r);
    TestCarry(MakeAcRig());
    for (const int bones : {304, kBones}) {  // an AC with its parts' own bones: the arms' numbers are over 255
        const Rig big = WithParts(MakeRig(), bones), ac = WithParts(MakeAcRig(), bones);
        std::printf("---- the rig with %d bones, its right hand is number %d ----\n", big.N(), big.Find("R_Hand"));
        Check(big.N() == bones && big.Find("L_Hand") > 255 && ac.N() == bones && ac.Find("R_UpperArm") > 255, "the arms are behind the parts' bones");
        TestTheory(big);
        TestRuns(big);
        TestStatic(big);
        TestMoving(big);
        TestRewrite(big);
        TestAnswer(big);
        TestSortie(ac);
        TestWhole(big);
        TestParts(big);
        TestNear(big);
        TestCarry(ac);
    }
    TestLedger();
    TestFrameCount();
    TestConfig();
    std::printf("palette_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
