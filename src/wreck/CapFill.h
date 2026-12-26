#pragma once

// The closed face of a cut (docs/WRECK.md "The break and the motion"): the lines the plane drew through a piece's shells, in, triangles
// out.
//
// A mech is no single skin: its shells are stuck into each other, some are open plates with nothing behind them. So nothing here asks
// whether a line closes. Every triangle of the plane asks how far the lines, all together, go round it: the generalized winding number
// (A. Jacobson, L. Kavan, O. Sorkine-Hornung, "Robust Inside-Outside Segmentation using Generalized Winding Numbers", ACM Transactions
// on Graphics 32(4), 2013, https://igl.ethz.ch/projects/winding-number/). More than half round: metal. Closed lines count one each,
// shells in shells fill once, a hollow wall stays hollow, a bent plate alone fills as deep as it is bent, and a front plate and a back
// plate that never meet fill the chest between them. A sheet that is hardly bent stays a sheet.
//
// The triangulation (class Cdt) is Genko's: Fallen Tsushima's (endynamoo/tsushimavr, MIT, same author), src/game/MeshCut.h at commit
// 172b4d2d: points one by one (Lawson 1977), then the lines by flipping what crosses them (S. W. Sloan, "A fast algorithm for generating
// constrained Delaunay triangulations", Computers & Structures 47(3), 1993), on whole numbers; lines that cross are split where they do.
//
// Pure: wreck_break_selftest.

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace rv::wreck::capfill {

struct Pt {
    int64_t x = 0, y = 0;
};

class Cdt {
public:
    struct Tri {
        int v[3];
        int n[3];      // the neighbour across from v[i]
        int16_t w[3];  // the outline's passes along that edge, this triangle on their left
        bool c[3];     // an outline edge
    };
    std::vector<Pt> p;       // 0..2: the frame
    std::vector<Tri> t;
    std::vector<int> wind;

    void Begin() {
        p.clear();
        t.clear();
        of_.clear();
        const int64_t edge_ = int64_t{1} << 28;
        p.push_back({-edge_, -edge_});
        p.push_back({edge_, -edge_});
        p.push_back({0, edge_});
        of_.assign(3, 0);
        t.push_back({{0, 1, 2}, {-1, -1, -1}, {0, 0, 0}, {false, false, false}});
        last_ = 0;
        crossings = 0;
    }
    int crossings = 0;  // outline edges that crossed another
    static constexpr int kMostCrossings = 3000;  // Genko's was 200: a mech's shells are stuck into each other

    static int64_t Orient(const Pt& a, const Pt& b, const Pt& c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    }

    // The point's number (the one already there when it is the same place), or -1.
    int Point(Pt q) {
        int at = Locate(q);
        if (at < 0) return -1;
        int edge = -1;
        for (int i = 0; i < 3; ++i) {
            const Pt& a = p[t[at].v[i]];
            if (a.x == q.x && a.y == q.y) return t[at].v[i];
        }
        for (int i = 0; i < 3; ++i) {
            if (Orient(p[t[at].v[(i + 1) % 3]], p[t[at].v[(i + 2) % 3]], q) == 0) edge = i;
        }
        const int id = static_cast<int>(p.size());
        p.push_back(q);
        of_.push_back(at);
        if (edge < 0) SplitTri(at, id);
        else if (!SplitEdge(at, edge, id)) return -1;
        Settle();
        return id;
    }

    // The outline's edge from a to b, passed `w` times (net). False when it could not be made.
    bool Edge(int a, int b, int w) {
        todo_.clear();
        todo_.push_back({a, b});
        int guard = 0;
        while (!todo_.empty()) {
            if (++guard > 4000) return false;
            const auto e = todo_.back();
            todo_.pop_back();
            if (e.first != e.second && !Straight(e.first, e.second, w)) return false;
        }
        return true;
    }

    bool Winding() {
        wind.assign(t.size(), INT32_MIN);
        stack_.clear();
        for (int i = 0; i < static_cast<int>(t.size()); ++i) {
            if (t[i].v[0] < 3 || t[i].v[1] < 3 || t[i].v[2] < 3) {
                wind[i] = 0;
                stack_.push_back(i);
            }
        }
        while (!stack_.empty()) {
            const int i = stack_.back();
            stack_.pop_back();
            for (int k = 0; k < 3; ++k) {
                const int o = t[i].n[k];
                if (o < 0 || wind[o] != INT32_MIN) continue;
                wind[o] = wind[i] - t[i].w[k];
                stack_.push_back(o);
            }
        }
        return true;
    }

private:
    std::vector<int> of_;  // a triangle of each point
    std::vector<int> stack_;
    std::vector<std::pair<int, int>> check_, todo_, cross_, fresh_;
    int last_ = 0;

    int Slot(int tri, int v) const { return t[tri].v[0] == v ? 0 : t[tri].v[1] == v ? 1 : 2; }
    int Across(int tri, int from) const { return t[tri].n[0] == from ? 0 : t[tri].n[1] == from ? 1 : 2; }
    void Point_(int tri) {
        for (int k = 0; k < 3; ++k) of_[t[tri].v[k]] = tri;
    }
    void Meet(int a, int was, int now) {
        if (a >= 0) t[a].n[Across(a, was)] = now;
    }

    int Locate(Pt q) {
        int at = last_ < static_cast<int>(t.size()) ? last_ : 0;
        for (int step = 0; step < 4 * static_cast<int>(t.size()) + 16; ++step) {
            int go = -1;
            for (int k = 0; k < 3 && go < 0; ++k) {
                const int i = (k + step) % 3;  // turning the first edge asked breaks a walk in circles
                if (Orient(p[t[at].v[(i + 1) % 3]], p[t[at].v[(i + 2) % 3]], q) < 0) go = i;
            }
            if (go < 0) return last_ = at;
            at = t[at].n[go];
            if (at < 0) return -1;
        }
        return -1;
    }

    void SplitTri(int a, int id) {
        const Tri o = t[a];
        const int b = static_cast<int>(t.size()), c = b + 1;
        // a: id, v1, v2 (across from v0); b: id, v2, v0; c: id, v0, v1.
        t[a] = {{id, o.v[1], o.v[2]}, {o.n[0], b, c}, {o.w[0], 0, 0}, {o.c[0], false, false}};
        t.push_back({{id, o.v[2], o.v[0]}, {o.n[1], c, a}, {o.w[1], 0, 0}, {o.c[1], false, false}});
        t.push_back({{id, o.v[0], o.v[1]}, {o.n[2], a, b}, {o.w[2], 0, 0}, {o.c[2], false, false}});
        Meet(o.n[1], a, b);
        Meet(o.n[2], a, c);
        Point_(a);
        Point_(b);
        Point_(c);
        check_.push_back({a, id});
        check_.push_back({b, id});
        check_.push_back({c, id});
    }

    // The edge across from t[a].v[i] split at `id` (on it, or beside it by the rounding).
    bool SplitEdge(int a, int i, int id) {
        const int o = t[a].n[i];
        if (o < 0) return false;
        const Tri A = t[a], B = t[o];
        const int j = Across(o, a);
        const int top = A.v[i], r = A.v[(i + 1) % 3], l = A.v[(i + 2) % 3], bot = B.v[j];
        // A: top r l; B: bot l r. Four: top r id, top id l, bot l id, bot id r, each the right way round.
        const Pt q = p[id];
        if (Orient(p[top], p[r], q) <= 0 || Orient(p[top], q, p[l]) <= 0 || Orient(p[bot], p[l], q) <= 0 ||
            Orient(p[bot], q, p[r]) <= 0) {
            return false;
        }
        const int a2 = static_cast<int>(t.size()), o2 = a2 + 1;
        const int nRight = A.n[(i + 2) % 3], nLeft = A.n[(i + 1) % 3];  // across from l: (top, r); from r: (l, top)
        const int mLeft = B.n[(j + 2) % 3], mRight = B.n[(j + 1) % 3];  // across from r: (bot, l); from l: (r, bot)
        const int16_t w = A.w[i], wR = A.w[(i + 2) % 3], wL = A.w[(i + 1) % 3], uL = B.w[(j + 2) % 3], uR = B.w[(j + 1) % 3];
        const bool c = A.c[i], cR = A.c[(i + 2) % 3], cL = A.c[(i + 1) % 3], dL = B.c[(j + 2) % 3], dR = B.c[(j + 1) % 3];
        const int16_t back = static_cast<int16_t>(-w);
        t[a] = {{top, r, id}, {o2, a2, nRight}, {w, 0, wR}, {c, false, cR}};
        t[o] = {{bot, l, id}, {a2, o2, mLeft}, {back, 0, uL}, {c, false, dL}};
        t.push_back({{top, id, l}, {o, nLeft, a}, {w, wL, 0}, {c, cL, false}});
        t.push_back({{bot, id, r}, {a, mRight, o}, {back, uR, 0}, {c, dR, false}});
        Meet(nLeft, a, a2);
        Meet(mRight, o, o2);
        Point_(a);
        Point_(o);
        Point_(a2);
        Point_(o2);
        // The outer edges are each across from `id`.
        for (int k : {a, o, a2, o2}) check_.push_back({k, id});
        return true;
    }

    // The edge across from t[a].v[i] turned: a gets (v, r, q), its neighbour (v, q, l). False when it cannot be.
    bool Flip(int a, int i) {
        const int o = t[a].n[i];
        if (o < 0 || t[a].c[i]) return false;
        const Tri A = t[a], B = t[o];
        const int j = Across(o, a);
        const int v = A.v[i], r = A.v[(i + 1) % 3], l = A.v[(i + 2) % 3], q = B.v[j];
        if (Orient(p[v], p[r], p[q]) <= 0 || Orient(p[v], p[q], p[l]) <= 0) return false;
        const int nR = (i + 2) % 3, nL = (i + 1) % 3;  // in A: across from l is (v, r); from r is (l, v)
        const int mL = (j + 2) % 3, mR = (j + 1) % 3;  // in B (q, l, r): across from r is (q, l); from l is (r, q)
        t[a] = {{v, r, q}, {B.n[mR], o, A.n[nR]}, {B.w[mR], 0, A.w[nR]}, {B.c[mR], false, A.c[nR]}};
        t[o] = {{v, q, l}, {B.n[mL], A.n[nL], a}, {B.w[mL], A.w[nL], 0}, {B.c[mL], A.c[nL], false}};
        Meet(B.n[mR], o, a);
        Meet(A.n[nL], a, o);
        Point_(a);
        Point_(o);
        return true;
    }

    bool InCircle(int a, int b, int c, int d) const {
        const double ax = static_cast<double>(p[a].x - p[d].x), ay = static_cast<double>(p[a].y - p[d].y);
        const double bx = static_cast<double>(p[b].x - p[d].x), by = static_cast<double>(p[b].y - p[d].y);
        const double cx = static_cast<double>(p[c].x - p[d].x), cy = static_cast<double>(p[c].y - p[d].y);
        const double al = ax * ax + ay * ay, bl = bx * bx + by * by, cl = cx * cx + cy * cy;
        const double x = al * (bx * cy - by * cx), y = bl * (ax * cy - ay * cx), z = cl * (ax * by - ay * bx);
        // Clearly inside only: a tie must not flip for ever.
        return x - y + z > 1.0e-9 * (std::fabs(x) + std::fabs(y) + std::fabs(z));
    }

    void Settle() {
        int guard = 0;
        while (!check_.empty() && ++guard < 100000) {
            const auto e = check_.back();
            check_.pop_back();
            const int a = e.first;
            if (t[a].v[0] != e.second && t[a].v[1] != e.second && t[a].v[2] != e.second) continue;
            const int i = Slot(a, e.second), o = t[a].n[i];
            if (o < 0 || t[a].c[i]) continue;
            const int q = t[o].v[Across(o, a)];
            if (!InCircle(t[a].v[0], t[a].v[1], t[a].v[2], q)) continue;
            if (Flip(a, i)) {
                check_.push_back({a, e.second});
                check_.push_back({o, e.second});
            }
        }
        check_.clear();
    }

    // The triangle with the edge a -> b (b after a, round it), or -1; `slot`: the corner across from it.
    int WithEdge(int a, int b, int* slot) const {
        const int first = of_[a];
        int at = first;
        for (int guard = 0; at >= 0 && guard < 100000; ++guard) {
            const int i = Slot(at, a);
            if (t[at].v[(i + 1) % 3] == b) {
                *slot = (i + 2) % 3;
                return at;
            }
            at = t[at].n[(i + 1) % 3];
            if (at == first) return -1;
        }
        // A corner of the frame: its triangles do not go all the way round. The rest of them, the other way.
        at = first;
        for (int guard = 0; at >= 0 && guard < 100000; ++guard) {
            const int i = Slot(at, a);
            if (t[at].v[(i + 1) % 3] == b) {
                *slot = (i + 2) % 3;
                return at;
            }
            at = t[at].n[(i + 2) % 3];
        }
        return -1;
    }

    void Mark(int tri, int slot, int w) {
        t[tri].c[slot] = true;
        t[tri].w[slot] = static_cast<int16_t>(t[tri].w[slot] + w);
        const int o = t[tri].n[slot];
        if (o >= 0) {
            const int j = Across(o, tri);
            t[o].c[j] = true;
            t[o].w[j] = static_cast<int16_t>(t[o].w[j] - w);
        }
    }

    bool Straight(int a, int b, int w) {
        int slot = 0;
        int e = WithEdge(a, b, &slot);
        if (e >= 0) return Mark(e, slot, w), true;
        // The triangle round a that the line leaves through.
        const Pt A = p[a], B = p[b];
        const int first = of_[a];
        int at = first, r = -1, l = -1;
        for (int guard = 0; guard < 100000; ++guard) {
            const int i = Slot(at, a), v1 = t[at].v[(i + 1) % 3], v2 = t[at].v[(i + 2) % 3];
            const int64_t o1 = Orient(A, p[v1], B), o2 = Orient(A, p[v2], B);
            if (o1 == 0 && (p[v1].x - A.x) * (B.x - A.x) + (p[v1].y - A.y) * (B.y - A.y) > 0) {
                todo_.push_back({v1, b});  // straight through a point
                todo_.push_back({a, v1});
                return true;
            }
            if (o1 > 0 && o2 < 0) {
                r = v1;
                l = v2;
                break;
            }
            at = t[at].n[(i + 1) % 3];
            if (at < 0 || at == first) return false;
        }
        if (r < 0) return false;
        cross_.clear();
        fresh_.clear();
        int to = b;
        for (int guard = 0;; ++guard) {
            if (guard > 100000) return false;
            const int i = 3 - Slot(at, r) - Slot(at, l);
            if (t[at].c[i]) return Crossing(at, i, r, l, a, b);
            cross_.push_back({r, l});
            const int o = t[at].n[i];
            if (o < 0) return false;
            const int v = t[o].v[Across(o, at)];
            at = o;
            if (v == b) break;
            const int64_t s = Orient(A, B, p[v]);
            if (s == 0) {
                to = v;
                break;
            }
            if (s > 0) l = v;
            else r = v;
        }
        // Flip until nothing crosses a -> to.
        const Pt T = p[to];
        size_t head = 0;
        for (int guard = 0; head < cross_.size(); ++guard) {
            if (guard > 200000) return false;
            const auto c = cross_[head++];
            int s = 0;
            const int x = WithEdge(c.first, c.second, &s);
            if (x < 0) return false;
            const int o = t[x].n[s];
            const int v = t[x].v[s], q = t[o].v[Across(o, x)];
            if (!Flip(x, s)) {
                cross_.push_back(c);
                continue;
            }
            const int64_t sv = Orient(A, T, p[v]), sq = Orient(A, T, p[q]);
            if (v != a && v != to && q != a && q != to && ((sv > 0 && sq < 0) || (sv < 0 && sq > 0))) {
                cross_.push_back(sv < 0 ? std::make_pair(v, q) : std::make_pair(q, v));
            } else {
                fresh_.push_back({v, q});
            }
        }
        e = WithEdge(a, to, &slot);
        if (e < 0) return false;
        Mark(e, slot, w);
        // The triangles the flips left, better shaped again.
        for (const auto& f : fresh_) {
            int s = 0;
            const int x = WithEdge(f.first, f.second, &s);
            if (x < 0 || t[x].c[s] || t[x].n[s] < 0) continue;
            const int o = t[x].n[s];
            if (InCircle(t[x].v[0], t[x].v[1], t[x].v[2], t[o].v[Across(o, x)])) Flip(x, s);
        }
        if (to != b) todo_.push_back({to, b});
        return true;
    }

    // a -> b meets the outline edge r - l: a point where they cross, on both.
    bool Crossing(int at, int slot, int r, int l, int a, int b) {
        if (++crossings > kMostCrossings) return false;
        const Pt A = p[a], B = p[b], R = p[r], L = p[l];
        const double d1 = static_cast<double>(Orient(A, B, L)), d2 = static_cast<double>(Orient(A, B, R));
        const double u = d1 / (d1 - d2);  // from L to R
        Pt q{L.x + std::llround(u * static_cast<double>(R.x - L.x)), L.y + std::llround(u * static_cast<double>(R.y - L.y))};
        const bool atL = q.x == L.x && q.y == L.y, atR = q.x == R.x && q.y == R.y;
        int id;
        if (atL || atR) {
            id = atL ? l : r;
        } else {
            id = static_cast<int>(p.size());
            p.push_back(q);
            of_.push_back(at);
            if (!SplitEdge(at, slot, id)) {
                p.pop_back();
                of_.pop_back();
                id = u < 0.5 ? l : r;
            } else {
                Settle();
            }
        }
        if (id == a || id == b) return false;
        todo_.push_back({id, b});
        todo_.push_back({a, id});
        return true;
    }
};

struct P2 {
    float x = 0, y = 0;
};
// One line the plane drew, in the plane, metres; the metal on its left.
struct Line {
    std::vector<P2> at;
    std::vector<float> lift;      // metres out of the plane, one a point; may be empty (a clean cut)
    bool closed = false;
};
struct Face {
    std::vector<P2> at;
    std::vector<uint32_t> index;  // counter-clockwise
    std::vector<float> edge;      // one a point: metres to the rim
    std::vector<float> lift;      // one a point, as the lines had it; NAN: a point of our own
    float area = 0;
    int openFilled = 0;           // open lines with metal on their inner side
    int openLeft = 0;             // ... and the rest: sheets
};

class Filler {
public:
    // False: nothing is to be filled (sheets alone), or it could not be done.
    bool Fill(const std::vector<Line>& lines, float inner, Face* out) {
        *out = Face{};
        P2 lo{1e9f, 1e9f}, hi{-1e9f, -1e9f};
        size_t points = 0;
        for (const Line& l : lines)
            for (P2 p : l.at) {
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
                ++points;
            }
        const float wide = std::max(hi.x - lo.x, hi.y - lo.y);
        if (points < 3 || !(wide > 1e-4f)) return false;
        mid_ = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f};
        scale_ = static_cast<double>(1 << 21) / wide;  // the frame is 2^28 away: a long way off
        cdt_.Begin();
        chords_.clear();
        lift_.assign(3, NAN);
        for (const Line& l : lines) Add(l);
        // Points inside, so that the light on the face has somewhere to rise to. They lie off the lines' own places.
        if (inner > 0) {
            const float step = std::max(inner, wide / 24);
            int row = 0;
            for (float y = lo.y + step * 0.6f; y < hi.y; y += step * 0.87f, ++row)
                for (float x = lo.x + step * (row & 1 ? 0.9f : 0.4f); x < hi.x; x += step) cdt_.Point(At({x, y}));
        }
        cdt_.Winding();
        const size_t n = cdt_.t.size();
        in_.assign(n, 0);
        for (size_t i = 0; i < n; ++i) {
            const Cdt::Tri& t = cdt_.t[i];
            if (t.v[0] < 3 || t.v[1] < 3 || t.v[2] < 3 || cdt_.wind[i] == INT32_MIN) continue;
            const P2 a = Of(t.v[0]), b = Of(t.v[1]), c = Of(t.v[2]), m{(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3};
            float w = static_cast<float>(cdt_.wind[i]);
            for (const Chord& h : chords_) w -= Angle(h.from, h.to, m) * (1 / 6.2831853f);
            in_[i] = w > 0.5f;
        }
        std::vector<uint32_t>& number = number_;
        number.assign(cdt_.p.size(), UINT32_MAX);
        rim_.clear();
        onRim_.clear();
        for (size_t i = 0; i < n; ++i) {
            if (!in_[i]) continue;
            const Cdt::Tri& t = cdt_.t[i];
            const P2 a = Of(t.v[0]), b = Of(t.v[1]), c = Of(t.v[2]);
            out->area += 0.5f * ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
            for (int k = 0; k < 3; ++k) {
                uint32_t& to = number[t.v[k]];
                if (to == UINT32_MAX) {
                    to = static_cast<uint32_t>(out->at.size());
                    out->at.push_back(Of(t.v[k]));
                    out->lift.push_back(static_cast<size_t>(t.v[k]) < lift_.size() ? lift_[t.v[k]] : NAN);
                }
                out->index.push_back(to);
                const int o = t.n[k];
                if (o >= 0 && in_[o]) continue;
                rim_.push_back({Of(t.v[(k + 1) % 3]), Of(t.v[(k + 2) % 3])});
                onRim_.push_back(t.v[(k + 1) % 3]);
                onRim_.push_back(t.v[(k + 2) % 3]);
            }
        }
        for (Chord& h : chords_) (Beside(h) ? out->openFilled : out->openLeft)++;
        if (out->index.empty()) return false;
        out->edge.assign(out->at.size(), -1.0f);
        for (int v : onRim_) out->edge[number[v]] = 0;
        for (size_t i = 0; i < out->at.size(); ++i) {
            if (out->edge[i] == 0) continue;
            float least = 1e9f;
            for (const auto& r : rim_) least = std::min(least, Off(r.first, r.second, out->at[i]));
            out->edge[i] = std::sqrt(least);
        }
        return true;
    }

private:
    struct Chord {
        P2 from, to;  // what closes an open line: from its end to its start
        P2 beside;    // a little to the left of the middle of the line
    };
    Pt At(P2 p) const { return {std::llround((p.x - mid_.x) * scale_), std::llround((p.y - mid_.y) * scale_)}; }
    P2 Of(int v) const { return {static_cast<float>(cdt_.p[v].x / scale_) + mid_.x, static_cast<float>(cdt_.p[v].y / scale_) + mid_.y}; }
    // The angle the way from a to b covers, seen from m; against the clock is over 0.
    static float Angle(P2 a, P2 b, P2 m) {
        const float ax = a.x - m.x, ay = a.y - m.y, bx = b.x - m.x, by = b.y - m.y;
        return std::atan2(ax * by - ay * bx, ax * bx + ay * by);
    }
    static float Off(P2 a, P2 b, P2 p) {  // squared
        const float dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
        const float t = l > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / l, 0.0f, 1.0f) : 0;
        const float x = a.x + dx * t - p.x, y = a.y + dy * t - p.y;
        return x * x + y * y;
    }
    void Add(const Line& l) {
        const size_t n = l.at.size();
        if (n < 2) return;
        int first = -1, last = -1;
        for (size_t i = 0; i < n; ++i) {
            const int v = cdt_.Point(At(l.at[i]));
            if (v < 0) continue;
            if (static_cast<size_t>(v) >= lift_.size()) lift_.resize(static_cast<size_t>(v) + 1, NAN);
            lift_[v] = i < l.lift.size() ? l.lift[i] : 0.0f;
            if (last >= 0 && v != last) cdt_.Edge(last, v, 1);
            if (first < 0) first = v;
            last = v;
        }
        if (first < 0 || first == last) return;
        cdt_.Edge(last, first, 1);
        if (l.closed) return;
        Chord h{l.at.back(), l.at.front(), {}};
        const P2 a = l.at[(n - 1) / 2], b = l.at[(n - 1) / 2 + 1];
        const float dx = b.x - a.x, dy = b.y - a.y, d = std::max(std::sqrt(dx * dx + dy * dy), 1e-6f);
        h.beside = {(a.x + b.x) * 0.5f - dy / d * 0.004f, (a.y + b.y) * 0.5f + dx / d * 0.004f};
        chords_.push_back(h);
    }
    bool Beside(const Chord& h) const {
        for (size_t i = 0; i < cdt_.t.size(); ++i) {
            if (!in_[i]) continue;
            const Cdt::Tri& t = cdt_.t[i];
            const P2 a = Of(t.v[0]), b = Of(t.v[1]), c = Of(t.v[2]), m = h.beside;
            auto left = [&](P2 p, P2 q) { return (q.x - p.x) * (m.y - p.y) - (q.y - p.y) * (m.x - p.x) >= 0; };
            if (left(a, b) && left(b, c) && left(c, a)) return true;
        }
        return false;
    }

    Cdt cdt_;
    std::vector<Chord> chords_;
    std::vector<uint8_t> in_;
    std::vector<uint32_t> number_;
    std::vector<std::pair<P2, P2>> rim_;
    std::vector<int> onRim_;
    std::vector<float> lift_;
    P2 mid_;
    double scale_ = 1;
};

}  // namespace rv::wreck::capfill
