// How a killed enemy's mesh comes apart (src/wreck/ShellPrep.h, CapFill.h, Break.h; docs/WRECK.md "The break and the motion"), on the
// made-up mech of wreck_test_mech.h. Run:
//   build\bin\wreck_break_selftest.exe                  the checks
//   build\bin\wreck_break_selftest.exe --png <folder>   and pictures of the cuts, each piece in its own colour
//   build\bin\wreck_break_selftest.exe --time           and how long it takes, up to 150,000 triangles
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "wreck/Break.h"
#include "wreck_picture.h"
#include "wreck_test_mech.h"

using namespace rv::wreck;
using namespace rv::wrecktest;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAILED: %s\n", what.c_str());
}
std::string Num(double v) {
    char s[40];
    std::snprintf(s, sizeof(s), "%.4g", v);
    return s;
}

Death Kill(const Mech& m, By by, V3 at, V3 dir, V3 normal = {}, float strength = 1) {
    Death d;
    d.handle = m.body.handle;
    d.by = by;
    d.place = m.body.origin;
    d.radius = 1.5f;
    d.height = 8;
    d.at = m.body.origin + at;
    d.dir = Unit(dir);
    d.normal = Len2(normal) > 0 ? Unit(normal) : V3{};
    d.stab = by == By::Sword && Len2(normal) == 0;
    d.strength = strength;
    return d;
}

// The volume of a closed soup of triangles, and how far it is from being closed (0: watertight).
struct Tight {
    double volume = 0, gap = 0, area = 0;
};
Tight Measure(const std::vector<std::array<V3, 3>>& t) {
    Tight r;
    double n[3] = {};
    // Places within a millimetre are one, wherever the borders between two cells fall.
    std::map<std::array<long long, 3>, std::vector<int>> cell;
    std::vector<V3> place;
    std::map<std::pair<int, int>, int> edge;
    auto key = [&](V3 p) {
        const std::array<long long, 3> c{std::llround(p.x * 500.0), std::llround(p.y * 500.0), std::llround(p.z * 500.0)};
        for (long long x = -1; x <= 1; ++x)
            for (long long y = -1; y <= 1; ++y)
                for (long long z = -1; z <= 1; ++z) {
                    const auto it = cell.find({c[0] + x, c[1] + y, c[2] + z});
                    if (it == cell.end()) continue;
                    for (int i : it->second)
                        if (Len(place[static_cast<size_t>(i)] - p) < 0.001f) return i;
                }
        cell[c].push_back(static_cast<int>(place.size()));
        place.push_back(p);
        return static_cast<int>(place.size()) - 1;
    };
    for (const auto& a : t) {
        const V3 x = Cross(a[1] - a[0], a[2] - a[0]) * 0.5f;
        n[0] += x.x;
        n[1] += x.y;
        n[2] += x.z;
        r.area += Len(x);
        r.volume += Dot(a[0], Cross(a[1], a[2])) / 6.0;
        for (int k = 0; k < 3; ++k) {
            const int p = key(a[k]), q = key(a[(k + 1) % 3]);
            if (p == q) continue;
            if (p < q) ++edge[{p, q}];
            else --edge[{q, p}];
        }
    }
    for (const auto& [k, c] : edge)
        if (c) r.gap += std::abs(c) * Len(place[static_cast<size_t>(k.first)] - place[static_cast<size_t>(k.second)]);
    return r;
}
std::vector<std::array<V3, 3>> Soup(const Body& body, const Broken& b, int piece, bool caps) {
    const auto at = PosedWith(body, &b);
    std::vector<std::array<V3, 3>> t;
    for (size_t d = 0; d < b.parts.size(); ++d) {
        const auto& i = b.parts[d].index[static_cast<size_t>(piece)];
        for (size_t k = 0; k + 2 < i.size(); k += 3) t.push_back({at[d][i[k]], at[d][i[k + 1]], at[d][i[k + 2]]});
    }
    if (caps)
        for (const Cap& c : b.caps)
            if (c.piece == piece && !c.wound)
                for (size_t k = 0; k + 2 < c.index.size(); k += 3) t.push_back({c.at[c.index[k]], c.at[c.index[k + 1]], c.at[c.index[k + 2]]});
    return t;
}

// What must hold for every break: numbers in range, every triangle in one piece, the surface as large as before.
void Sound(const Mech& m, const Broken& b, const BreakReport& r, const std::string& name) {
    const size_t n = b.pieces.size();
    Check(n >= 1 && b.parts.size() == m.body.parts.size(), name + ": pieces and draws");
    std::vector<size_t> tris(n, 0);
    const auto at = PosedWith(m.body, nullptr);
    double before = 0, after = 0;
    for (size_t d = 0; d < m.body.parts.size(); ++d) {
        const Part& p = m.body.parts[d];
        // Uncut triangles: each exactly once in all pieces together.
        std::multiset<std::array<uint32_t, 3>> want, have;
        for (size_t k = 0; k + 2 < p.index.size(); k += 3) {
            want.insert({p.index[k], p.index[k + 1], p.index[k + 2]});
            before += 0.5 * Len(Cross(at[d][p.index[k + 1]] - at[d][p.index[k]], at[d][p.index[k + 2]] - at[d][p.index[k]]));
        }
        const std::vector<std::vector<V3>> now = PosedWith(m.body, &b);
        size_t twice = 0, strange = 0;
        for (size_t q = 0; q < b.parts[d].index.size(); ++q) {
            const auto& i = b.parts[d].index[q];
            tris[q] += i.size() / 3;
            for (size_t k = 0; k + 2 < i.size(); k += 3) {
                if (i[k] >= now[d].size() || i[k + 1] >= now[d].size() || i[k + 2] >= now[d].size()) {
                    ++strange;
                    continue;
                }
                after += 0.5 * Len(Cross(now[d][i[k + 1]] - now[d][i[k]], now[d][i[k + 2]] - now[d][i[k]]));
                if (i[k] >= p.bind.size() || i[k + 1] >= p.bind.size() || i[k + 2] >= p.bind.size()) continue;  // a cut one
                const std::array<uint32_t, 3> t{i[k], i[k + 1], i[k + 2]};
                if (!want.count(t)) ++strange;
                else if (have.count(t) >= want.count(t)) ++twice;
                have.insert(t);
            }
        }
        Check(!strange, name + ": triangles that were never there, or numbers out of range: " + Num(static_cast<double>(strange)));
        Check(!twice, name + ": triangles in two pieces: " + Num(static_cast<double>(twice)));
        for (const NewVertex& v : b.parts[d].added) Check(v.t >= 0 && v.t <= 1, name + ": a new vertex off its edge");
    }
    Check(std::fabs(after - before) < 1e-3 * before, name + ": the surface was " + Num(before) + " m2 and is " + Num(after));
    double share = 0;
    for (size_t i = 0; i < n; ++i) {
        const Piece& p = b.pieces[i];
        share += p.share;
        Check(tris[i] > 0, name + ": piece " + Num(static_cast<double>(i)) + " is empty");
        Check(p.share > 0 && Finite(p.middle) && p.half.x > 0 && p.half.y > 0 && p.half.z > 0, name + ": a piece with no size");
        Check(p.hull.size() >= 4 && p.hull.size() <= 20, name + ": hull points: " + Num(static_cast<double>(p.hull.size())));
        for (V3 h : p.hull)
            Check(std::fabs(h.x - p.middle.x) <= p.half.x + 1e-3f && std::fabs(h.y - p.middle.y) <= p.half.y + 1e-3f && std::fabs(h.z - p.middle.z) <= p.half.z + 1e-3f,
                  name + ": a hull point outside the box");
    }
    Check(std::fabs(share - 1) < 1e-3, name + ": the shares add up to " + Num(share));
    for (const Joint& j : b.joints)
        Check(j.a >= 0 && j.b >= 0 && j.a < static_cast<int>(n) && j.b < static_cast<int>(n) && j.a != j.b &&
                  b.pieces[static_cast<size_t>(j.a)].body == b.pieces[static_cast<size_t>(j.b)].body,
              name + ": a joint between two bodies");
    for (const Cap& c : b.caps) {
        Check(c.piece >= 0 && c.piece < static_cast<int>(n) && c.edge.size() == c.at.size() && !c.index.empty(), name + ": a cap");
        for (uint32_t i : c.index) Check(i < c.at.size(), name + ": a cap's index");
    }
    Check(!r.capless, name + ": faces that could not be made: " + Num(r.capless));
}
int Bodies(const Broken& b) {
    int n = 0;
    for (const Piece& p : b.pieces) n = std::max(n, p.body + 1);
    return n;
}
std::vector<float> Shares(const Broken& b) {
    std::vector<float> s(static_cast<size_t>(Bodies(b)), 0);
    for (const Piece& p : b.pieces) s[static_cast<size_t>(p.body)] += p.share;
    std::sort(s.rbegin(), s.rend());
    return s;
}
std::string Say(const BreakReport& r, const Broken& b) {
    std::string s = Num(r.pieces) + " pieces (" + Num(r.plates) + " plates) in " + Num(r.bodies) + " bodies, " + Num(r.joints) + " joints, cuts " + Num(r.cuts) + ", " +
                    Num(r.cutCells) + " of " + Num(r.cells) + " cells cut, lines " + Num(r.lines) + ": closed " + Num(r.closed) + ", filled " + Num(r.filled) + ", open " +
                    Num(r.open) + "; caps " + Num(static_cast<double>(b.caps.size())) + " of " + Num(r.capTriangles) + " triangles; bodies' shares";
    for (float x : Shares(b)) s += " " + Num(std::round(x * 1000) / 1000);
    return s;
}

struct Case {
    const char* name;
    Death death;
};
std::vector<Case> Cases(const Mech& m) {
    return {
        {"waist", Kill(m, By::Sword, {0, 4.45f, 0.4f}, {-1, 0, 0}, {0, 1, 0.03f})},
        {"diagonal", Kill(m, By::Sword, {0, 5.3f, 0.6f}, {-1, -1, 0}, {-0.7f, 0.75f, 0.1f})},
        {"upright", Kill(m, By::Sword, {0.1f, 5, 0.6f}, {0, -1, 0}, {1, 0.06f, 0.02f})},
        {"neck", Kill(m, By::Sword, {0, 6.8f, 0.3f}, {1, 0, 0}, {0.1f, 1, 0})},
        {"thighs", Kill(m, By::Sword, {0, 2.9f, 0.4f}, {1, 0, 0}, {0.05f, 1, 0})},
        {"stab", Kill(m, By::Sword, {0.1f, 5.6f, 1.2f}, {0.05f, -0.1f, -1})},
        {"rifle", Kill(m, By::Gun, {0.3f, 5.6f, 1.0f}, {-0.2f, -0.05f, -1}, {}, 0.45f)},
        {"bazooka", Kill(m, By::Gun, {-0.2f, 5.2f, 1.0f}, {0.1f, 0.05f, -1}, {}, 1)},
    };
}

void TestPrepare(const Mech& m, const Prepared& p) {
    Check(p.bones >= 24 && p.bones <= 26, "bones found: " + Num(p.bones) + " of 25");
    Check(static_cast<int>(p.shells) == m.shells, "shells found: " + Num(p.shells) + " of " + Num(m.shells));
    Check(p.spaces == 3, "bind spaces: " + Num(p.spaces));
    Check(!p.clockwise && !p.dropped.badIndex && !p.dropped.badPlace, "nothing of it is bad");
    size_t kept = 0;
    for (const auto& o : p.order) kept += o.size() / 3;
    Check(kept + p.dropped.flat == m.Triangles(), "every triangle is somewhere");
    int closed = 0;
    for (const auto& c : p.cells) closed += c.closed;
    Check(closed > 50 && closed < static_cast<int>(p.cells.size()) - 12, "closed cells: " + Num(closed) + " of " + Num(static_cast<double>(p.cells.size())));
    // Draws with palettes of their own: a bone is one bone in all of them (the head's box and its light).
    std::set<uint32_t> bone;
    for (const auto& c : p.cells) bone.insert(c.bone);
    Check(bone.size() == p.bones || bone.size() + 1 == p.bones, "a bone without a shell");
}

void TestSword(const Mech& m, const Prepared& p) {
    Breaker breaker;
    const PieceConfig c;
    for (const Case& k : Cases(m)) {
        if (k.death.by != By::Sword || k.death.stab) continue;
        Broken b;
        BreakReport r;
        const bool ok = breaker.Break(p, m.body, k.death, c, &b, &r);
        Check(ok, std::string(k.name) + ": " + r.why);
        if (!ok) continue;
        std::printf("%-9s %s\n", k.name, Say(r, b).c_str());
        Sound(m, b, r, k.name);
        const std::vector<float> s = Shares(b);
        Check(s.size() >= 2 && s.size() <= 8, std::string(k.name) + ": bodies: " + Num(static_cast<double>(s.size())));
        Check(s[1] > 0.05f, std::string(k.name) + ": the second body is " + Num(s[1]));
        Check(b.pieces.size() <= 14, std::string(k.name) + ": pieces " + Num(static_cast<double>(b.pieces.size())));
        Check(r.moved < 0.7f, std::string(k.name) + ": the plane was moved " + Num(r.moved));
        // Every vertex on its side of the plane.
        const V3 o = k.death.at - m.body.origin, n = k.death.normal;
        const auto at = PosedWith(m.body, &b);
        float worst = 0;
        std::map<int, int> sideOf;
        for (const Cap& cap : b.caps) {
            sideOf[cap.piece] = Dot(cap.normal, n) < 0 ? 1 : -1;
            for (V3 q : cap.at) worst = std::max(worst, std::fabs(std::fabs(Dot(q - o, n)) - r.moved));
        }
        Check(worst < 1e-3f, std::string(k.name) + ": a cap " + Num(worst) + " m off the plane");
        // Turned the right way: each cap faces out of its piece.
        for (const Cap& cap : b.caps) {
            V3 sum;
            for (size_t i = 0; i + 2 < cap.index.size(); i += 3)
                sum += Cross(cap.at[cap.index[i + 1]] - cap.at[cap.index[i]], cap.at[cap.index[i + 2]] - cap.at[cap.index[i]]);
            Check(Dot(Unit(sum), cap.normal) > 0.99f, std::string(k.name) + ": a cap turned the wrong way");
        }
        for (size_t q = 0; q < b.pieces.size(); ++q) {
            if (!sideOf.count(static_cast<int>(q))) continue;
            for (size_t d = 0; d < b.parts.size(); ++d)
                for (uint32_t i : b.parts[d].index[q]) worst = std::max(worst, -static_cast<float>(sideOf[static_cast<int>(q)]) * Dot(at[d][i] - o, n) - r.moved);
        }
        Check(worst < 1e-3f, std::string(k.name) + ": a vertex " + Num(worst) + " m on the wrong side");
    }
    // The waist: the trunk, the legs, and no more than the arms' ends that hung below it.
    {
        Broken b;
        BreakReport r;
        breaker.Break(p, m.body, Cases(m)[0].death, c, &b, &r);
        const std::vector<float> s = Shares(b);
        Check(s.size() <= 4 && s[0] + s[1] > 0.85f, "waist: two halves are " + Num(s[0] + s[1]) + " of it, bodies " + Num(static_cast<double>(s.size())));
        int legs = 0;
        for (const Piece& q : b.pieces) legs += q.middle.y < 4.0f && q.half.y > 0.5f;
        Check(legs >= 4, "waist: the legs have joints to buckle at: " + Num(legs) + " pieces below");
    }
    // Across the chest: two bodies, the rifle (a model with a space of its own) still in its hand.
    {
        Broken b;
        breaker.Break(p, m.body, Cases(m)[1].death, c, &b, nullptr);
        Check(Shares(b).size() == 2, "diagonal: two bodies and no loose rifle: " + Num(static_cast<double>(Shares(b).size())));
    }
    // A blade that only grazed the shoulder still takes something off.
    {
        Broken b;
        BreakReport r;
        const Death d = Kill(m, By::Sword, {0, 9.5f, 0}, {1, 0, 0}, {0, 1, 0});
        Check(breaker.Break(p, m.body, d, c, &b, &r) && r.moved > 1 && Shares(b).size() >= 2, "a cut over its head is brought down to it: moved " + Num(r.moved));
        Sound(m, b, r, "over its head");
    }
}

// Closed shells alone: the halves are watertight and add up to the whole.
void TestVolumes() {
    Mech m;
    m.body.parts.resize(kDrawCount);
    m.body.handle = 7;
    rv::wrecktest::detail::Maker k{&m, 7};
    k.Box(kFrame, kPelvis, {0, 4, 0}, {0.8f, 1.5f, 0.6f}, 0.8f, kTrim);  // its lid is another draw
    k.Ball(kFrame, kPelvis, {0, 5.4f, 0}, 0.7f);                          // stuck into the box
    k.Tube(kArmour, kPelvis, {-2, 4.6f, 0.1f}, {2, 4.4f, 0}, 0.3f, 0.2f);  // and a bar through it
    PoseMech(&m, Stance::Bind);
    Prepared p;
    Check(Prepare(m.body, &p) && p.shells == 3, "three shells, one of two materials: " + Num(p.shells));
    double whole = 0;
    for (const auto& c : p.cells) whole += c.mass;
    // The cap fills shells in shells once, so the volumes are taken shell by shell: from a plane, the cut face counts nothing.
    Dice dice(5);
    Breaker breaker;
    PieceConfig c;
    c.limbs = 1;
    int tight = 0, tried = 0;
    for (int i = 0; i < 60; ++i) {
        const V3 at{dice.Between(-0.3f, 0.3f), dice.Between(3.2f, 5.4f), dice.Between(-0.3f, 0.3f)}, n = dice.Way();
        Broken b;
        BreakReport r;
        if (!breaker.Break(p, m.body, Kill(m, By::Sword, at, {1, 0, 0}, n), c, &b, &r)) {
            Check(false, std::string("a random cut: ") + r.why);
            continue;
        }
        Sound(m, b, r, "random cut " + Num(i));
        Check(r.open == 0 && r.filled == 0 && r.closed == r.lines, "random cut " + Num(i) + ": lines that do not close: " + Num(r.open + r.filled));
        // One shell alone, the ball, cut by the same plane: watertight, and both volumes together the ball's.
        Mech one;
        one.body.parts.resize(kDrawCount);
        rv::wrecktest::detail::Maker k1{&one, 7};
        k1.Box(kFrame, kPelvis, {0, 4, 0}, {0.8f, 1.5f, 0.6f}, 0.8f, kTrim);
        PoseMech(&one, Stance::Bind);
        Prepared q;
        Prepare(one.body, &q);
        Broken half;
        if (!breaker.Break(q, one.body, Kill(one, By::Sword, {at.x, at.y - 3.0f, at.z}, {1, 0, 0}, n), c, &half, &r)) continue;
        double sum = 0;
        bool shut = true;
        for (size_t j = 0; j < half.pieces.size(); ++j) {
            const Tight t = Measure(Soup(one.body, half, static_cast<int>(j), true));
            sum += t.volume;
            shut = shut && t.gap < 0.02;
            Check(std::fabs(t.volume / q.mass - half.pieces[j].share) < 2e-3, "a half's share " + Num(half.pieces[j].share) + ", its volume's " + Num(t.volume / q.mass));
        }
        ++tried;
        tight += shut;
        Check(std::fabs(sum - q.mass) < 1e-3 * q.mass, "random cut " + Num(i) + ": the halves' volume " + Num(sum) + " of " + Num(q.mass));
    }
    Check(tried > 40 && tight == tried, "watertight halves: " + Num(tight) + " of " + Num(tried));
    Check(whole > 5, "the volume of three shells: " + Num(whole));
}

// Lines that do not close: what is filled and what is left.
void TestFill() {
    capfill::Filler f;
    capfill::Face face;
    auto arc = [](float r, float from, float to, int n, float x = 0) {
        capfill::Line l;
        for (int i = 0; i <= n; ++i) {
            const float a = from + (to - from) * static_cast<float>(i) / static_cast<float>(n);
            l.at.push_back({x + r * std::cos(a), r * std::sin(a)});
        }
        return l;
    };
    const float pi = 3.14159265f;
    capfill::Line ring = arc(1, 0, 2 * pi, 60);
    ring.at.pop_back();
    ring.closed = true;
    Check(f.Fill({ring}, 0.1f, &face) && std::fabs(face.area - pi) < 0.02f, "a ring is filled: " + Num(face.area));
    float deepest = 0;
    for (float e : face.edge) deepest = std::max(deepest, e);
    Check(deepest > 0.85f && deepest <= 1.01f, "the middle is a metre from the rim: " + Num(deepest));
    capfill::Line other = ring;
    for (auto& q : other.at) q.x += 1;
    Check(f.Fill({ring, other}, 0.1f, &face) && std::fabs(face.area - 5.0548f) < 0.03f, "two rings through each other are filled once: " + Num(face.area));
    capfill::Line hole = arc(0.5f, 2 * pi, 0, 40);
    hole.at.pop_back();
    hole.closed = true;
    Check(f.Fill({ring, hole}, 0.1f, &face) && std::fabs(face.area - 0.75f * pi) < 0.03f, "a hollow wall stays hollow: " + Num(face.area));
    // A chest: a front plate and a back plate that never meet, the gaps open.
    const capfill::Line front = arc(1, 0.35f, pi - 0.35f, 30), back = arc(1, pi + 0.35f, 2 * pi - 0.35f, 30);
    Check(f.Fill({front, back}, 0.1f, &face) && face.area > 2.6f && face.area < 3.3f, "the chest between two plates is filled: " + Num(face.area));
    Check(face.openFilled == 2, "both plates have metal behind them: " + Num(face.openFilled));
    // One bent plate fills as deep as it is bent; a flat one is a sheet.
    Check(f.Fill({arc(1, 0, pi, 40)}, 0.1f, &face) && std::fabs(face.area - pi / 2) < 0.05f, "half a ring is filled up to its ends: " + Num(face.area));
    capfill::Line flat;
    flat.at = {{0, 0}, {1, 0}, {2, 0}};
    Check(!f.Fill({flat}, 0.1f, &face) && face.openLeft == 1, "a flat sheet has no face");
    // A plate that looks the wrong way (seen from inside) has none either.
    Check(!f.Fill({arc(1, pi, 0, 40)}, 0.1f, &face), "a plate seen from behind has no face");
    capfill::Line bad = ring;
    bad.at[3].x = NAN;
    Check(!f.Fill({bad}, 0.1f, &face), "a place that is no number");
}

void TestStab(const Mech& m, const Prepared& p) {
    Breaker breaker;
    PieceConfig c;
    const Death d = Cases(m)[5].death;
    Broken b;
    BreakReport r;
    Check(breaker.Break(p, m.body, d, c, &b, &r), std::string("stab: ") + r.why);
    std::printf("stab      %s\n", Say(r, b).c_str());
    Sound(m, b, r, "stab");
    Check(Bodies(b) == 1 && r.newVertices == 0 && b.joints.size() + 1 == b.pieces.size(), "a stab leaves it whole");
    Check(b.pieces.size() >= 7, "and gives it joints to fold at: " + Num(static_cast<double>(b.pieces.size())) + " pieces");
    int holes = 0;
    const V3 o = d.at - m.body.origin;
    for (const Cap& w : b.caps) {
        holes += w.wound;
        const V3 q = w.at[0] - o;
        Check(Len(q - d.dir * Dot(q, d.dir)) < 0.05f, "a hole on the blade's line");
    }
    Check(holes == 2 && b.caps.size() == 2, "a hole on both sides");
    if (holes == 2) Check(Dot(b.caps[0].normal, d.dir) < -0.3f && Dot(b.caps[1].normal, d.dir) > 0.3f && Dot(b.caps[1].at[0] - b.caps[0].at[0], d.dir) > 1.0f, "in in front, out at the back");
    c.stab = StabDoes::Tear;
    Check(breaker.Break(p, m.body, d, c, &b, &r) && Bodies(b) >= 2, "`stab tear`: it breaks in two");
    std::printf("tear      %s\n", Say(r, b).c_str());
    Sound(m, b, r, "tear");
    c.stab = StabDoes::Burst;
    Check(breaker.Break(p, m.body, d, c, &b, &r) && b.pieces.size() > 12, "`stab burst`");
    Sound(m, b, r, "stab burst");
}

void TestGun(const Mech& m, const Prepared& p) {
    Breaker breaker;
    const PieceConfig c;
    int joints[2] = {}, pieces[2] = {};
    for (int k = 0; k < 2; ++k) {
        const Case one = Cases(m)[static_cast<size_t>(6 + k)];
        Broken b, again;
        BreakReport r;
        Check(breaker.Break(p, m.body, one.death, c, &b, &r), std::string(one.name) + ": " + r.why);
        std::printf("%-9s %s\n", one.name, Say(r, b).c_str());
        Sound(m, b, r, one.name);
        int big = 0;
        float largest = 0;
        for (const Piece& q : b.pieces) {
            big += q.share > 0.015f;
            largest = std::max(largest, q.share);
        }
        Check(big >= 6 && big <= 14, std::string(one.name) + ": big pieces: " + Num(big));
        Check(r.plates >= 6 && r.plates <= 20, std::string(one.name) + ": plates: " + Num(r.plates));
        Check(largest < 0.45f, std::string(one.name) + ": the largest piece is " + Num(largest));
        joints[k] = r.joints;
        pieces[k] = big;
        // The same enemy breaks the same way; another one does not.
        Breaker fresh;
        fresh.Break(p, m.body, one.death, c, &again, nullptr);
        bool same = again.pieces.size() == b.pieces.size() && again.caps.size() == b.caps.size();
        for (size_t d = 0; same && d < b.parts.size(); ++d) same = again.parts[d].index == b.parts[d].index;
        for (size_t i = 0; same && i < b.caps.size(); ++i) same = std::memcmp(again.caps[i].at.data(), b.caps[i].at.data(), b.caps[i].at.size() * sizeof(V3)) == 0;
        Check(same, std::string(one.name) + ": the same input, the same pieces");
        Death other = one.death;
        other.handle += 1;
        fresh.Break(p, m.body, other, c, &again, nullptr);
        bool differs = again.pieces.size() != b.pieces.size();
        for (size_t d = 0; !differs && d < b.parts.size(); ++d) differs = again.parts[d].index != b.parts[d].index;
        Check(differs, std::string(one.name) + ": another enemy, other pieces");
    }
    Check(joints[0] > joints[1] && joints[1] <= 2, "a rifle leaves more of it together: joints " + Num(joints[0]) + " and " + Num(joints[1]));
    Check(pieces[1] >= pieces[0], "a bazooka makes more pieces");
}

// Bad input is left out; nothing crashes, and what is good still breaks.
void TestBad(const Mech& good) {
    Breaker breaker;
    const PieceConfig c;
    Dice dice(99);
    for (int go = 0; go < 14; ++go) {
        Mech m = good;
        std::string name = "bad input " + Num(go);
        Part& p = m.body.parts[static_cast<size_t>(go % kDrawCount)];
        for (int i = 0; i < 40; ++i) {
            const size_t v = dice.Next() % p.bind.size(), t = dice.Next() % p.index.size();
            switch (go % 7) {
                case 0: p.index[t] = 0xFFFFFFF0u; break;
                case 1: p.bind[v].y = i & 1 ? NAN : INFINITY; break;
                case 2: p.weight[v] = {0, 0, 0, 0}; break;
                case 3: p.weight[v] = {NAN, -1, 7, 0}; break;
                case 4: p.joint[v] = {9999, 9999, 9999, 9999}; break;
                case 5: p.index[t] = p.index[(t + 1) % p.index.size()]; break;
                case 6: p.bind[v] = {1e30f, 0, 0}; break;
            }
        }
        if (go == 9) p.index.resize(p.index.size() - 1);  // half a triangle
        if (go == 10) p.palette.clear();
        if (go == 11) p.weight.clear();
        if (go == 12) p.joint.clear();
        if (go == 13) p.bind.clear();
        Prepared q;
        const bool ready = Prepare(m.body, &q);
        Check(ready, name + ": prepared");
        if (!ready) continue;
        for (const Case& k : Cases(good)) {
            Broken b;
            BreakReport r;
            const bool ok = breaker.Break(q, m.body, k.death, c, &b, &r);
            Check(ok && b.pieces.size() >= 2, name + ", " + k.name + ": " + r.why);
            for (size_t d = 0; ok && d < b.parts.size(); ++d)
                for (const auto& list : b.parts[d].index)
                    for (uint32_t i : list) Check(i < m.body.parts[d].bind.size() + b.parts[d].added.size(), name + ": an index out of range");
            for (const Piece& s : b.pieces) Check(Finite(s.middle) && Finite(s.half), name + ": a place that is no number");
        }
    }
    // Deaths that make no sense, on a good mesh.
    Prepared p;
    Prepare(good.body, &p);
    Broken b;
    BreakReport r;
    Death d = Cases(good)[0].death;
    d.at = {NAN, 0, 0};
    d.normal = {NAN, 1, 0};
    d.dir = {};
    d.strength = NAN;
    Check(breaker.Break(p, good.body, d, c, &b, &r) && Bodies(b) >= 2, "a death with no place and no plane is still a cut");
    d.by = By::Gun;
    Check(breaker.Break(p, good.body, d, c, &b, &r), "a shot from nowhere");
    d.by = By::Other;
    Check(!breaker.Break(p, good.body, d, c, &b, &r) && b.pieces.empty(), "not the player's kill: nothing is broken");
    Mech lost = good;
    lost.body.parts[0].palette[kChest].m[0][3] = NAN;
    d = Cases(good)[0].death;
    Check(!breaker.Break(p, lost.body, d, c, &b, &r) && b.pieces.empty(), "a bone that is nowhere at the death: the game's own picture");
    lost = good;
    lost.body.parts.pop_back();
    Check(!breaker.Break(p, lost.body, d, c, &b, &r), "another mesh than the prepared one");
    Body none;
    Check(!Prepare(none, &p), "no mesh at all");
}

// Faces going with the clock, a mech caught in its bind pose, one draw alone.
void TestOther() {
    Breaker breaker;
    const PieceConfig c;
    Broken b, a;
    BreakReport r, s;
    const Mech m = MakeMech(0.6f), back = MakeMech(0.6f, true);
    Prepared p, q;
    Prepare(m.body, &p);
    Prepare(back.body, &q);
    Check(q.clockwise && !p.clockwise, "faces with the clock are told");
    breaker.Break(p, m.body, Cases(m)[1].death, c, &a, &s);
    Check(breaker.Break(q, back.body, Cases(back)[1].death, c, &b, &r), "a clockwise mech");
    Check(r.pieces == s.pieces && r.capTriangles == s.capTriangles, "comes apart as the other one");
    for (const Cap& cap : b.caps) {
        V3 sum;
        for (size_t i = 0; i + 2 < cap.index.size(); i += 3)
            sum += Cross(cap.at[cap.index[i + 1]] - cap.at[cap.index[i]], cap.at[cap.index[i + 2]] - cap.at[cap.index[i]]);
        Check(Dot(Unit(sum), cap.normal) < -0.99f, "its caps go with the clock too");
    }
    // Captured in its bind pose, every matrix the same: a row's number tells the bones.
    Mech still = MakeMech(0.6f);
    PoseMech(&still, Stance::Bind);
    Prepare(still.body, &p);
    Check(p.bones >= 25, "bones of a mech in its bind pose: " + Num(p.bones));
    PoseMech(&still, Stance::Fight);
    Check(breaker.Break(p, still.body, Cases(still)[0].death, c, &b, &r) && Shares(b).size() <= 5, "prepared in one pose, cut in another");
    Sound(still, b, r, "another pose");
    // Both feet with one matrix, as when nothing of the legs is bent: two bones all the same.
    {
        Mech feet = MakeMech(0.6f);
        for (Part& part : feet.body.parts)
            if (part.palette.size() == kBoneCount) {
                const bool turned = &part == &feet.body.parts[kTrim];
                auto row = [&](int bone) -> M34& { return part.palette[static_cast<size_t>(turned ? kBoneCount - 1 - bone : bone)]; };
                row(kFootR) = row(kToeR) = row(kToeL) = row(kFootL);
            }
        Prepare(feet.body, &p);
        uint32_t left = kNone, right = kNone;
        for (const Prepared::Cell& cell : p.cells) {
            if (cell.hi.y > 1.1f || cell.part >= kWeapon) continue;
            uint32_t& foot = cell.middle.x > 0 ? left : right;
            if (cell.middle.y < 0.6f) foot = foot == kNone || foot == cell.bone ? cell.bone : kNone - 1;
        }
        Check(left < 1000 && right < 1000 && left != right, "two feet with one matrix are two bones: " + Num(left) + " and " + Num(right));
    }
    // Prepared standing, killed fighting: the arm that hung at the hip then is no part of the hip now.
    PoseMech(&still, Stance::Stand);
    Check(Prepare(still.body, &p), "prepared standing");
    PoseMech(&still, Stance::Fight);
    Check(breaker.Break(p, still.body, Cases(still)[0].death, c, &b, &r) && Shares(b).size() <= 5 && Shares(b)[1] > 0.2f, "prepared standing, cut fighting");
}

// Not a mech at all: a tank whose turret never turned, all of it one bone, and a box that is one shell.
void TestTank() {
    Mech m;
    m.body.handle = 77;
    m.body.parts.resize(kDrawCount);
    rv::wrecktest::detail::Maker k{&m, 5};
    k.Box(kArmour, kPelvis, {0, 1.2f, 0}, {1.6f, 0.5f, 3}, 0.9f);
    k.Box(kFrame, kPelvis, {1.7f, 0.6f, 0}, {0.4f, 0.6f, 3.2f});
    k.Box(kFrame, kPelvis, {-1.7f, 0.6f, 0}, {0.4f, 0.6f, 3.2f});
    k.Box(kArmour, kPelvis, {0, 2.2f, -0.4f}, {1.1f, 0.5f, 1.4f}, 0.8f);
    k.Tube(kFrame, kPelvis, {0, 2.2f, 0.8f}, {0, 2.3f, 4.6f}, 0.14f, 0.12f);
    for (int i = 0; i < 8; ++i) k.Box(kTrim, kPelvis, {i & 1 ? 1.0f : -1.0f, 1.8f, 2.4f - 0.6f * i}, {0.2f, 0.12f, 0.2f});
    PoseMech(&m, Stance::Fight);
    Mech box;
    box.body.handle = 78;
    box.body.parts.resize(1);
    rv::wrecktest::detail::Maker one{&box, 5};
    one.Box(kFrame, kPelvis, {0, 2, 0}, {1, 2, 1});
    box.body.parts[0].palette.assign(kBoneCount, M34{});
    Breaker breaker;
    for (const Mech* body : {&m, &box}) {
        Prepared p;
        const std::string name = body == &m ? "tank" : "box";
        Check(Prepare(body->body, &p) && p.bones <= 3, name + ": prepared, bones " + Num(p.bones));
        for (const Death& d : {Kill(*body, By::Sword, {0, 1.6f, 0}, {1, 0, 0}, {0.3f, 1, 0}), Kill(*body, By::Sword, {0, 1.6f, 0}, {0, 0, -1}), Kill(*body, By::Gun, {0, 1.5f, 2}, {0, 0, -1}, {}, 1),
                               Kill(*body, By::Gun, {0, 1.5f, 2}, {0, 0, -1}, {}, 0.3f)}) {
            Broken b;
            BreakReport r;
            Check(breaker.Break(p, body->body, d, {}, &b, &r), name + ": breaks: " + r.why);
            Sound(*body, b, r, name);
            int big = 0;
            for (const Piece& q : b.pieces) big += q.share > 0.04f;
            Check(d.by == By::Gun ? big >= 4 : d.stab ? b.pieces.size() >= 1 && r.newVertices == 0 : big >= 2, name + ": pieces " + Num(big));
        }
    }
}

// A model with thousands of loose little shells: they stay with what they sit on.
void TestRivets() {
    const Mech m = MakeMech(1, false, 1500);
    Prepared p;
    Check(Prepare(m.body, &p) && p.shells > 1500, "a mech with rivets: " + Num(p.shells) + " shells");
    Breaker breaker;
    for (const Case& k : Cases(m)) {
        Broken b;
        BreakReport r;
        Check(breaker.Break(p, m.body, k.death, {}, &b, &r), std::string("rivets, ") + k.name);
        Sound(m, b, r, std::string("rivets, ") + k.name);
        if (k.death.by == By::Sword) Check(Shares(b).back() >= PieceConfig{}.crumb * 0.99f, std::string("rivets, ") + k.name + ": a crumb of its own: " + Num(Shares(b).back()));
        Check(b.pieces.size() <= 36 && (k.death.by == By::Gun || Shares(b).size() <= 8), std::string("rivets, ") + k.name + ": pieces " + Num(static_cast<double>(b.pieces.size())));
    }
}

void Pictures(const std::string& folder) {
    const Mech m = MakeMech(1.4f);
    Prepared p;
    Prepare(m.body, &p);
    Breaker breaker;
    std::vector<Picture> sheet;
    for (const Case& k : Cases(m)) {
        Broken b;
        breaker.Break(p, m.body, k.death, {}, &b, nullptr);
        for (int far_ = 0; far_ < 2; ++far_) {
            // Pushed apart from the wound, so that the faces are seen.
            std::vector<Rigid> at(b.pieces.size());
            const V3 o = k.death.at - m.body.origin;
            std::vector<V3> mid(b.pieces.size());
            std::vector<float> mass(b.pieces.size());
            for (const Piece& q : b.pieces) mid[static_cast<size_t>(q.body)] += q.middle * q.share, mass[static_cast<size_t>(q.body)] += q.share;
            for (size_t i = 0; i < b.pieces.size(); ++i) {
                const size_t body = static_cast<size_t>(b.pieces[i].body);
                const V3 c = mid[body] * (1 / mass[body]);
                at[i].move = far_ ? (c - o) * 0.35f + (Bodies(b) == 1 ? (b.pieces[i].middle - o) * 0.25f : V3{}) : V3{};
            }
            Picture q(400, 400);
            q.Begin({{8, 5.2f, 12}, {0, 4.0f, 0}, 44});
            PaintBroken(&q, m.body, m.look, b, at, 1, far_ != 0);
            sheet.push_back(std::move(q));
        }
    }
    const std::string path = folder + "/break_cuts.png";
    std::printf("%s %s\n", SaveSheet(path, sheet, 4) ? "wrote" : "could NOT write", path.c_str());
}

void Times() {
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    struct Size {
        float detail;
        int rivets;
    };
    for (const Size z : {Size{1, 0}, Size{2, 0}, Size{2.8f, 0}, Size{2, 4000}}) {
        const Mech m = MakeMech(z.detail, false, z.rivets);
        Prepared p;
        const auto t0 = Clock::now();
        Prepare(m.body, &p);
        const auto t1 = Clock::now();
        std::printf("%zu triangles, %zu shells: prepared in %.1f ms\n", m.Triangles(), static_cast<size_t>(p.shells), ms(t0, t1));
        Breaker breaker;
        for (const Case& k : Cases(m)) {
            double least = 1e9, first = 0;
            for (int i = 0; i < 9; ++i) {
                Broken b;
                const auto a = Clock::now();
                breaker.Break(p, m.body, k.death, {}, &b, nullptr);
                const double t = ms(a, Clock::now());
                if (!i) first = t;
                least = std::min(least, t);
            }
            std::printf("  %-9s %.1f ms (the first time %.1f)\n", k.name, least, first);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder;
    bool time = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--png") && i + 1 < argc) folder = argv[++i];
        else if (!std::strcmp(argv[i], "--time")) time = true;
    }
    const Mech m = MakeMech();
    Prepared p;
    Check(Prepare(m.body, &p), "the mech is prepared");
    std::printf("the made-up mech: %zu triangles, %u shells, %u bones, %zu cells, %zu touches, %.1f m\n", m.Triangles(), p.shells, p.bones, p.cells.size(), p.touches.size(), p.size);
    TestPrepare(m, p);
    TestFill();
    TestVolumes();
    TestSword(m, p);
    TestStab(m, p);
    TestGun(m, p);
    TestBad(MakeMech(0.6f));
    TestRivets();
    TestTank();
    TestOther();
    if (time) Times();
    if (!folder.empty()) Pictures(folder);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
