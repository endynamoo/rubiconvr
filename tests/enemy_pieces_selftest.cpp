// An enemy taken out of the game's draws and drawn in pieces by them (docs/WRECK.md "Drawn in pieces"): src/wreck/PieceMesh.h alone, then the
// running module in a made-up game on Windows' software device (wreck_rig.h). The body it takes is held against the made-up game's own mesh
// and bones to the millimetre; the pictures of both eyes, and how far each point of them says it went since the last frame, against pictures of
// the pieces drawn by themselves. Run:
//   build\bin\enemy_pieces_selftest.exe          (`-v`: the module's log too; `--png <folder>`: pictures)
// `--gpu`: on this PC's own card, some twenty seconds; `--debug`: only what we do with Direct3D ourselves, under its debug layer (which the
// list hooks refuse); `--many`: only the mech of many parts, some seconds.
// It writes rubiconvr_wreck.txt next to itself and deletes it again.
#include "wreck_rig.h"

#include <timeapi.h>

#include <atomic>
#include <map>
#include <numeric>

#include "bridge_fake.h"
#include "nstereo/PngWrite.h"
#include "wreck/Break.h"
#include "wreck/BreakUp.h"
#include "wreck/PieceBuffers.h"
#include "wreck/PieceMesh.h"
#include "wreck/PieceMotion.h"
#include "wreck/ShellPrep.h"
#include "wreck/WreckPass.h"

namespace wreck = rv::wreck;
using namespace rv::wreck::draws;
using rv::wreck::Body;
using rv::wreck::Broken;
using rv::wreck::Quat;
using rv::wreck::Rigid;

namespace rv::bridge {
Space& ProcessSpace() {
    static bridgetest::FakeSpace space;
    return space;
}
Memory& Mem() {
    static Memory m(&ProcessSpace(), bridgetest::Ac6Layout());
    return m;
}
}  // namespace rv::bridge

namespace {

std::string g_png;
bool g_hardware = false, g_debug = false, g_many = false;

Rigid Moved(V3 axis, float degrees, V3 about, V3 move) {
    const float a = degrees / 57.29578f / 2, l = VLen(axis);
    Rigid r;
    r.turn = {axis.x / l * std::sin(a), axis.y / l * std::sin(a), axis.z / l * std::sin(a), std::cos(a)};
    r.about = about;
    r.move = move;
    return r;
}
V3 PosedOf(const wreck::Part& p, const std::vector<wreck::NewVertex>& added, uint32_t v) {
    if (v < p.bind.size()) return Skinned(p, v);
    const wreck::NewVertex& n = added[v - p.bind.size()];
    const V3 a = PosedOf(p, added, n.a), b = PosedOf(p, added, n.b);
    return VAdd(a, VMul(VSub(b, a), n.t));
}

// Two pieces, over and under a plane, every triangle on it split.
Broken Halves(const Body& body, V3 at, V3 normal) {
    Broken o;
    o.handle = body.handle;
    o.pieces.resize(2);
    for (const wreck::Part& p : body.parts) {
        wreck::PartPieces q;
        q.index.resize(2);
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> made;
        std::vector<float> off(p.bind.size());
        for (size_t i = 0; i < off.size(); ++i) off[i] = VDot(VSub(Skinned(p, i), at), normal);
        auto cross = [&](uint32_t a, uint32_t b) {
            if (a > b) std::swap(a, b);
            const auto [i, fresh] = made.try_emplace({a, b}, static_cast<uint32_t>(p.bind.size() + q.added.size()));
            if (fresh) q.added.push_back({a, b, off[a] / (off[a] - off[b])});
            return i->second;
        };
        for (size_t t = 0; t + 2 < p.index.size(); t += 3) {
            uint32_t v[3] = {p.index[t], p.index[t + 1], p.index[t + 2]};
            const int up = (off[v[0]] >= 0) + (off[v[1]] >= 0) + (off[v[2]] >= 0);
            if (up == 0 || up == 3) {
                q.index[up == 3 ? 0 : 1].insert(q.index[up == 3 ? 0 : 1].end(), v, v + 3);
                continue;
            }
            while ((off[v[0]] >= 0) != (up == 1) || (off[v[1]] >= 0) == (up == 1) || (off[v[2]] >= 0) == (up == 1)) std::rotate(v, v + 1, v + 3);  // the lone one first
            const uint32_t x = cross(v[0], v[1]), y = cross(v[0], v[2]);
            auto& lone = q.index[up == 1 ? 0 : 1];
            auto& pair = q.index[up == 1 ? 1 : 0];
            lone.insert(lone.end(), {v[0], x, y});
            pair.insert(pair.end(), {x, v[1], v[2], x, v[2], y});
        }
        o.parts.push_back(std::move(q));
    }
    return o;
}
// A piece for every `bones` joints, cut anywhere: no new vertices, the triangles go by their first vertex.
Broken Burst(const Body& body, int bones, int pieces) {
    Broken o;
    o.handle = body.handle;
    o.pieces.resize(static_cast<size_t>(pieces));
    for (const wreck::Part& p : body.parts) {
        wreck::PartPieces q;
        q.index.resize(static_cast<size_t>(pieces));
        for (size_t t = 0; t + 2 < p.index.size(); t += 3) {
            const size_t to = static_cast<size_t>(std::min(p.joint[p.index[t]][0] / bones, pieces - 1));
            q.index[to].insert(q.index[to].end(), p.index.begin() + static_cast<ptrdiff_t>(t), p.index.begin() + static_cast<ptrdiff_t>(t) + 3);
        }
        o.parts.push_back(std::move(q));
    }
    return o;
}

// ---- The builder alone -----------------------------------------------------------------------------------------------------------------

// A mesh of the rig as the module reads it, posed.
struct Alone {
    rig::Mesh mesh;
    Body body;
    std::vector<uint32_t> number;
    InputElement e[5] = {{"POSITION", 0, 0, 0, 6, false}, {"NORMAL", 0, 0, 12, 31, false}, {"BLENDINDICES", 0, 0, 16, 30, false}, {"BLENDWEIGHT", 0, 0, 20, 28, false}, {"TEXCOORD", 0, 0, 24, 16, false}};
    VertexForm form;
    explicit Alone(int bones) : mesh(rig::Tower(bones, 3, 6, 0)) {
        FormOf(e, 5, &form);
        MeshBytes b;
        b.vertex[0] = reinterpret_cast<const uint8_t*>(mesh.v.data()), b.vertexBytes[0] = mesh.v.size() * 32, b.stride[0] = 32;
        b.index = reinterpret_cast<const uint8_t*>(mesh.i.data()), b.indexBytes = mesh.i.size() * 2, b.count = static_cast<uint32_t>(mesh.i.size());
        MeshFacts f;
        body.parts.resize(1);
        Decode(b, form, &body.parts[0], &f, &number);
        rig::Body pose;
        pose.handle = 3;
        pose.yaw = 30;
        body.parts[0].palette = rig::Game::Pose(pose, mesh, 0.4);
    }
    PieceSource Source(const wreck::PartPieces& pieces) const {
        PieceSource s;
        s.part = &body.parts[0], s.pieces = &pieces, s.form = form, s.layout = e, s.elements = 5;
        s.raw[0] = reinterpret_cast<const uint8_t*>(mesh.v.data()), s.stride[0] = 32, s.number = number.data();
        return s;
    }
};
// The furthest any corner of any triangle is from where its piece takes it.
float Furthest(const Alone& a, const Broken& broken, const std::vector<RowOf>& row, const PieceMesh& mesh, const std::vector<Rigid>& rigid) {
    float worst = 0;
    size_t at = 0;
    for (size_t p = 0; p < broken.parts[0].index.size(); ++p)
        for (const uint32_t v : broken.parts[0].index[p]) {
            const V3 want = VApply(VMatrix(rigid[p]), PosedOf(a.body.parts[0], broken.parts[0].added, v));
            const uint8_t* x = mesh.vertex[0].data() + static_cast<size_t>(mesh.index[at++]) * 32;
            float place[3];
            std::memcpy(place, x, 12);
            V3 is;
            for (int k = 0; k < 4; ++k) {
                if (!x[20 + k]) continue;
                const RowOf& r = row[x[16 + k]];
                if (!r.used || r.piece != p) return 1e9f;
                const M34 m = VMul(VMatrix(rigid[r.piece]), a.body.parts[0].palette[r.joint]);
                is = VAdd(is, VMul(VApply(m, {place[0], place[1], place[2]}), static_cast<float>(x[20 + k]) / 255.0f));
            }
            worst = std::max(worst, VLen(VSub(is, want)));
        }
    return at == mesh.index.size() ? worst : 1e9f;
}
void BuilderTests() {
    M34 i;
    const M34 m = rig::Turned({1, 2, 3}, 50, {4, 5, 6}, {7, 8, 9});
    Check(VInverse(m, &i) && VLen(VSub(VApply(i, VApply(m, {1, 2, 3})), {1, 2, 3})) < 1e-4f, "a matrix undone");
    const Rigid r = Moved({0, 1, 0}, 90, {1, 0, 0}, {0, 5, 0});
    Check(VLen(VSub(VApply(VMatrix(r), {2, 0, 0}), {1, 5, -1})) < 1e-5f, "a piece's motion: turned about its middle, then moved");
    bool half = true;
    for (float v : {0.0f, 1.0f, -2.5f, 0.333333f, 1000.0f, -0.00001f, 65504.0f, 0.99999f}) half &= std::fabs(HalfOf(ToHalf(v)) - v) <= std::max(std::fabs(v) / 1024, 1e-7f);
    Check(half, "halves there and back");

    const Alone a(11);
    const std::vector<Rigid> two = {Moved({1, 0, 0}, 70, {0, 4, 0}, {1, 2, 3}), Moved({0, 0, 1}, -20, {0, 1, 0}, {-1, 0, 0})};
    std::vector<RowOf> row;
    std::vector<PieceMesh> mesh;
    PieceSay say;
    PieceBuilder builder;
    const Broken cut = Halves(a.body, {0, 3.1f, 0}, {0.3f, 0.9f, 0.1f});
    bool ok = builder.Build({a.Source(cut.parts[0])}, a.body.parts[0].palette, 2, 64, &row, &mesh, &say);
    float off = ok ? Furthest(a, cut, row, mesh[0], two) : 1e9f;
    int own = 0;
    for (int j = 0; j < 11; ++j) own += row[static_cast<size_t>(j)].used && row[static_cast<size_t>(j)].joint == j;
    std::printf("      cut in two: %zu new vertices, %d rows, %d folded, at most %.5f m off\n", cut.parts[0].added.size(), say.rows, say.folded, off);
    Check(ok && off < 0.001f && cut.parts[0].added.size() > 20 && say.folded == 0, "cut in two through its joints: every corner where its piece takes it, to the millimetre");
    Check(own == 11 && say.rows > 11, "... each bone keeps its own row, and the second piece's have new ones behind them");
    const Broken burst = Burst(a.body, 1, 11);
    std::vector<Rigid> many;
    for (int k = 0; k < 11; ++k) many.push_back(Moved({1, 1, 0}, 13.0f * static_cast<float>(k), {0, 1, 0}, {static_cast<float>(k), 0, 0}));
    ok = builder.Build({a.Source(burst.parts[0])}, a.body.parts[0].palette, 11, 64, &row, &mesh, &say);
    off = ok ? Furthest(a, burst, row, mesh[0], many) : 1e9f;
    Check(ok && off < 0.001f && say.folded == 0, "burst into eleven: the same");
    ok = builder.Build({a.Source(burst.parts[0])}, a.body.parts[0].palette, 11, 13, &row, &mesh, &say);
    off = ok ? Furthest(a, burst, row, mesh[0], many) : 1e9f;
    std::printf("      with room for 13 rows: %d folded, at most %.5f m off\n", say.folded, off);
    Check(ok && off < 0.001f && say.folded > 0 && say.rows <= 13, "... with room for thirteen rows: what has no row goes along on its piece's main one, and is where it was");
    Check(!builder.Build({a.Source(burst.parts[0])}, a.body.parts[0].palette, 11, 10, &row, &mesh, &say) && *say.why, "less room than bones: refused");
    Broken wrong = burst;
    wrong.parts[0].index[0][0] = 60000;
    Check(!builder.Build({a.Source(wrong.parts[0])}, a.body.parts[0].palette, 11, 64, &row, &mesh, &say), "a triangle of a vertex that is not there: refused");
}

// ---- In the made-up game -----------------------------------------------------------------------------------------------------------------

std::mutex g_peopleMutex;
std::vector<wreck::Person> g_people;
void People(uint64_t, float, std::vector<wreck::Person>* out) {
    std::lock_guard lock(g_peopleMutex);
    *out = g_people;
}
void Tell(const rig::Game& g) {
    std::lock_guard lock(g_peopleMutex);
    g_people.clear();
    V3 mine{};
    for (const rig::Body& b : g.body)
        if (b.mine) mine = b.at;
    for (const rig::Body& b : g.body) {
        if (!b.handle) continue;
        wreck::Person p;
        p.c = {b.handle, b.classRva, b.ap, b.radius, b.height, b.at, b.mine, b.deadMs != 0};
        p.deadMs = b.deadMs;
        p.goneMs = b.goneMs;
        p.away = VLen(VSub(b.at, mine));
        g_people.push_back(p);
    }
}
void Run(rig::Game& g, int frames, int ms = 5) {
    for (int i = 0; i < frames; ++i) {
        g.Frame();
        Tell(g);
        Sleep(static_cast<DWORD>(ms));
    }
}
std::wstring g_file;
void Write(const char* text) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, g_file.c_str(), L"wb") || !f) return;
    std::fputs(text, f);
    std::fclose(f);
}
void Png(const std::string& name, const rig::Picture& p) {
    if (g_png.empty()) return;
    std::vector<uint8_t> x = p.rgba;
    for (size_t i = 3; i < x.size(); i += 4) x[i] = 255;
    const std::string png = rv::nstereo::EncodePng(320, 180, [&](uint32_t y) { return x.data() + static_cast<size_t>(y) * 320 * 4; });
    FILE* f = nullptr;
    if (fopen_s(&f, (g_png + "/" + name + ".png").c_str(), "wb") || !f) return;
    std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
}

// The body against the made-up game's own: which frame its bones are of (all parts of the same one), and how far the furthest vertex is off.
struct Exact {
    int frame = -1;  // back from the newest
    float off = 1e9f;
    bool triangles = false;
};
Exact Against(const Body& body, const rig::Body& b) {
    Exact best;
    for (size_t h = 0; h < b.history.size(); ++h) {
        const auto& bones = b.history[b.history.size() - 1 - h];
        if (bones.size() != b.mesh.size() || body.parts.size() != b.mesh.size()) continue;
        std::vector<int> used(b.mesh.size(), 0);
        float worst = 0;
        bool triangles = true;
        for (const wreck::Part& p : body.parts) {  // each part has a mesh of its own that fits
            float least = 1e9f;
            size_t which = 0;
            for (size_t k = 0; k < b.mesh.size(); ++k) {
                const rig::Mesh& m = *b.mesh[k];
                if (used[k] || p.index.size() != m.i.size() - m.first || p.palette.size() != bones[k].size()) continue;
                float w = 0;
                for (size_t t = 0; t < p.index.size(); ++t) {
                    const rig::Vertex& v = m.v[static_cast<size_t>(m.i[m.first + t] + m.base)];
                    V3 want;
                    for (int j = 0; j < 4; ++j)
                        if (v.weight[j]) want = VAdd(want, VMul(VApply(bones[k][v.joint[j]], {v.place[0], v.place[1], v.place[2]}), static_cast<float>(v.weight[j]) / 255.0f));
                    w = std::max(w, VLen(VSub(VAdd(Skinned(p, p.index[t]), body.origin), want)));
                    if (w > 0.01f) break;
                }
                if (w < least) least = w, which = k;
            }
            if (least > 1e8f) triangles = false;
            else used[which] = 1;
            worst = std::max(worst, least);
        }
        if (worst < best.off) best = {static_cast<int>(h), worst, triangles};
    }
    return best;
}

// The picture as it ought to be: everybody as the game has them but the broken one, and its pieces by themselves.
struct Wanted {
    std::vector<rig::Mesh> piece;  // one a piece: the vertices as posed at the death, from the body's origin
    V3 origin;
    uint64_t handle = 0;
};
Wanted Alone2(rig::Game& g, const Body& body, const Broken& broken) {
    Wanted w;
    w.origin = body.origin;
    w.handle = body.handle;
    const rig::Body* from = nullptr;
    for (const rig::Body& b : g.body)
        if (b.handle == body.handle) from = &b;
    w.piece.resize(broken.pieces.size());
    // The normals as the bytes have them: by the part's vertex, found again by its place.
    for (size_t i = 0; i < body.parts.size(); ++i) {
        const wreck::Part& p = body.parts[i];
        const rig::Mesh* m = nullptr;
        for (const rig::Mesh* x : from->mesh)
            if (x->i.size() - x->first == p.index.size()) m = x;
        std::vector<std::array<float, 3>> normal(p.bind.size() + broken.parts[i].added.size());
        for (size_t t = 0; t < p.index.size(); ++t)
            for (int c = 0; c < 3; ++c) normal[p.index[t]][static_cast<size_t>(c)] = m->v[static_cast<size_t>(m->i[m->first + t] + m->base)].normal[c];
        for (size_t a = 0; a < broken.parts[i].added.size(); ++a)
            for (size_t c = 0; c < 3; ++c) {
                const wreck::NewVertex& n = broken.parts[i].added[a];
                normal[p.bind.size() + a][c] = std::round(normal[n.a][c] + (normal[n.b][c] - normal[n.a][c]) * n.t);
            }
        for (size_t k = 0; k < broken.parts[i].index.size(); ++k)
            for (const uint32_t v : broken.parts[i].index[k]) {
                rig::Mesh& out = w.piece[k];
                const V3 at = PosedOf(p, broken.parts[i].added, v);
                rig::Vertex x{};
                x.place[0] = at.x, x.place[1] = at.y, x.place[2] = at.z;
                for (size_t c = 0; c < 3; ++c) x.normal[c] = static_cast<int8_t>(normal[v][c]);
                x.weight[0] = 255;
                out.i.push_back(static_cast<uint16_t>(out.v.size()));
                out.v.push_back(x);
            }
    }
    for (rig::Mesh& m : w.piece) {
        const size_t n = m.i.size();  // from behind as well
        for (size_t i = 0; i + 2 < n; i += 3) m.i.push_back(m.i[i]), m.i.push_back(m.i[i + 2]), m.i.push_back(m.i[i + 1]);
        if (n) g.Load(m);
    }
    return w;
}
rig::Picture Ought(rig::Game& g, const Wanted* w, const std::vector<Rigid>& now, const std::vector<Rigid>& before, float aside) {
    std::vector<std::pair<const rig::Mesh*, UINT>> all;
    const bool late = std::exchange(g.late, false);
    for (auto* some : {&g.scenery, &g.body})
        for (rig::Body& b : *some)
            for (size_t k = 0; b.drawn && k < b.mesh.size(); ++k)
                if (!w || !b.handle || b.handle != w->handle) all.push_back({b.mesh[k], g.Bind(b.now[k], b.before[k], b.at)});
    for (size_t k = 0; w && k < w->piece.size() && !now.empty(); ++k) {
        if (w->piece[k].i.empty()) continue;
        auto at = [&](const Rigid& r) { return std::vector<M34>{rig::Mul(rig::Turned({0, 1, 0}, 0, {0, 0, 0}, w->origin), VMatrix(r))}; };
        all.push_back({&w->piece[k], g.Bind(at(now[k]), at(before[k]), w->origin)});
    }
    g.late = late;
    return g.Ought(all, aside);
}
struct Differs {
    int covered = 0, colour = 0, motion = 0;
    float worst = 0;
    bool Same() const { return covered > 1500 && colour * 200 < covered && motion * 200 < covered; }  // half a percent: edges
};
Differs Compare(const rig::Picture& a, const rig::Picture& b) {
    Differs d;
    for (size_t i = 0; i < 320 * 180; ++i) {
        const bool any = a.motion[i * 4 + 3] > 0 || b.motion[i * 4 + 3] > 0;
        if (!any) continue;
        ++d.covered;
        int c = 0;
        for (size_t k = 0; k < 4; ++k) c = std::max(c, std::abs(a.rgba[i * 4 + k] - b.rgba[i * 4 + k]));
        if (c > 3) {
            ++d.colour;
            continue;
        }
        float m = 0;
        for (size_t k = 0; k < 3; ++k) m = std::max(m, std::fabs(a.motion[i * 4 + k] - b.motion[i * 4 + k]));
        d.worst = std::max(d.worst, m);
        if (m > 0.002f) ++d.motion;
    }
    return d;
}

// Our own painter over the finished pictures of both eyes, as WreckDraw.cpp has it.
struct Painted {
    rig::Picture bare[2], eye[2];
    int shots = 0;
    bool body = false;
    float colour[3] = {};
};
Painted PaintEyes(rig::Game& g, wreck::WreckPass& pass) {
    Painted p;
    wreck::Measured m;
    while (pass.Take(&m)) wreck::Colour(m);
    wreck::WreckShot shot[4];
    p.shots = wreck::FrameShots(shot, 4);
    if (p.shots) p.body = shot[0].body, std::copy(shot[0].colour, shot[0].colour + 3, p.colour);
    for (int e = 0; e < 2; ++e) {
        p.bare[e] = e ? g.OtherEye(0.6f) : g.Read();
        rv::blade::EyePicture to;
        to.eye.pos = {g.eyeAt.x + (e ? 0.6f : 0), g.eyeAt.y, g.eyeAt.z};
        to.eye.right = {1, 0, 0}, to.eye.up = {0, 1, 0}, to.eye.forward = {0, 0, 1};
        to.eye.p00 = 0.8f, to.eye.p11 = 1.4f;
        to.lens = {0, 0.1f};
        to.depth = g.depth.Get();
        to.timed = true;
        to.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        p.eye[e] = g.Finish([&](ID3D12Resource* image) {
            to.image = image;
            if (!pass.Draw(g.queue.Get(), to, shot, p.shots, e == 0)) std::printf("      not painted: %s\n", pass.Why());
        });
    }
    return p;
}
// Points where the picture changed; `where`: only there.
int Changed(const rig::Picture& a, const rig::Picture& b, const std::function<bool(size_t, const uint8_t*)>& where = nullptr) {
    int n = 0;
    for (size_t i = 0; i < 320 * 180; ++i) {
        int d = 0;
        for (size_t k = 0; k < 3; ++k) d = std::max(d, std::abs(a.rgba[i * 4 + k] - b.rgba[i * 4 + k]));
        n += d > 6 && (!where || where(i, b.rgba.data() + i * 4));
    }
    return n;
}

struct Stage {
    rig::Game g;
    rig::Mesh hull = rig::Tower(11, 3, 6, 40), armour = rig::Tower(11, 3.4f, 6, 0), gun = rig::Tower(1, 0.5f, 3, 0), junk = rig::Tower(1, 4, 4, 0), acBody = rig::Tower(38, 4, 10, 0);
};

rig::Body Enemy(Stage& s, uint64_t handle, V3 at) {
    rig::Body b;
    b.handle = handle, b.classRva = 0x3833BB8, b.ap = 470, b.at = at;
    b.mesh = {&s.hull, &s.armour, &s.gun, &s.gun};  // the same gun in both hands
    b.aside = {{}, {}, {-2.5f, 1.5f, 0}, {2.5f, 1.5f, 0}};
    b.speed = {0, 0, 20};
    return b;
}

wreck::TakeSay g_said;
int g_otherParts = 0;  // bodies taken with more or fewer meshes than an enemy has: a crate it walked past
// (A busy machine takes its time: a minute at most. Without a body there is nothing to go on with.)
bool TakeWithin(rig::Game& g, uint64_t handle, Body* body, uint64_t after) {
    const uint64_t t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 60000) {
        Run(g, 3);
        if (wreck::Take(handle, body, &g_said) && g_said.poseMs >= after) {
            if (body->parts.size() != 4) ++g_otherParts, std::printf("      %08X was taken with %zu parts, %d missing\n", static_cast<unsigned>(handle), body->parts.size(), g_said.missing);
            if (body->parts.size() != 4 && g_verbose) {
                for (const wreck::Part& part : body->parts) std::printf("        a part of %zu vertices, its first bone at %.1f %.1f %.1f from its feet\n", part.bind.size(), part.palette[0].m[0][3], part.palette[0].m[1][3], part.palette[0].m[2][3]);
                for (const rig::Body& b : g.body) std::printf("        %08X stands at %.1f %.1f %.1f, dead %d\n", static_cast<unsigned>(b.handle), b.at.x, b.at.y, b.at.z, b.deadMs != 0);
            }
            return true;
        }
    }
    std::printf("FAIL: not taken in a minute: %s\n", g_said.why);
    std::fflush(stdout);
    DeleteFileW(g_file.c_str());
    TerminateProcess(GetCurrentProcess(), 1);
    return false;
}

// `frames` of the pieces moving, each held against what it ought to be, in both eyes. The first is the first one shown.
struct Seen {
    int left = 0, right = 0, frames = 0;
    Differs worst;
};
Seen Watch(Stage& s, const Wanted& w, uint64_t handle, int pieces, int frames, const std::string& name) {
    Seen seen;
    const wreck::PieceCosts c0 = wreck::CostsSoFar();
    std::vector<Rigid> now(static_cast<size_t>(pieces)), before = now;
    auto motion = [&](int f) {
        std::vector<Rigid> r;
        for (int k = 0; k < pieces; ++k) {
            const float side = pieces == 2 ? (k ? -1.0f : 1.0f) : static_cast<float>(k) - static_cast<float>(pieces - 1) / 2;
            r.push_back(Moved({side, 0.2f, 1}, 4.0f * static_cast<float>(f) * (pieces == 2 ? side : 1), {0, 3, 0}, {0.03f * side * static_cast<float>(f), 0.05f * static_cast<float>(f), 0}));
        }
        return r;
    };
    for (int f = 0; f < frames; ++f) {
        const std::vector<Rigid> next = motion(f + 1);
        wreck::Move(handle, next.data(), pieces);
        s.g.Frame();
        Tell(s.g);
        const rig::Picture left = s.g.Read(), right = s.g.OtherEye(0.6f);
        const bool first = f == 0;
        const rig::Picture wantLeft = Ought(s.g, &w, now, before, 0), wantRight = Ought(s.g, &w, now, before, 0.6f);
        const Differs a = Compare(left, wantLeft), b = Compare(right, wantRight);
        if (f == frames - 1 || first) Png(name + (first ? "_first" : "_last"), left), Png(name + (first ? "_first" : "_last") + "_ought", wantLeft), Png(name + (first ? "_first" : "_last") + "_right", right);
        ++seen.frames;
        // In the very first the frame before was the whole body's, still alive under it: nothing went far.
        const bool l = first ? a.covered > 1500 && a.colour * 200 < a.covered && a.worst < 2 : a.Same(), r = first ? b.covered > 1500 && b.colour * 200 < b.covered && b.worst < 2 : b.Same();
        seen.left += l;
        seen.right += r;
        if (a.colour > seen.worst.colour || a.motion > seen.worst.motion) seen.worst = a;
        if (g_verbose && (!l || !r)) std::printf("      frame %d: left %d of %d colours, %d motions; right %d of %d, %d\n", f, a.colour, a.covered, a.motion, b.colour, b.covered, b.motion);
        before = now;
        now = next;
        Sleep(4);
    }
    std::printf("      %s: %d frames, the left eye right in %d, the right in %d; at worst %d of %d points another colour, %d another motion (%.4f m)\n", name.c_str(), seen.frames, seen.left, seen.right,
                seen.worst.colour, seen.worst.covered, seen.worst.motion, seen.worst.worst);
    const wreck::PieceCosts c = wreck::CostsSoFar();
    const double f = frames;
    std::printf("      %s: a frame %.1f draws, %.4f ms as they are recorded, %.4f ms at the submits (%.0f rows), %.4f ms at Present; %llu left out of a pass, %llu not known yet, %llu without room\n", name.c_str(),
                static_cast<double>(c.draws - c0.draws) / f, (c.recordMs - c0.recordMs) / f, (c.submitMs - c0.submitMs) / f, static_cast<double>(c.rows - c0.rows) / f, (c.presentMs - c0.presentMs) / f,
                static_cast<unsigned long long>(c.leftOut - c0.leftOut), static_cast<unsigned long long>(c.unknown - c0.unknown), static_cast<unsigned long long>(c.noRoom - c0.noRoom));
    return seen;
}
bool Whole(Stage& s) {
    s.g.Frame();
    Tell(s.g);
    const Differs d = Compare(s.g.Read(), Ought(s.g, nullptr, {}, {}, 0));
    return d.Same();
}

// Our own lists, one by one, under the debug layer: a mesh copied out, buffers made, a draw under a condition, the painter.
void DebugTests() {
    rig::Game g;
    g.debug = true;
    g.hardware = g_hardware;
    if (!g.Open()) return Check(false, "a device with the debug layer");
    rig::Mesh hull = rig::Tower(11, 3, 6, 40);
    g.Load(hull);
    wreck::MeshCopy copy;
    wreck::MeshCopy::Want want;
    want.key = 1;
    want.part[0] = {hull.ibv.BufferLocation, hull.ibv.SizeInBytes};
    want.part[1] = {hull.vbv.BufferLocation, hull.vbv.SizeInBytes};
    const char* why = "";
    Check(copy.Prepare(g.device.Get(), want, &why) && copy.Submit(g.queue.Get(), copy.Turn(), &rig::Game::RawSubmit, &rig::Game::RawSignal), std::string("a mesh is copied out ") + why);
    g.Wait();
    Check(copy.Landed() == 1 && std::memcmp(copy.Bytes(0), hull.i.data(), hull.i.size() * 2) == 0 && std::memcmp(copy.Bytes(1), hull.v.data(), hull.v.size() * 32) == 0, "... byte for byte");
    copy.Done();
    wreck::PieceBuffers buffers;
    std::vector<wreck::PaintVertex> v;
    std::vector<uint32_t> index;
    for (const rig::Vertex& x : hull.v) v.push_back({{x.place[0], x.place[1], x.place[2]}, {x.normal[0], x.normal[1], x.normal[2], 0}, 0.1f, 0});
    for (size_t i = hull.first; i < hull.i.size(); ++i) index.push_back(static_cast<uint32_t>(hull.i[i] + hull.base));
    std::vector<uint8_t> bytes(v.size() * sizeof(wreck::PaintVertex) + index.size() * 4);
    std::memcpy(bytes.data(), v.data(), v.size() * sizeof(wreck::PaintVertex));
    std::memcpy(bytes.data() + v.size() * sizeof(wreck::PaintVertex), index.data(), index.size() * 4);
    const ComPtr<ID3D12Resource> card = buffers.Make(g.device.Get(), bytes.data(), bytes.size(), &rig::Game::RawSubmit, &rig::Game::RawSignal, &why);
    Check(card != nullptr, std::string("vertices of ours on the card ") + why);
    // The condition as PieceSwap.h sets it: eight bytes in upload memory; nothing but 0 leaves the draw out.
    const ComPtr<ID3D12Resource> condition = wreck::MakeBuffer(g.device.Get(), D3D12_HEAP_TYPE_UPLOAD, 64);
    uint64_t* c = nullptr;
    condition->Map(0, nullptr, reinterpret_cast<void**>(&c));
    c[0] = 0, c[1] = 1;
    g.eyeAt = {0, 3, -14};
    float scene[64] = {};
    scene[0] = 0.8f, scene[5] = 1.4f, scene[11] = 1, scene[14] = 0.1f;
    g.sceneVa = g.Put(scene, sizeof(scene));
    g.Eye(0);
    const std::vector<M34> still(11);
    const UINT slot = g.Bind(still, still, {});
    int drawn[2] = {};
    for (int k = 0; k < 2; ++k) {
        g.ownAlloc->Reset();
        g.ownList->Reset(g.ownAlloc.Get(), g.view.Get());
        g.Begin(g.ownList.Get(), 1);
        g.ownList->SetPredication(condition.Get(), static_cast<UINT64>(k) * 8, D3D12_PREDICATION_OP_EQUAL_ZERO);
        g.Draw(g.ownList.Get(), hull, slot);
        g.ownList->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
        g.ownList->Close();
        ID3D12CommandList* lists[] = {g.ownList.Get()};
        g.queue->ExecuteCommandLists(1, lists);
        g.Wait();
        const rig::Picture p = g.Read();
        for (size_t i = 0; i < 320 * 180; ++i) drawn[k] += p.motion[i * 4 + 3] > 0;
    }
    Check(drawn[0] == 0 && drawn[1] > 1000, "a draw under a condition: 0 leaves it out, 1 lets it through");
    wreck::WreckPass pass;
    Check(pass.Make(g.device.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 320, 180), "the painter is made");
    wreck::WreckShot shot;
    const M34 place = rig::Turned({0, 1, 0}, 40, {0, 0, 0}, {4, 0, 0});
    shot.vb = {card->GetGPUVirtualAddress(), static_cast<UINT>(v.size() * sizeof(wreck::PaintVertex)), sizeof(wreck::PaintVertex)};
    shot.ib = {card->GetGPUVirtualAddress() + v.size() * sizeof(wreck::PaintVertex), static_cast<UINT>(index.size() * 4), DXGI_FORMAT_R32_UINT};
    shot.bodyCount = static_cast<uint32_t>(index.size()) - 48, shot.capCount = 48;
    shot.piece = &place, shot.pieces = 1, shot.body = true;
    shot.spots = 1, shot.spot[0] = {0, 3, 0};  // on what the game has drawn there
    rv::blade::EyePicture to;
    to.eye.pos = {0, 3, -14}, to.eye.right = {1, 0, 0}, to.eye.up = {0, 1, 0}, to.eye.forward = {0, 0, 1}, to.eye.p00 = 0.8f, to.eye.p11 = 1.4f;
    to.lens = {0, 0.1f};
    to.depth = g.depth.Get(), to.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE, to.timed = true;
    const rig::Picture before = g.Read();
    const rig::Picture after = g.Finish([&](ID3D12Resource* image) {
        to.image = image;
        pass.Draw(g.queue.Get(), to, &shot, 1, true);
    });
    wreck::Measured m;
    const bool measured = pass.Take(&m);
    const uint8_t* middle = before.rgba.data() + (90 * 320 + 160) * 4;
    Check(Changed(before, after) > 800, "... and paints");
    Check(measured && std::fabs(m.colour[2] - middle[2] / 255.0f) < 0.1f && std::fabs(m.colour[0] - middle[0] / 255.0f) < 0.1f, "... and tells the colour the game has there");
    pass.WaitIdle(1000);
    Check(g.Errors() == 0, "the debug layer has nothing to say");
}

// ---- Joined: who died in, pieces in the game's draws out (wreck/BreakUp.h) ------------------------------------------------------------

std::atomic<float> g_speed{1};
std::atomic<bool> g_play{true}, g_still{false}, g_wanted{false};
std::atomic<int> g_blasts{0};
// The one in pieces as this frame shows it: how old its death is, and how far its pieces have gone in all.
struct Fallen {
    bool there = false;
    int pieces = 0;
    float age = 0, gone = 0;
};
Fallen FallenNow(uint64_t handle) {
    wreck::WreckShot shot[wreck::WreckPass::kMostShots];
    const int n = wreck::FrameShots(shot, wreck::WreckPass::kMostShots);
    Fallen f;
    for (int i = 0; i < n; ++i) {
        if (shot[i].handle != handle) continue;
        f.there = true, f.pieces = shot[i].pieces, f.age = shot[i].age;
        for (int k = 0; k < shot[i].pieces; ++k) {
            const wreck::M34& m = shot[i].piece[k];
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c) f.gone += std::fabs(m.m[r][c] - (r == c ? 1.0f : 0.0f));
        }
    }
    return f;
}
void Joined(Stage& s) {
    namespace bu = wreck::breakup;
    rig::Game& g = s.g;
    bu::World world;
    world.speed = [] { return g_speed.load(); };
    world.play = [] { return g_play.load(); };
    world.still = [] { return g_still.load(); };
    world.want = [](bool on) { g_wanted = on; };
    world.blast = [](const wreck::Death&) { ++g_blasts; };
    bu::Start(g_file.c_str(), world);
    uint64_t next = 0x1410000020;
    wreck::Death d;
    // Somebody new stands there, alive; and dies of it.
    // (Each 8 m beyond the last on its side, where it is one of ours that lies in pieces there; and not in the arms of the two that walk ahead.)
    int place = 0;
    auto alive = [&] {
        g.body[3].handle = next++, g.body[3].deadMs = 0, g.body[3].drawn = true, g.body[3].speed = {};
        g.body[3].at = VAdd(g.body[0].at, {place % 2 ? 17.0f : -15.0f, 1, 17 + 8.0f * static_cast<float>(place / 2)});
        ++place;
        const uint32_t learnt = bu::SoFar().learnt;
        Body b;
        const uint64_t now = GetTickCount64();
        Run(g, 20);
        TakeWithin(g, g.body[3].handle, &b, now);
        for (int i = 0; i < 400 && !learnt && !bu::SoFar().learnt; ++i) Run(g, 1);
        return g.body[3].handle;
    };
    auto dies = [&](wreck::By by, V3 normal, bool stab) {
        rig::Body& b = g.body[3];
        d = {};
        b.deadMs = d.tickMs = GetTickCount64();
        d.handle = b.handle, d.by = by, d.place = b.at, d.radius = 2, d.height = 6, d.at = VAdd(b.at, {0, 3.4f, 0}), d.dir = {1, 0, 0}, d.normal = normal, d.stab = stab;
        bu::Died(d);
    };
    auto until = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 600; ++i) {
            if (done()) return true;
            Run(g, 1);
        }
        return false;
    };
    // A mech of 36 parts, all in one pair of buffers, as the game's are: it is known as soon as one of three parts is (the dam, run103).
    const auto ManyParts = [&] {
        Body live;
        static std::vector<rig::Mesh> part(36);
        for (size_t i = 0; i < part.size(); ++i) part[i] = rig::Tower(1 + static_cast<int>(i % 2), 0.6f + 0.05f * static_cast<float>(i), 1 + 0.1f * static_cast<float>(i), 0);
        g.LoadTogether(part);
        const std::vector<const rig::Mesh*> had(g.body[3].mesh.begin(), g.body[3].mesh.end());
        g.body[3].mesh.clear();
        for (rig::Mesh& m : part) g.body[3].mesh.push_back(&m);
        g.body[3].now.clear(), g.body[3].before.clear(), g.body[3].nowVa.clear();
        g.body[3].handle = next++, g.body[3].deadMs = 0, g.body[3].drawn = true, g.body[3].ap = 472;
        g.body[3].at = VAdd(g.body[0].at, {place % 2 ? 17.0f : -15.0f, 1, 17 + 8.0f * static_cast<float>(place / 2)}), ++place;
        int posed = 0, read = 0;
        for (int i = 1; i <= 900 && !read; ++i) {
            Run(g, 1);
            const bool all = wreck::Take(g.body[3].handle, &live, &g_said) && live.parts.size() == part.size();
            if (!posed && (all || std::strcmp(g_said.why, "it was not seen whole yet") != 0)) posed = i;
            if (all) read = i;
        }
        std::printf("      a mech of 36 parts: seen whole after %d frames, read after %d%s%s (%zu parts, %d missing, pose %llu ms old)\n", posed, read, *g_said.why ? "; " : "", g_said.why, live.parts.size(), g_said.missing,
                    static_cast<unsigned long long>(GetTickCount64() - g_said.poseMs));
        for (size_t i = 0; !read && i < part.size(); ++i) {
            const float tall = 1 + 0.1f * static_cast<float>(i);
            if (std::none_of(live.parts.begin(), live.parts.end(), [&](const wreck::Part& p) {
                    float y = 0;
                    for (const V3& v : p.bind) y = std::max(y, v.y);
                    return std::fabs(y - tall) < 0.02f;
                }))
                std::printf("      DBG missing part %zu of %d bones\n", i, part[i].bones);
        }
        Check(read && read - posed < 40, "a mech of many parts is read in one go, not part by part");
        const uint64_t many = g.body[3].handle;
        dies(wreck::By::Gun, {0, 1, 0}, false);
        Check(until([&] { return FallenNow(many).there; }) && FallenNow(many).pieces > 4, "... and comes apart");
        g.body[3].mesh.assign(had.begin(), had.end());
        g.body[3].now.clear(), g.body[3].before.clear(), g.body[3].nowVa.clear();
        g.body[3].ap = 470;
    };
    // A mission is no empty hall (run102, the Wall): a new kind of mech stands among ninety things that are built into the map, and by a gate that swings.
    const auto AmongHouses = [&] {
        Body live;
        static std::vector<rig::Mesh> crowd(90);
        static rig::Mesh gate = rig::Tower(3, 40, 30, 0);
        const V3 here = VAdd(g.body[0].at, {place % 2 ? 17.0f : -15.0f, 1, 17 + 8.0f * static_cast<float>(place / 2)});
        const size_t before = g.scenery.size();
        for (size_t i = 0; i < crowd.size(); ++i) {
            crowd[i] = rig::Tower(1 + static_cast<int>(i % 3), 1.5f, 2, 0);
            g.Load(crowd[i]);
            rig::Body b;
            const float turn = 6.2832f * static_cast<float>(i) / 90, far_ = 4 + static_cast<float>(i % 5);
            b.mesh = {&crowd[i]}, b.at = VAdd(here, {far_ * std::cos(turn), 0, far_ * std::sin(turn)}), b.still = true;
            g.scenery.push_back(b);
        }
        g.Load(gate);
        rig::Body swings;
        swings.mesh = {&gate}, swings.at = VAdd(here, {2, 0, 3});
        g.scenery.push_back(swings);
        Write("break\n");
        g.body[3].handle = next++, g.body[3].deadMs = 0, g.body[3].drawn = true, g.body[3].speed = {}, g.body[3].at = here, g.body[3].ap = 471, ++place;
        for (int i = 0; i < 1500 && !(wreck::Take(g.body[3].handle, &live, &g_said) && live.parts.size() == 4 && GetTickCount64() - g_said.poseMs < 250); ++i) Run(g, 1);
        std::printf("      among ninety houses and a gate: taken with %zu parts, %llu ms old%s%s\n", live.parts.size(), static_cast<unsigned long long>(GetTickCount64() - g_said.poseMs), *g_said.why ? "; " : "", g_said.why);
        Check(live.parts.size() == 4 && GetTickCount64() - g_said.poseMs < 250, "a mech among the houses of a mission is known, and none of them is taken for a part of it");
        const uint64_t among = g.body[3].handle;
        dies(wreck::By::Sword, {0.1f, 0.72f, -0.687f}, false);
        Check(until([&] { return FallenNow(among).there; }) && FallenNow(among).pieces > 4, "... and comes apart");
        g_still = true;  // a long pause: nobody moves at all
        for (rig::Body& b : g.body) b.still = true;
        Run(g, 400);
        for (rig::Body& b : g.body) b.still = false;
        g_still = false;
        Run(g, 60);
        Check(wreck::Take(g.body[1].handle, &live, &g_said) && live.parts.size() == 4 && GetTickCount64() - g_said.poseMs < 250, "after a pause in which nobody stirred the living are still known");
        // It flies on past six hundred other houses, and then another of its kind comes, with parts nobody has seen.
        static std::vector<rig::Mesh> street(600), other(3);
        for (size_t i = 0; i < street.size(); ++i) street[i] = rig::Tower(1, 1.5f + 0.001f * static_cast<float>(i), 2, 0);
        for (size_t i = 0; i < other.size(); ++i) other[i] = rig::Tower(3, 2, 3 + static_cast<float>(i), 0);
        for (size_t at = 0; at < street.size(); at += 100) {
            std::vector<rig::Mesh> block(std::make_move_iterator(street.begin() + static_cast<ptrdiff_t>(at)), std::make_move_iterator(street.begin() + static_cast<ptrdiff_t>(at + 100)));
            g.LoadTogether(block);
            std::move(block.begin(), block.end(), street.begin() + static_cast<ptrdiff_t>(at));
        }
        g.LoadTogether(other);
        g.body[3].handle = next++, g.body[3].deadMs = 0, g.body[3].drawn = true, ++place;
        for (size_t at = 0; at < street.size(); at += 100) {
            g.scenery.resize(before);
            g.body[3].at = VAdd(g.body[0].at, {-15, 1, 60});  // (the player flies on)
            for (size_t i = 0; i < 100; ++i) {
                rig::Body b;
                const float turn = 6.2832f * static_cast<float>(i) / 100, far_ = 4 + static_cast<float>(i % 5);
                b.mesh = {&street[at + i]}, b.at = VAdd(g.body[3].at, {far_ * std::cos(turn), 0, far_ * std::sin(turn)}), b.still = true;
                g.scenery.push_back(b);
            }
            Run(g, 40);
        }
        const std::vector<const rig::Mesh*> had(g.body[3].mesh.begin(), g.body[3].mesh.end());
        g.body[3].mesh = {&other[0], &other[1], &other[2]};
        g.body[3].now.clear(), g.body[3].before.clear(), g.body[3].nowVa.clear();
        g.body[3].handle = next++, g.body[3].at = VAdd(g.body[0].at, {-15, 1, 60});
        int frames = 0;
        while (++frames < 400 && !(wreck::Take(g.body[3].handle, &live, &g_said) && live.parts.size() == 3)) Run(g, 1);
        std::printf("      another of its kind after six hundred houses: %zu parts after %d frames%s%s\n", live.parts.size(), frames, *g_said.why ? "; " : "", g_said.why);
        Check(live.parts.size() == 3 && frames < 200, "after a street full of houses a mech with new parts is known as quickly");
        const uint64_t later = g.body[3].handle;
        dies(wreck::By::Gun, {}, false);
        Check(until([&] { return FallenNow(later).there; }) && FallenNow(later).pieces > 2, "... and comes apart");
        g.body[3].mesh.assign(had.begin(), had.end());
        g.body[3].now.clear(), g.body[3].before.clear(), g.body[3].nowVa.clear();
        g.scenery.resize(before);
        g.body[3].ap = 470;
    };
    if (g_many) {
        Write("break\n");
        Run(g, 60);
        AmongHouses();
        return ManyParts();
    }
    const uint64_t first = alive();
    dies(wreck::By::Gun, {}, false);
    Run(g, 40);
    Check(bu::SoFar().died == 0 && !wreck::HowShown(first).there && !g_wanted, "joined, without the word `break`: nobody is broken, and nobody watches the deaths");

    Write("break\n");
    Check(until([] { return g_wanted.load(); }), "the word `break`: the watch on deaths is asked for");
    alive();
    Check(bu::SoFar().learnt >= 1, "a mech is learnt while it lives");
    const uint64_t cut = g.body[3].handle;
    dies(wreck::By::Sword, {0.1f, 0.72f, -0.687f}, false);
    const uint64_t t0 = GetTickCount64();
    Check(until([&] { return FallenNow(cut).there; }), "killed by the sword: it is in pieces");
    std::printf("      shown %llu ms after the death; %d pieces\n", static_cast<unsigned long long>(GetTickCount64() - t0), FallenNow(cut).pieces);
    Run(g, 60);
    const Fallen a = FallenNow(cut);
    Run(g, 60);
    const Fallen b = FallenNow(cut);
    Check(a.there && b.there && a.age > 0.1f && b.age > a.age + 0.1f && b.gone > a.gone + 0.3f && wreck::HowShown(cut).frames > 60, "... they fall, in the game's own draws");
    g_speed = 0.3f;
    const uint64_t slowFrom = GetTickCount64();
    const float slowAge = FallenNow(cut).age;
    Run(g, 80);
    const float went = FallenNow(cut).age - slowAge, real = static_cast<float>(GetTickCount64() - slowFrom) / 1000;
    Check(went > 0.15f * real && went < 0.45f * real, "... slowly in the slow motion");
    g_speed = 1;
    g_still = true;
    Run(g, 10);
    const Fallen p = FallenNow(cut);
    Run(g, 700);  // more than three seconds
    const Fallen q = FallenNow(cut);
    Check(p.there && q.there && q.age == p.age && std::fabs(q.gone - p.gone) < 1e-4f, "... not at all in the pause menu, and are still there after it");
    g_still = false;
    bu::Rose(cut);
    Run(g, 3);
    Check(!wreck::HowShown(cut).there && bu::SoFar().rose == 1 && bu::SoFar().lying == 0, "it has AP again: the game draws it whole");

    const uint64_t shot = alive();
    dies(wreck::By::Gun, {}, false);
    Check(g_blasts == 0, "(no fire of ours at a sword's kill)");
    Check(until([&] { return FallenNow(shot).there; }) && FallenNow(shot).pieces > 4 && g_blasts == 1, "shot down: it bursts, and its fire is called for once");
    const uint64_t stabbed = alive();
    dies(wreck::By::Sword, {}, true);
    Check(until([&] { return FallenNow(stabbed).there; }) && g_blasts == 1, "stabbed: it folds, without a fire of ours");
    const uint32_t left = bu::SoFar().left;
    // In a fight there is no calm frame: hits flash over the hull (it is drawn once more), and now and then a part is out of the picture.
    const uint64_t fought = alive();
    {
        rig::Body& e = g.body[3];
        const auto mesh = e.mesh;
        const auto aside = e.aside;
        int turn = 0;
        auto under = [&](int frames) {
            for (int i = 0; i < frames; ++i, ++turn) {
                e.mesh = mesh, e.aside = aside;
                // (Only the last one comes and goes: the made-up game keeps the bones of the frame before by the mesh's number.)
                if (turn % 5 == 1) e.mesh.pop_back(), e.aside.pop_back();
                else if (turn % 3 != 2) e.mesh.push_back(&s.hull), e.aside.push_back({});
                Run(g, 1);
            }
        };
        under(200);
        Body b;
        const bool got = wreck::Take(fought, &b, &g_said);
        const uint64_t age = GetTickCount64() - g_said.poseMs;
        std::printf("      under fire: %zu parts, %llu ms old, %d of them from the pose before\n", b.parts.size(), static_cast<unsigned long long>(got ? age : 0), g_said.filled);
        Check(got && b.parts.size() == 4 && age < 250, "under fire its pose is still known, whole, and new");
        dies(wreck::By::Gun, {}, false);
        for (int i = 0; i < 100 && !FallenNow(fought).there; ++i) under(1);
        Check(FallenNow(fought).there && FallenNow(fought).pieces > 4, "... and shot down there, it bursts");
        e.mesh = mesh, e.aside = aside;
    }
    bu::Rose(fought);
    const uint64_t other = alive();
    // The two before have left the world, and their pieces lie there still. Those who live, some beside them and with the same meshes, keep all of theirs.
    const uint32_t drawn1 = wreck::HowShown(shot).frames, drawn2 = wreck::HowShown(stabbed).frames;
    Run(g, 100);
    const uint32_t more1 = wreck::HowShown(shot).frames - drawn1, more2 = wreck::HowShown(stabbed).frames - drawn2;
    std::printf("      the two that are gone took somebody's draws in %u and %u of 100 frames\n", more1, more2);
    Check(wreck::HowShown(shot).there && wreck::HowShown(stabbed).there && more1 == 0 && more2 == 0, "one that has left the world takes nobody's draws");
    dies(wreck::By::Other, {}, false);
    Run(g, 60);
    Check(!wreck::HowShown(other).there && bu::SoFar().left == left, "one that somebody else killed is the game's");
    const uint64_t tall = alive();
    Write("break\ntallest 5\n");
    Run(g, 80);
    const int blasts = g_blasts;
    dies(wreck::By::Gun, {}, false);
    Check(until([&] { return bu::SoFar().left == left + 1; }) && !wreck::HowShown(tall).there && g_blasts == blasts, "a taller one than `tallest` is left to the game, its end as well");
    Write("break\nlife 1\nsink 0.2\n");
    const uint64_t brief = alive();
    Run(g, 80);
    dies(wreck::By::Gun, {}, false);
    Check(until([&] { return FallenNow(brief).there; }) && until([&] { return !FallenNow(brief).there; }) && wreck::HowShown(brief).there, "its pieces sink away; the body the game still draws stays hidden");
    // Brought back under the same handle, and nobody says so (run101: the pilot fought someone unseen for a quarter of a minute).
    g.body[3].deadMs = 0;
    Check(until([&] { return !wreck::HowShown(brief).there; }), "one that lives again is the game's, though nobody told of it");
    Write("break\n");
    Run(g, 350);  // (new words: all that was known of the living is learnt anew)
    dies(wreck::By::Sword, {0.1f, 0.72f, -0.687f}, false);
    Check(until([&] { return FallenNow(brief).there; }), "... and killed again it comes apart again");
    // One lies in pieces, and all draws are told at the submit: those with the same meshes who live must be learnt all the same.
    Write("break\nway submitted\n");
    Run(g, 350);
    Check(FallenNow(brief).there, "(one lies in pieces meanwhile)");
    const uint64_t seen = g.body[1].handle;
    Body live;
    const bool known = wreck::Take(seen, &live, &g_said);
    std::printf("      beside one in pieces, told at the submit: the pose of a living one is %llu ms old, %zu parts\n", static_cast<unsigned long long>(known ? GetTickCount64() - g_said.poseMs : 0), live.parts.size());
    Check(known && live.parts.size() == 4 && GetTickCount64() - g_said.poseMs < 250, "... the living with the same meshes are still known");
    AmongHouses();
    ManyParts();
    Write("break\nlife 1\nsink 0.2\n");
    const uint64_t last = alive();
    dies(wreck::By::Gun, {}, false);
    until([&] { return FallenNow(last).there; });
    g_play = false;
    Run(g, 200);
    Check(bu::SoFar().lying == 0 && !FallenNow(last).there, "out of play: all is let go");
    g_play = true;
    Write("pieces\n");
    Check(until([] { return !g_wanted.load(); }), "without the word: off");
    g.body[3].deadMs = 0;
    Run(g, 5);
}

void LiveTests() {
    Stage s;
    rig::Game& g = s.g;
    rv::effect::book::SetWanted(true);
    g.culled = true;
    g.hardware = g_hardware;
    if (!g.Open()) {
        std::printf("SKIP: no software Direct3D 12 device\n");
        return;
    }
    if (!lm::Install(g.device.Get())) return Check(false, "the list hooks");
    lm::SetOn(true);
    g.head = {0, 5, 6};  // in front of its own body
    Write("pieces\n");
    wreck::SetPeople(&People);
    wreck::Start();
    for (rig::Mesh* m : {&s.hull, &s.armour, &s.gun, &s.junk, &s.acBody}) g.Load(*m);
    rig::Body me;
    me.handle = 0x1410000001, me.classRva = 0x3800000, me.ap = 9000, me.radius = 4, me.height = 10, me.mine = true, me.at = {1000, 20, -300}, me.speed = {0, 0, 20};
    me.mesh = {&s.acBody, &s.gun};
    g.body.push_back(me);
    const uint64_t one = 0x1410000002, two = 0x1410000003, three = 0x1410000004;
    g.body.push_back(Enemy(s, one, {996, 22, -276}));
    g.body.push_back(Enemy(s, two, {1003, 22, -274}));  // the same meshes, 7 m beside it
    g.body.push_back(Enemy(s, three, {1008, 22, -270}));
    for (int i = 0; i < 30; ++i) {
        rig::Body b;
        b.mesh = {&s.junk}, b.at = {960.0f + 9.0f * static_cast<float>(i % 10), 18, -240.0f + 20.0f * static_cast<float>(i / 10)}, b.still = true;
        g.scenery.push_back(b);
    }
    // Crates along the first one's way, each a mesh of its own: one or two always stand within its reach.
    std::vector<rig::Mesh> crate(40);
    for (size_t i = 0; i < crate.size(); ++i) {
        crate[i] = rig::Tower(1, 2, 2, 0);
        g.Load(crate[i]);
        rig::Body b;
        b.mesh = {&crate[i]}, b.at = {991, 18, -276.0f + 7.0f * static_cast<float>(i)}, b.still = true;
        g.scenery.push_back(b);
    }
    if (g_many) return Joined(s);
    Body body;
    Check(!wreck::Take(one, &body, &g_said) && *g_said.why, "nothing seen yet: nothing to take, and why");

    // ---- alive: ready before anything happens ----
    Check(TakeWithin(g, one, &body, 0), "an enemy near is ready to be taken, alive");
    Exact x = Against(body, g.body[1]);
    std::printf("      alive: %zu parts of one frame, %d frames ago, at most %.6f m off\n", body.parts.size(), x.frame, x.off);
    Check(x.triangles && x.frame >= 0 && x.off < 0.001f && body.parts.size() == 4, "... all its meshes, posed as in one and the same frame, to the millimetre; both guns, each in its hand");
    Check(Logged("wreck: KIND") == 0, "... without a word of the probe's in the log");
    Broken cut = Halves(body, {0, 3, 0}, {0, 1, 0});
    cut.handle = 77;
    const char* why = "";
    Check(!wreck::Show(cut, &why) && *why, "one that was not taken is not shown");

    // ---- dead: the pose goes on being read ----
    auto kill = [&](size_t which) {
        g.body[which].deadMs = GetTickCount64();
        return g.body[which].deadMs;
    };
    uint64_t died = kill(1);
    Check(TakeWithin(g, one, &body, died + 60), "dead: taken as it is after its death");
    x = Against(body, g.body[1]);
    std::printf("      dead: %d frames ago, at most %.6f m off, the pose %lld ms old\n", x.frame, x.off, static_cast<long long>(GetTickCount64() - g_said.poseMs));
    Check(x.triangles && x.off < 0.001f && x.frame <= 4, "... a pose of the last few frames");

    // ---- (a) the bones are there as the draws are recorded ----
    for (int k = 0; k < 400 && Logged("told from others' as they are recorded") == 0; ++k) Run(g, 10);
    Check(Logged("told from others' as they are recorded") == 1, "the bones are there as the draws are recorded: seen by itself");
    const bool taken = wreck::Take(one, &body, &g_said);
    cut = Halves(body, {0, 3.3f, 0}, {0.25f, 0.95f, 0.1f});
    Wanted w = Alone2(g, body, cut);
    Check(taken && Whole(s), "until it is shown the game's picture is its own");
    g.Frame();
    Tell(g);
    const rig::Picture with = g.Read();
    const Differs gone = Compare(with, Ought(g, &w, {}, {}, 0));
    std::printf("      the body covers %d points of %d\n", gone.colour, gone.covered);
    Check(gone.colour > 700, "(the pictures are of something: without that enemy they differ by all of it)");
    const int64_t t0 = GetTickCount64();
    Check(wreck::Show(cut, &why), std::string("cut in two and shown ") + why);
    std::printf("      made ready in %lld ms\n", static_cast<long long>(GetTickCount64() - t0));
    g.Frame();  // the frame that ends now is still whole; the next one is ours
    Tell(g);
    Seen seen = Watch(s, w, one, 2, 24, "cut");
    Check(seen.left == seen.frames && seen.right == seen.frames, "(a) the halves in the game's own draws: every frame as it ought to be, in both eyes, from the first; the others beside it whole");
    Check(g.mirrored > 40, "... the other eye by the lists' mirrors");
    Check(wreck::HowShown(one).frames >= 24 && wreck::HowShown(one).there, "... and it is said how long the game has drawn them");
    // The game binds the last frame's bones where that frame had them.
    wreck::Drop(one);
    Run(g, 2);
    Check(Whole(s) && !wreck::HowShown(one).there, "let go: the game's own picture again, at once");
    g.sameBefore = true;
    // (Another one in its place: on a slow machine it has been dead for too long by now to be followed.)
    const uint64_t five = 0x1410000006, six = 0x1410000007;
    g.body[1].handle = five, g.body[1].deadMs = 0;
    Run(g, 60);
    Check(TakeWithin(g, five, &body, GetTickCount64()), "the next one taken");
    Broken burst = Burst(body, 1, 11);
    w = Alone2(g, body, burst);
    Check(wreck::Show(burst, &why), std::string("burst into eleven ") + why);
    g.Frame();
    Tell(g);
    seen = Watch(s, w, five, 11, 24, "burst");
    Check(seen.left == seen.frames && seen.right == seen.frames, "(a) eleven pieces, the last frame's bones read where that frame had them: as it ought to be");

    // ---- hidden, and what ends by itself ----
    wreck::Drop(five, true);
    Run(g, 2);
    {
        g.Frame();
        Tell(g);
        const Differs d = Compare(g.Read(), Ought(g, &w, {}, {}, 0));
        Check(d.Same(), "its pieces gone: nothing of it is drawn, the game's body neither");
    }
    wreck::Drop(five);
    Run(g, 2);

    // ---- meshes that read one palette, and the shadows submitted before the picture is recorded: our rows stand there by then ----
    g.shared = true;
    g.pipelined = true;
    g.sameBefore = false;
    died = kill(2);
    Check(TakeWithin(g, two, &body, died + 60), "a second one dies");
    cut = Halves(body, {0, 2, 0}, {0.7f, 0.7f, 0});
    w = Alone2(g, body, cut);
    Check(wreck::Show(cut, &why), std::string("... cut and shown, its hull and its armour on one palette ") + why);
    g.Frame();
    Tell(g);
    seen = Watch(s, w, two, 2, 16, "shared");
    Check(seen.left == seen.frames && seen.right == seen.frames, "(a) meshes on one palette share its rows: as it ought to be");
    Sleep(10);
    const uint64_t still = GetTickCount64();
    while (GetTickCount64() - still < 20000 && wreck::HowShown(two).there) Run(g, 5);
    const uint64_t took = GetTickCount64() - still;
    Check(!wreck::HowShown(two).there && took > 2500 && Logged("nobody moves the pieces") == 1 && Whole(s), "nobody moves them for three seconds: the game's again");
    g.shared = false;
    g.pipelined = false;

    // ---- (b) a game that writes the bones after it has recorded the draws ----
    g.late = true;
    for (int k = 0; k < 600 && Logged("told from others' at the submit") == 0; ++k) Run(g, 10);
    Check(Logged("told from others' at the submit") == 1, "a game that writes its bones later: seen by itself, and told at the submit from then on");
    died = kill(3);
    Check(TakeWithin(g, three, &body, died + 60), "a third one dies");
    cut = Halves(body, {0, 3.3f, 0}, {-0.25f, 0.95f, 0.1f});
    w = Alone2(g, body, cut);
    Check(wreck::Show(cut, &why), std::string("... and is shown ") + why);
    g.Frame();
    Tell(g);
    seen = Watch(s, w, three, 2, 24, "late");
    Check(seen.left == seen.frames && seen.right == seen.frames, "(b) both recorded, and the submit chooses: as it ought to be, in both eyes; the others beside it whole");
    wreck::Drop(three);
    Run(g, 2);
    Check(Whole(s), "... let go: whole");
    g.late = false;
    g.pipelined = true;
    g.body[3].handle = six, g.body[3].deadMs = 0;
    Run(g, 30);
    Check(TakeWithin(g, six, &body, GetTickCount64()), "... the next one taken");
    cut = Halves(body, {0, 2.6f, 0}, {0, 1, 0});
    w = Alone2(g, body, cut);
    why = "";
    Check(wreck::Show(cut, &why), std::string("... and shown ") + why);
    g.Frame();
    Tell(g);
    seen = Watch(s, w, six, 2, 12, "pipelined");
    Check(seen.left == seen.frames && seen.right == seen.frames, "(b) with the shadows submitted before the picture is recorded: the same");
    wreck::Drop(six);
    g.pipelined = false;
    Run(g, 2);

    // ---- two in pieces at once, one mesh ----
    const uint64_t seven = 0x1410000008;
    g.body[2].handle = seven, g.body[2].deadMs = 0;
    Body other;
    Check(TakeWithin(g, six, &body, 0) && TakeWithin(g, seven, &other, 0), "two that stand side by side, taken");
    Check(wreck::Show(Halves(body, {0, 3, 0}, {0, 1, 0}), &why) && wreck::Show(Halves(other, {0, 3, 0}, {0, 1, 0}), &why), "... and both shown");
    const uint32_t f0 = wreck::HowShown(seven).frames, f1 = wreck::HowShown(six).frames;
    const Rigid stay[2];
    for (int i = 0; i < 20; ++i) wreck::Move(seven, stay, 2), wreck::Move(six, stay, 2), Run(g, 1);
    Check(wreck::HowShown(seven).frames >= f0 + 18 && wreck::HowShown(six).frames >= f1 + 18, "... each by its own draws");
    // Moved by another thread all the time: never let go for being late, whichever clock was read first.
    std::atomic<bool> stop{false};
    std::thread mover([&] {
        while (!stop) wreck::Move(seven, stay, 2), wreck::Move(six, stay, 2), Sleep(0);
    });
    for (int i = 0; i < 40 && wreck::HowShown(seven).there && wreck::HowShown(six).there; ++i) Run(g, 10);
    stop = true;
    mover.join();
    Check(wreck::HowShown(seven).there && wreck::HowShown(six).there, "... and moved from another thread: kept for as long as that goes on");

    wreck::Drop(seven), wreck::Drop(six);
    Run(g, 30);

    // ---- the whole way: broken by a sword, its motion, the molten faces, and the game stops drawing the body ----
    {
        wreck::WreckPass pass;
        Check(wreck::WreckPass::Compile() && pass.Make(g.device.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, 320, 180), "the painter is made");
        // Everybody stands still from here on, the third one 11 m before the eye.
        for (rig::Body& b : g.body) b.speed = {};
        g.body[3].at = VAdd(g.body[0].at, {1.5f, 1, 17});
        const uint64_t four = 0x1410000005;  // (a new one, alive)
        g.body[3].handle = four, g.body[3].deadMs = 0;
        Run(g, 20);
        const uint64_t stood = GetTickCount64();
        Run(g, 60);
        Check(TakeWithin(g, four, &body, stood), "a body taken once more");
        wreck::Prepared prepared;
        wreck::Breaker breaker;
        wreck::BreakReport report;
        wreck::Death death;
        const rig::Body& b = g.body[3];
        death.handle = four, death.by = wreck::By::Sword, death.place = b.at, death.radius = 2, death.height = 6;
        death.at = VAdd(b.at, {0, 3.4f, 0}), death.dir = {1, 0, 0}, death.normal = {0.1f, 0.72f, -0.687f}, death.speed = b.speed;
        const wreck::PieceConfig config;
        Broken broken;
        Check(wreck::Prepare(body, &prepared) && breaker.Break(prepared, body, death, config, &broken, &report) && !broken.caps.empty(), std::string("... broken by the sword: ") + report.why);
        std::printf("      %zu pieces, %zu faces\n", broken.pieces.size(), broken.caps.size());
        why = "";
        const bool shown = wreck::Show(broken, &why);
        Check(shown, std::string("... and shown ") + why);
        wreck::PieceMotion motion;
        motion.Begin(broken, death, body.origin, config);
        const int n = static_cast<int>(broken.pieces.size());
        float age = 0;
        auto step = [&] {
            motion.Step(0.014f);
            age += 0.014f;
            wreck::Move(four, motion.Now().data(), n, age);
            g.Frame();
            Tell(g);
            Sleep(4);
        };
        for (int i = 0; i < 30; ++i) step();
        const Painted hot = PaintEyes(g, pass);
        auto molten = [](size_t, const uint8_t* c) { return c[0] > 190 && c[0] > c[2] + 30; };
        const int left = Changed(hot.bare[0], hot.eye[0], molten), right = Changed(hot.bare[1], hot.eye[1], molten);
        std::printf("      after %.2f s: %d and %d molten points in the two eyes\n", age, left, right);
        Check(hot.shots == 1 && !hot.body && left > 60 && right > 60 && std::abs(left - right) < 0.4 * (left + right), "the faces of the cut glow in both eyes, while the game draws the pieces");
        for (int i = 0; i < 10; ++i) step(), PaintEyes(g, pass);  // the game's colour is looked at meanwhile
        const Painted last = PaintEyes(g, pass);
        g.body[3].drawn = false;  // the explosion: the game draws it no more
        for (int i = 0; i < 3; ++i) step();
        const Painted own = PaintEyes(g, pass);
        const Wanted ought = Alone2(g, body, broken);
        // Where the pieces are, by their own picture; ours must cover it and little else.
        const std::vector<Rigid> before(static_cast<size_t>(n));
        for (int e = 0; e < 2; ++e) {
            // The frame that has just ended shows the motion handed over the frame before.
            const std::vector<Rigid> at(motion.Now().begin(), motion.Now().end());
            const rig::Picture want = Ought(g, &ought, at, at, e ? 0.6f : 0);
            int both = 0, wantOnly = 0, oursOnly = 0;
            float sum[3] = {};
            for (size_t i = 0; i < 320 * 180; ++i) {
                int d = 0, w0 = 0;
                for (size_t k = 0; k < 3; ++k) d = std::max(d, std::abs(own.bare[e].rgba[i * 4 + k] - own.eye[e].rgba[i * 4 + k])), w0 = std::max(w0, std::abs(own.bare[e].rgba[i * 4 + k] - want.rgba[i * 4 + k]));
                both += d > 4 && w0 > 4, wantOnly += d <= 4 && w0 > 4, oursOnly += d > 4 && w0 <= 4;
                if (d > 4 && w0 > 4)
                    for (size_t k = 0; k < 3; ++k) sum[k] += own.eye[e].rgba[i * 4 + k] / 255.0f;
            }
            std::printf("      the game has stopped: %d points covered by the pieces and by ours, %d by the pieces alone, %d by ours alone; its colour was %.2f %.2f %.2f, ours is %.2f %.2f %.2f\n", both, wantOnly, oursOnly,
                        own.colour[0], own.colour[1], own.colour[2], sum[0] / std::max(both, 1), sum[1] / std::max(both, 1), sum[2] / std::max(both, 1));
            // (one step of the motion lies between the two: some points at the rims)
            Check(own.body && both > 500 && wantOnly * 8 < both && oursOnly * 8 < both, e ? "... in the other eye as well" : "the game stops drawing the body: from that frame on we draw the pieces, in the same place");
        }
        Check(std::fabs(own.colour[0] - 0.16f) + std::fabs(own.colour[2] - 0.17f) > 0.05f, "... in the colour the game showed them in last");
        Png("hot_left", hot.eye[0]), Png("hot_right", hot.eye[1]), Png("last_game", last.eye[0]), Png("own_left", own.eye[0]), Png("own_right", own.eye[1]);
        for (int i = 0; i < 260; ++i) step();
        const Painted cold = PaintEyes(g, pass);
        const int glow = Changed(cold.bare[0], cold.eye[0], molten);
        const int faces = Changed(cold.bare[0], cold.eye[0]);
        std::printf("      after %.2f s: %d points painted, %d of them molten; the painter %.3f ms of the software device an eye\n", age, faces, glow, pass.GpuMs());
        Check(faces > 200 && glow * 10 < left, "... and cool: dark after some seconds");
        {
            const std::vector<Rigid> at(motion.Now().begin(), motion.Now().end());
            const rig::Picture want = Ought(g, &ought, at, at, 0);
            Png("cold_ought", want);
            int both = 0, wantOnly = 0;
            for (size_t i = 0; i < 320 * 180; ++i) {
                int d = 0, w0 = 0;
                for (size_t k = 0; k < 3; ++k) d = std::max(d, std::abs(cold.bare[0].rgba[i * 4 + k] - cold.eye[0].rgba[i * 4 + k])), w0 = std::max(w0, std::abs(cold.bare[0].rgba[i * 4 + k] - want.rgba[i * 4 + k]));
                both += d > 4 && w0 > 4, wantOnly += d <= 4 && w0 > 4;
            }
            std::printf("      lying there: %d points covered by the pieces and by ours, %d by the pieces alone\n", both, wantOnly);
            Check(both > 500 && wantOnly * 8 < both, "... lying where they fell");
        }
        Png("cold", cold.eye[0]);
        g.body[3].drawn = true;
        wreck::Drop(four);
        pass.WaitIdle(2000);
        Run(g, 3);
        Check(PaintEyes(g, pass).shots == 0 && Whole(s), "let go: nothing of ours is painted");
    }

    Joined(s);

    Check(g_otherParts == 0, "nothing that only stood near an enemy was ever taken for a part of it");

    // ---- the end of a sortie ----
    g.body.resize(1);
    g.body[0].handle = 0;
    Run(g, 60);
    Check(!wreck::HowShown(seven).there && !wreck::HowShown(six).there && !wreck::Take(seven, &body, &g_said), "out of play: everything is let go");
    Write("off\n");
    Run(g, 60, 8);
    Check(!wreck::Take(seven, &body, &g_said), "off");
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "-v") == 0) g_verbose = true;
        if (std::strcmp(argv[i], "--gpu") == 0) g_hardware = true;
        if (std::strcmp(argv[i], "--debug") == 0) g_debug = true;
        if (std::strcmp(argv[i], "--many") == 0) g_many = true;
        if (std::strcmp(argv[i], "--png") == 0 && i + 1 < argc) g_png = argv[++i];
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_file = path;
    g_file.resize(g_file.find_last_of(L"\\/") + 1);
    g_file += wreck::kFile;
    timeBeginPeriod(1);
    SayCrashes();
    BuilderTests();
    g_debug ? DebugTests() : LiveTests();
    DeleteFileW(g_file.c_str());
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    std::fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);
}
