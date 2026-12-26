#pragma once

// A killed enemy's mesh comes apart (docs/WRECK.md "The break and the motion"): a Death and a Body in, Broken out.
//
//   Prepared p;  Prepare(body, &p);                               // when the mesh is captured (wreck/ShellPrep.h)
//   Breaker b;   b.Break(p, body, death, config, &broken, &say);  // at the death, with that moment's palettes; some milliseconds
//
//   The sword cuts by the plane of the real blade, through every shell, as posed. What still hangs together on a side is one BODY:
//   shells that touch, shells of one bone, and whatever is left goes with its nearest. So a cut at the waist gives a mech's two halves
//   (and the hands that hung below it), not forty loose plates. Each body is then a few PIECES at its own joints, so that the legs can
//   buckle and the arms swing: pieces with one Piece::body are held by Broken::joints.
//   A stab leaves it whole: pieces and joints as above, and a glowing hole where the blade went in and where it came out.
//   A gun bursts it: the limbs apart, the largest ones torn across once or twice by rough planes, small plates thrown off. The weaker
//   the shot, the more still hangs together.
//
// Cutting in the posed space, one weld at a time so that no seam opens, is as in Genko: Fallen Tsushima (endynamoo/tsushimavr, MIT, same
// author, src/game/MeshCut.h at commit 172b4d2d, docs/MESH-CUT.md); the code is new, as mechs are many shells and not one skin.
//
// Pure, one thread at a time, the same input gives the same output: wreck_break_selftest.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "wreck/CapFill.h"
#include "wreck/PieceConfig.h"
#include "wreck/ShellPrep.h"
#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

struct BreakReport {
    const char* why = "";         // when nothing was broken
    int cells = 0, cutCells = 0;  // shells (by bone), and those a plane went through
    int cuts = 0, bodies = 0, pieces = 0, plates = 0, joints = 0;
    int newVertices = 0, triangles = 0, capTriangles = 0;
    int lines = 0;                // the lines the planes drew through the shells, both sides together
    int closed = 0;               // ... that close: capped
    int filled = 0;               // ... that do not, with metal on their inner side all the same
    int open = 0;                 // ... that do not, and stay sheets
    int capless = 0;              // faces that could not be made
    float moved = 0;              // m: how far the sword's plane was brought nearer to the middle
    float smaller = 0;            // 0..1: the share of the smaller side of the first cut
};

class Breaker {
public:
    // False: nothing is broken (`say->why`), and the enemy is drawn as the game draws it.
    bool Break(const Prepared& p, const Body& body, const Death& death, const PieceConfig& config, Broken* out, BreakReport* say = nullptr) {
        BreakReport none;
        r_ = say ? say : &none;
        *r_ = BreakReport{};
        *out = Broken{};
        p_ = &p;
        b_ = &body;
        d_ = &death;
        c_ = &config;
        o_ = out;
        auto no = [&](const char* why) {
            r_->why = why;
            *out = Broken{};
            return false;
        };
        if (death.by == By::Other) return no("not by the player");
        if (!p.Fits(body)) return no("not the mesh that was prepared");
        if (!Pose()) return no("a bone is nowhere");
        out->handle = body.handle;
        at_ = Finite(death.at) && Len2(death.at) > 0 ? death.at - body.origin : middle_;
        if (!Finite(at_) || Len(at_ - middle_) > 3 * p.size) at_ = middle_;
        dir_ = Unit(Finite(death.dir) ? death.dir : V3{}, {0, 0, 1});
        dice_ = Dice(death.handle ? death.handle : body.handle);
        Begin();
        const bool sword = death.by == By::Sword;
        power_ = std::clamp(std::isfinite(death.strength) ? death.strength : 1.0f, 0.0f, 1.0f);
        if (sword && (!death.stab || config.stab == StabDoes::Tear)) out->fall = Fall::Cut;
        else if (sword ? config.stab == StabDoes::Fold : power_ < config.fold) out->fall = Fall::Fold;
        else out->fall = Fall::Burst;
        if (out->fall == Fall::Cut) Slash();
        else if (out->fall == Fall::Fold) Fold(sword);
        else Burst();
        if (frags_.empty() || pieces_ < 1) return no("nothing came of it");
        Finish();
        return true;
    }

private:
    static constexpr float kOn = 2e-4f;      // m: so near the plane is on it
    static constexpr int kMostCuts = 10;

    struct Tri {
        uint32_t part, v[3];
    };
    // A plane, rough or clean: h(place) = how far above it.
    struct Blade {
        V3 at, n{0, 1, 0}, u, w;  // u, w: in the plane
        float rough = 0, wave = 1;
        V3 k[3];                  // the roughness: x, y the wave's ways in the plane, z its phase
        void Make(V3 through, V3 normal) {
            at = through;
            n = normal;
            u = Aside(n);
            w = Cross(n, u);
        }
        float Lift(float x, float y) const {
            if (rough <= 0) return 0;
            float s = 0;
            for (int i = 0; i < 3; ++i) s += std::sin((k[i].x * x + k[i].y * y) * wave + k[i].z) * (i == 0 ? 0.5f : 0.3f);
            return s * rough;
        }
        float operator()(V3 p) const {
            const V3 q = p - at;
            return Dot(q, n) - (rough > 0 ? Lift(Dot(q, u), Dot(q, w)) : 0.0f);
        }
    };
    // A cell, or what a cut left of one in one part.
    struct Frag {
        uint32_t cell = 0;
        bool whole = true;
        std::array<int8_t, kMostCuts> side{};  // of each cut: above it 1, below it -1, 0: it was not in it
        uint32_t root = 0;                     // a cut one's: which connected part of its shell
        uint32_t first = 0, count = 0;         // a cut one's triangles, of tris_
        float mass = 0;
        V3 middle, lo, hi;
        int body = 0, piece = 0;
        bool lost = false;                     // too small for a side of its own: it stays with the other side
    };
    struct Met {  // a touch's places at the death, by either cell
        V3 a[Prepared::Touch::kMost], b[Prepared::Touch::kMost], mid;
    };
    struct Edge {
        int a, b;
        float strength;
        V3 at;
    };
    struct Seg {
        uint32_t from, to;  // welds; the face on the left
        int frag, cut;
        int8_t side;
    };

    // ---- The pose at the death ------------------------------------------------------------------------------------------

    bool Pose() {
        const Prepared& p = *p_;
        const size_t n = p.skins.size();
        posed_.resize(n);
        lo_ = {1e9f, 1e9f, 1e9f};
        hi_ = -lo_;
        for (size_t i = 0; i < n; ++i) {
            const Prepared::Skin& s = p.skins[i];
            const Part& part = b_->parts[s.part];
            const V3 at = PosedAt(part.palette, s, part.bind[s.vertex]);
            posed_[i] = at;
            lo_ = Least(lo_, at);
            hi_ = Most(hi_, at);
            if (!(std::fabs(at.x) + std::fabs(at.y) + std::fabs(at.z) < 4000)) return false;
        }
        middle_ = (lo_ + hi_) * 0.5f;
        size_ = std::max({hi_.x - lo_.x, hi_.y - lo_.y, hi_.z - lo_.z, 0.01f});
        return size_ < 20 * p.size;
    }

    void Begin() {
        const Prepared& p = *p_;
        frags_.clear();
        tris_.clear();
        segs_.clear();
        blades_.clear();
        void_.clear();
        loose_.clear();
        wounds_.clear();
        pieces_ = 0;
        extra_.assign(p.order.size(), {});
        o_->parts.assign(p.order.size(), {});
        if (vert_.size() < p.order.size()) vert_.resize(p.order.size());
        for (size_t d = 0; d < p.order.size(); ++d) vert_[d].Clear(1024);
        frags_.reserve(p.cells.size() + 256);
        for (uint32_t c = 0; c < p.cells.size(); ++c) {
            Frag f;
            f.cell = c;
            f.mass = p.cells[c].mass;
            f.middle = Apply(b_->parts[p.cells[c].part].palette[p.cells[c].row], p.cells[c].middle);
            Box(p.cells[c], &f);
            frags_.push_back(f);
        }
        r_->cells = static_cast<int>(p.cells.size());
        met_.resize(p.touches.size());
        for (size_t i = 0; i < p.touches.size(); ++i) {
            const Prepared::Touch& t = p.touches[i];
            const Prepared::Cell &A = p.cells[t.a], &B = p.cells[t.b];
            const M34 &ma = b_->parts[A.part].palette[A.row], &mb = b_->parts[B.part].palette[B.row];
            Met& m = met_[i];
            m.mid = {};
            for (int k = 0; k < t.samples; ++k) {
                m.a[k] = Apply(ma, t.atA[k]);
                m.b[k] = Apply(mb, t.atB[k]);
                m.mid += (m.a[k] + m.b[k]) * (0.5f / static_cast<float>(t.samples));
            }
        }
        Link();
    }
    void Box(const Prepared::Cell& cell, Frag* f) const {
        f->lo = {1e9f, 1e9f, 1e9f};
        f->hi = -f->lo;
        for (uint32_t w : cell.out) {
            f->lo = Least(f->lo, posed_[w]);
            f->hi = Most(f->hi, posed_[w]);
        }
    }
    uint32_t WeldOf(uint32_t part, uint32_t v) const {
        const std::vector<uint32_t>& base = p_->weldOf[part];
        return v < base.size() ? base[v] : extra_[part][v - base.size()];
    }
    template <class F>
    void Triangles(const Frag& f, F each) const {
        if (!f.whole) {
            for (uint32_t i = f.first; i < f.first + f.count; ++i) each(tris_[i]);
            return;
        }
        for (const Prepared::Range& r : p_->cells[f.cell].ranges) {
            const uint32_t* v = &p_->order[r.part][r.first];
            for (uint32_t i = 0; i < r.count; i += 3) each(Tri{r.part, {v[i], v[i + 1], v[i + 2]}});
        }
    }

    // ---- One cut --------------------------------------------------------------------------------------------------------

    // The frags of `which` (all of them in the cut) by the blade. Their `side` of this cut is set; those it goes through are replaced.
    // The mass of a cut shell: the sum of its triangles' tetrahedra from a point IN the plane, where the cut face counts nothing.
    int Split(const Blade& blade, std::vector<int> which) {
        const Prepared& p = *p_;
        const int cut = static_cast<int>(blades_.size());
        blades_.push_back(blade);
        void_.push_back(0);
        dist_.resize(posed_.size());
        std::vector<uint8_t> through(p.shells, 0);  // the shell is met: all its cells go triangle by triangle
        for (int i : which) {
            Frag& f = frags_[i];
            float least = 1e9f, most = -1e9f;
            auto look = [&](uint32_t w) {
                const float h = blade(posed_[w]), d = std::fabs(h) < kOn ? 0.0f : h;
                dist_[w] = d;
                least = std::min(least, d);
                most = std::max(most, d);
            };
            if (f.whole) {
                const Prepared::Cell& cell = p.cells[f.cell];
                for (uint32_t k = cell.firstWeld; k < cell.firstWeld + cell.welds; ++k) look(p.cellWelds[k]);
            } else {
                Triangles(f, [&](const Tri& t) {
                    for (uint32_t v : t.v) look(WeldOf(t.part, v));
                });
            }
            f.side[cut] = least >= 0 ? int8_t{1} : most <= 0 ? int8_t{-1} : int8_t{0};
            if (!f.side[cut]) through[p.cells[f.cell].shell] = 1;
        }
        up_.Reset(posed_.size());
        down_.Reset(posed_.size());
        weld_.Clear(2048);
        fresh_.clear();
        const size_t firstSeg = segs_.size();
        std::vector<int> gone;
        for (int i : which) {
            const Prepared::Cell& cell = p.cells[frags_[i].cell];
            if (!through[cell.shell]) continue;
            ++r_->cutCells;
            gone.push_back(i);
            const Frag f = frags_[i];
            Triangles(f, [&](const Tri& t) { SplitOne(t, i, cut, cell.sign); });
        }
        // What is new, by cell, side and connected part.
        const size_t old = frags_.size();
        std::vector<uint32_t> quick[2];
        quick[0].assign(posed_.size(), kNone);
        quick[1].assign(posed_.size(), kNone);
        pair_.Clear(256);
        for (Fresh& t : fresh_) {
            const int s = t.side > 0;
            const uint32_t root = (s ? up_ : down_).Of(WeldOf(t.t.part, t.t.v[0]));
            uint32_t& q = quick[s][root];
            if (q == kNone || frags_[q].cell != frags_[t.from].cell) {
                uint32_t& n = pair_.At(detail::Key(root, frags_[t.from].cell) ^ (static_cast<uint64_t>(s) << 63));
                if (n == kNone) {
                    n = static_cast<uint32_t>(frags_.size());
                    Frag f = frags_[t.from];
                    f.whole = false;
                    f.side[cut] = static_cast<int8_t>(t.side);
                    f.root = root;
                    f.count = 0;
                    frags_.push_back(f);
                }
                q = n;
            }
            t.to = q;
            ++frags_[q].count;
        }
        uint32_t next = static_cast<uint32_t>(tris_.size());
        for (size_t i = old; i < frags_.size(); ++i) {
            frags_[i].first = next;
            next += frags_[i].count;
            frags_[i].count = 0;
        }
        tris_.resize(next);
        for (const Fresh& t : fresh_) {
            Frag& f = frags_[t.to];
            tris_[f.first + f.count++] = t.t;
        }
        // The lines, now that the parts have their numbers.
        for (size_t i = firstSeg; i < segs_.size(); ++i) {
            Seg& s = segs_[i];
            s.frag = static_cast<int>(quick[s.side > 0][(s.side > 0 ? up_ : down_).Of(s.from)]);
        }
        Weigh(old, blade.at, gone);
        // The cut ones are gone; the lines of an earlier cut that went through them belong to their halves.
        if (!gone.empty()) Leave(gone, old, firstSeg);
        return cut;
    }

    struct Fresh {
        Tri t;
        int from;
        int side;
        uint32_t to = 0;
    };
    void Give(const Tri& t, int from, int cut, int side, float sign) {
        uint32_t w[3];
        for (int k = 0; k < 3; ++k) w[k] = WeldOf(t.part, t.v[k]);
        if (w[0] == w[1] || w[1] == w[2] || w[2] == w[0]) return;
        detail::Sets& s = side > 0 ? up_ : down_;
        s.Join(w[0], w[1]);
        s.Join(w[0], w[2]);
        fresh_.push_back({t, from, side});
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = w[k], b = w[(k + 1) % 3];
            if (dist_[a] != 0 || dist_[b] != 0) continue;
            // The face's own rim goes the other way than the surface's.
            segs_.push_back(sign > 0 ? Seg{b, a, 0, cut, static_cast<int8_t>(side)} : Seg{a, b, 0, cut, static_cast<int8_t>(side)});
        }
    }
    void SplitOne(const Tri& t, int from, int cut, float sign) {
        uint32_t w[3];
        int up = 0, down = 0;
        for (int k = 0; k < 3; ++k) {
            w[k] = WeldOf(t.part, t.v[k]);
            up += dist_[w[k]] > 0;
            down += dist_[w[k]] < 0;
        }
        if (!down && !up) {  // it lies in the plane: a face of what is behind it
            const V3 n = Cross(posed_[w[1]] - posed_[w[0]], posed_[w[2]] - posed_[w[0]]) * sign;
            Give(t, from, cut, Dot(n, blades_[cut].n) > 0 ? -1 : 1, sign);
            return;
        }
        if (!down || !up) {
            Give(t, from, cut, up ? 1 : -1, sign);
            return;
        }
        if (up + down == 2) {  // through a corner
            int k = 0;
            while (dist_[w[k]] != 0) ++k;
            const uint32_t a = t.v[k], b = t.v[(k + 1) % 3], c = t.v[(k + 2) % 3], m = Between(t.part, b, c);
            Give({t.part, {a, b, m}}, from, cut, dist_[w[(k + 1) % 3]] > 0 ? 1 : -1, sign);
            Give({t.part, {a, m, c}}, from, cut, dist_[w[(k + 2) % 3]] > 0 ? 1 : -1, sign);
            return;
        }
        int k = 0;  // the corner alone on its side
        while ((dist_[w[k]] > 0) != (up == 1)) ++k;
        const uint32_t a = t.v[k], b = t.v[(k + 1) % 3], c = t.v[(k + 2) % 3], ab = Between(t.part, a, b), ac = Between(t.part, a, c);
        const int lone = up == 1 ? 1 : -1;
        Give({t.part, {a, ab, ac}}, from, cut, lone, sign);
        // The four-sided rest by its shorter way across.
        const uint32_t wb = WeldOf(t.part, b), wc = WeldOf(t.part, c), wab = WeldOf(t.part, ab), wac = WeldOf(t.part, ac);
        if (Len2(posed_[wb] - posed_[wac]) < Len2(posed_[wc] - posed_[wab])) {
            Give({t.part, {ab, b, ac}}, from, cut, -lone, sign);
            Give({t.part, {b, c, ac}}, from, cut, -lone, sign);
        } else {
            Give({t.part, {ab, b, c}}, from, cut, -lone, sign);
            Give({t.part, {ab, c, ac}}, from, cut, -lone, sign);
        }
    }
    // The vertex where the edge from a to b meets the plane. One place a weld edge, one vertex a draw and edge.
    uint32_t Between(uint32_t part, uint32_t a, uint32_t b) {
        uint32_t wa = WeldOf(part, a), wb = WeldOf(part, b);
        if (wa > wb) {
            std::swap(wa, wb);
            std::swap(a, b);
        }
        uint32_t& v = vert_[part].At(detail::Key(a, b) ^ (static_cast<uint64_t>(blades_.size()) << 58));
        if (v != kNone) return v;
        const float t = dist_[wa] / (dist_[wa] - dist_[wb]);
        uint32_t& w = weld_.At(detail::Key(wa, wb));
        if (w == kNone) {
            w = static_cast<uint32_t>(posed_.size());
            posed_.push_back(Mix(posed_[wa], posed_[wb], t));
            dist_.push_back(0);
            up_.up.push_back(w);
            down_.up.push_back(w);
        }
        std::vector<NewVertex>& added = o_->parts[part].added;
        v = static_cast<uint32_t>(p_->weldOf[part].size() + added.size());
        added.push_back({a, b, t});
        extra_[part].push_back(w);
        ++r_->newVertices;
        return v;
    }

    // The mass, the middle and the box of the frags from `old` on, and their halves' sum as before.
    void Weigh(size_t old, V3 about, const std::vector<int>& gone) {
        for (size_t i = old; i < frags_.size(); ++i) {
            Frag& f = frags_[i];
            const Prepared::Cell& cell = p_->cells[f.cell];
            double vol = 0, x = 0, y = 0, z = 0, area = 0;
            V3 flat;
            f.lo = {1e9f, 1e9f, 1e9f};
            f.hi = -f.lo;
            Triangles(f, [&](const Tri& t) {
                const V3 a = posed_[WeldOf(t.part, t.v[0])] - about, b = posed_[WeldOf(t.part, t.v[1])] - about,
                         c = posed_[WeldOf(t.part, t.v[2])] - about, n = Cross(b - a, c - a), s = a + b + c;
                const double v = Dot(a, Cross(b, c)) / 6.0 * cell.sign, ar = 0.5 * Len(n);
                vol += v;
                x += v * s.x;
                y += v * s.y;
                z += v * s.z;
                area += ar;
                flat += s * static_cast<float>(ar / 3);
                f.lo = Least(Least(f.lo, a), Least(b, c));
                f.hi = Most(Most(f.hi, a), Most(b, c));
            });
            f.lo += about;
            f.hi += about;
            // The first cut through a closed shell is exact. Torn again it is only near enough: by the surface.
            const bool exact = cell.closed && vol > 1e-9 && blades_.size() == 1;
            f.mass = static_cast<float>(exact ? vol : area);
            f.middle = about + (exact ? V3{static_cast<float>(x / vol / 4), static_cast<float>(y / vol / 4), static_cast<float>(z / vol / 4)}
                                      : area > 0 ? flat * static_cast<float>(1 / area) : (f.lo + f.hi) * 0.5f - about);
            f.middle = Most(f.lo, Least(f.hi, f.middle));
        }
        // By cell: the parts of one share out what it had.
        pair_.Clear(256);
        std::vector<float> whole, had;
        auto of = [&](uint32_t cell) {
            uint32_t& n = pair_.At(cell);
            if (n == kNone) {
                n = static_cast<uint32_t>(whole.size());
                whole.push_back(0);
                had.push_back(0);
            }
            return n;
        };
        for (int i : gone) had[of(frags_[i].cell)] += frags_[i].mass;
        for (size_t i = old; i < frags_.size(); ++i) whole[of(frags_[i].cell)] += frags_[i].mass;
        for (size_t i = old; i < frags_.size(); ++i) {
            const uint32_t n = of(frags_[i].cell);
            frags_[i].mass = whole[n] > 0 ? had[n] * frags_[i].mass / whole[n] : 0;
        }
    }

    // The frags `gone` taken out of the list; whoever held a number of one holds the right one again.
    void Leave(const std::vector<int>& gone, size_t old, size_t firstSeg) {
        std::vector<int> to(frags_.size());
        std::vector<uint8_t> out(frags_.size(), 0);
        for (int i : gone) out[i] = 1;
        // An earlier cut's line on a part that was cut again: to the half its ends lie on.
        for (size_t i = 0; i < firstSeg; ++i) {
            Seg& s = segs_[i];
            if (s.frag < 0 || !out[s.frag]) continue;
            const uint32_t cell = frags_[s.frag].cell;
            const float h = dist_[s.from] + dist_[s.to];
            int best = -1;
            for (size_t k = old; k < frags_.size() && best < 0; ++k) {
                const Frag& f = frags_[k];
                if (f.cell != cell || (h != 0 && (f.side.at(blades_.size() - 1) > 0) != (h > 0))) continue;
                const uint32_t w = dist_[s.from] != 0 ? s.from : s.to;
                if ((f.side.at(blades_.size() - 1) > 0 ? up_ : down_).Of(w) == f.root) best = static_cast<int>(k);
            }
            s.frag = best;
        }
        int n = 0;
        for (size_t i = 0; i < frags_.size(); ++i) {
            to[i] = out[i] ? -1 : n++;
            if (!out[i] && to[i] != static_cast<int>(i)) frags_[static_cast<size_t>(to[i])] = frags_[i];
        }
        frags_.resize(static_cast<size_t>(n));
        for (Seg& s : segs_)
            if (s.frag >= 0) s.frag = to[s.frag];
    }

    // ---- What hangs together ----------------------------------------------------------------------------------------------

    // No blade went between the two.
    static bool OneSide(const Frag& a, const Frag& b) {
        for (int i = 0; i < kMostCuts; ++i)
            if (a.side[i] * b.side[i] < 0) return false;
        return true;
    }
    // Which part of a cell holds the place.
    int FragAt(uint32_t cell, V3 at) const {
        if (first_[cell] < 0 || next_[first_[cell]] < 0) return first_[cell];
        int best = -1;
        float least = 1e18f;
        for (int i = first_[cell]; i >= 0; i = next_[i]) {
            const Frag& f = frags_[i];
            bool in = true;
            for (size_t c = 0; c < blades_.size() && in; ++c)
                if (f.side[c]) in = (blades_[c](at) > 0) == (f.side[c] > 0);
            if (!in) continue;
            // The one whose box it is in, and of those the nearest: a cell is seldom cut into more than two on one side.
            const float d = Len2(Most(Most(f.lo - at, at - f.hi), {})) * 100 + Len2(f.middle - at);
            if (d < least) {
                least = d;
                best = i;
            }
        }
        return best;
    }

    // Every pair of frags that touch, where no blade went between.
    void Link() {
        const Prepared& p = *p_;
        first_.assign(p.cells.size(), -1);
        next_.assign(frags_.size(), -1);
        for (int i = static_cast<int>(frags_.size()) - 1; i >= 0; --i) {
            next_[i] = first_[frags_[i].cell];
            first_[frags_[i].cell] = i;
        }
        edges_.clear();
        auto add = [&](int a, int b, float strength, V3 at) {
            if (a < 0 || b < 0 || a == b || !OneSide(frags_[a], frags_[b])) return;
            for (size_t k = edges_.size(); k-- > 0 && k + 6 >= edges_.size();)
                if (edges_[k].a == a && edges_[k].b == b) {
                    edges_[k].at = Mix(edges_[k].at, at, strength / (edges_[k].strength + strength));
                    edges_[k].strength += strength;
                    return;
                }
            edges_.push_back({a, b, strength, at});
        };
        for (const Prepared::Seam& s : p.seams) {
            const int n = std::min(s.count, 4);
            for (int k = 0; k < n; ++k) {
                const V3 at = posed_[s.weld[static_cast<size_t>(k)]];
                add(FragAt(s.a, at), FragAt(s.b, at), 1000.0f / static_cast<float>(n), at);
            }
        }
        for (size_t i = 0; i < p.touches.size(); ++i) {
            const Prepared::Touch& t = p.touches[i];
            const Met& m = met_[i];
            const int a = first_[t.a], b = first_[t.b];
            if (a >= 0 && b >= 0 && next_[a] < 0 && next_[b] < 0) {
                if (OneSide(frags_[a], frags_[b])) edges_.push_back({a, b, static_cast<float>(t.count), m.mid});
                continue;
            }
            for (int k = 0; k < t.samples; ++k)
                add(FragAt(t.a, m.a[k]), FragAt(t.b, m.b[k]), static_cast<float>(t.count) / static_cast<float>(t.samples), Mix(m.a[k], m.b[k], 0.5f));
        }
    }

    static float Gap(V3 lo, V3 hi, V3 lo2, V3 hi2) {
        const V3 d = Most(Most(lo - hi2, lo2 - hi), {});
        return Len(d);
    }
    struct Lot {  // frags that hold together
        float mass = 0;
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        std::vector<int> frags;
        int side = 0;
    };

    // The frags of `which`, by what holds them together: numbers in Frag::body from `firstBody` on. `cut`: the one that parted them (-1:
    // none, they are all one body in the end). At most `most`; one under `crumb` of mass goes with its nearest. How many there are.
    int Gather(const std::vector<int>& which, int cut, int most, int firstBody, float crumb) {
        std::vector<int>& in = scratch_;
        in.assign(frags_.size(), -1);
        for (size_t k = 0; k < which.size(); ++k) in[which[k]] = static_cast<int>(k);
        lots_.Reset(which.size());
        for (const Edge& e : edges_)
            if (in[e.a] >= 0 && in[e.b] >= 0 && e.strength >= 2) lots_.Join(static_cast<uint32_t>(in[e.a]), static_cast<uint32_t>(in[e.b]));
        std::vector<Lot> lot;
        std::vector<int> lotOf(which.size(), -1);
        for (size_t k = 0; k < which.size(); ++k) {
            const uint32_t root = lots_.Of(static_cast<uint32_t>(k));
            if (lotOf[root] < 0) {
                lotOf[root] = static_cast<int>(lot.size());
                lot.emplace_back();
            }
            Lot& l = lot[static_cast<size_t>(lotOf[root])];
            const Frag& f = frags_[which[k]];
            l.frags.push_back(which[k]);
            l.mass += f.mass;
            l.lo = Least(l.lo, f.lo);
            l.hi = Most(l.hi, f.hi);
            l.side = cut >= 0 ? f.side[cut] : 0;
        }
        std::stable_sort(lot.begin(), lot.end(), [](const Lot& a, const Lot& b) { return a.mass > b.mass; });
        auto into = [&](size_t from, size_t to) {
            Lot &a = lot[to], &b = lot[from];
            a.mass += b.mass;
            a.lo = Least(a.lo, b.lo);
            a.hi = Most(a.hi, b.hi);
            a.frags.insert(a.frags.end(), b.frags.begin(), b.frags.end());
            b.frags.clear();
            b.mass = 0;
        };
        // Two parts with the same bone in them, side by side, are one (a chest's front and back plate), a crumb goes with its nearest.
        const float reach = 0.035f * size_;
        for (size_t i = lot.size(); i-- > 1;) {
            if (lot[i].frags.empty()) continue;
            const bool tiny = lot[i].mass < crumb;
            size_t best = lot.size();
            float least = tiny ? 1e9f : reach;
            for (size_t j = 0; j < i; ++j) {
                if (lot[j].frags.empty() || lot[j].side != lot[i].side) continue;
                const float away = Gap(lot[i].lo, lot[i].hi, lot[j].lo, lot[j].hi);
                if (away > least) continue;
                float d = 1e9f;
                for (int a : lot[i].frags)
                    for (int b : lot[j].frags) {
                        const bool kin = p_->cells[frags_[a].cell].bone == p_->cells[frags_[b].cell].bone;
                        if (!kin && !tiny) continue;
                        d = std::min(d, Gap(frags_[a].lo, frags_[a].hi, frags_[b].lo, frags_[b].hi) + (kin ? 0.0f : 0.03f * size_));
                    }
                if (tiny && lot[j].mass < crumb) d += 0.1f * size_;  // sooner to a real part than to another crumb
                if (d < least) {
                    least = d;
                    best = j;
                }
            }
            if (best < lot.size()) into(i, best);
        }
        auto left = [&] {
            int n = 0;
            for (const Lot& l : lot) n += !l.frags.empty();
            return n;
        };
        // Too many, or a side of nothing but crumbs: the smallest goes with its nearest, of its own side if there is one.
        for (int n = left(); n > 1; n = left()) {
            size_t i = lot.size();
            for (size_t k = 0; k < lot.size(); ++k)
                if (!lot[k].frags.empty() && (i == lot.size() || lot[k].mass <= lot[i].mass)) i = k;
            const bool speck = lot[i].mass < 0.25f * crumb;
            if (cut >= 0 && n <= most && !speck) break;
            size_t best = lot.size();
            float least = 1e9f;
            for (size_t j = 0; j < lot.size(); ++j) {
                if (j == i || lot[j].frags.empty()) continue;
                const float d = Gap(lot[i].lo, lot[i].hi, lot[j].lo, lot[j].hi) + (lot[j].side != lot[i].side ? 1000.0f : 0.0f);
                if (d < least) {
                    least = d;
                    best = j;
                }
            }
            if (lot[best].side != lot[i].side)
                for (int f : lot[i].frags) frags_[f].lost = true;
            into(i, best);
        }
        int n = 0;
        for (const Lot& l : lot) {
            if (l.frags.empty()) continue;
            for (int f : l.frags) frags_[f].body = firstBody + n;
            ++n;
        }
        return n;
    }

    // Each body's frags by bone, small ones with their neighbours, at most `most` pieces in all: numbers in Frag::piece.
    void Limbs(int bodies, int most, float least) {
        struct Node {
            int body;
            uint32_t bone;
            float mass = 0;
            V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
            int up = -1;
        };
        std::vector<Node> node;
        pair_.Clear(256);
        for (Frag& f : frags_) {
            uint32_t& n = pair_.At(detail::Key(static_cast<uint32_t>(f.body), p_->cells[f.cell].bone));
            if (n == kNone) {
                n = static_cast<uint32_t>(node.size());
                node.push_back({f.body, p_->cells[f.cell].bone});
            }
            f.piece = static_cast<int>(n);
            node[n].mass += f.mass;
            node[n].lo = Least(node[n].lo, f.lo);
            node[n].hi = Most(node[n].hi, f.hi);
        }
        std::vector<Edge> link;
        pair_.Clear(256);
        for (const Edge& e : edges_) {
            int a = frags_[e.a].piece, b = frags_[e.b].piece;
            if (a == b || node[a].body != node[b].body) continue;
            if (a > b) std::swap(a, b);
            uint32_t& n = pair_.At(detail::Key(static_cast<uint32_t>(a), static_cast<uint32_t>(b)));
            if (n == kNone) {
                n = static_cast<uint32_t>(link.size());
                link.push_back({a, b, 0, {}});
            }
            link[n].strength += e.strength;
        }
        auto of = [&](int n) {
            while (node[n].up >= 0) n = node[n].up;
            return n;
        };
        int count = static_cast<int>(node.size());
        std::vector<int> perBody(static_cast<size_t>(bodies), 0);
        for (const Node& n : node) ++perBody[static_cast<size_t>(n.body)];
        std::vector<float> to(node.size());
        for (;;) {
            int least_ = -1;  // (not "small": a macro of windows.h)
            for (int i = 0; i < static_cast<int>(node.size()); ++i)
                if (node[i].up < 0 && perBody[static_cast<size_t>(node[i].body)] > 1 && (least_ < 0 || node[i].mass < node[least_].mass)) least_ = i;
            if (least_ < 0 || (node[least_].mass >= least * p_->mass && count <= most)) break;
            std::fill(to.begin(), to.end(), 0.0f);
            for (const Edge& e : link) {
                const int a = of(e.a), b = of(e.b);
                if (a == b) continue;
                if (a == least_) to[b] += e.strength;
                if (b == least_) to[a] += e.strength;
            }
            int best = -1;
            float score = -1e18f;
            for (int i = 0; i < static_cast<int>(node.size()); ++i) {
                if (i == least_ || node[i].up >= 0 || node[i].body != node[least_].body) continue;
                const float s = to[i] > 0 ? to[i] : -1 - Gap(node[i].lo, node[i].hi, node[least_].lo, node[least_].hi);
                if (s > score) {
                    score = s;
                    best = i;
                }
            }
            node[least_].up = best;
            node[best].mass += node[least_].mass;
            node[best].lo = Least(node[best].lo, node[least_].lo);
            node[best].hi = Most(node[best].hi, node[least_].hi);
            --perBody[static_cast<size_t>(node[least_].body)];
            --count;
        }
        std::vector<int> number(node.size(), -1);
        pieces_ = 0;
        for (Frag& f : frags_) {
            int& n = number[of(f.piece)];
            if (n < 0) n = pieces_++;
            f.piece = n;
        }
    }

    // ---- The three deaths ---------------------------------------------------------------------------------------------------

    std::vector<int> All() const {
        std::vector<int> a(frags_.size());
        for (size_t i = 0; i < a.size(); ++i) a[i] = static_cast<int>(i);
        return a;
    }
    std::vector<int> Of(int piece) const {
        std::vector<int> a;
        for (size_t i = 0; i < frags_.size(); ++i)
            if (frags_[i].piece == piece) a.push_back(static_cast<int>(i));
        return a;
    }

    // How much of the surface is under the plane; the plane brought nearer when it takes too little.
    void Centre(Blade* b, float least) {
        std::vector<float>& d = floats_;
        d.clear();
        for (uint32_t w : p_->grain) d.push_back(Dot(posed_[w] - b->at, b->n));
        if (d.size() < 8) return;
        std::sort(d.begin(), d.end());
        const size_t under = static_cast<size_t>(std::lower_bound(d.begin(), d.end(), 0.0f) - d.begin());
        const float share = static_cast<float>(under) / static_cast<float>(d.size());
        size_t want = d.size();
        if (share < least) want = static_cast<size_t>(least * static_cast<float>(d.size()));
        if (share > 1 - least) want = static_cast<size_t>((1 - least) * static_cast<float>(d.size() - 1));
        if (want < d.size()) {
            b->at += b->n * d[want];
            r_->moved = std::fabs(d[want]);
        }
        r_->smaller = std::max(least, std::min(share, 1 - share));
    }
    void Rough(Blade* b, float size) {
        b->rough = c_->rough * size;
        b->wave = 6.2831853f / std::max(size, 0.1f);
        for (V3& k : b->k) {
            const float a = dice_.Between(0, 6.2831853f), f = dice_.Between(1.2f, 3.2f);
            k = {std::cos(a) * f, std::sin(a) * f, dice_.Between(0, 6.2831853f)};
        }
    }

    void Slash() {
        Blade b;
        V3 n = Unit(Finite(d_->normal) ? d_->normal : V3{});
        const bool tear = d_->stab;
        if (tear || Len2(n) < 0.5f) {
            // No plane is known: across the body, leaning the way the blow went.
            const V3 flat = Unit(V3{dir_.x, 0, dir_.z}, {0, 0, 1});
            n = Unit(V3{0, 1, 0} + flat * dice_.Between(-0.35f, 0.1f) + Cross({0, 1, 0}, flat) * dice_.Between(-0.35f, 0.35f));
        }
        // Up is above: so that "the upper part" is a side.
        if (n.y < 0 || (n.y == 0 && n.x + n.z < 0)) n = -n;
        b.Make(at_, n);
        Centre(&b, std::min(c_->least, 0.45f));
        if (tear) Rough(&b, 0.35f * size_);
        const int cut = Split(b, All());
        r_->cuts = 1;
        Link();
        r_->bodies = Gather(All(), cut, static_cast<int>(c_->most), 0, c_->crumb * p_->mass);
        Limbs(r_->bodies, std::max(static_cast<int>(c_->limbs), r_->bodies), c_->limb);
        if (tear) Wounds();
    }

    void Fold(bool stabbed) {
        r_->bodies = Gather(All(), -1, 1, 0, c_->crumb * p_->mass);
        Limbs(1, static_cast<int>(c_->limbs), c_->limb);
        if (stabbed) Wounds();
    }

    void Burst() {
        const float power = power_;
        r_->bodies = Gather(All(), -1, 1, 0, c_->crumb * p_->mass);
        const int want = std::max(2, static_cast<int>(std::lround(Mixed(0.5f, 1, power) * c_->chunks)));
        const int tears = power > 0.65f ? 3 : power > 0.3f ? 2 : 1;
        Limbs(1, std::max(2, want - tears), c_->limb);
        // The largest torn across, again and again until there are enough: a mech of few bones too.
        for (int round = 0; pieces_ < want && round < 6 && blades_.size() + 1 < kMostCuts; ++round) {
            std::vector<float> mass(static_cast<size_t>(pieces_), 0);
            for (const Frag& f : frags_) mass[static_cast<size_t>(f.piece)] += f.mass;
            const int big = static_cast<int>(std::max_element(mass.begin(), mass.end()) - mass.begin());
            if (mass[static_cast<size_t>(big)] < 0.09f * p_->mass) break;
            std::vector<int> of = Of(big);
            V3 lo{1e9f, 1e9f, 1e9f}, hi = -lo, mid;
            for (int i : of) {
                lo = Least(lo, frags_[i].lo);
                hi = Most(hi, frags_[i].hi);
                mid += frags_[i].middle * (frags_[i].mass / mass[static_cast<size_t>(big)]);
            }
            // Across its longest side, more or less, and not quite in the middle.
            const V3 s = hi - lo;
            const V3 axis = s.x >= s.y && s.x >= s.z ? V3{1, 0, 0} : s.y >= s.z ? V3{0, 1, 0} : V3{0, 0, 1};
            const float longest = std::max({s.x, s.y, s.z});
            Blade b;
            b.Make(mid + axis * (longest * dice_.Between(-0.12f, 0.12f)), Unit(axis + dice_.Way() * 0.55f, axis));
            Rough(&b, longest);
            const int cut = Split(b, of);
            ++r_->cuts;
            Link();
            of = Of(big);
            const int n = Gather(of, cut, 2, 0, std::max(c_->crumb * p_->mass, 0.15f * mass[static_cast<size_t>(big)]));
            if (n < 2) {
                void_[static_cast<size_t>(cut)] = 1;
                continue;
            }
            for (int i : of)
                if (frags_[i].body) frags_[i].piece = pieces_ + frags_[i].body - 1;
            pieces_ += n - 1;
        }
        // Small plates of their own, sooner near the shot.
        std::vector<std::pair<float, int>> plate;
        std::vector<int> left(static_cast<size_t>(pieces_), 0);
        for (const Frag& f : frags_) ++left[static_cast<size_t>(f.piece)];
        for (size_t i = 0; i < frags_.size(); ++i) {
            const Frag& f = frags_[i];
            const V3 s = f.hi - f.lo;
            const float longest = std::max({s.x, s.y, s.z});
            const Prepared::Cell& cell = p_->cells[f.cell];
            if (!f.whole || p_->cellsOfShell[cell.shell] > 1 || longest > 0.18f * size_ || longest < 0.015f * size_ || f.mass > 0.015f * p_->mass) continue;
            plate.push_back({Len(f.middle - at_) / size_ + dice_.Share() * 0.8f, static_cast<int>(i)});
        }
        std::sort(plate.begin(), plate.end());
        const int plates = static_cast<int>(std::lround(Mixed(0.4f, 1, power) * c_->plates));
        for (const auto& [score, i] : plate) {
            if (r_->plates >= plates) break;
            if (left[static_cast<size_t>(frags_[i].piece)] < 3) continue;
            --left[static_cast<size_t>(frags_[i].piece)];
            frags_[i].piece = pieces_++;
            loose_.push_back(frags_[i].piece);
            ++r_->plates;
        }
    }
    static float Mixed(float a, float b, float t) { return a + (b - a) * t; }

    // Where the blade's line meets the hull, first and last.
    void Wounds() {
        float first = 1e9f, last = -1e9f;
        V3 n[2], at[2];
        int piece[2] = {-1, -1};
        // The blade's own line first; when it met nothing (a graze), the one through the middle.
        for (int go = 0; go < 2 && piece[0] < 0; ++go) {
            const V3 o = go ? Mix(at_, middle_, 0.8f) : at_;
            for (const Frag& f : frags_) {
                const V3 m = (f.lo + f.hi) * 0.5f - o;
                const float r = Len(f.hi - f.lo) * 0.5f;
                if (Len2(m - dir_ * Dot(m, dir_)) > r * r) continue;
                const float sign = p_->cells[f.cell].sign;
                Triangles(f, [&](const Tri& t) {
                    const V3 a = posed_[WeldOf(t.part, t.v[0])], e1 = posed_[WeldOf(t.part, t.v[1])] - a, e2 = posed_[WeldOf(t.part, t.v[2])] - a;
                    const V3 h = Cross(dir_, e2);
                    const float det = Dot(e1, h);
                    if (std::fabs(det) < 1e-9f) return;
                    const V3 s = o - a;
                    const float u = Dot(s, h) / det;
                    if (u < 0 || u > 1) return;
                    const V3 q = Cross(s, e1);
                    const float v = Dot(dir_, q) / det;
                    if (v < 0 || u + v > 1) return;
                    const float d = Dot(e2, q) / det;
                    const V3 out = Unit(Cross(e1, e2)) * sign;
                    if (d < first && Dot(out, dir_) < 0) {
                        first = d;
                        n[0] = out;
                        at[0] = o + dir_ * d;
                        piece[0] = f.piece;
                    }
                    if (d > last && Dot(out, dir_) > 0) {
                        last = d;
                        n[1] = out;
                        at[1] = o + dir_ * d;
                        piece[1] = f.piece;
                    }
                });
            }
        }
        for (int k = 0; k < 2; ++k) {
            if (piece[k] < 0) continue;
            // Between the hull's own way there and the blade's: a hole seen along the blade.
            const V3 way = Unit(n[k] + (k ? dir_ : -dir_) * 0.6f), u = Aside(way), w = Cross(way, u);
            Cap c;
            c.piece = piece[k];
            c.normal = way;
            c.cut = -1 - k;
            c.wound = true;
            const V3 mid = at[k] + way * 0.03f;
            c.at.push_back(mid);
            c.edge.push_back(c_->hole);
            constexpr int kRound = 14;
            for (int i = 0; i < kRound; ++i) {
                const float a = 6.2831853f * static_cast<float>(i) / kRound, rad = c_->hole * dice_.Between(0.8f, 1.15f);
                c.at.push_back(mid + u * (std::cos(a) * rad) + w * (std::sin(a) * rad));
                c.edge.push_back(0);
                const uint32_t p = static_cast<uint32_t>(1 + i), q = static_cast<uint32_t>(1 + (i + 1) % kRound);
                c.index.insert(c.index.end(), {0u, p_->clockwise ? q : p, p_->clockwise ? p : q});
            }
            wounds_.push_back(std::move(c));
        }
    }

    // ---- The answer ---------------------------------------------------------------------------------------------------------

    void Finish() {
        const Prepared& p = *p_;
        // The heaviest piece first; the plates last.
        std::vector<float> mass(static_cast<size_t>(pieces_), 0);
        std::vector<V3> mid(static_cast<size_t>(pieces_));
        for (const Frag& f : frags_) {
            mass[static_cast<size_t>(f.piece)] += f.mass;
            mid[static_cast<size_t>(f.piece)] += f.middle * f.mass;
        }
        std::vector<int> rank(static_cast<size_t>(pieces_)), number(static_cast<size_t>(pieces_));
        for (int i = 0; i < pieces_; ++i) rank[static_cast<size_t>(i)] = i;
        std::stable_sort(rank.begin(), rank.end(), [&](int a, int b) { return mass[static_cast<size_t>(a)] > mass[static_cast<size_t>(b)]; });
        for (int i = 0; i < pieces_; ++i) number[static_cast<size_t>(rank[static_cast<size_t>(i)])] = i;
        std::vector<uint8_t> loose(static_cast<size_t>(pieces_), 0);
        for (int l : loose_) loose[static_cast<size_t>(number[static_cast<size_t>(l)])] = 1;
        loose_.clear();
        for (Frag& f : frags_) f.piece = number[static_cast<size_t>(f.piece)];
        for (Cap& c : wounds_) c.piece = number[static_cast<size_t>(c.piece)];
        o_->pieces.resize(static_cast<size_t>(pieces_));
        for (int i = 0; i < pieces_; ++i) {
            Piece& q = o_->pieces[static_cast<size_t>(i)];
            const size_t was = static_cast<size_t>(rank[static_cast<size_t>(i)]);
            q.share = p.mass > 0 ? mass[was] / p.mass : 0;
            q.middle = mass[was] > 0 ? mid[was] * (1 / mass[was]) : middle_;
        }
        Lists();
        Caps();
        Hulls();
        Joints(loose);
        r_->pieces = pieces_;
        for (const PartPieces& q : o_->parts)
            for (const auto& i : q.index) r_->triangles += static_cast<int>(i.size() / 3);
        for (const Cap& c : o_->caps) r_->capTriangles += static_cast<int>(c.index.size() / 3);
        r_->joints = static_cast<int>(o_->joints.size());
        int bodies = 0;
        for (const Piece& q : o_->pieces) bodies = std::max(bodies, q.body + 1);
        r_->bodies = bodies;
    }

    void Lists() {
        std::vector<size_t> count(o_->parts.size() * static_cast<size_t>(pieces_), 0);
        const size_t draws = o_->parts.size();
        for (const Frag& f : frags_) {
            if (f.whole)
                for (const Prepared::Range& r : p_->cells[f.cell].ranges) count[static_cast<size_t>(f.piece) * draws + r.part] += r.count;
            else
                Triangles(f, [&](const Tri& t) { count[static_cast<size_t>(f.piece) * draws + t.part] += 3; });
        }
        for (size_t d = 0; d < draws; ++d) {
            o_->parts[d].index.assign(static_cast<size_t>(pieces_), {});
            for (int i = 0; i < pieces_; ++i) o_->parts[d].index[static_cast<size_t>(i)].reserve(count[static_cast<size_t>(i) * draws + d]);
        }
        for (const Frag& f : frags_) {
            const size_t q = static_cast<size_t>(f.piece);
            if (f.whole) {
                for (const Prepared::Range& r : p_->cells[f.cell].ranges) {
                    const auto from = p_->order[r.part].begin() + r.first;
                    std::vector<uint32_t>& to = o_->parts[r.part].index[q];
                    to.insert(to.end(), from, from + r.count);
                }
            } else {
                Triangles(f, [&](const Tri& t) {
                    std::vector<uint32_t>& to = o_->parts[t.part].index[q];
                    to.insert(to.end(), t.v, t.v + 3);
                });
            }
        }
    }

    void Hulls() {
        std::vector<float> far_(static_cast<size_t>(pieces_) * kWays * 2, -1e9f);
        std::vector<V3> who(far_.size());
        std::vector<V3> lo(static_cast<size_t>(pieces_), V3{1e9f, 1e9f, 1e9f}), hi(static_cast<size_t>(pieces_), V3{-1e9f, -1e9f, -1e9f});
        for (const Frag& f : frags_) {
            const size_t base = static_cast<size_t>(f.piece) * kWays * 2;
            lo[static_cast<size_t>(f.piece)] = Least(lo[static_cast<size_t>(f.piece)], f.lo);
            hi[static_cast<size_t>(f.piece)] = Most(hi[static_cast<size_t>(f.piece)], f.hi);
            auto look = [&](V3 at) {
                for (int j = 0; j < kWays; ++j) {
                    const float d = Dot(at, kWay[j]);
                    // A flat side has many outermost points: the first by a hair keeps it, so that corners are not told twice.
                    if (d > far_[base + j] + 1e-4f) far_[base + j] = d, who[base + j] = at;
                    if (-d > far_[base + kWays + j] + 1e-4f) far_[base + kWays + j] = -d, who[base + kWays + j] = at;
                }
            };
            if (f.whole)
                for (uint32_t w : p_->cells[f.cell].out) look(posed_[w]);
            else
                Triangles(f, [&](const Tri& t) {
                    for (uint32_t v : t.v) look(posed_[WeldOf(t.part, v)]);
                });
        }
        for (int i = 0; i < pieces_; ++i) {
            Piece& q = o_->pieces[static_cast<size_t>(i)];
            q.half = Most(hi[static_cast<size_t>(i)] - q.middle, q.middle - lo[static_cast<size_t>(i)]);
            const float same = 0.03f * std::max({q.half.x, q.half.y, q.half.z});
            // The slanted ways first: those are the corners.
            static constexpr int kTurn[kWays] = {3, 4, 5, 6, 0, 1, 2, 7, 8, 9, 10, 11, 12};
            for (int j : kTurn)
                for (int back = 0; back < 2; ++back) {
                    const V3 at = who[(static_cast<size_t>(i) * 2 + static_cast<size_t>(back)) * kWays + static_cast<size_t>(j)];
                    bool known = q.hull.size() >= 20;
                    for (V3 h : q.hull) known = known || Len2(h - at) < same * same;
                    if (!known) q.hull.push_back(at);
                }
        }
    }

    // The faces of the cuts: each piece closes its own lines.
    void Caps() {
        struct Group {
            int piece, cut;
            int8_t side;
            std::vector<std::pair<uint32_t, uint32_t>> seg;
        };
        std::vector<Group> group;
        pair_.Clear(64);
        for (const Seg& s : segs_) {
            if (s.frag < 0 || frags_[s.frag].lost || void_[static_cast<size_t>(s.cut)]) continue;
            const int piece = frags_[s.frag].piece;
            uint32_t& g = pair_.At(detail::Key(static_cast<uint32_t>(piece), static_cast<uint32_t>(s.cut * 2 + (s.side > 0))));
            if (g == kNone) {
                g = static_cast<uint32_t>(group.size());
                group.push_back({piece, s.cut, s.side, {}});
            }
            group[g].seg.push_back({s.from, s.to});
        }
        for (Group& g : group) {
            const Blade& b = blades_[static_cast<size_t>(g.cut)];
            const V3 n = g.side > 0 ? -b.n : b.n, u = b.u, w = Cross(n, u);
            Chain(g.seg, b, u, w);
            r_->lines += static_cast<int>(lines_.size());
            for (const capfill::Line& l : lines_) r_->closed += l.closed;
            capfill::Face face;
            const bool ok = filler_.Fill(lines_, 0.03f * size_, &face);
            r_->filled += face.openFilled;
            r_->open += face.openLeft;
            if (!ok) {
                for (const capfill::Line& l : lines_)
                    if (l.closed && l.at.size() > 3) {
                        ++r_->capless;
                        break;
                    }
                continue;
            }
            Cap c;
            c.piece = g.piece;
            c.cut = g.cut;
            c.normal = n;
            c.at.reserve(face.at.size());
            for (size_t i = 0; i < face.at.size(); ++i) {
                const capfill::P2 q = face.at[i];
                const V3 flat = b.at + u * q.x + w * q.y;
                const float lift = std::isnan(face.lift[i]) ? b.Lift(Dot(flat - b.at, b.u), Dot(flat - b.at, b.w)) : face.lift[i];
                c.at.push_back(flat + b.n * lift);
            }
            c.edge = std::move(face.edge);
            c.index = std::move(face.index);
            if (p_->clockwise)
                for (size_t i = 0; i + 2 < c.index.size(); i += 3) std::swap(c.index[i + 1], c.index[i + 2]);
            o_->caps.push_back(std::move(c));
        }
        for (Cap& c : wounds_) o_->caps.push_back(std::move(c));
        wounds_.clear();
    }
    // Edges into lines. One that is there both ways is no border at all.
    void Chain(std::vector<std::pair<uint32_t, uint32_t>>& seg, const Blade& b, V3 u, V3 w) {
        lines_.clear();
        std::sort(seg.begin(), seg.end());
        std::vector<uint8_t> used(seg.size(), 0);
        for (size_t i = 0; i < seg.size(); ++i) {
            if (used[i] || seg[i].first > seg[i].second) continue;
            for (auto it = std::lower_bound(seg.begin(), seg.end(), std::make_pair(seg[i].second, seg[i].first));
                 it != seg.end() && *it == std::make_pair(seg[i].second, seg[i].first); ++it) {
                const size_t j = static_cast<size_t>(it - seg.begin());
                if (used[j]) continue;
                used[i] = used[j] = 1;
                break;
            }
        }
        pair_.Clear(seg.size() * 2);
        std::vector<int> ends;     // by place: how many lines come in, less those that go out
        std::vector<uint32_t> where;
        auto place = [&](uint32_t v) {
            uint32_t& n = pair_.At(v);
            if (n == kNone) {
                n = static_cast<uint32_t>(ends.size());
                ends.push_back(0);
                where.push_back(v);
            }
            return n;
        };
        for (size_t i = 0; i < seg.size(); ++i) {
            if (used[i]) continue;
            --ends[place(seg[i].first)];
            ++ends[place(seg[i].second)];
        }
        auto flat = [&](uint32_t v, capfill::Line* l) {
            const V3 q = posed_[v] - b.at;
            l->at.push_back({Dot(q, u), Dot(q, w)});
            if (b.rough > 0) l->lift.push_back(Dot(q, b.n));
        };
        auto walk = [&](size_t i) {
            capfill::Line l;
            const uint32_t start = seg[i].first;
            flat(start, &l);
            uint32_t at = start;
            for (;;) {
                size_t j = static_cast<size_t>(std::lower_bound(seg.begin(), seg.end(), std::make_pair(at, 0u)) - seg.begin());
                while (j < seg.size() && seg[j].first == at && used[j]) ++j;
                if (j >= seg.size() || seg[j].first != at) break;
                used[j] = 1;
                at = seg[j].second;
                if (at == start) {
                    l.closed = true;
                    break;
                }
                flat(at, &l);
            }
            if (l.at.size() > 1) lines_.push_back(std::move(l));
        };
        for (size_t i = 0; i < seg.size(); ++i)  // the open ones from their beginning
            if (!used[i] && ends[pair_.Get(seg[i].first)] < 0) {
                ++ends[pair_.Get(seg[i].first)];
                walk(i);
            }
        for (size_t i = 0; i < seg.size(); ++i)
            if (!used[i]) walk(i);
        // Two materials that should share a border and miss it by a hair.
        const float join = std::max(0.002f * size_, 0.004f);
        for (size_t i = 0; i < lines_.size(); ++i) {
            for (bool more = !lines_[i].at.empty(); more && !lines_[i].closed;) {
                more = false;
                const capfill::P2 end = lines_[i].at.back();
                size_t best = lines_.size();
                float least = join * join;
                for (size_t j = 0; j < lines_.size(); ++j) {
                    if (lines_[j].closed || lines_[j].at.empty()) continue;
                    const float x = lines_[j].at.front().x - end.x, y = lines_[j].at.front().y - end.y;
                    if (x * x + y * y < least) {
                        least = x * x + y * y;
                        best = j;
                    }
                }
                if (best == lines_.size()) break;
                if (best == i) {
                    lines_[i].closed = lines_[i].at.size() > 2;
                    break;
                }
                lines_[i].at.insert(lines_[i].at.end(), lines_[best].at.begin(), lines_[best].at.end());
                lines_[i].lift.insert(lines_[i].lift.end(), lines_[best].lift.begin(), lines_[best].lift.end());
                lines_[best].at.clear();
                more = true;
            }
        }
        lines_.erase(std::remove_if(lines_.begin(), lines_.end(), [](const capfill::Line& l) { return l.at.size() < 2; }), lines_.end());
    }

    // The strongest touches between the pieces, a tree for each body; a gun's shot breaks some of them.
    void Joints(const std::vector<uint8_t>& loose) {
        const bool gun = o_->fall == Fall::Burst;
        const float power = gun ? power_ : 0;
        if (gun) Link();
        std::vector<Edge> link;
        pair_.Clear(256);
        for (const Edge& e : edges_) {
            int a = frags_[e.a].piece, b = frags_[e.b].piece;
            if (a == b || loose[static_cast<size_t>(a)] || loose[static_cast<size_t>(b)]) continue;
            if (!gun && frags_[e.a].body != frags_[e.b].body) continue;
            if (a > b) std::swap(a, b);
            uint32_t& n = pair_.At(detail::Key(static_cast<uint32_t>(a), static_cast<uint32_t>(b)));
            if (n == kNone) {
                n = static_cast<uint32_t>(link.size());
                link.push_back({a, b, 0, {}});
            }
            link[n].strength += e.strength;
            link[n].at += e.at * e.strength;
        }
        if (!gun) {  // pieces of one body that touch nowhere: by the shortest way
            detail::Sets s;
            s.Reset(static_cast<size_t>(pieces_));
            std::vector<int> body(static_cast<size_t>(pieces_), 0);
            for (const Frag& f : frags_) body[static_cast<size_t>(f.piece)] = f.body;
            for (const Edge& e : link) s.Join(static_cast<uint32_t>(e.a), static_cast<uint32_t>(e.b));
            for (int i = 1; i < pieces_; ++i) {
                int best = -1;
                float least = 1e9f;
                for (int j = 0; j < i; ++j) {
                    if (body[static_cast<size_t>(j)] != body[static_cast<size_t>(i)]) continue;
                    if (s.Of(static_cast<uint32_t>(i)) == s.Of(static_cast<uint32_t>(j))) {
                        best = -1;
                        break;
                    }
                    const float d = Len(o_->pieces[static_cast<size_t>(i)].middle - o_->pieces[static_cast<size_t>(j)].middle);
                    if (d < least) {
                        least = d;
                        best = j;
                    }
                }
                if (best < 0) continue;
                s.Join(static_cast<uint32_t>(i), static_cast<uint32_t>(best));
                link.push_back({best, i, 0.001f, Mix(o_->pieces[static_cast<size_t>(i)].middle, o_->pieces[static_cast<size_t>(best)].middle, 0.5f) * 0.001f});
            }
        }
        std::stable_sort(link.begin(), link.end(), [](const Edge& a, const Edge& b) { return a.strength > b.strength; });
        detail::Sets tree;
        tree.Reset(static_cast<size_t>(pieces_));
        // On which side of each tear a piece is: the halves of a torso do not hang together by an arm that touches both.
        std::vector<std::array<int8_t, kMostCuts>> side(static_cast<size_t>(pieces_));
        for (auto& x : side) x.fill(0);
        for (const Frag& f : frags_)
            for (size_t c = 0; c < blades_.size(); ++c)
                if (f.side[c] && !void_[c] && !f.lost) side[static_cast<size_t>(f.piece)][c] = f.side[c];
        for (const Edge& e : link) {
            const uint32_t ra = tree.Of(static_cast<uint32_t>(e.a)), rb = tree.Of(static_cast<uint32_t>(e.b));
            bool parted = ra == rb;
            for (size_t c = 0; c < blades_.size(); ++c) parted = parted || side[ra][c] * side[rb][c] < 0;
            if (parted) continue;
            tree.Join(ra, rb);
            for (size_t c = 0; c < blades_.size(); ++c) side[tree.Of(ra)][c] = side[ra][c] ? side[ra][c] : side[rb][c];
            // The pieces are numbered by mass: the smaller number is the heavier one.
            o_->joints.push_back({e.a, e.b, e.at * (1 / e.strength)});
        }
        if (gun) {  // the joints nearest to the hit give, and the more of them the stronger it was
            std::vector<std::pair<float, Joint>> held;
            for (const Joint& j : o_->joints) held.push_back({Len(j.at - at_) / size_ + dice_.Share() * 0.3f, j});
            std::stable_sort(held.begin(), held.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            held.resize(static_cast<size_t>(std::lround(static_cast<float>(held.size()) * std::clamp(1.15f - 1.3f * power, 0.0f, 1.0f))));
            o_->joints.clear();
            for (const auto& h : held) o_->joints.push_back(h.second);
        }
        detail::Sets s;
        s.Reset(static_cast<size_t>(pieces_));
        for (const Joint& j : o_->joints) s.Join(static_cast<uint32_t>(j.a), static_cast<uint32_t>(j.b));
        std::vector<int> number(static_cast<size_t>(pieces_), -1);
        int n = 0;
        for (int i = 0; i < pieces_; ++i) {
            int& b = number[s.Of(static_cast<uint32_t>(i))];
            if (b < 0) b = n++;
            o_->pieces[static_cast<size_t>(i)].body = b;
        }
    }

    const Prepared* p_ = nullptr;
    const Body* b_ = nullptr;
    const Death* d_ = nullptr;
    const PieceConfig* c_ = nullptr;
    Broken* o_ = nullptr;
    BreakReport* r_ = nullptr;
    Dice dice_{0};
    V3 at_, dir_, middle_, lo_, hi_;
    float size_ = 1, power_ = 1;
    int pieces_ = 0;

    std::vector<V3> posed_;    // by weld, the new ones after the old
    std::vector<float> dist_;  // of the cut in hand
    std::vector<std::vector<uint32_t>> extra_;  // the new vertices' welds, by draw
    std::vector<Frag> frags_;
    std::vector<Tri> tris_;
    std::vector<Fresh> fresh_;
    std::vector<Seg> segs_;
    std::vector<Blade> blades_;
    std::vector<Edge> edges_;
    std::vector<Met> met_;
    std::vector<int> first_, next_, scratch_, loose_;
    std::vector<float> floats_;
    std::vector<uint8_t> void_;  // a cut that parted nothing: its faces are not made
    std::vector<Cap> wounds_;
    std::vector<capfill::Line> lines_;
    capfill::Filler filler_;
    detail::Table pair_, weld_;
    std::vector<detail::Table> vert_;
    detail::Sets up_, down_, lots_;
};

}  // namespace rv::wreck
