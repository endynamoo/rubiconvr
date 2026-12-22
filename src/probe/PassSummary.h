#pragma once

// M2 step P1: one command list's work, cut into "passes" (a pass starts at each OMSetRenderTargets,
// or at a debug event once the pass has work), and summarised as one log line each; and the choice
// of the main scene pass (the largest render target drawn with a depth buffer). Filled by the D3D12
// command-list hooks (render/NsProbe.cpp) during a burst; pure (no Windows or game code):
// ns_pass_selftest.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rv::nsprobe {

// A render or depth target, from the view's creation (format and the mip's size).
struct Target {
    bool known = false;  // the descriptor was seen at its creation
    int format = 0;      // DXGI_FORMAT
    uint32_t width = 0, height = 0;
    uint64_t id = 0;     // the resource's address, to tell targets apart
};

struct Clear {
    bool depth = false;  // a depth-stencil clear (else a render target)
    Target target;
    float color[4]{};    // render target
    float depthValue = 0;
    uint8_t stencil = 0;
    uint32_t flags = 0;  // D3D12_CLEAR_FLAGS
};

struct CbvBind {
    uint32_t root = 0;
    uint64_t va = 0;
    bool compute = false;
};

struct Pass {
    static constexpr int kMaxRt = 8;
    static constexpr int kMaxClears = 4;
    static constexpr int kMaxCbvs = 24;

    Target rt[kMaxRt];
    int rtCount = 0;
    Target ds;
    bool hasDs = false;
    bool hasViewport = false;
    float vp[6]{};             // the first viewport: x, y, width, height, min depth, max depth
    uint32_t viewportSets = 0;
    uint32_t draws = 0;        // DrawInstanced
    uint32_t indexedDraws = 0; // DrawIndexedInstanced
    uint64_t instances = 0;
    uint32_t dispatches = 0;
    uint32_t indirect = 0;     // ExecuteIndirect
    uint32_t barriers = 0;
    uint32_t tables = 0;       // SetGraphicsRootDescriptorTable
    uint32_t rootConstants = 0;// SetGraphicsRoot32BitConstants
    Clear clears[kMaxClears];
    int clearCount = 0;        // kept; more are counted
    uint32_t clearsTotal = 0;
    CbvBind cbvs[kMaxCbvs];
    int cbvCount = 0;          // distinct (root, VA) kept; more are counted
    uint32_t cbvTotal = 0;
    char marker[48]{};         // the debug event that opened it, if any

    uint32_t AllDraws() const { return draws + indexedDraws + indirect; }
    bool HasWork() const { return AllDraws() || dispatches || clearsTotal; }

    void AddCbv(uint32_t root, uint64_t va, bool compute) {
        ++cbvTotal;
        for (int i = 0; i < cbvCount; ++i)
            if (cbvs[i].root == root && cbvs[i].va == va && cbvs[i].compute == compute) return;
        if (cbvCount < kMaxCbvs) cbvs[cbvCount++] = {root, va, compute};
    }
    void AddClear(const Clear& c) {
        ++clearsTotal;
        if (clearCount < kMaxClears) clears[clearCount++] = c;
    }
};

// A short name for the formats a renderer uses; "fmt<N>" otherwise.
inline std::string FormatName(int f) {
    switch (f) {
        case 0: return "UNKNOWN";
        case 2: return "RGBA32F";
        case 9: return "RGBA16_TYPELESS";
        case 10: return "RGBA16F";
        case 11: return "RGBA16_UNORM";
        case 16: return "RG32F";
        case 19: return "R32G8X24_TYPELESS";
        case 20: return "D32S8";
        case 23: return "RGB10A2_TYPELESS";
        case 24: return "RGB10A2";
        case 26: return "R11G11B10F";
        case 27: return "RGBA8_TYPELESS";
        case 28: return "RGBA8";
        case 29: return "RGBA8_SRGB";
        case 34: return "RG16F";
        case 35: return "RG16_UNORM";
        case 39: return "R32_TYPELESS";
        case 40: return "D32";
        case 41: return "R32F";
        case 42: return "R32_UINT";
        case 44: return "R24G8_TYPELESS";
        case 45: return "D24S8";
        case 49: return "RG8";
        case 54: return "R16F";
        case 55: return "D16";
        case 56: return "R16_UNORM";
        case 57: return "R16_UINT";
        case 61: return "R8";
        case 62: return "R8_UINT";
        case 87: return "BGRA8";
        case 91: return "BGRA8_SRGB";
        default: break;
    }
    return "fmt" + std::to_string(f);
}

inline std::string TargetText(const Target& t) {
    if (!t.known) return "?";
    char text[64];
    std::snprintf(text, sizeof(text), "%s %ux%u", FormatName(t.format).c_str(), t.width, t.height);
    return text;
}

// One line: "rt=[RGBA16F 1280x720, R11G11B10F 1280x720] ds=D32S8 1280x720 vp=0,0 1280x720 z0..1
// draws=12+340i inst=420 disp=0 ind=0 bar=4 cbv=7/52 clr=[rt0 0,0,0,0; ds d=0 s=0] ev=\"...\"".
inline std::string PassLine(const Pass& p) {
    std::string s = "rt=[";
    for (int i = 0; i < p.rtCount; ++i) {
        if (i) s += ", ";
        s += TargetText(p.rt[i]);
    }
    s += "]";
    s += " ds=" + (p.hasDs ? TargetText(p.ds) : std::string("-"));
    char text[256];
    if (p.hasViewport) {
        std::snprintf(text, sizeof(text), " vp=%.0f,%.0f %.0fx%.0f z%.2g..%.2g%s", p.vp[0], p.vp[1], p.vp[2], p.vp[3],
                      p.vp[4], p.vp[5], p.viewportSets > 1 ? "+" : "");
        s += text;
    }
    std::snprintf(text, sizeof(text), " draws=%u+%ui inst=%llu disp=%u ind=%u bar=%u tab=%u r32=%u cbv=%d/%u", p.draws,
                  p.indexedDraws, static_cast<unsigned long long>(p.instances), p.dispatches, p.indirect, p.barriers,
                  p.tables, p.rootConstants, p.cbvCount, p.cbvTotal);
    s += text;
    if (p.clearsTotal) {
        s += " clr=[";
        for (int i = 0; i < p.clearCount; ++i) {
            const Clear& c = p.clears[i];
            if (i) s += "; ";
            if (c.depth) {
                std::snprintf(text, sizeof(text), "ds %s d=%g s=%u f=%u", TargetText(c.target).c_str(), c.depthValue,
                              c.stencil, c.flags);
            } else {
                std::snprintf(text, sizeof(text), "rt %s %g,%g,%g,%g", TargetText(c.target).c_str(), c.color[0],
                              c.color[1], c.color[2], c.color[3]);
            }
            s += text;
        }
        if (p.clearsTotal > static_cast<uint32_t>(p.clearCount)) s += "; ...";
        s += "]";
    }
    if (p.marker[0]) {
        s += " ev=\"";
        s += p.marker;
        s += "\"";
    }
    return s;
}

// A main-scene candidate: at least one render target, a depth target, and draws.
inline bool SceneCandidate(const Pass& p) { return p.rtCount >= 1 && p.hasDs && p.rt[0].known && p.AllDraws() > 0; }

// The main scene pass: the candidate with the largest first render target, then the most draws.
// -1 when none.
inline int PickMainPass(const std::vector<const Pass*>& passes) {
    int best = -1;
    uint64_t bestArea = 0;
    uint32_t bestDraws = 0;
    for (size_t i = 0; i < passes.size(); ++i) {
        const Pass* p = passes[i];
        if (!p || !SceneCandidate(*p)) continue;
        const uint64_t area = static_cast<uint64_t>(p->rt[0].width) * p->rt[0].height;
        const uint32_t draws = p->AllDraws();
        if (best < 0 || area > bestArea || (area == bestArea && draws > bestDraws)) {
            best = static_cast<int>(i);
            bestArea = area;
            bestDraws = draws;
        }
    }
    return best;
}

// Whether `p` draws to the same scene as `main` (same first target's size and the same depth
// target): the G-buffer is often several passes.
inline bool SameScene(const Pass& main, const Pass& p) {
    return SceneCandidate(p) && p.rt[0].width == main.rt[0].width && p.rt[0].height == main.rt[0].height &&
           p.ds.id == main.ds.id && p.ds.width == main.ds.width && p.ds.height == main.ds.height;
}

}  // namespace rv::nsprobe
