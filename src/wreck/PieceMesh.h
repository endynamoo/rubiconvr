#pragma once

// An enemy's meshes made ready to be drawn in pieces, by the game's own draws (docs/WRECK.md "Drawn in pieces"). The pure part:
// enemy_mesh_selftest.
//
// The game's shader moves a vertex by the rows of the palette its joints name. So a piece needs no draw of its own: its vertices name rows of
// their own, and those rows are the bones as they were at the death, moved with the piece. One draw a mesh stays one draw a mesh, with the
// game's materials, passes and light; only the vertices, the indices and what stands in the palette are ours.
//
// The palette is the game's own buffer, with the game's room: 38 bones in a buffer of 64 rows, say. A joint that one piece uses keeps its row,
// so that what the game wrote there for the frame before still fits; one that several use gets a free row for each further piece. When the room
// runs out, the joints a piece hardly uses are folded into its main one: those vertices are put where they were, and move with the piece all the
// same. Meshes that share a palette share the rows.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "wreck/EnemyDraws.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck::draws {

// ---- Matrices ----------------------------------------------------------------------------------------------------------------

inline M34 VMul(const M34& a, const M34& b) {  // a after b
    M34 m;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 4; ++k) m.m[i][k] = a.m[i][0] * b.m[0][k] + a.m[i][1] * b.m[1][k] + a.m[i][2] * b.m[2][k] + (k == 3 ? a.m[i][3] : 0.0f);
    return m;
}
inline M34 VMatrix(const Rigid& r) {
    const Quat q = r.turn;
    M34 m;
    m.m[0][0] = 1 - 2 * (q.y * q.y + q.z * q.z), m.m[0][1] = 2 * (q.x * q.y - q.z * q.w), m.m[0][2] = 2 * (q.x * q.z + q.y * q.w);
    m.m[1][0] = 2 * (q.x * q.y + q.z * q.w), m.m[1][1] = 1 - 2 * (q.x * q.x + q.z * q.z), m.m[1][2] = 2 * (q.y * q.z - q.x * q.w);
    m.m[2][0] = 2 * (q.x * q.z - q.y * q.w), m.m[2][1] = 2 * (q.y * q.z + q.x * q.w), m.m[2][2] = 1 - 2 * (q.x * q.x + q.y * q.y);
    m.m[0][3] = m.m[1][3] = m.m[2][3] = 0;
    const V3 a = VApply(m, r.about);
    m.m[0][3] = r.about.x + r.move.x - a.x, m.m[1][3] = r.about.y + r.move.y - a.y, m.m[2][3] = r.about.z + r.move.z - a.z;
    return m;
}
inline bool VInverse(const M34& a, M34* out) {
    const auto& m = a.m;
    const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (!(std::fabs(det) > 1e-9f)) return false;
    M34 o;
    const float s = 1 / det;
    o.m[0][0] = c00 * s, o.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * s, o.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * s;
    o.m[1][0] = c01 * s, o.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * s, o.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * s;
    o.m[2][0] = c02 * s, o.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * s, o.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * s;
    o.m[0][3] = o.m[1][3] = o.m[2][3] = 0;
    const V3 t = VApply(o, {m[0][3], m[1][3], m[2][3]});
    o.m[0][3] = -t.x, o.m[1][3] = -t.y, o.m[2][3] = -t.z;
    *out = o;
    return true;
}

// ---- A vertex' lanes written ------------------------------------------------------------------------------------------------------

inline uint16_t ToHalf(float v) {
    const uint16_t sign = std::signbit(v) ? 0x8000 : 0;
    v = std::fabs(v);
    if (!(v < 65520.0f)) return static_cast<uint16_t>(sign | 0x7C00);
    if (v < 6.103515625e-5f) return static_cast<uint16_t>(sign | static_cast<uint16_t>(std::lrint(std::ldexp(v, 24))));
    int e = 0;
    const float m = std::frexp(v, &e);  // 0.5..1
    const uint32_t bits = static_cast<uint32_t>(std::lrint(std::ldexp(m, 11)));  // 1024..2048
    return static_cast<uint16_t>(sign | ((static_cast<uint32_t>(e + 14) << 10) + (bits - 1024)));
}
// False: a value the format has no room for (it is written as near as it goes).
inline bool WriteLanes(const FormatInfo& f, const float in[4], uint8_t* p) {
    bool ok = true;
    auto within = [&](float v, float lo, float hi) {
        if (!(v >= lo - 0.002f && v <= hi + 0.002f)) ok = false;
        return std::isfinite(v) ? std::clamp(v, lo, hi) : 0.0f;
    };
    if (f.bits == 10) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const float most = i == 3 ? 3.0f : 1023.0f;
            const float x = f.kind == 'n' ? within(in[i], 0, 1) * most : within(in[i], 0, most);
            v |= static_cast<uint32_t>(std::lrint(x)) << (i == 3 ? 30 : i * 10);
        }
        std::memcpy(p, &v, 4);
        return ok;
    }
    for (int i = 0; i < f.lanes; ++i) {
        const float x = in[i];
        if (f.bits == 32) {
            uint32_t v = 0;
            if (f.kind == 'f') std::memcpy(&v, &x, 4);
            else if (f.kind == 'i') v = static_cast<uint32_t>(static_cast<int32_t>(std::llrint(within(x, -2e9f, 2e9f))));
            else v = static_cast<uint32_t>(std::llrint(within(x, 0, 4e9f)));
            std::memcpy(p + i * 4, &v, 4);
        } else if (f.bits == 16) {
            uint16_t v = 0;
            if (f.kind == 'f') v = ToHalf(x);
            else if (f.kind == 'n') v = static_cast<uint16_t>(std::lrint(within(x, 0, 1) * 65535));
            else if (f.kind == 's') v = static_cast<uint16_t>(static_cast<int16_t>(std::lrint(within(x, -1, 1) * 32767)));
            else if (f.kind == 'i') v = static_cast<uint16_t>(static_cast<int16_t>(std::lrint(within(x, -32768, 32767))));
            else v = static_cast<uint16_t>(std::lrint(within(x, 0, 65535)));
            std::memcpy(p + i * 2, &v, 2);
        } else {
            uint8_t v = 0;
            if (f.kind == 'n') v = static_cast<uint8_t>(std::lrint(within(x, 0, 1) * 255));
            else if (f.kind == 's') v = static_cast<uint8_t>(static_cast<int8_t>(std::lrint(within(x, -1, 1) * 127)));
            else if (f.kind == 'i') v = static_cast<uint8_t>(static_cast<int8_t>(std::lrint(within(x, -128, 127))));
            else v = static_cast<uint8_t>(std::lrint(within(x, 0, 255)));
            p[i] = v;
        }
    }
    return ok;
}

// ---- The pieces ----------------------------------------------------------------------------------------------------------------------

struct RowOf {
    uint16_t piece = 0, joint = 0;
    bool used = false;
};
// One mesh of the palette's.
struct PieceSource {
    const Part* part = nullptr;
    const PartPieces* pieces = nullptr;
    VertexForm form;
    const InputElement* layout = nullptr;  // offsets filled in
    int elements = 0;
    const uint8_t* raw[kSlots] = {};       // the game's vertices from the number `least` on
    uint32_t stride[kSlots] = {};
    const uint32_t* number = nullptr;      // the part's vertex -> its place in `raw`
};
struct PieceMesh {
    std::vector<uint8_t> vertex[kSlots];
    std::vector<uint32_t> index;
    uint32_t vertices = 0;
};
struct PieceSay {
    const char* why = "";
    int rows = 0;            // rows of the palette in use
    int folded = 0;          // vertices put onto their piece's main joint for want of room
    int whole = 0;           // meshes without joints: they go with one piece
};

class PieceBuilder {
public:
    // `rows`: the bones at the death (Part::palette of these meshes); `capacity`: rows the game's buffer has room for. False: `say->why`.
    // `bothSides`: every triangle once more, turned round: the game leaves out what is seen from behind, and most shells of a mech are open there.
    bool Build(const std::vector<PieceSource>& mesh, const std::vector<M34>& rows, int pieces, int capacity, std::vector<RowOf>* row, std::vector<PieceMesh>* out, PieceSay* say, bool bothSides = false) {
        *say = PieceSay{};
        auto no = [&](const char* why) {
            say->why = why;
            return false;
        };
        bones_ = &rows;
        const int joints = static_cast<int>(rows.size());
        if (!joints || pieces < 1 || pieces > 4096) return no("no bones or no pieces");
        for (const PieceSource& s : mesh)
            for (int i = 0; i < 2; ++i)
                if (s.form.joints[i].there && s.form.joints[i].info.bits == 8) capacity = std::min(capacity, 256);
        capacity = std::min(capacity, 4096);
        if (capacity < joints) return no("the palette has less room than bones");
        pieces_ = pieces;
        joints_ = joints;
        use_.assign(static_cast<size_t>(pieces) * static_cast<size_t>(joints), 0.0f);
        row_.assign(static_cast<size_t>(capacity), RowOf{});
        at_.assign(use_.size(), -1);
        made_.assign(mesh.size(), {});
        int fixed = -1;  // the piece that has row 0 for a mesh without joints
        for (size_t m = 0; m < mesh.size(); ++m) {
            if (!Take(mesh[m], &made_[m])) return no("a vertex names a bone that is not there");
            if (mesh[m].form.joints[0].there) continue;
            ++say->whole;
            if (fixed < 0) {
                size_t most = 0;
                for (size_t p = 0; p < mesh[m].pieces->index.size(); ++p)
                    if (mesh[m].pieces->index[p].size() > most) most = mesh[m].pieces->index[p].size(), fixed = static_cast<int>(p);
                fixed = std::max(fixed, 0);
            }
        }
        for (size_t m = 0; m < mesh.size(); ++m) Count(mesh[m], made_[m], fixed);

        // The rows.
        if (fixed >= 0) Give(fixed, 0, 0);
        for (int j = 0; j < joints; ++j) {
            if (row_[static_cast<size_t>(j)].used) continue;
            int best = -1;
            for (int p = 0; p < pieces; ++p)
                if (Use(p, j) > 0 && (best < 0 || Use(p, j) > Use(best, j))) best = p;
            if (best >= 0) Give(best, j, j);
        }
        struct More {
            float use;
            int piece, joint;
        };
        std::vector<More> more;
        std::vector<int> main(static_cast<size_t>(pieces), -1);
        for (int p = 0; p < pieces; ++p) {
            int best = -1;
            bool has = false;
            for (int j = 0; j < joints; ++j) {
                if (!(Use(p, j) > 0)) continue;
                has |= At(p, j) >= 0;
                if (best < 0 || Use(p, j) > Use(p, best)) best = j;
                if (At(p, j) < 0) more.push_back({Use(p, j), p, j});
            }
            if (best >= 0 && !has) more.push_back({1e30f, p, best});  // every piece has one row at least
        }
        std::sort(more.begin(), more.end(), [](const More& a, const More& b) { return a.use != b.use ? a.use > b.use : a.piece != b.piece ? a.piece < b.piece : a.joint < b.joint; });
        for (const More& x : more) {
            if (At(x.piece, x.joint) >= 0) continue;
            const int free_ = Free(joints, capacity);
            if (free_ < 0) {
                if (x.use > 1e29f) return no("more pieces than the palette has room for");
                break;
            }
            Give(x.piece, x.joint, free_);
        }
        for (int p = 0; p < pieces; ++p)
            for (int j = 0; j < joints; ++j)
                if (At(p, j) >= 0 && (main[static_cast<size_t>(p)] < 0 || Use(p, j) > Use(p, main[static_cast<size_t>(p)]))) main[static_cast<size_t>(p)] = j;
        for (const RowOf& r : row_) say->rows += r.used;

        out->assign(mesh.size(), {});
        for (size_t m = 0; m < mesh.size(); ++m)
            if (!Emit(mesh[m], made_[m], main, fixed, &(*out)[m], say)) return no(say->why);
        for (size_t m = 0; bothSides && m < mesh.size(); ++m) {
            std::vector<uint32_t>& x = (*out)[m].index;
            const size_t n = x.size();
            x.reserve(n * 2);
            for (size_t i = 0; i + 2 < n; i += 3) x.push_back(x[i]), x.push_back(x[i + 2]), x.push_back(x[i + 1]);
        }
        *row = row_;
        return true;
    }

private:
    struct Skin {
        uint16_t joint[4] = {};
        float weight[4] = {};
    };
    // A vertex the cut made: where it is as posed, its bones, and its bytes, mixed.
    struct Made {
        std::vector<V3> at;
        std::vector<Skin> skin;
        std::vector<uint8_t> raw[kSlots];
    };

    float& Use(int p, int j) { return use_[static_cast<size_t>(p) * static_cast<size_t>(joints_) + static_cast<size_t>(j)]; }
    int& At(int p, int j) { return at_[static_cast<size_t>(p) * static_cast<size_t>(joints_) + static_cast<size_t>(j)]; }
    void Give(int p, int j, int row) {
        row_[static_cast<size_t>(row)] = {static_cast<uint16_t>(p), static_cast<uint16_t>(j), true};
        At(p, j) = row;
    }
    int Free(int joints, int capacity) const {  // behind the game's own first
        for (int i = joints; i < capacity; ++i)
            if (!row_[static_cast<size_t>(i)].used) return i;
        for (int i = 0; i < joints; ++i)
            if (!row_[static_cast<size_t>(i)].used) return i;
        return -1;
    }

    static const uint8_t* RawOf(const PieceSource& s, const Made& d, uint32_t v, int slot) {
        const size_t own = s.part->bind.size();
        return v < own ? s.raw[slot] + static_cast<size_t>(s.number[v]) * s.stride[slot] : d.raw[slot].data() + (v - own) * s.stride[slot];
    }
    V3 Posed(const PieceSource& s, const Made& d, uint32_t v) const {
        const size_t own = s.part->bind.size();
        if (v >= own) return d.at[v - own];
        V3 o;
        for (int k = 0; k < 4; ++k)
            if (s.part->weight[v][k] > 0) o = VAdd(o, VMul(VApply((*bones_)[s.part->joint[v][k]], s.part->bind[v]), s.part->weight[v][k]));
        return o;
    }
    static Skin SkinOf(const PieceSource& s, const Made& d, uint32_t v) {
        const size_t own = s.part->bind.size();
        if (v >= own) return d.skin[v - own];
        Skin k;
        for (int i = 0; i < 4; ++i) k.joint[i] = s.part->joint[v][i], k.weight[i] = s.part->weight[v][i];
        return k;
    }

    bool Take(const PieceSource& s, Made* d) const {
        for (size_t i = 0; i < s.part->bind.size(); ++i)
            for (int k = 0; k < 4; ++k)
                if (s.part->weight[i][k] > 0 && s.part->joint[i][k] >= joints_) return false;
        const size_t own = s.part->bind.size();
        for (int slot = 0; slot < kSlots; ++slot)
            if (s.raw[slot]) d->raw[slot].resize(s.pieces->added.size() * s.stride[slot]);
        for (size_t i = 0; i < s.pieces->added.size(); ++i) {
            const NewVertex& n = s.pieces->added[i];
            if (n.a >= own + i || n.b >= own + i || !(n.t >= 0 && n.t <= 1)) return false;
            const V3 a = Posed(s, *d, n.a), b = Posed(s, *d, n.b);
            d->at.push_back(VAdd(a, VMul(VSub(b, a), n.t)));
            const Skin x = SkinOf(s, *d, n.a), y = SkinOf(s, *d, n.b);
            struct W {
                float w;
                uint16_t j;
            } w[8];
            int c = 0;
            for (int k = 0; k < 8; ++k) {
                const uint16_t j = k < 4 ? x.joint[k] : y.joint[k - 4];
                const float v = k < 4 ? x.weight[k] * (1 - n.t) : y.weight[k - 4] * n.t;
                if (!(v > 0)) continue;
                int at = 0;
                while (at < c && w[at].j != j) ++at;
                if (at == c) w[c++] = {0, j};
                w[at].w += v;
            }
            std::sort(w, w + c, [](const W& p, const W& q) { return p.w > q.w; });
            Skin z;
            for (int k = 0; k < 4 && k < c; ++k) z.joint[k] = w[k].j, z.weight[k] = w[k].w;
            d->skin.push_back(z);
            // Its bytes: each element mixed in its own format; whole numbers are the nearer one's.
            for (int slot = 0; slot < kSlots; ++slot)
                if (s.raw[slot]) std::memcpy(d->raw[slot].data() + i * s.stride[slot], RawOf(s, *d, n.t < 0.5f ? n.a : n.b, slot), s.stride[slot]);
            for (int e = 0; e < s.elements; ++e) {
                const InputElement& l = s.layout[e];
                const FormatInfo f = InfoOf(l.format);
                if (l.perInstance || l.slot >= kSlots || !s.raw[l.slot] || !f.lanes || f.kind == 'u' || f.kind == 'i' || l.offset + BytesOf(f) > s.stride[l.slot]) continue;
                float p[4], q[4];
                ReadLanes(f, RawOf(s, *d, n.a, l.slot) + l.offset, p);
                ReadLanes(f, RawOf(s, *d, n.b, l.slot) + l.offset, q);
                for (int k = 0; k < 4; ++k) p[k] += (q[k] - p[k]) * n.t;
                WriteLanes(f, p, d->raw[l.slot].data() + i * s.stride[l.slot] + l.offset);
            }
        }
        for (const std::vector<uint32_t>& list : s.pieces->index)
            for (const uint32_t v : list)
                if (v >= own + s.pieces->added.size()) return false;
        return true;
    }

    // How much each piece hangs on each joint.
    void Count(const PieceSource& s, const Made& d, int fixed) {
        if (!s.form.joints[0].there) return void(Use(fixed, 0) += static_cast<float>(s.part->bind.size()));
        const size_t own = s.part->bind.size();
        std::vector<int> seen(own + d.at.size(), -1);
        for (size_t p = 0; p < s.pieces->index.size() && p < static_cast<size_t>(pieces_); ++p)
            for (const uint32_t v : s.pieces->index[p]) {
                if (seen[v] == static_cast<int>(p)) continue;
                seen[v] = static_cast<int>(p);
                if (v >= own) {
                    Use(static_cast<int>(p), d.skin[v - own].joint[0]) += 1;
                    continue;
                }
                EachJoint(s, v, [&](int, int, int j, float w) {
                    if (w > 0 && j < joints_) Use(static_cast<int>(p), j) += w;
                });
            }
    }
    // The joints as they stand in the vertex, up to eight: fn(lane set, lane, joint, weight).
    template <class Fn>
    static void EachJoint(const PieceSource& s, uint32_t v, Fn&& fn) {
        for (int k = 0; k < 2; ++k) {
            const Lane &j = s.form.joints[k], &w = s.form.weights[k];
            if (!j.there || (k && !w.there)) continue;
            float a[4], b[4] = {1, 0, 0, 0};
            ReadJoints(j.info, s.raw[j.slot] + static_cast<size_t>(s.number[v]) * s.stride[j.slot] + j.offset, a);
            if (w.there) {
                ReadLanes(w.info, s.raw[w.slot] + static_cast<size_t>(s.number[v]) * s.stride[w.slot] + w.offset, b);
                if (w.info.lanes == 3) b[3] = 1 - b[0] - b[1] - b[2];
                for (int i = w.info.lanes; i < 4; ++i)
                    if (w.info.lanes != 3) b[i] = 0;
            }
            for (int i = 0; i < j.info.lanes; ++i) fn(k, i, static_cast<int>(a[i]), b[i] < 0.0005f ? 0.0f : b[i]);
        }
    }

    bool Emit(const PieceSource& s, const Made& d, const std::vector<int>& main, int fixed, PieceMesh* out, PieceSay* say) {
        const size_t own = s.part->bind.size();
        auto add = [&](uint32_t v) {
            for (int slot = 0; slot < kSlots; ++slot) {
                if (!s.raw[slot]) continue;
                const uint8_t* from = RawOf(s, d, v, slot);
                out->vertex[slot].insert(out->vertex[slot].end(), from, from + s.stride[slot]);
            }
            return out->vertices++;
        };
        if (!s.form.joints[0].there) {  // it cannot come apart: whole, with one piece
            std::vector<uint32_t> is(own, ~0u);
            for (const uint32_t v : s.part->index) {
                if (is[v] == ~0u) is[v] = add(v);
                out->index.push_back(is[v]);
            }
            (void)fixed;
            return true;
        }
        std::vector<std::pair<int, uint32_t>> is(own + d.at.size(), {-1, 0u});
        std::vector<M34> undo(static_cast<size_t>(joints_));
        std::vector<uint8_t> undone(static_cast<size_t>(joints_), 0);
        for (size_t p = 0; p < s.pieces->index.size() && p < static_cast<size_t>(pieces_); ++p)
            for (const uint32_t v : s.pieces->index[p]) {
                if (is[v].first != static_cast<int>(p)) {
                    is[v] = {static_cast<int>(p), add(v)};
                    const uint32_t n = is[v].second;
                    uint8_t* to[kSlots];
                    for (int slot = 0; slot < kSlots; ++slot) to[slot] = s.raw[slot] ? out->vertex[slot].data() + static_cast<size_t>(n) * s.stride[slot] : nullptr;
                    const int home = main[p];
                    if (home < 0) return say->why = "a piece without a joint", false;
                    const int homeRow = At(static_cast<int>(p), home);
                    bool all = v < own;
                    if (all) EachJoint(s, v, [&](int, int, int j, float w) { all = all && (!(w > 0) || (j < joints_ && At(static_cast<int>(p), j) >= 0)); });
                    if (all) {  // its own weights, its joints' numbers the rows'
                        float r[2][4] = {};
                        for (auto& x : r) std::fill(x, x + 4, static_cast<float>(homeRow));
                        EachJoint(s, v, [&](int k, int i, int j, float w) {
                            if (w > 0) r[k][i] = static_cast<float>(At(static_cast<int>(p), j));
                        });
                        for (int k = 0; k < 2; ++k)
                            if (s.form.joints[k].there) WriteJoints(s.form.joints[k].info, r[k], to[s.form.joints[k].slot] + s.form.joints[k].offset);
                    } else {  // on one joint alone, put where it is as posed
                        int j = v >= own ? d.skin[v - own].joint[0] : home;
                        if (At(static_cast<int>(p), j) < 0) j = home;
                        if (!undone[static_cast<size_t>(j)]) {
                            if (!VInverse((*bones_)[static_cast<size_t>(j)], &undo[static_cast<size_t>(j)])) return say->why = "a bone that is flat", false;
                            undone[static_cast<size_t>(j)] = 1;
                        }
                        const V3 at = VApply(undo[static_cast<size_t>(j)], Posed(s, d, v));
                        uint8_t* place = to[s.form.place.slot] + s.form.place.offset;
                        float f[4];
                        ReadLanes(s.form.place.info, place, f);
                        f[0] = at.x, f[1] = at.y, f[2] = at.z;
                        if (!WriteLanes(s.form.place.info, f, place)) return say->why = "a new vertex lies outside what the mesh's format can say", false;
                        const float row = static_cast<float>(At(static_cast<int>(p), j));
                        const float r[4] = {row, row, row, row}, one[4] = {1, 0, 0, 0}, none[4] = {};
                        for (int k = 0; k < 2; ++k) {
                            if (s.form.joints[k].there) WriteJoints(s.form.joints[k].info, r, to[s.form.joints[k].slot] + s.form.joints[k].offset);
                            if (s.form.weights[k].there) WriteLanes(s.form.weights[k].info, k ? none : one, to[s.form.weights[k].slot] + s.form.weights[k].offset);
                        }
                        if (v < own) ++say->folded;
                    }
                }
                out->index.push_back(is[v].second);
            }
        return true;
    }

    const std::vector<M34>* bones_ = nullptr;
    int pieces_ = 0, joints_ = 0;
    std::vector<float> use_;
    std::vector<int> at_;
    std::vector<RowOf> row_;
    std::vector<Made> made_;
};

}  // namespace rv::wreck::draws
