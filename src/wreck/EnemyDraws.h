#pragma once

// Which of the game's draws are an enemy's (docs/WRECK.md), the pure part: matrices in a draw's constants, whose they are by where they
// stand, a vertex as the pipeline's input layout has it, and the words of rubiconvr_wreck.txt. No Windows or D3D code but the numbers of
// DXGI_FORMAT. Tests: enemy_mesh_selftest.
//
// A skinned part of the game's binds a run of matrices, one a bone: E = inverse bind x bone x world, three rows of (axis | place), every
// 0x30 bytes, in world space, built anew in upload memory each frame (docs/BONE-PALETTE.md [live, the player's AC]). So wherever a bone is,
// its entry's place lies about where the body's feet are, off by at most the body's own size. Enemies of one model share their meshes and
// so their draws: only that place tells whose a draw is.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "wreck/PieceConfig.h"
#include "wreck/WreckTypes.h"

namespace rv::wreck::draws {

// (Names of their own: the contract's types are in rv::wreck, and other parts of the feature have their arithmetic there.)
inline V3 VAdd(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 VSub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 VMul(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float VDot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float VLen(V3 a) { return std::sqrt(VDot(a, a)); }
inline V3 VApply(const M34& m, V3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3], m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}
inline V3 VPlace(const M34& m) { return {m.m[0][3], m.m[1][3], m.m[2][3]}; }

// ---- The words ---------------------------------------------------------------------------------------------------------

struct Words {
    bool probe = false;   // look and write to the log
    bool copy = false;    // ... and copy each kind's meshes out of the card's memory once, and say what they are
    bool pieces = false;  // the meshes and the poses of the enemies near are kept ready (Take), and pieces can be drawn (Show)
    bool breaks = false;  // ... and the killed come apart (BreakUp.h)
    int way = 0;          // how a dead one's draws are told from others': 0 what the draws themselves say, 1 as they are recorded, 2 at the submit
    float range = 200;    // metres: enemies further off are not looked at
    std::string unknown;  // the first word not understood
    bool Any() const { return probe || pieces; }
};
// The file is shared: a line that begins with a word of the break, the motion or the watch on deaths is theirs.
inline bool OthersWord(const std::string& word) {
    if (word == "deaths" || word == "stab") return true;
    for (const PieceWord& p : kPieceWords)
        if (word == p.word) return true;
    return false;
}
inline Words ParseWords(std::string_view text) {
    Words w;
    std::vector<std::string> word, line;
    std::string now;
    bool comment = false;
    auto end = [&] {
        if (!now.empty()) line.push_back(now);
        now.clear();
    };
    auto lineEnd = [&] {
        end();
        if (!line.empty() && !OthersWord(line[0])) word.insert(word.end(), line.begin(), line.end());
        line.clear();
        comment = false;
    };
    for (const char c : text) {
        if (c == '\n') lineEnd();
        if (c == '#') comment = true;
        if (comment || static_cast<unsigned char>(c) <= ' ' || static_cast<unsigned char>(c) >= 0x80) end();
        else now += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    lineEnd();
    for (size_t i = 0; i < word.size(); ++i) {
        if (word[i] == "probe") w.probe = true;
        else if (word[i] == "copy") w.copy = true;
        else if (word[i] == "pieces") w.pieces = true;
        else if (word[i] == "break") w.breaks = w.pieces = true;
        else if (word[i] == "way" && i + 1 < word.size()) w.way = word[i + 1] == "recorded" ? 1 : word[i + 1] == "submitted" ? 2 : 0, ++i;
        else if (word[i] == "off") w.probe = w.copy = w.pieces = w.breaks = false;
        else if (word[i] == "range" && i + 1 < word.size()) {
            char* stop = nullptr;
            const float v = std::strtof(word[++i].c_str(), &stop);
            if (stop && !*stop && std::isfinite(v)) w.range = std::clamp(v, 10.0f, 1000.0f);
        } else if (w.unknown.empty()) {
            w.unknown = word[i];
        }
    }
    return w;
}

// ---- Matrices ----------------------------------------------------------------------------------------------------------

enum class Form : uint8_t { T34, T44, R44, R43, Count };  // T: (axis | place) in rows; R: axes in rows, the place in the last one
inline const char* FormText(Form f) {
    static constexpr const char* kText[] = {"3x4 (rows of axis | place)", "4x4 (the place in the last column)", "4x4 (the place in the last row)",
                                            "4x3 packed (the place in the last row)", "?"};
    return kText[static_cast<int>(f)];
}
inline constexpr int StrideOf(Form f) { return f == Form::T34 || f == Form::R43 ? 12 : 16; }  // floats

// The matrix at `f`, and whether it is one a body can have: three axes at right angles, of about any scale (an enemy may be a scaled model).
inline bool LoadMatrix(const float* f, Form form, M34* out) {
    M34 m;
    auto one = [](float v, float want) { return std::fabs(v - want) <= 1e-4f; };
    switch (form) {
        case Form::T44:
            if (!one(f[12], 0) || !one(f[13], 0) || !one(f[14], 0) || !one(f[15], 1)) return false;
            [[fallthrough]];
        case Form::T34: std::memcpy(m.m, f, sizeof(m.m)); break;
        case Form::R44:
            if (!one(f[3], 0) || !one(f[7], 0) || !one(f[11], 0) || !one(f[15], 1)) return false;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c) m.m[r][c] = f[c * 4 + r];
            break;
        case Form::R43:
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c) m.m[r][c] = f[c * 3 + r];
            break;
        default: return false;
    }
    float len[3];
    for (int c = 0; c < 3; ++c) {
        len[c] = std::sqrt(m.m[0][c] * m.m[0][c] + m.m[1][c] * m.m[1][c] + m.m[2][c] * m.m[2][c]);
        if (!(len[c] > 0.02f && len[c] < 50)) return false;
    }
    for (int c = 0; c < 3; ++c) {
        const int d = (c + 1) % 3;
        const float dot = m.m[0][c] * m.m[0][d] + m.m[1][c] * m.m[1][d] + m.m[2][c] * m.m[2][d];
        if (!(std::fabs(dot) < 0.03f * len[c] * len[d])) return false;
    }
    for (int r = 0; r < 3; ++r)
        if (!(std::fabs(m.m[r][3]) < 1e5f)) return false;
    *out = m;
    return true;
}

struct MatrixRun {
    uint32_t off = 0;  // bytes
    Form form = Form::T34;
    int count = 0;
};
// The run that begins at `at` (floats) in the form that makes it longest; count 0: none.
inline MatrixRun RunAt(const float* f, size_t n, size_t at, int most = 512) {
    MatrixRun best;
    M34 m;
    for (int k = 0; k < static_cast<int>(Form::Count); ++k) {
        const Form form = static_cast<Form>(k);
        const size_t stride = static_cast<size_t>(StrideOf(form));
        int count = 0;
        for (size_t i = at; i + stride <= n && count < most && LoadMatrix(f + i, form, &m); i += stride) ++count;
        // Three rows alone read a 4x4 as well, once: the 4x4 wins the tie.
        if (count > best.count || (count == best.count && count && best.form == Form::T34 && form == Form::T44)) best = {static_cast<uint32_t>(at * 4), form, count};
    }
    return best;
}
inline void LoadRun(const float* f, size_t n, const MatrixRun& r, std::vector<M34>* out) {
    out->clear();
    M34 m;
    for (int i = 0; i < r.count; ++i) {
        const size_t at = r.off / 4 + static_cast<size_t>(i) * static_cast<size_t>(StrideOf(r.form));
        if (at + static_cast<size_t>(StrideOf(r.form)) > n || !LoadMatrix(f + at, r.form, &m)) break;
        out->push_back(m);
    }
}

// ---- Whose ---------------------------------------------------------------------------------------------------------------

struct Char {
    uint64_t handle = 0;
    uint32_t classRva = 0;
    int apMost = 0;
    float radius = 0, height = 0;
    V3 at;                 // its feet
    bool mine = false;     // the player's AC
    bool dead = false;
};
// How far from the feet an entry's place may lie: a limb turned about its joint takes the bind's origin with it.
inline float ReachOf(const Char& c) {
    const float h = c.height > 0 ? c.height : 10, r = c.radius > 0 ? c.radius : 4;
    return 1.5f * h + r + 3;  // 3 m: the frame drawn is up to two behind the place just read
}
struct Whose {
    int who = -1;
    float nearest = 0, middle = 0;  // of its entries' places to the feet
};
// `e`: a run's matrices. The character their middle distance is least to; none: further than its reach from all. The first is always the
// thing's own; what lies behind a short run in the ring is another's of an earlier frame and may read as more of it. So the first must be in
// reach, and where the middle says nobody, the first says it.
inline Whose WhoseAre(const M34* e, int n, const Char* c, int chars) {
    Whose best, byFirst;
    float at[64];
    const int step = std::max(1, n / 64);
    for (int i = 0; i < chars && n > 0; ++i) {
        const float first = VLen(VSub(VPlace(e[0]), c[i].at)), reach = ReachOf(c[i]);
        if (first > reach) continue;
        if (byFirst.who < 0 || first < byFirst.middle) byFirst = {i, first, first};
        int k = 0;
        for (int j = 0; j < n && k < 64; j += step) at[k++] = VLen(VSub(VPlace(e[j]), c[i].at));
        std::sort(at, at + k);
        const float middle = at[k / 2];
        if (middle > reach || (best.who >= 0 && middle >= best.middle)) continue;
        best = {i, at[0], middle};
    }
    return best.who >= 0 ? best : byFirst;
}

// ---- A vertex, as the pipeline's input layout has it ----------------------------------------------------------------------

// Bytes of a DXGI_FORMAT a vertex can have, and its text; 0: not one known here.
struct FormatInfo {
    uint32_t format = 0;
    uint8_t lanes = 0, bits = 0;
    char kind = 0;  // 'f' float, 'n' unorm, 's' snorm, 'u' uint, 'i' sint
    const char* text = "";
};
inline FormatInfo InfoOf(uint32_t format) {
    static constexpr FormatInfo kAll[] = {
        {2, 4, 32, 'f', "float4"},  {3, 4, 32, 'u', "uint4"},   {4, 4, 32, 'i', "int4"},     {6, 3, 32, 'f', "float3"},  {7, 3, 32, 'u', "uint3"},
        {10, 4, 16, 'f', "half4"},  {11, 4, 16, 'n', "unorm16x4"}, {12, 4, 16, 'u', "ushort4"}, {13, 4, 16, 's', "snorm16x4"}, {14, 4, 16, 'i', "short4"},
        {16, 2, 32, 'f', "float2"}, {17, 2, 32, 'u', "uint2"},  {24, 4, 10, 'n', "unorm10x3_2"}, {25, 4, 10, 'u', "uint10x3_2"},
        {28, 4, 8, 'n', "unorm8x4"}, {30, 4, 8, 'u', "ubyte4"}, {31, 4, 8, 's', "snorm8x4"}, {32, 4, 8, 'i', "byte4"},   {34, 2, 16, 'f', "half2"},
        {35, 2, 16, 'n', "unorm16x2"}, {36, 2, 16, 'u', "ushort2"}, {37, 2, 16, 's', "snorm16x2"}, {38, 2, 16, 'i', "short2"}, {41, 1, 32, 'f', "float"},
        {42, 1, 32, 'u', "uint"},   {43, 1, 32, 'i', "int"},    {87, 4, 8, 'n', "bgra8"}};
    for (const FormatInfo& f : kAll)
        if (f.format == format) return f;
    return {format, 0, 0, 0, "?"};
}
inline uint32_t BytesOf(const FormatInfo& f) { return f.bits == 10 ? 4u : f.lanes * f.bits / 8u; }

inline float HalfOf(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(static_cast<float>(m + 1024), e - 25);
    return h & 0x8000 ? -v : v;
}
// The lanes of one element; the ones it has not are 0, the fourth 1.
inline void ReadLanes(const FormatInfo& f, const uint8_t* p, float out[4]) {
    out[0] = out[1] = out[2] = 0;
    out[3] = 1;
    if (f.bits == 10) {
        uint32_t v;
        std::memcpy(&v, p, 4);
        for (int i = 0; i < 4; ++i) {
            const uint32_t x = i == 3 ? v >> 30 : v >> i * 10 & 1023;
            out[i] = f.kind == 'n' ? static_cast<float>(x) / (i == 3 ? 3.0f : 1023.0f) : static_cast<float>(x);
        }
        return;
    }
    for (int i = 0; i < f.lanes; ++i) {
        if (f.bits == 32) {
            uint32_t v;
            std::memcpy(&v, p + i * 4, 4);
            if (f.kind == 'f') std::memcpy(&out[i], &v, 4);
            else out[i] = f.kind == 'i' ? static_cast<float>(static_cast<int32_t>(v)) : static_cast<float>(v);
        } else if (f.bits == 16) {
            uint16_t v;
            std::memcpy(&v, p + i * 2, 2);
            const float s = static_cast<float>(static_cast<int16_t>(v));
            out[i] = f.kind == 'f' ? HalfOf(v) : f.kind == 'n' ? static_cast<float>(v) / 65535.0f : f.kind == 's' ? std::max(s / 32767.0f, -1.0f) : f.kind == 'i' ? s : static_cast<float>(v);
        } else {
            const uint8_t v = p[i];
            const float s = static_cast<float>(static_cast<int8_t>(v));
            out[i] = f.kind == 'n' ? static_cast<float>(v) / 255.0f : f.kind == 's' ? std::max(s / 127.0f, -1.0f) : f.kind == 'i' ? s : static_cast<float>(v);
        }
    }
}

// Joints: whole numbers, also where the format is one that a shader would read as 0..1.
inline float JointScale(const FormatInfo& f) { return f.kind != 'n' ? 1.0f : f.bits == 8 ? 255.0f : f.bits == 16 ? 65535.0f : 1.0f; }
inline void ReadJoints(const FormatInfo& f, const uint8_t* p, float out[4]) {
    ReadLanes(f, p, out);
    for (int i = 0; i < f.lanes; ++i) out[i] = std::floor(out[i] * JointScale(f) + 0.5f);
}
inline void WriteJoints(const FormatInfo& f, const float in[4], uint8_t* p) {
    for (int i = 0; i < f.lanes; ++i) {
        const uint32_t v = static_cast<uint32_t>(in[i]);
        if (f.bits == 8) p[i] = static_cast<uint8_t>(v);
        else if (f.bits == 16 && f.kind != 'f') {
            const uint16_t s = static_cast<uint16_t>(v);
            std::memcpy(p + i * 2, &s, 2);
        } else if (f.bits == 32 && f.kind != 'f') {
            std::memcpy(p + i * 4, &v, 4);
        } else if (f.bits == 32) {
            std::memcpy(p + i * 4, &in[i], 4);
        }
    }
}
// Whether joints can be read and written in it.
inline bool JointFormat(const FormatInfo& f) { return f.lanes && f.bits != 10 && !(f.bits == 16 && f.kind == 'f') && f.kind != 's'; }

inline constexpr int kSlots = 4;     // vertex buffers looked at
struct Lane {
    bool there = false;
    uint8_t slot = 0;
    uint32_t offset = 0;
    FormatInfo info;
};
// What of a vertex says where it goes. `joints` / `weights`: the first four and the next four.
struct VertexForm {
    Lane place, joints[2], weights[2];
};
struct InputElement {
    const char* name;
    uint32_t index, slot, offset, format;
    bool perInstance;
};
inline constexpr uint32_t kAppended = 0xFFFF;  // D3D12_APPEND_ALIGNED_ELEMENT as effect/PipelineBook.h keeps it
// The offsets an "append" leaves out, filled in (Direct3D's rule: right after the element before it in the same slot, on its own lane's size).
inline void FillOffsets(InputElement* e, int n) {
    uint32_t next[16] = {};
    for (int i = 0; i < n; ++i) {
        const FormatInfo f = InfoOf(e[i].format);
        const uint32_t align = f.bits == 10 || !f.bits ? 4u : std::max(1u, f.bits / 8u), slot = e[i].slot & 15;
        if (e[i].offset == kAppended) e[i].offset = (next[slot] + align - 1) & ~(align - 1);
        next[slot] = e[i].offset + (BytesOf(f) ? BytesOf(f) : 4u);
    }
}
inline bool NameIs(const char* name, std::string_view want) {
    size_t i = 0;
    for (; i < want.size() && name[i]; ++i)
        if ((name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]) != want[i]) return false;
    return i == want.size() && !name[i];
}
// False: no place that can be read.
inline bool FormOf(const InputElement* e, int n, VertexForm* out) {
    VertexForm v;
    for (int i = 0; i < n; ++i) {
        const FormatInfo f = InfoOf(e[i].format);
        if (e[i].perInstance || !f.lanes || e[i].slot >= kSlots) continue;
        const Lane l{true, static_cast<uint8_t>(e[i].slot), e[i].offset, f};
        if (NameIs(e[i].name, "POSITION") && e[i].index == 0) v.place = l;
        if (e[i].index < 2 && (NameIs(e[i].name, "BLENDINDICES") || NameIs(e[i].name, "BLENDINDEX"))) v.joints[e[i].index] = l;
        if (e[i].index < 2 && (NameIs(e[i].name, "BLENDWEIGHT") || NameIs(e[i].name, "BLENDWEIGHTS"))) v.weights[e[i].index] = l;
    }
    *out = v;
    for (const Lane& l : v.joints)
        if (l.there && !JointFormat(l.info)) return false;
    return v.place.there && v.place.info.lanes >= 3;
}

// The bytes of a mesh as they lie in its buffers.
struct MeshBytes {
    const uint8_t* vertex[kSlots] = {};
    size_t vertexBytes[kSlots] = {};
    uint32_t stride[kSlots] = {};
    const uint8_t* index = nullptr;
    size_t indexBytes = 0;  // from the draw's first index
    uint32_t indexSize = 2;
    uint32_t count = 0;     // indices of the draw
    int32_t base = 0;       // its base vertex
    bool strip = false;
};
struct MeshFacts {
    uint32_t vertices = 0, triangles = 0, least = 0, most = 0;  // `least`..`most`: the vertex numbers its indices use
    V3 low, high;                 // of the bind places
    int mostJoint = -1;
    uint32_t wholeWeights = 0;    // vertices whose weights add up to 1
    uint32_t rigid = 0;           // ... that hang on one bone
    uint32_t dropped = 0;         // triangles with a vertex outside the buffers, or of no size
};
// The mesh as the contract has it (WreckTypes.h Part): only the vertices its triangles use, numbered from 0. False: it does not make sense.
// `vertexOf`: for each of the part's vertices its number in the game's buffers (with the draw's base vertex added); may be null.
inline bool Decode(const MeshBytes& b, const VertexForm& v, Part* part, MeshFacts* facts, std::vector<uint32_t>* vertexOf = nullptr) {
    *facts = {};
    part->bind.clear(), part->joint.clear(), part->weight.clear(), part->index.clear();
    if (vertexOf) vertexOf->clear();
    if (!v.place.there || !b.index || (b.indexSize != 2 && b.indexSize != 4) || b.count < 3 || b.indexBytes < static_cast<size_t>(b.count) * b.indexSize) return false;
    // How many whole vertices every buffer that is read has.
    uint64_t have = ~0ull;
    auto need = [&](const Lane& l) {
        if (!l.there) return true;
        if (!b.vertex[l.slot] || !b.stride[l.slot]) return false;
        const uint64_t end = l.offset + BytesOf(l.info);
        have = std::min<uint64_t>(have, b.vertexBytes[l.slot] < end ? 0 : (b.vertexBytes[l.slot] - end) / b.stride[l.slot] + 1);
        return true;
    };
    bool ok = need(v.place);
    for (int i = 0; i < 2; ++i) ok = need(v.joints[i]) && need(v.weights[i]) && ok;
    if (!ok || !have) return false;

    std::vector<uint32_t> list;
    list.reserve(b.count);
    auto at = [&](uint32_t i) -> int64_t {
        uint32_t x = 0;
        std::memcpy(&x, b.index + static_cast<size_t>(i) * b.indexSize, b.indexSize);
        if (b.strip && x == (b.indexSize == 2 ? 0xFFFFu : 0xFFFFFFFFu)) return -1;  // a new strip begins
        return static_cast<int64_t>(x) + b.base;
    };
    auto triangle = [&](int64_t i, int64_t j, int64_t k) {
        if (i == j || j == k || i == k) return void(b.strip ? 0 : ++facts->dropped);
        for (const int64_t x : {i, j, k})
            if (x < 0 || static_cast<uint64_t>(x) >= have) return void(++facts->dropped);
        list.insert(list.end(), {static_cast<uint32_t>(i), static_cast<uint32_t>(j), static_cast<uint32_t>(k)});
    };
    if (b.strip) {
        int64_t p = -1, q = -1;
        bool odd = false;
        for (uint32_t i = 0; i < b.count; ++i) {
            const int64_t x = at(i);
            if (x < 0) {
                p = q = -1;
                odd = false;
                continue;
            }
            if (p >= 0) odd ? triangle(q, p, x) : triangle(p, q, x), odd = !odd;
            p = q;
            q = x;
        }
    } else {
        for (uint32_t i = 0; i + 2 < b.count; i += 3) triangle(at(i), at(i + 1), at(i + 2));
    }
    if (list.empty()) return false;
    const auto [lo, hi] = std::minmax_element(list.begin(), list.end());
    facts->least = *lo;
    facts->most = *hi;
    std::vector<uint32_t> number(static_cast<size_t>(facts->most - facts->least) + 1, ~0u);
    facts->low = {1e30f, 1e30f, 1e30f};
    facts->high = {-1e30f, -1e30f, -1e30f};
    part->index.reserve(list.size());
    for (const uint32_t x : list) {
        uint32_t& n = number[x - facts->least];
        if (n == ~0u) {
            n = static_cast<uint32_t>(part->bind.size());
            if (vertexOf) vertexOf->push_back(x);
            auto lanes = [&](const Lane& l, float out[4]) { ReadLanes(l.info, b.vertex[l.slot] + static_cast<size_t>(x) * b.stride[l.slot] + l.offset, out); };
            float f[4];
            lanes(v.place, f);
            const V3 p{f[0], f[1], f[2]};
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || VLen(p) > 1e4f) return false;
            facts->low = {std::min(facts->low.x, p.x), std::min(facts->low.y, p.y), std::min(facts->low.z, p.z)};
            facts->high = {std::max(facts->high.x, p.x), std::max(facts->high.y, p.y), std::max(facts->high.z, p.z)};
            // The four heaviest of up to eight.
            struct W {
                float w;
                int j;
            } w[8] = {};
            int count = 0;
            for (int k = 0; k < 2; ++k) {
                if (!v.joints[k].there) continue;
                float j[4], g[4] = {1, 0, 0, 0};
                ReadJoints(v.joints[k].info, b.vertex[v.joints[k].slot] + static_cast<size_t>(x) * b.stride[v.joints[k].slot] + v.joints[k].offset, j);
                if (v.weights[k].there) lanes(v.weights[k], g);
                else if (k) continue;
                if (v.weights[k].there && v.weights[k].info.lanes == 3) g[3] = 1 - g[0] - g[1] - g[2];
                for (int i = 0; i < v.joints[k].info.lanes; ++i) w[count++] = {g[i], static_cast<int>(j[i])};
            }
            float sum = 0;
            for (int i = 0; i < count; ++i) sum += w[i].w;
            if (!count) w[0] = {1, 0}, count = 1, sum = 1;
            if (std::fabs(sum - 1) < 0.02f) ++facts->wholeWeights;
            std::sort(w, w + count, [](const W& c, const W& d) { return c.w > d.w; });
            if (count < 2 || w[1].w < 0.004f) ++facts->rigid;
            std::array<uint16_t, 4> joint{};
            std::array<float, 4> weight{};
            float four = 0;
            for (int i = 0; i < 4 && i < count; ++i) four += std::max(w[i].w, 0.0f);
            for (int i = 0; i < 4 && i < count; ++i) {
                if (!(w[i].w > 0) || !(four > 0)) break;
                if (w[i].j < 0 || w[i].j > 0xFFFF) return false;
                joint[i] = static_cast<uint16_t>(w[i].j);
                weight[i] = w[i].w / four;
                facts->mostJoint = std::max(facts->mostJoint, w[i].j);
            }
            if (!(four > 0)) weight[0] = 1;
            part->bind.push_back(p);
            part->joint.push_back(joint);
            part->weight.push_back(weight);
        }
        part->index.push_back(n);
    }
    facts->vertices = static_cast<uint32_t>(part->bind.size());
    facts->triangles = static_cast<uint32_t>(part->index.size() / 3);
    return true;
}

// Where a vertex of the part is drawn.
inline V3 Skinned(const Part& p, size_t i) {
    V3 out;
    for (int k = 0; k < 4; ++k)
        if (p.weight[i][k] > 0 && p.joint[i][k] < p.palette.size()) out = VAdd(out, VMul(VApply(p.palette[p.joint[i][k]], p.bind[i]), p.weight[i][k]));
    return out;
}

}  // namespace rv::wreck::draws
