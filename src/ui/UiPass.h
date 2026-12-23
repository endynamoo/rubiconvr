#pragma once

// The VR UI (docs/VR-UI.md): which of the game's passes draw its HUD and menus, told apart from the scene by
// what the D3D12 hooks see. Pure (no Windows, D3D or OpenXR code): tests/ui_pass_selftest.cpp, on pass lines
// recorded by the native-stereo probe (D:/RubiconVR-recordings/run6/rubiconvr_ns_probe.log).
//
// What the probe shows (docs/VR-UI.md 1, 1b): ONE RGBA8 render target at the output size (2560x1440), the UI target,
// is cleared to (0, 0, 0, 1) once a frame, and then command lists recorded on the game's UI thread draw into it
// with a D32S8 depth-stencil bound (the masks of the menus' panels); then a full-screen pass with no depth reads it
// (and the scene's final image) and writes the composite, and a last one the back buffer. It is an over-the-scene
// layer whose alpha is the scene's TRANSMITTANCE (cleared to 1, every "over" draw multiplies it by 1 - a) [inferred
// from the clear]. So the split is a redirect: the UI target's binds go to a texture of ours, the game's own UI
// target stays cleared, and its composite gives the scene alone (the eye images are UI-free).
//
// Rules (and why):
// - A UI clear: a full clear (no rects) of an RGBA8-family target at the output size to exactly (0, 0, 0, 1). It
//   only makes a target a CANDIDATE: the G-buffer's second target gets the same clear every frame, and so does the
//   scene's final image at the title (runs 53 to 55: that one was taken for the UI's and the picture froze). Which
//   candidate is the UI target is ui/UiJudge.h's, by evidence over many frames.
// - From a recorded frame with no ids (the probe log): after the frame's last UI clear, every pass with one
//   render target of the cleared target's format and size, a depth-stencil bound and draws, up to the first
//   pass that writes that size with no depth after them (the composite).

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "probe/PassSummary.h"
#include "ui/ReticleSplit.h"

namespace rv::ui {

// Next to the game's exe: the VR UI's switch (docs/VR-UI.md 4). Without it nothing is hooked.
inline constexpr const wchar_t* kVrUiFile = L"rubiconvr_vr_ui.txt";

// ---- The switch's words ---------------------------------------------------------------------------------------

enum class Mode { Off, Watch, On };

// The UI target's alpha: what the game's clear (0, 0, 0, 1) says it is (transmittance: 1 = the scene shows),
// or coverage (1 = the UI hides the scene), if the live test says the guess is wrong.
enum class AlphaMode { Transmittance, Coverage };

struct Config {
    Mode mode = Mode::Off;
    AlphaMode alpha = AlphaMode::Transmittance;
    float widthDeg = 0.0f;   // 0: the default (UiMath.h HudSettings)
    float distanceM = 0.0f;  // 0: the default
    // The curved HUD (ui/HudCurve.h, docs/VR-UI.md 3b). 0 / unset: the default.
    bool curve = true;       // `curve on` (the default) / `curve off` or `flat`: the flat quad
    float radiusM = 0.0f;    // `radius <m>`, 0.5 to 10
    float angleDeg = 0.0f;   // `angle <deg>`, 20 to 180: the cylinder's central angle (0: sized by HudCurve.h)
    float scale = 0.0f;      // `scale <x>`, 0.5 to 2: the whole HUD's size, curved or flat
    bool tiltSet = false;    // `tilt <deg>`, -30 to 30 (down is positive): asked
    float tiltDeg = 0.0f;
    ReticleConfig reticle;   // `reticle head|panel` and `reticle_...` (ui/ReticleSplit.h, docs/VR-UI.md 3c)
    bool dump = false;       // `dump`: each save of the file with this word writes the HUD and the back buffer to PNG
};

// The file's words, any case, any order: `watch` (find and log the UI passes, change nothing: the default for
// an empty file), `on` (split: the HUD on its own quad), `off`; `coverage` / `transmittance`; `size <deg>`,
// `distance <m>` (the flat quad); `curve on|off` (or `flat`), `radius <m>`, `angle <deg>`, `scale <x>`,
// `tilt <deg>` (the curved HUD, ui/HudCurve.h); `reticle head|panel`, `reticle_scale <x>`, `reticle_distance <m>`,
// `reticle_region <l> <t> <r> <b>`, `reticle_messages <l> <t> <r> <b>` or `off`, `reticle_hints` the same (fractions of the image), `reticle_follow
// on|off` (the reticle's own layer, ui/ReticleSplit.h); `dump` (docs/VR-UI.md 4). Unknown words and values out of range are
// ignored. The `on` / `off` after `curve` and the `reticle` words belong to them (they never switch the split).
namespace detail {
// Four fractions, left top right bottom, from words[at]. False (and `out` as it was): not a rectangle.
inline bool ParseRect(const std::vector<std::string>& words, size_t at, Rect* out) {
    float v[4];
    for (size_t k = 0; k < 4; ++k) {
        if (at + k >= words.size()) return false;
        char* end = nullptr;
        v[k] = std::strtof(words[at + k].c_str(), &end);
        if (end == words[at + k].c_str() || *end || !(v[k] >= 0.0f && v[k] <= 1.0f)) return false;
    }
    if (v[0] >= v[2] || v[1] >= v[3]) return false;
    *out = {v[0], v[1], v[2], v[3]};
    return true;
}
}  // namespace detail

inline Config ParseConfig(const std::string& text, bool fileThere) {
    Config c;
    if (!fileThere) return c;
    c.mode = Mode::Watch;
    std::vector<std::string> words;
    std::string w;
    for (char ch : text) {
        const bool sep = ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == ',' || ch == ';' || ch == '=';
        if (sep) {
            if (!w.empty()) words.push_back(w);
            w.clear();
        } else {
            w += (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
    }
    if (!w.empty()) words.push_back(w);
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string& x = words[i];
        const char* next = i + 1 < words.size() ? words[i + 1].c_str() : nullptr;
        if (x == "watch") c.mode = Mode::Watch;
        else if (x == "on" || x == "split") c.mode = Mode::On;
        else if (x == "off") c.mode = Mode::Off;
        else if (x == "coverage") c.alpha = AlphaMode::Coverage;
        else if (x == "transmittance") c.alpha = AlphaMode::Transmittance;
        else if (x == "dump") c.dump = true;
        else if (x == "size" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 20.0f && v <= 90.0f) c.widthDeg = v;
            ++i;
        } else if (x == "distance" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 0.5f && v <= 5.0f) c.distanceM = v;
            ++i;
        } else if (x == "curve" || x == "curved") {
            c.curve = true;
            if (next && (std::strcmp(next, "on") == 0 || std::strcmp(next, "off") == 0)) {
                c.curve = std::strcmp(next, "on") == 0;
                ++i;
            }
        } else if (x == "flat") {
            c.curve = false;
        } else if (x == "radius" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 0.5f && v <= 10.0f) c.radiusM = v;
            ++i;
        } else if (x == "angle" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 20.0f && v <= 180.0f) c.angleDeg = v;
            ++i;
        } else if (x == "scale" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 0.5f && v <= 2.0f) c.scale = v;
            ++i;
        } else if (x == "tilt" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= -30.0f && v <= 30.0f && (v != 0.0f || next[0] == '0' || next[0] == '-' || next[0] == '+')) {
                c.tiltDeg = v;
                c.tiltSet = true;
            }
            ++i;
        } else if (x == "reticle" && next) {
            if (std::strcmp(next, "head") == 0 || std::strcmp(next, "panel") == 0) {
                c.reticle.head = std::strcmp(next, "head") == 0;
                ++i;
            }
        } else if (x == "reticle_scale" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 0.2f && v <= 2.0f) c.reticle.scale = v;
            ++i;
        } else if (x == "reticle_distance" && next) {
            const float v = static_cast<float>(std::atof(next));
            if (v >= 1.0f && v <= 1000.0f) c.reticle.distanceM = v;
            ++i;
        } else if (x == "reticle_region") {
            if (detail::ParseRect(words, i + 1, &c.reticle.region)) i += 4;
        } else if (x == "reticle_messages") {
            if (next && std::strcmp(next, "off") == 0) {
                c.reticle.messages = Rect{};
                ++i;
            } else if (detail::ParseRect(words, i + 1, &c.reticle.messages)) {
                i += 4;
            }
        } else if (x == "reticle_hints") {
            if (next && std::strcmp(next, "off") == 0) {
                c.reticle.hints = Rect{};
                ++i;
            } else if (detail::ParseRect(words, i + 1, &c.reticle.hints)) {
                i += 4;
            }
        } else if (x == "reticle_follow" && next && (std::strcmp(next, "on") == 0 || std::strcmp(next, "off") == 0)) {
            c.reticle.follow = std::strcmp(next, "on") == 0;
            ++i;
        }
    }
    return c;
}

inline const char* ModeName(Mode m) {
    switch (m) {
        case Mode::Off: return "off";
        case Mode::Watch: return "watch";
        case Mode::On: return "on";
    }
    return "?";
}

// ---- Who calls the split, and when (docs/VR-UI.md 5) ----------------------------------------------------------

// The split's entry points (ui/UiSplit.h) must run in the OUTERMOST detours of List::OMSetRenderTargets and
// List::ClearRenderTargetView, so every other hook (the probe's records, native stereo's list mirror) sees the
// targets the split chose. Who calls them:
// - native stereo (rubiconvr_native.txt arms the probe, and the list mirror is hooked over the probe's list
//   hooks): the MIRROR's detours (render/ListMirror.h SetTargetHooks) decide each bind BEFORE the mirror records
//   it, so the right eye's replay draws the HUD into our texture as the game's list did, never into the game's UI
//   target (both eyes' images are UI-free); the descriptors come from the probe's CreateRenderTargetView detour;
// - the probe alone (rubiconvr_ns_probe.txt): ui/UiHooks' own list hooks, installed after the probe's (so they
//   are the outermost); the descriptors from the probe's detour;
// - neither: ui/UiHooks hooks all of them.
struct HookPlan {
    bool viaMirror = false;  // the list mirror's detours call the split (listmirror::SetTargetHooks)
    bool ownLists = false;   // ui/UiHooks hooks OMSetRenderTargets and ClearRenderTargetView itself
    bool ownDevice = false;  // ui/UiHooks hooks Device::CreateRenderTargetView itself (else the probe's detour does)
};

inline HookPlan PlanHooks(bool probeOn, bool nativeArmed) {
    HookPlan p;
    p.viaMirror = nativeArmed && probeOn;  // the mirror is hooked from the probe's device hooks only
    p.ownLists = !p.viaMirror;
    p.ownDevice = !probeOn;
    return p;
}

// Whether the UI comes off the game's image this headset frame (xr/XrUi.h Frame's `split`). With the stereo
// layer set up (native stereo, alternate-eye rendering or the test pattern: xrstereo::Active), only while that
// layer shows its eye images (xrstereo::Live): menus, the garage and loads (no eye pairs: the flat theater
// screen shows) keep the HUD baked into the game's image (DESIGN.md 2). Without it (M1's screen alone), always:
// the test of the layer (the screen without its HUD, the HUD on its own quad in front of it). Taken from whether
// the layer is live, not from whether this headset frame renders, so a frame the runtime skips never stops it.
inline bool SplitWanted(bool stereoLayerSetUp, bool stereoLayerLive) {
    return !stereoLayerSetUp || stereoLayerLive;
}

// ---- The classifier -----------------------------------------------------------------------------------------

// The 8-bit RGBA formats a UI target can be (DXGI: R8G8B8A8 typeless/unorm/srgb, B8G8R8A8 unorm/typeless/srgb).
inline bool IsRgba8Family(int format) {
    return format == 27 || format == 28 || format == 29 || format == 87 || format == 90 || format == 91;
}

// A UI clear (above): the target is a candidate, no more. `rects`: the clear's rectangle count (0: the whole target).
inline bool IsUiClear(const nsprobe::Target& t, const float color[4], uint32_t rects, uint32_t outW, uint32_t outH) {
    if (!t.known || rects != 0 || !outW || !outH) return false;
    if (!IsRgba8Family(t.format) || t.width != outW || t.height != outH) return false;
    return color[0] == 0.0f && color[1] == 0.0f && color[2] == 0.0f && color[3] == 1.0f;
}

// The shape of a UI pass without ids: one target of the UI target's format and size, a depth-stencil, draws.
inline bool LooksLikeUiPass(const nsprobe::Pass& p, int format, uint32_t w, uint32_t h) {
    return p.rtCount == 1 && p.rt[0].known && p.rt[0].format == format && p.rt[0].width == w &&
           p.rt[0].height == h && p.hasDs && p.AllDraws() > 0;
}

// The frame's split from passes in queue order with no ids (the probe log): the UI passes' indices. `clearAt`
// (optional) gets the UI clear's pass, `compositeAt` the composite's (-1: none).
inline std::vector<int> SplitFrame(const std::vector<nsprobe::Pass>& passes, uint32_t outW, uint32_t outH,
                                   int* clearAt = nullptr, int* compositeAt = nullptr) {
    std::vector<int> ui;
    int clear = -1;
    int format = 0;
    for (size_t i = 0; i < passes.size(); ++i) {
        const nsprobe::Pass& p = passes[i];
        for (int c = 0; c < p.clearCount; ++c) {
            if (!p.clears[c].depth && IsUiClear(p.clears[c].target, p.clears[c].color, 0, outW, outH)) {
                clear = static_cast<int>(i);
                format = p.clears[c].target.format;
            }
        }
    }
    int composite = -1;
    if (clear >= 0) {
        for (size_t i = static_cast<size_t>(clear); i < passes.size(); ++i) {
            const nsprobe::Pass& p = passes[i];
            if (LooksLikeUiPass(p, format, outW, outH)) {
                ui.push_back(static_cast<int>(i));
            } else if (!ui.empty() && !p.hasDs && p.rtCount >= 1 && p.rt[0].width == outW && p.rt[0].height == outH &&
                       p.AllDraws() > 0) {
                composite = static_cast<int>(i);
                break;
            }
        }
    }
    if (clearAt) *clearAt = clear;
    if (compositeAt) *compositeAt = composite;
    return ui;
}

// ---- Reading the probe's pass lines back (render/NsProbe.cpp writes them with nsprobe::PassLine) ------------

inline int FormatFromName(const std::string& name) {
    for (int f = 0; f < 200; ++f) {
        if (nsprobe::FormatName(f) == name) return f;
    }
    return -1;
}

// "RGBA8 2560x1440" (or "?").
inline bool ParseTarget(const std::string& text, nsprobe::Target* out) {
    *out = nsprobe::Target{};
    const size_t space = text.find(' ');
    if (space == std::string::npos) return text == "?";
    const int f = FormatFromName(text.substr(0, space));
    unsigned w = 0, h = 0;
    if (f < 0 || sscanf_s(text.c_str() + space + 1, "%ux%u", &w, &h) != 2) return false;
    out->known = true;
    out->format = f;
    out->width = w;
    out->height = h;
    return true;
}

// The text between `open` (e.g. "rt=[") and the next ']'; empty when absent.
inline std::string Bracketed(const std::string& line, const char* open) {
    const size_t a = line.find(open);
    if (a == std::string::npos) return {};
    const size_t from = a + std::strlen(open);
    const size_t b = line.find(']', from);
    return b == std::string::npos ? std::string() : line.substr(from, b - from);
}

inline std::vector<std::string> SplitOn(const std::string& s, const char* sep) {
    std::vector<std::string> out;
    size_t at = 0;
    const size_t n = std::strlen(sep);
    while (at <= s.size()) {
        const size_t b = s.find(sep, at);
        out.push_back(s.substr(at, b == std::string::npos ? std::string::npos : b - at));
        if (b == std::string::npos) break;
        at = b + n;
    }
    return out;
}

// One probe pass line ("p0* rt=[RGBA8 2560x1440] ds=D32S8 2560x1440 vp=... draws=3+37i ... clr=[...]") into a
// Pass (no ids: the log has none). False when it is not a pass line.
inline bool ParsePassLine(const std::string& line, nsprobe::Pass* out) {
    *out = nsprobe::Pass{};
    if (line.find("rt=[") == std::string::npos || line.find(" ds=") == std::string::npos) return false;
    const std::string rts = Bracketed(line, "rt=[");
    if (!rts.empty()) {
        for (const std::string& t : SplitOn(rts, ", ")) {
            if (out->rtCount >= nsprobe::Pass::kMaxRt) break;
            if (!ParseTarget(t, &out->rt[out->rtCount])) return false;
            ++out->rtCount;
        }
    }
    const size_t ds = line.find(" ds=");
    if (line.compare(ds + 4, 1, "?") == 0) {
        out->hasDs = true;  // a depth target the probe did not see made
    } else if (line.compare(ds + 4, 1, "-") != 0) {
        const size_t end = line.find(' ', line.find(' ', ds + 4) + 1);
        if (!ParseTarget(line.substr(ds + 4, end - (ds + 4)), &out->ds)) return false;
        out->hasDs = true;
    }
    const size_t vp = line.find(" vp=");
    if (vp != std::string::npos) {
        float x = 0, y = 0, w = 0, h = 0;
        if (sscanf_s(line.c_str() + vp + 4, "%f,%f %fx%f", &x, &y, &w, &h) == 4) {
            out->hasViewport = true;
            out->vp[0] = x, out->vp[1] = y, out->vp[2] = w, out->vp[3] = h, out->vp[5] = 1.0f;
        }
    }
    const size_t draws = line.find(" draws=");
    if (draws != std::string::npos) {
        unsigned d = 0, di = 0;
        if (sscanf_s(line.c_str() + draws + 7, "%u+%ui", &d, &di) == 2) out->draws = d, out->indexedDraws = di;
    }
    const size_t disp = line.find(" disp=");
    if (disp != std::string::npos) out->dispatches = static_cast<uint32_t>(std::strtoul(line.c_str() + disp + 6, nullptr, 10));
    const size_t ind = line.find(" ind=");
    if (ind != std::string::npos) out->indirect = static_cast<uint32_t>(std::strtoul(line.c_str() + ind + 5, nullptr, 10));
    const std::string clr = Bracketed(line, "clr=[");
    if (!clr.empty()) {
        for (const std::string& c : SplitOn(clr, "; ")) {
            if (c.size() < 3 || c == "...") continue;
            nsprobe::Clear k;
            k.depth = c.compare(0, 3, "ds ") == 0;
            // "rt RGBA8 2560x1440 0,0,0,1" / "ds D32S8 2560x1440 d=0 s=0 f=1"
            const size_t a = c.find(' ');
            const size_t b = c.find(' ', a + 1);
            const size_t e = c.find(' ', b + 1);
            if (a == std::string::npos || b == std::string::npos || e == std::string::npos) continue;
            if (!ParseTarget(c.substr(a + 1, e - a - 1), &k.target)) continue;
            if (!k.depth) {
                sscanf_s(c.c_str() + e + 1, "%f,%f,%f,%f", &k.color[0], &k.color[1], &k.color[2], &k.color[3]);
            }
            out->AddClear(k);
        }
    }
    return true;
}

}  // namespace rv::ui
