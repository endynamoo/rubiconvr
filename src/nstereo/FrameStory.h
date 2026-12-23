#pragma once

// `temporal probe` (docs/EYE-TEMPORAL.md "The one-minute look"): what one of the game's frames does, told from the notes its
// lists' mirrors take anyway (nstereo/ListNotes.h) plus, only while the probe is on, every pass's targets and every texture
// copy. From them: the last pass into the scene and the first of the HUD, the screen-sized targets with their formats and the
// states the frame leaves them in, the motion vectors, the game's TAA and which of its two history textures it wrote, the
// exposure and the tone map, and which textures take turns from frame to frame (every double-buffered memory of the last frame
// does). Pure (no Windows or D3D code): tests/frame_story_selftest.cpp.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "nstereo/ListNotes.h"

namespace rv::nstereo {

// DXGI_FORMAT numbers the story knows.
inline constexpr int kFmtRg32f = 16, kFmtRgb10a2 = 24, kFmtR11g11b10f = 26, kFmtRgba8 = 28, kFmtRgba8Srgb = 29, kFmtRg16f = 34, kFmtR8Uint = 62,
                     kFmtBgra8 = 87;

struct StoryPass {
    uint32_t list = 0;
    PassNote pass;
};
struct StoryTarget {
    uint64_t id = 0;
    uint32_t w = 0, h = 0, passes = 0;
    int format = 0, first = 0, last = 0;  // passes' places
    bool stateKnown = false;
    uint32_t begin = 0, end = 0;  // D3D12_RESOURCE_STATES before the frame's first transition and after its last
};

struct FrameStory {
    std::vector<StoryPass> passes;      // in the order submitted
    std::vector<StoryTarget> targets;   // the screen-sized ones, in the order first used
    int lastScene = -1, firstUi = -1;   // places in `passes`
    int velocity = -1, velocityPasses = 0;
    // The game's TAA, told by its stencil and vector pass [R8_UINT, RG16F] and the R11G11B10F passes after it.
    int taaPrepare = -1, taaResolve = -1, taaBack = -1;
    uint64_t history = 0;               // the texture the resolve wrote
    int exposure = -1, toneMap = -1;    // the last RG32F 1x1 pass; the first 8 or 10 bit pass of the screen's size after the scene
    uint64_t depth = 0;                 // bound by the most screen-sized passes that are not the HUD's
};

inline bool LastBefore(const std::vector<const ListNotes*>& lists, uint64_t id, uint32_t* begin, uint32_t* end) {
    bool any = false;
    for (const ListNotes* n : lists)
        for (const Transition& t : n->transitions) {
            if (t.resource != id || (t.subresource != 0 && t.subresource != 0xFFFFFFFFu)) continue;
            if (!any) *begin = t.before;
            *end = t.after;
            any = true;
        }
    return any;
}

inline FrameStory TellFrame(const std::vector<const ListNotes*>& lists, uint32_t screenW, uint32_t screenH) {
    FrameStory s;
    for (size_t l = 0; l < lists.size(); ++l)
        for (const PassNote& p : lists[l]->passes) s.passes.push_back({static_cast<uint32_t>(l), p});
    std::unordered_map<uint64_t, int> depths;
    const auto screen = [&](const PassNote& p) { return p.w == screenW && p.h == screenH; };
    const auto eightBit = [](int f) { return f == kFmtRgba8 || f == kFmtRgba8Srgb || f == kFmtBgra8 || f == kFmtRgb10a2; };
    for (int i = 0; i < static_cast<int>(s.passes.size()); ++i) {
        const PassNote& p = s.passes[i].pass;
        if (p.ui) {
            if (s.firstUi < 0) s.firstUi = i;
            continue;
        }
        if (p.count && p.format[0] == kFmtRg32f && p.w == 1 && p.h == 1) s.exposure = i;
        if (!screen(p)) continue;
        if (p.count) s.lastScene = i;
        if (p.depth && ++depths[p.depth] > (s.depth ? depths[s.depth] : 0)) s.depth = p.depth;
        for (int k = 0; k < p.count; ++k) {
            StoryTarget* t = nullptr;
            for (StoryTarget& x : s.targets)
                if (x.id == p.colour[k]) t = &x;
            if (!t) {
                s.targets.push_back({p.colour[k], p.w, p.h, 0, p.format[k], i, i, false, 0, 0});
                t = &s.targets.back();
            }
            ++t->passes;
            t->last = i;
        }
        if (p.count == 1 && p.format[0] == kFmtRg16f) {
            if (s.velocity < 0) s.velocity = i;
            ++s.velocityPasses;
        }
        if (p.count == 2 && p.format[0] == kFmtR8Uint && p.format[1] == kFmtRg16f) s.taaPrepare = i;
        if (s.taaPrepare >= 0 && s.taaResolve >= 0 && s.taaBack < 0 && p.count == 1 && p.format[0] == kFmtR11g11b10f) s.taaBack = i;
        if (s.taaPrepare >= 0 && s.taaResolve < 0 && i > s.taaPrepare && p.count == 1 && p.format[0] == kFmtR11g11b10f) {
            s.taaResolve = i;
            s.history = p.colour[0];
        }
        if (s.toneMap < 0 && p.count == 1 && eightBit(p.format[0]) && s.exposure >= 0) s.toneMap = i;
    }
    for (StoryTarget& t : s.targets) t.stateKnown = LastBefore(lists, t.id, &t.begin, &t.end);
    return s;
}

// Which textures take turns: written in every second frame, over the last `kWindow` frames. A pair of them is a memory of the
// last frame (the game's TAA, its SSAO, its fog): both eyes of a frame read the same one and write the same one.
class TurnTaking {
public:
    static constexpr int kWindow = 12;
    enum Kind : uint8_t { kTarget = 1, kUav = 2 };
    struct Texture {
        uint64_t id = 0;
        uint32_t mask = 0;  // bit 0: this frame
        uint8_t kinds = 0;
    };

    void Frame(const std::vector<const ListNotes*>& lists) {
        for (auto& [id, t] : seen_) t.mask <<= 1;
        for (const ListNotes* n : lists) {
            for (const PassNote& p : n->passes)
                for (int k = 0; k < p.count; ++k) Mark(p.colour[k], kTarget);
            for (const Transition& t : n->transitions)
                if (t.after == 0x8) Mark(t.resource, kUav);  // UNORDERED_ACCESS
        }
        for (auto it = seen_.begin(); it != seen_.end();) it = (it->second.mask & 0xFFFF) ? std::next(it) : seen_.erase(it);
        ++frames_;
    }
    // In this frame's order of address; `now`: written in this frame.
    std::vector<Texture> Turns() const {
        std::vector<Texture> out;
        if (frames_ < kWindow) return out;
        constexpr uint32_t all = (1u << kWindow) - 1, odd = 0x55555555u & all, even = 0xAAAAAAAAu & all;
        for (const auto& [id, t] : seen_)
            if ((t.mask & all) == odd || (t.mask & all) == even) out.push_back(t);
        std::sort(out.begin(), out.end(), [](const Texture& a, const Texture& b) { return a.id < b.id; });
        return out;
    }
    void Clear() {
        seen_.clear();
        frames_ = 0;
    }

private:
    void Mark(uint64_t id, uint8_t kind) {
        if (!id || (seen_.size() >= 4096 && !seen_.count(id))) return;
        Texture& t = seen_[id];
        t.id = id;
        t.mask |= 1;
        t.kinds |= kind;
    }
    std::unordered_map<uint64_t, Texture> seen_;
    int frames_ = 0;
};

inline std::string FormatName(int f) {
    switch (f) {
        case 2: return "RGBA32F";
        case 10: return "RGBA16F";
        case kFmtRg32f: return "RG32F";
        case 20: return "D32S8";
        case kFmtRgb10a2: return "RGB10A2";
        case kFmtR11g11b10f: return "R11G11B10F";
        case kFmtRgba8: return "RGBA8";
        case kFmtRgba8Srgb: return "RGBA8s";
        case kFmtRg16f: return "RG16F";
        case 40: return "D32";
        case 41: return "R32F";
        case 49: return "RG8";
        case 54: return "R16F";
        case 56: return "R16";
        case 61: return "R8";
        case kFmtR8Uint: return "R8UI";
        case kFmtBgra8: return "BGRA8";
    }
    return "format " + std::to_string(f);
}

// A state's bits in words, the ones a texture is left in.
inline std::string StateName(uint32_t s) {
    if (!s) return "COMMON";
    static constexpr struct {
        uint32_t bit;
        const char* name;
    } kBits[] = {{0x4, "RENDER_TARGET"}, {0x8, "UAV"}, {0x10, "DEPTH_WRITE"}, {0x20, "DEPTH_READ"}, {0x40, "NON_PIXEL"}, {0x80, "PIXEL"},
                 {0x400, "COPY_DEST"}, {0x800, "COPY_SOURCE"}};
    std::string out;
    uint32_t left = s;
    for (const auto& b : kBits) {
        if (!(s & b.bit)) continue;
        out += (out.empty() ? "" : "+") + std::string(b.name);
        left &= ~b.bit;
    }
    if (left) {
        char t[16];
        std::snprintf(t, sizeof(t), "%s0x%X", out.empty() ? "" : "+", left);
        out += t;
    }
    return out;
}

}  // namespace rv::nstereo
