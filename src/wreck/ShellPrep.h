#pragma once

// What can be known of an enemy's mesh before it dies (docs/WRECK.md "The break and the motion"), so that its death needs little more
// than the plane: which vertices are one place, which triangles are one shell, which bone each shell follows, which shells touch.
//
//   Prepared p;  Prepare(body, &p);      // once a captured mesh, on a thread of ours, 0.1 to 0.3 s for a big one
//
// A mech is not one skin but hundreds of hard shells, stuck into each other or only laid over one another, many of them open. So:
//   - a WELD is one place of the surface: vertices at the same place that follow the same bones (texture seams, two materials meeting);
//   - a SHELL is what its triangles join by their welds; a CELL is the part of a shell that follows one bone (a hard shell is one cell,
//     a skinned bellows two);
//   - a BONE is what moves as one: the palettes' rows with the same matrix, whatever draw they are from. Draws have palettes of their own,
//     and nobody tells us names;
//   - a TOUCH is where two cells come within a hand's width of each other, in the bind pose, where no arm rests on a hip. Two draws that
//     share no bone are modelled in spaces of their own (a weapon, a backpack): those are held against each other as posed.
//
// Bad input is left out and counted, never followed: an index out of range, a place that is no number, weights that do not add up.
// The welds and the reading of a surface by its integrals are Genko's: Fallen Tsushima's ideas (endynamoo/tsushimavr, MIT, same author,
// src/game/MeshCut.h at commit 172b4d2d), the code is new. Pure: wreck_break_selftest.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "wreck/WreckMath.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck {

inline constexpr uint32_t kNone = 0xFFFFFFFFu;

namespace detail {

// 64-bit keys to 32-bit values, emptied in no time.
class Table {
public:
    void Clear(size_t expect) {
        size_t n = 64;
        while (n < expect * 2) n *= 2;
        if (slot_.size() < n) {
            slot_.assign(n, Slot{});
            stamp_ = 0;
        }
        mask_ = slot_.size() - 1;
        count_ = 0;
        if (++stamp_ == 0) {
            for (Slot& s : slot_) s.stamp = 0;
            stamp_ = 1;
        }
    }
    // The key's value, kNone when it is new. Good until the next call.
    uint32_t& At(uint64_t key) {
        if ((count_ + 1) * 2 > slot_.size()) Grow();
        Slot& s = Find(key);
        if (s.stamp != stamp_) {
            s = {key, kNone, stamp_};
            ++count_;
        }
        return s.value;
    }
    // kNone when it is not there.
    uint32_t Get(uint64_t key) const {
        if (slot_.empty()) return kNone;
        const Slot& s = const_cast<Table*>(this)->Find(key);
        return s.stamp == stamp_ ? s.value : kNone;
    }

private:
    struct Slot {
        uint64_t key = 0;
        uint32_t value = kNone, stamp = 0;
    };
    Slot& Find(uint64_t key) {
        uint64_t h = key * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
        for (size_t i = h & mask_;; i = (i + 1) & mask_)
            if (slot_[i].stamp != stamp_ || slot_[i].key == key) return slot_[i];
    }
    void Grow() {
        std::vector<Slot> old;
        old.swap(slot_);
        slot_.assign(std::max<size_t>(64, old.size() * 2), Slot{});
        mask_ = slot_.size() - 1;
        for (const Slot& s : old)
            if (s.stamp == stamp_) Find(s.key) = s;
    }
    std::vector<Slot> slot_;
    size_t mask_ = 0, count_ = 0;
    uint32_t stamp_ = 0;
};

// Sets that are joined; the smallest number speaks for each, so the order does not matter.
struct Sets {
    std::vector<uint32_t> up;
    void Reset(size_t n) {
        up.resize(n);
        for (size_t i = 0; i < n; ++i) up[i] = static_cast<uint32_t>(i);
    }
    uint32_t Of(uint32_t a) {
        while (up[a] != a) a = up[a] = up[up[a]];
        return a;
    }
    bool Join(uint32_t a, uint32_t b) {
        a = Of(a);
        b = Of(b);
        if (a == b) return false;
        if (a > b) std::swap(a, b);
        up[b] = a;
        return true;
    }
};

inline uint64_t Key(uint32_t a, uint32_t b) { return (static_cast<uint64_t>(a) << 32) | b; }

}  // namespace detail

struct Prepared {
    struct Skin {                    // of a weld, cleaned: `n` rows of that draw's palette, weights that add up to 1
        uint32_t part = 0, vertex = 0;
        uint16_t row[4] = {};
        float w[4] = {};
        int n = 0;
    };
    struct Range {
        uint32_t part, first, count;  // of order[part], in indexes
    };
    struct Cell {
        uint32_t shell = 0, bone = 0;
        uint32_t part = 0;            // with `row`: the matrix it follows; `middle` is in that draw's bind space
        uint16_t row = 0;
        bool closed = false;          // its shell has no open edge, and it is all of it
        float sign = 1;               // -1: its faces look inwards (or the draw is mirrored)
        float area = 0, mass = 0;     // m2; m3 of metal, near enough to share an enemy out by
        V3 middle, lo, hi;            // bind
        std::vector<uint32_t> out;    // its outermost welds
        uint32_t firstWeld = 0, welds = 0;  // of cellWelds
        std::vector<Range> ranges;
    };
    struct Touch {
        static constexpr int kMost = 6;
        uint32_t a = 0, b = 0;        // cells
        int count = 0;                // how much: hand's-width cubes both have surface in
        int samples = 0;
        V3 atA[kMost], atB[kMost];    // the same places, in each one's bind space
    };
    struct Seam {                     // two cells of one shell
        uint32_t a = 0, b = 0;
        int count = 0;
        std::array<uint32_t, 4> weld{};
    };
    struct Dropped {
        uint32_t badIndex = 0, badPlace = 0, flat = 0;  // triangles
    };

    std::vector<Skin> skins;                        // one a weld
    std::vector<std::vector<uint32_t>> weldOf;      // [draw][vertex], kNone: no good
    std::vector<std::vector<uint32_t>> order;       // [draw]: its good triangles, cell by cell
    std::vector<Cell> cells;
    std::vector<uint32_t> cellWelds;
    std::vector<uint32_t> cellsOfShell;             // shell -> how many cells
    std::vector<Touch> touches;
    std::vector<Seam> seams;
    std::vector<uint32_t> grain;                    // welds, evenly over the surface: how much of it is on which side of a plane
    std::vector<size_t> vertices, indexes, rows;    // of each draw: the body at the death must be the same
    uint32_t bones = 0, shells = 0, spaces = 0;
    float size = 0;                                 // m: the longest side of its box, as posed
    float mass = 0;                                 // the cells' together
    float reach = 0;                                // m: what counts as touching
    bool clockwise = false;                         // the draws' triangles are seen from outside going with the clock
    Dropped dropped;

    bool Fits(const Body& b) const {
        if (b.parts.size() != vertices.size() || cells.empty()) return false;
        for (size_t i = 0; i < b.parts.size(); ++i)
            if (b.parts[i].bind.size() != vertices[i] || b.parts[i].index.size() != indexes[i] || b.parts[i].palette.size() < rows[i]) return false;
        return true;
    }
};

inline V3 PosedAt(const std::vector<M34>& palette, const Prepared::Skin& s, V3 bind) {
    if (s.n == 1) return Apply(palette[s.row[0]], bind);
    V3 p;
    for (int k = 0; k < s.n; ++k) p += Apply(palette[s.row[k]], bind) * s.w[k];
    return p;
}

class Preparer {
public:
    // False: there is nothing in it that could break.
    bool Prepare(const Body& body, Prepared* out) {
        *out = Prepared{};
        b_ = &body;
        p_ = out;
        Vertices();
        if (!Bones() || !Welds()) return false;
        Shells();
        if (out->cells.empty()) return false;
        Measure();
        Touches(false);
        if (out->spaces > 1) Touches(true);
        Apart();
        Grain();
        return out->mass > 0;
    }

private:
    static constexpr float kFar = 2000;       // m from the body's origin: no place of an enemy's
    static constexpr float kSheet = 0.05f;    // m: how thick a plate without a back is taken to be

    void Vertices() {
        const size_t n = b_->parts.size();
        Prepared& p = *p_;
        skin_.assign(n, {});
        posed_.assign(n, {});
        p.weldOf.assign(n, {});
        for (size_t d = 0; d < n; ++d) {
            const Part& part = b_->parts[d];
            const size_t rows = part.palette.size();
            p.vertices.push_back(part.bind.size());
            p.indexes.push_back(part.index.size());
            size_t used = 0;
            std::vector<uint8_t> good(rows, 0);
            for (size_t r = 0; r < rows; ++r) {
                bool ok = true;
                for (int i = 0; i < 12; ++i) ok = ok && std::isfinite(part.palette[r].m[i / 4][i % 4]);
                good[r] = ok;
            }
            skin_[d].resize(part.bind.size());
            posed_[d].resize(part.bind.size());
            for (size_t v = 0; v < part.bind.size(); ++v) {
                Prepared::Skin& s = skin_[d][v];
                s.part = static_cast<uint32_t>(d);
                s.vertex = static_cast<uint32_t>(v);
                float sum = 0;
                for (int k = 0; k < 4 && v < part.joint.size(); ++k) {
                    // A draw without weights is rigid.
                    const float w = v < part.weight.size() ? part.weight[v][k] : k ? 0.0f : 1.0f;
                    const uint16_t row = part.joint[v][k];
                    if (!(w > 1e-4f) || !std::isfinite(w) || row >= rows || !good[row]) continue;
                    int at = 0;
                    while (at < s.n && s.row[at] != row) ++at;
                    if (at == s.n) s.row[s.n++] = row;
                    s.w[at] += w;
                    sum += w;
                }
                if (!s.n) continue;
                for (int k = 0; k < s.n; ++k) s.w[k] /= sum;
                // The strongest first.
                for (int k = 1; k < s.n; ++k)
                    for (int j = k; j > 0 && s.w[j] > s.w[j - 1]; --j) {
                        std::swap(s.w[j], s.w[j - 1]);
                        std::swap(s.row[j], s.row[j - 1]);
                    }
                for (int k = 0; k < s.n; ++k) used = std::max<size_t>(used, s.row[k] + 1u);
                posed_[d][v] = PosedAt(part.palette, s, part.bind[v]);
                if (!Finite(part.bind[v]) || Len2(part.bind[v]) > kFar * kFar || !Finite(posed_[d][v]) || Len2(posed_[d][v]) > kFar * kFar) s.n = 0;
            }
            p.rows.push_back(used);
        }
    }

    static bool SameMatrix(const M34& a, const M34& b, V3 mid, V3 half) {
        const V3 at[4] = {mid, mid + V3{half.x, 0, 0}, mid + V3{0, half.y, 0}, mid + V3{0, 0, half.z}};
        for (V3 p : at)
            if (Len2(Apply(a, p) - Apply(b, p)) > 0.002f * 0.002f) return false;
        return true;
    }

    // Which rows of which palettes are one bone, and which draws share a bind space.
    bool Bones() {
        struct Known {
            uint32_t part;
            uint16_t row;
        };
        std::vector<Known> known;
        std::vector<V3> knownAt;  // the middle of what follows it
        std::vector<V3> mid(b_->parts.size()), half(b_->parts.size());
        detail::Sets space;
        space.Reset(b_->parts.size());
        bone_.assign(b_->parts.size(), {});
        for (size_t d = 0; d < b_->parts.size(); ++d) {
            const Part& part = b_->parts[d];
            V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
            std::vector<uint32_t> used(part.palette.size(), 0);
            std::vector<V3> at(part.palette.size());
            for (const Prepared::Skin& s : skin_[d]) {
                if (!s.n) continue;
                lo = Least(lo, part.bind[s.vertex]);
                hi = Most(hi, part.bind[s.vertex]);
                for (int k = 0; k < s.n; ++k) ++used[s.row[k]];
                at[s.row[0]] += posed_[d][s.vertex];
            }
            mid[d] = (lo + hi) * 0.5f;
            half[d] = Most((hi - lo) * 0.5f, {0.5f, 0.5f, 0.5f});
            bone_[d].assign(part.palette.size(), kNone);
            // Caught in its bind pose, most matrices are the same: then a row's number is all there is to tell bones apart by, and two
            // draws' rows are one bone only when what follows them is in one place.
            size_t rows = 0, same = 0;
            for (size_t r = 0; r < used.size(); ++r) {
                if (!used[r]) continue;
                at[r] = at[r] * (1.0f / static_cast<float>(used[r]));
                size_t n = 0;
                for (size_t q = 0; q < used.size(); ++q) n += used[q] && SameMatrix(part.palette[q], part.palette[r], mid[d], half[d]);
                same = std::max(same, n);
                ++rows;
            }
            const bool still = same >= 4 && same * 2 > rows;
            for (size_t r = 0; r < used.size(); ++r) {
                if (!used[r]) continue;
                for (size_t k = 0; k < known.size(); ++k) {
                    const Known& o = known[k];
                    if (!SameMatrix(b_->parts[o.part].palette[o.row], part.palette[r], mid[d], half[d])) continue;
                    space.Join(o.part, static_cast<uint32_t>(d));
                    if (still && (o.part == d || o.row != r || Len(knownAt[k] - at[r]) > 0.5f * Len(half[d]))) continue;
                    bone_[d][r] = static_cast<uint32_t>(k);
                    break;
                }
                if (bone_[d][r] != kNone) continue;
                bone_[d][r] = static_cast<uint32_t>(known.size());
                known.push_back({static_cast<uint32_t>(d), static_cast<uint16_t>(r)});
                knownAt.push_back(at[r]);
            }
        }
        if (known.empty()) return false;
        p_->bones = static_cast<uint32_t>(known.size());
        space_.resize(b_->parts.size());
        std::vector<uint32_t> number(b_->parts.size(), kNone);
        for (size_t d = 0; d < b_->parts.size(); ++d) {
            uint32_t& n = number[space.Of(static_cast<uint32_t>(d))];
            if (n == kNone) n = p_->spaces++;
            space_[d] = n;
        }
        return true;
    }

    bool Kin(const Prepared::Skin& a, const Prepared::Skin& b) const {
        if (a.n != b.n) return false;
        for (int k = 0; k < a.n; ++k) {
            const uint32_t bone = bone_[a.part][a.row[k]];
            bool found = false;
            for (int j = 0; j < b.n; ++j) found = found || (bone_[b.part][b.row[j]] == bone && std::fabs(a.w[k] - b.w[j]) < 0.03f);
            if (!found) return false;
        }
        return true;
    }

    bool Welds() {
        Prepared& p = *p_;
        size_t all = 0;
        for (const Part& part : b_->parts) all += part.bind.size();
        table_.Clear(all);
        std::vector<uint32_t> next;
        next.reserve(all);
        p.skins.reserve(all);
        for (size_t d = 0; d < b_->parts.size(); ++d) {
            const Part& part = b_->parts[d];
            p.weldOf[d].assign(part.bind.size(), kNone);
            for (size_t v = 0; v < part.bind.size(); ++v) {
                const Prepared::Skin& s = skin_[d][v];
                if (!s.n) continue;
                const V3 at = part.bind[v];
                const auto cell = [](float f) { return static_cast<uint64_t>(std::llround(static_cast<double>(f) * 10000.0)) & 0xFFFFF; };
                uint32_t& head = table_.At((cell(at.x) << 40 | cell(at.y) << 20 | cell(at.z)) ^ (static_cast<uint64_t>(space_[d]) << 60));
                uint32_t w = head;
                for (; w != kNone; w = next[w]) {
                    const Prepared::Skin& o = p.skins[w];
                    if (space_[o.part] == space_[d] && Len2(b_->parts[o.part].bind[o.vertex] - at) < 4e-8f && Kin(s, o)) break;
                }
                if (w == kNone) {
                    w = static_cast<uint32_t>(p.skins.size());
                    next.push_back(head);
                    head = w;
                    p.skins.push_back(s);
                }
                p.weldOf[d][v] = w;
            }
        }
        return !p.skins.empty();
    }

    void Shells() {
        Prepared& p = *p_;
        const size_t draws = b_->parts.size();
        detail::Sets shell;
        shell.Reset(p.skins.size());
        struct T {
            uint32_t v[3];
            uint32_t bone, cell;
            float area;
        };
        std::vector<std::vector<T>> tri(draws);
        for (size_t d = 0; d < draws; ++d) {
            const Part& part = b_->parts[d];
            const std::vector<uint32_t>& weldOf = p.weldOf[d];
            tri[d].reserve(part.index.size() / 3);
            for (size_t i = 0; i + 2 < part.index.size(); i += 3) {
                T t{{part.index[i], part.index[i + 1], part.index[i + 2]}, 0, 0, 0};
                if (t.v[0] >= weldOf.size() || t.v[1] >= weldOf.size() || t.v[2] >= weldOf.size()) {
                    ++p.dropped.badIndex;
                    continue;
                }
                const uint32_t w[3] = {weldOf[t.v[0]], weldOf[t.v[1]], weldOf[t.v[2]]};
                if (w[0] == kNone || w[1] == kNone || w[2] == kNone) {
                    ++p.dropped.badPlace;
                    continue;
                }
                if (w[0] == w[1] || w[1] == w[2] || w[2] == w[0]) {
                    ++p.dropped.flat;
                    continue;
                }
                shell.Join(w[0], w[1]);
                shell.Join(w[0], w[2]);
                // The bone most of it follows.
                uint32_t bone[12];
                float weight[12];
                int n = 0;
                for (uint32_t x : w) {
                    const Prepared::Skin& s = p.skins[x];
                    for (int k = 0; k < s.n; ++k) {
                        const uint32_t b = bone_[s.part][s.row[k]];
                        int j = 0;
                        while (j < n && bone[j] != b) ++j;
                        if (j == n) {
                            bone[n] = b;
                            weight[n++] = 0;
                        }
                        weight[j] += s.w[k];
                    }
                }
                int best = 0;
                for (int k = 1; k < n; ++k)
                    if (weight[k] > weight[best] + 1e-4f || (weight[k] > weight[best] - 1e-4f && bone[k] < bone[best])) best = k;
                t.bone = bone[best];
                const V3 a = posed_[d][t.v[0]];
                t.area = 0.5f * Len(Cross(posed_[d][t.v[1]] - a, posed_[d][t.v[2]] - a));
                tri[d].push_back(t);
            }
        }
        // Cells: a shell's triangles by bone.
        struct C {
            uint32_t root, bone;
            double area = 0;
        };
        std::vector<C> found;
        table_.Clear(4096);
        for (size_t d = 0; d < draws; ++d)
            for (T& t : tri[d]) {
                const uint32_t root = shell.Of(p.weldOf[d][t.v[0]]);
                uint32_t& c = table_.At(detail::Key(root, t.bone));
                if (c == kNone) {
                    c = static_cast<uint32_t>(found.size());
                    found.push_back({root, t.bone});
                }
                t.cell = c;
                found[c].area += t.area;
            }
        // What is too little of its shell to be a part of its own goes with the shell's largest.
        std::vector<uint32_t> largest(p.skins.size(), kNone);
        std::vector<double> area(p.skins.size(), 0);
        for (uint32_t c = 0; c < found.size(); ++c) {
            uint32_t& l = largest[found[c].root];
            if (l == kNone || found[c].area > found[l].area) l = c;
            area[found[c].root] += found[c].area;
        }
        std::vector<uint32_t> to(found.size()), number(found.size(), kNone), shellNo(p.skins.size(), kNone);
        for (uint32_t c = 0; c < found.size(); ++c) {
            const uint32_t l = largest[found[c].root];
            to[c] = c != l && found[c].area < 0.08 * area[found[c].root] ? l : c;
        }
        for (uint32_t c = 0; c < found.size(); ++c) {
            if (to[c] != c) continue;
            number[c] = static_cast<uint32_t>(p.cells.size());
            Prepared::Cell n;
            uint32_t& s = shellNo[found[c].root];
            if (s == kNone) {
                s = p.shells++;
                p.cellsOfShell.push_back(0);
            }
            ++p.cellsOfShell[s];
            n.shell = s;
            n.bone = found[c].bone;
            p.cells.push_back(std::move(n));
        }
        // Each draw's triangles in the order of their cells.
        p.order.assign(draws, {});
        std::vector<uint32_t> count;
        for (size_t d = 0; d < draws; ++d) {
            count.assign(p.cells.size() + 1, 0);
            for (T& t : tri[d]) ++count[(t.cell = number[to[t.cell]]) + 1];
            for (size_t c = 0; c < p.cells.size(); ++c) {
                if (count[c + 1]) p.cells[c].ranges.push_back({static_cast<uint32_t>(d), count[c] * 3, count[c + 1] * 3});
                count[c + 1] += count[c];
            }
            p.order[d].resize(tri[d].size() * 3);
            for (const T& t : tri[d]) {
                const size_t at = static_cast<size_t>(count[t.cell]++) * 3;
                std::copy(t.v, t.v + 3, p.order[d].begin() + static_cast<std::ptrdiff_t>(at));
            }
        }
        // Each cell's welds, and where two cells of one shell meet.
        std::vector<uint32_t> last(p.skins.size(), kNone);
        table_.Clear(256);
        for (uint32_t c = 0; c < p.cells.size(); ++c) {
            Prepared::Cell& cell = p.cells[c];
            cell.firstWeld = static_cast<uint32_t>(p.cellWelds.size());
            for (const Prepared::Range& r : cell.ranges)
                for (uint32_t i = r.first; i < r.first + r.count; ++i) {
                    const uint32_t w = p.weldOf[r.part][p.order[r.part][i]];
                    if (last[w] == c) continue;
                    if (last[w] != kNone && p.cells[last[w]].shell == cell.shell) {
                        uint32_t& s = table_.At(detail::Key(last[w], c));
                        if (s == kNone) {
                            s = static_cast<uint32_t>(p.seams.size());
                            p.seams.push_back({last[w], c});
                        }
                        Prepared::Seam& m = p.seams[s];
                        // Four places, spread over it.
                        if (m.count < 4) m.weld[static_cast<size_t>(m.count)] = w;
                        else if (m.count % 5 == 0) m.weld[static_cast<size_t>(m.count / 5 % 4)] = w;
                        ++m.count;
                    }
                    last[w] = c;
                    p.cellWelds.push_back(w);
                }
            cell.welds = static_cast<uint32_t>(p.cellWelds.size()) - cell.firstWeld;
        }
    }

    // The integrals of x n over a surface: volume times identity when it is closed (the divergence theorem).
    struct Surface {
        double m[3][3] = {}, area = 0, first[3] = {}, vol[3] = {};
        void Add(V3 a, V3 b, V3 c) {
            const V3 n = Cross(b - a, c - a) * 0.5f, x = (a + b + c) * (1.0f / 3);
            const float N[3] = {n.x, n.y, n.z}, X[3] = {x.x, x.y, x.z};
            const double s = Len(n), v = Dot(x, n) / 3.0;
            area += s;
            for (int i = 0; i < 3; ++i) {
                first[i] += X[i] * s;
                vol[i] += X[i] * 0.75 * v;
                for (int j = 0; j < 3; ++j) m[i][j] += static_cast<double>(X[i]) * N[j];
            }
        }
        double Volume() const { return (m[0][0] + m[1][1] + m[2][2]) / 3; }
        bool Closed() const {
            const double v = Volume(), slack = 0.03 * std::fabs(v) + 1e-9;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    if (std::fabs(m[i][j] - (i == j ? v : 0.0)) > slack) return false;
            return std::fabs(v) > 1e-7;
        }
    };

    void Measure() {
        Prepared& p = *p_;
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (const Prepared::Skin& s : p.skins) {
            lo = Least(lo, posed_[s.part][s.vertex]);
            hi = Most(hi, posed_[s.part][s.vertex]);
        }
        p.size = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 0.01f});
        std::vector<Surface> whole(p.shells), own(p.cells.size());
        std::vector<V3> about(p.shells, V3{NAN, 0, 0});
        for (size_t c = 0; c < p.cells.size(); ++c) {
            Prepared::Cell& cell = p.cells[c];
            V3& o = about[cell.shell];
            if (std::isnan(o.x)) {
                const Prepared::Skin& s = p.skins[p.cellWelds[cell.firstWeld]];
                o = posed_[s.part][s.vertex];
            }
            for (const Prepared::Range& r : cell.ranges)
                for (uint32_t i = r.first; i < r.first + r.count; i += 3) {
                    const uint32_t* v = &p.order[r.part][i];
                    const std::vector<V3>& at = posed_[r.part];
                    whole[cell.shell].Add(at[v[0]] - o, at[v[1]] - o, at[v[2]] - o);
                    own[c].Add(at[v[0]] - o, at[v[1]] - o, at[v[2]] - o);
                }
        }
        double around = 0;  // the closed shells' volumes, with their signs: which way this model's faces look
        for (Surface& s : whole)
            if (s.Closed()) around += s.Volume();
        p.clockwise = around < 0;
        for (size_t c = 0; c < p.cells.size(); ++c) {
            Prepared::Cell& cell = p.cells[c];
            const Surface &s = own[c], &all = whole[cell.shell];
            const bool shut = all.Closed(), alone = p.cellsOfShell[cell.shell] == 1;
            cell.sign = shut ? (all.Volume() < 0 ? -1.0f : 1.0f) : p.clockwise ? -1.0f : 1.0f;
            cell.closed = shut && alone;
            cell.area = static_cast<float>(s.area);
            const double share = all.area > 0 ? s.area / all.area : 0;
            cell.mass = static_cast<float>(shut ? std::fabs(all.Volume()) * share : s.area * kSheet);
            p.mass += cell.mass;
            // The matrix it goes by: its bone's, in the draw of its first triangle that has it.
            const Prepared::Skin* by = nullptr;
            for (uint32_t i = 0; i < cell.welds && !by; ++i) {
                const Prepared::Skin& k = p.skins[p.cellWelds[cell.firstWeld + i]];
                if (bone_[k.part][k.row[0]] == cell.bone) by = &k;
            }
            if (!by) by = &p.skins[p.cellWelds[cell.firstWeld]];
            cell.part = by->part;
            cell.row = by->row[0];
            V3 mid = about[cell.shell];
            const double v = all.Volume();
            if (cell.closed) mid += V3{static_cast<float>(s.vol[0] / v), static_cast<float>(s.vol[1] / v), static_cast<float>(s.vol[2] / v)};
            else if (s.area > 0) mid += V3{static_cast<float>(s.first[0] / s.area), static_cast<float>(s.first[1] / s.area), static_cast<float>(s.first[2] / s.area)};
            M34 back;
            cell.lo = {1e9f, 1e9f, 1e9f};
            cell.hi = {-1e9f, -1e9f, -1e9f};
            float far_[kWays * 2];
            uint32_t who[kWays * 2];
            std::fill(far_, far_ + kWays * 2, -1e9f);
            for (uint32_t i = 0; i < cell.welds; ++i) {
                const uint32_t w = p.cellWelds[cell.firstWeld + i];
                const Prepared::Skin& k = p.skins[w];
                const V3 at = b_->parts[k.part].bind[k.vertex];
                cell.lo = Least(cell.lo, at);
                cell.hi = Most(cell.hi, at);
                for (int j = 0; j < kWays; ++j) {
                    const float d = Dot(at, kWay[j]);
                    if (d > far_[j]) far_[j] = d, who[j] = w;
                    if (-d > far_[kWays + j]) far_[kWays + j] = -d, who[kWays + j] = w;
                }
            }
            cell.middle = Undo(b_->parts[cell.part].palette[cell.row], &back) ? Apply(back, mid) : (cell.lo + cell.hi) * 0.5f;
            std::sort(who, who + kWays * 2);
            cell.out.assign(who, std::unique(who, who + kWays * 2));
        }
    }

    // The surfaces in small cubes: two cells with surface in one cube touch there. Twice, the second time half a cube further, so that
    // a border between two cubes hides nothing.
    void Touches(bool posed) {
        Prepared& p = *p_;
        double area = 0;
        for (const Prepared::Cell& c : p.cells) area += c.area;
        if (!posed) p.reach = std::clamp(0.007f * p.size, 0.02f, 0.25f);
        const float cube = std::max(p.reach, static_cast<float>(std::sqrt(area / 60000.0)));
        if (!posed) {
            table_.Clear(1024);  // the pairs
        }
        for (int half = 0; half < 2; ++half) {
            cubes_.Clear(1 << 17);
            nodes_.clear();
            const float shift = 512 + 0.5f * half;
            for (uint32_t c = 0; c < p.cells.size(); ++c) {
                const Prepared::Cell& cell = p.cells[c];
                for (const Prepared::Range& r : cell.ranges) {
                    const std::vector<V3>& at = posed ? posed_[r.part] : b_->parts[r.part].bind;
                    const uint64_t space = posed ? 0 : space_[r.part];
                    for (uint32_t i = r.first; i < r.first + r.count; i += 3) {
                        const uint32_t* v = &p.order[r.part][i];
                        const V3 a = at[v[0]], ab = at[v[1]] - a, ac = at[v[2]] - a;
                        const float longest = std::sqrt(std::max({Len2(ab), Len2(ac), Len2(ab - ac)}));
                        const int n = std::clamp(static_cast<int>(std::ceil(longest / (0.8f * cube))), 1, 256);
                        for (int y = 0; y < n; ++y)
                            for (int x = 0; x < n - y; ++x) {
                                const V3 q = a + ab * ((static_cast<float>(x) + 0.333f) / n) + ac * ((static_cast<float>(y) + 0.333f) / n);
                                const V3 g = q * (1 / cube) + V3{shift, shift, shift};
                                if (!(g.x > 0 && g.y > 0 && g.z > 0 && g.x < 32000 && g.y < 32000 && g.z < 32000)) continue;
                                const uint64_t key = (space << 48) | (static_cast<uint64_t>(g.x) << 32) | (static_cast<uint64_t>(g.y) << 16) | static_cast<uint64_t>(g.z);
                                Put(key, c, q, posed);
                            }
                    }
                }
            }
        }
    }
    void Put(uint64_t key, uint32_t c, V3 at, bool posed) {
        uint32_t& head = cubes_.At(key);
        int n = 0;
        for (uint32_t i = head; i != kNone; i = nodes_[i].next, ++n)
            if (nodes_[i].cell == c || n > 10) return;
        for (uint32_t i = head; i != kNone; i = nodes_[i].next) Touching(nodes_[i].cell, c, at, posed);
        nodes_.push_back({c, head});
        head = static_cast<uint32_t>(nodes_.size() - 1);
    }
    void Touching(uint32_t a, uint32_t b, V3 at, bool posed) {
        Prepared& p = *p_;
        if (a > b) std::swap(a, b);
        const Prepared::Cell &A = p.cells[a], &B = p.cells[b];
        if (A.shell == B.shell || (posed && space_[A.part] == space_[B.part])) return;
        uint32_t& i = table_.At(detail::Key(a, b));
        if (i == kNone) {
            i = static_cast<uint32_t>(p.touches.size());
            p.touches.push_back({});
            p.touches.back().a = a;
            p.touches.back().b = b;
        }
        Prepared::Touch& t = p.touches[i];
        const int n = t.count++;
        int to = -1;
        if (n < Prepared::Touch::kMost) to = t.samples++;
        else if (n % 7 == 0) to = n / 7 % Prepared::Touch::kMost;
        if (to < 0) return;
        t.atA[to] = t.atB[to] = at;
        if (posed) {
            M34 back;
            if (Undo(b_->parts[A.part].palette[A.row], &back)) t.atA[to] = Apply(back, at);
            if (Undo(b_->parts[B.part].palette[B.row], &back)) t.atB[to] = Apply(back, at);
        }
    }

    // Both feet of a mech that stands straight have the same matrix: what follows "one bone" in two places is two bones.
    void Apart() {
        Prepared& p = *p_;
        detail::Sets lot;
        lot.Reset(p.cells.size());
        for (const Prepared::Touch& t : p.touches)
            if (p.cells[t.a].bone == p.cells[t.b].bone) lot.Join(t.a, t.b);
        for (const Prepared::Seam& t : p.seams)
            if (p.cells[t.a].bone == p.cells[t.b].bone) lot.Join(t.a, t.b);
        struct L {
            uint32_t bone, root;
            V3 lo, hi;
            bool on = true;
        };
        std::vector<L> all;
        std::vector<uint32_t> of(p.cells.size(), kNone);
        for (uint32_t c = 0; c < p.cells.size(); ++c) {
            uint32_t& n = of[lot.Of(c)];
            if (n == kNone) {
                n = static_cast<uint32_t>(all.size());
                all.push_back({p.cells[c].bone, lot.Of(c), p.cells[c].lo, p.cells[c].hi});
            }
            all[n].lo = Least(all[n].lo, p.cells[c].lo);
            all[n].hi = Most(all[n].hi, p.cells[c].hi);
        }
        std::stable_sort(all.begin(), all.end(), [](const L& a, const L& b) { return a.bone < b.bone; });
        const float near_ = 0.06f * p.size;
        for (bool more = true; more;) {
            more = false;
            for (size_t i = 0; i < all.size(); ++i) {
                if (!all[i].on) continue;
                for (size_t j = i + 1; j < all.size() && all[j].bone == all[i].bone; ++j) {
                    if (!all[j].on || Len(Most(Most(all[i].lo - all[j].hi, all[j].lo - all[i].hi), {})) > near_) continue;
                    all[i].lo = Least(all[i].lo, all[j].lo);
                    all[i].hi = Most(all[i].hi, all[j].hi);
                    lot.Join(all[i].root, all[j].root);
                    all[j].on = false;
                    more = true;
                }
            }
        }
        std::vector<uint32_t> number(p.cells.size(), kNone);
        std::vector<uint8_t> taken(p.bones, 0);
        for (uint32_t c = 0; c < p.cells.size(); ++c) {
            uint32_t& n = number[lot.Of(c)];
            const uint32_t bone = p.cells[c].bone;
            if (n == kNone) {
                n = taken[bone] ? p.bones++ : bone;
                if (n == bone) taken[bone] = 1;
            }
            p.cells[c].bone = n;
        }
    }

    void Grain() {
        Prepared& p = *p_;
        double all = 0, sum = 0;
        for (const Prepared::Cell& c : p.cells) all += c.area;
        const double step = all / 1500;
        double at = step * 0.5;
        for (size_t d = 0; d < p.order.size(); ++d)
            for (size_t i = 0; i < p.order[d].size(); i += 3) {
                const uint32_t* v = &p.order[d][i];
                const V3 a = posed_[d][v[0]];
                sum += 0.5 * Len(Cross(posed_[d][v[1]] - a, posed_[d][v[2]] - a));
                for (int k = 0; sum > at && p.grain.size() < 4000; at += step, ++k) p.grain.push_back(p.weldOf[d][v[k % 3]]);
            }
    }

    struct Node {
        uint32_t cell, next;
    };
    const Body* b_ = nullptr;
    Prepared* p_ = nullptr;
    std::vector<std::vector<Prepared::Skin>> skin_;
    std::vector<std::vector<V3>> posed_;
    std::vector<std::vector<uint32_t>> bone_;  // [draw][row]
    std::vector<uint32_t> space_;
    detail::Table table_, cubes_;
    std::vector<Node> nodes_;
};

inline bool Prepare(const Body& body, Prepared* out) { return Preparer().Prepare(body, out); }

}  // namespace rv::wreck
