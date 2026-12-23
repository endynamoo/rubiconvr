// `temporal probe` (render/FrameProbe.h). Written new for Rubicon Eyes.
#include "render/FrameProbe.h"

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>

#include "common/Log.h"
#include "nstereo/FrameStory.h"
#include "render/NsProbe.h"
#include "xr/EyeInputsLive.h"

namespace rv::frameprobe {
namespace {

using nstereo::FrameStory;
using nstereo::PassNote;

constexpr uint64_t kWholeMs = 15000;  // the whole list of passes, so often
constexpr size_t kMostLines = 90;

// The Present thread's.
nstereo::TurnTaking g_turns;
uint64_t g_saidAt = 0, g_wholeAt = 0;
std::set<std::pair<int, int>> g_offsets;  // the jitters seen this second, in hundredths of a pixel
float g_offMost = 0;
uint64_t g_frames = 0, g_taaFrames = 0, g_sameHistory = 0;
uint64_t g_lastHistory = 0;

std::string PassText(const PassNote& p) {
    std::string s;
    char t[96];
    for (int k = 0; k < p.count; ++k) s += (k ? ", " : "") + nstereo::FormatName(p.format[k]);
    if (!p.count) s = "depth alone";
    snprintf(t, sizeof(t), " %ux%u%s%s", p.w, p.h, p.depth ? " with depth" : "", p.ui ? " (the HUD)" : "");
    return s + t;
}
bool Same(const PassNote& a, const PassNote& b) {
    if (a.count != b.count || a.depth != b.depth || a.ui != b.ui || a.w != b.w || a.h != b.h) return false;
    for (int k = 0; k < a.count; ++k)
        if (a.colour[k] != b.colour[k]) return false;
    return true;
}

// A texture this frame's own lists moved between states: it is alive until the GPU has run them.
std::string Describe(uint64_t id) {
    const D3D12_RESOURCE_DESC d = reinterpret_cast<ID3D12Resource*>(id)->GetDesc();
    char t[96];
    if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) snprintf(t, sizeof(t), "a buffer of %llu bytes", static_cast<unsigned long long>(d.Width));
    else snprintf(t, sizeof(t), "%s %llux%u%s", nstereo::FormatName(static_cast<int>(d.Format)).c_str(), static_cast<unsigned long long>(d.Width), d.Height,
                  d.DepthOrArraySize > 1 ? (" x" + std::to_string(d.DepthOrArraySize)).c_str() : "");
    return t;
}

void SayWhole(const FrameStory& s) {
    Log("upscale: temporal probe: the frame's passes, in order (place: list: targets; the same ones in a row counted):");
    size_t lines = 0;
    for (size_t i = 0; i < s.passes.size() && lines < kMostLines;) {
        size_t j = i + 1;
        while (j < s.passes.size() && Same(s.passes[i].pass, s.passes[j].pass)) ++j;
        const PassNote& p = s.passes[i].pass;
        // Shadow maps and small pictures say nothing here, but the exposure's chain ends in one pixel.
        if (p.w >= 1024 || p.format[0] == nstereo::kFmtRg32f || p.ui) {
            Log("upscale: temporal probe:   %3zu: list %u: %s [%llX]%s", i, s.passes[i].list, PassText(p).c_str(),
                static_cast<unsigned long long>(p.count ? p.colour[0] : p.depth), j - i > 1 ? (" x" + std::to_string(j - i)).c_str() : "");
            ++lines;
        }
        i = j;
    }
}

}  // namespace

void SetOn(bool on) {
    if (nstereo::g_storyOn.exchange(on) == on) return;
    Log("upscale: temporal probe %s", on ? "on: what a frame does, once a second (read-only)" : "off");
}
bool On() { return nstereo::g_storyOn.load(std::memory_order_relaxed); }

void OnTargets(nstereo::ListNotes* notes, unsigned count, const uint64_t* targets, bool range, uint64_t depth, bool ui) {
    if (!On() || notes->passes.size() >= nstereo::kMostPasses) return;
    PassNote p;
    p.ui = ui;
    nsprobe::TargetLook look;
    // With one range the others' descriptors follow the first; only the first is looked up then.
    for (unsigned i = 0; targets && i < count && i < (range ? 1u : 8u) && p.count < PassNote::kMost; ++i) {
        if (!nsprobe::LookAtTarget(targets[i], &look)) continue;
        if (!p.count) {
            p.w = look.width;
            p.h = look.height;
        }
        p.colour[p.count] = look.id;
        p.format[p.count] = look.format;
        ++p.count;
    }
    if (depth && nsprobe::LookAtTarget(depth, &look)) {
        p.depth = look.id;
        if (!p.count) {
            p.w = look.width;
            p.h = look.height;
        }
    }
    if (p.count || p.depth) notes->passes.push_back(p);
}

void OnFrame(const std::vector<const nstereo::ListNotes*>& lists, const std::vector<const nstereo::ListNotes*>& replayed, uint32_t screenW,
             uint32_t screenH, uint64_t frame, bool uiSplit) {
    if (!On()) return;
    g_turns.Frame(lists);
    ++g_frames;
    const FrameStory s = nstereo::TellFrame(lists, screenW, screenH);
    if (s.history) {
        ++g_taaFrames;
        if (s.history == g_lastHistory) ++g_sameHistory;
        g_lastHistory = s.history;
    }
    eyeinputs::Drawn drawn;
    if (frame > 4 && eyeinputs::Live().Find(frame - 4, &drawn)) {  // the worker is done with that one
        g_offsets.insert({static_cast<int>(std::lround(drawn.jitter.x * 100)), static_cast<int>(std::lround(drawn.jitter.y * 100))});
        g_offMost = std::max(g_offMost, std::max(std::fabs(drawn.jitter.x), std::fabs(drawn.jitter.y)));
    }
    const uint64_t now = GetTickCount64();
    if (now - g_saidAt < 1000) return;
    g_saidAt = now;
    const auto at = [&](int i) {
        if (i < 0) return std::string("none");
        return std::to_string(i) + " (list " + std::to_string(s.passes[static_cast<size_t>(i)].list) + ", " + PassText(s.passes[static_cast<size_t>(i)].pass) + ")";
    };
    Log("upscale: temporal probe: frame %llu: %zu lists (%zu replayed), %zu passes; last into the scene %s; first of the HUD %s%s", static_cast<unsigned long long>(frame),
        lists.size(), replayed.size(), s.passes.size(), at(s.lastScene).c_str(), at(s.firstUi).c_str(),
        uiSplit ? "" : " (the VR UI's split is off: the HUD is drawn into the scene's image)");
    uint32_t begin = 0, left = 0, right = 0;
    if (s.depth && nstereo::LastBefore(lists, s.depth, &begin, &left)) {
        right = left;
        uint32_t unused = 0;
        nstereo::LastBefore(replayed, s.depth, &unused, &right);
        Log("upscale: temporal probe: the scene's depth %llX: %s; the frame begins with it in %s, leaves it in %s, the right eye's lists in %s", static_cast<unsigned long long>(s.depth),
            Describe(s.depth).c_str(), nstereo::StateName(begin).c_str(), nstereo::StateName(left).c_str(), nstereo::StateName(right).c_str());
    } else {
        Log("upscale: temporal probe: the scene's depth %llX: no transition of it in the frame: its state is NOT KNOWN, so it is never copied",
            static_cast<unsigned long long>(s.depth));
    }
    for (const nstereo::StoryTarget& t : s.targets)
        Log("upscale: temporal probe: target %llX %s: %u passes, %d to %d; %s", static_cast<unsigned long long>(t.id), nstereo::FormatName(t.format).c_str(), t.passes, t.first,
            t.last, t.stateKnown ? ("from " + nstereo::StateName(t.begin) + " to " + nstereo::StateName(t.end)).c_str() : "no transition seen");
    Log("upscale: temporal probe: motion vectors: %s, %d passes; the exposure's one pixel: %s; the tone map: %s", at(s.velocity).c_str(), s.velocityPasses, at(s.exposure).c_str(),
        at(s.toneMap).c_str());
    Log("upscale: temporal probe: the game's TAA: prepare %s; resolve %s; back into the scene %s; wrote history %llX; in %llu of %llu frames, %llu times the same texture as the "
        "frame before (0: the two take turns; both eyes of a frame write this one)",
        at(s.taaPrepare).c_str(), at(s.taaResolve).c_str(), at(s.taaBack).c_str(), static_cast<unsigned long long>(s.history), static_cast<unsigned long long>(g_taaFrames),
        static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(g_sameHistory));
    const std::vector<nstereo::TurnTaking::Texture> turns = g_turns.Turns();
    std::string text;
    size_t named = 0;
    for (const auto& t : turns) {
        uint32_t b0 = 0, e0 = 0;
        const bool moved = nstereo::LastBefore(lists, t.id, &b0, &e0);  // in this frame's lists: alive
        if (named++ >= 24) continue;
        char head[64];
        snprintf(head, sizeof(head), "%s%llX", text.empty() ? "" : "; ", static_cast<unsigned long long>(t.id));
        text += head;
        text += (t.mask & 1) ? " (now" : " (last time";
        text += t.kinds & nstereo::TurnTaking::kUav ? ", compute" : "";
        text += moved ? ", " + Describe(t.id) + ", left in " + nstereo::StateName(e0) + ")" : ")";
    }
    Log("upscale: temporal probe: %zu textures take turns from frame to frame (memories of the last frame that both eyes share): %s", turns.size(), text.empty() ? "none" : text.c_str());
    float sx = 0, sy = 0;
    const int shift = eyeinputs::Live().ShiftSeen(&sx, &sy);
    Log("upscale: temporal probe: the projections' sub-pixel offset this second: %zu different ones, up to %.2f px; the camera's lens shift reads %.6f, %.6f (%s)", g_offsets.size(),
        static_cast<double>(g_offMost), static_cast<double>(sx), static_cast<double>(sy), shift == 1 ? "as expected" : shift == 2 ? "NOT a lens shift: no jitter through it" : "not read yet");
    if (now - g_wholeAt >= kWholeMs) {
        g_wholeAt = now;
        SayWhole(s);
    }
    g_offsets.clear();
    g_offMost = 0;
    g_frames = g_taaFrames = g_sameHistory = 0;
}

}  // namespace rv::frameprobe
