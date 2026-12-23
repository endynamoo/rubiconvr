#pragma once

// The render size above the monitor's (docs/RENDER-SIZE.md): the pure part, with no Windows code so
// tests/render_size_selftest.cpp covers it. The hooks are render/RenderSize.cpp; the launcher's size
// choice is launcher/GameResolution.h.
//
// AC6 rewrites its own GraphicsConfig.xml to the monitor's size (2026-12-21: the launcher wrote
// 2688 x 1512, the game made its swap chain at 2560 x 1440 and saved 2560 x 1440 back). The game
// imports only CreateDXGIFactory(1) from dxgi and GetSystemMetrics / GetDesktopWindow /
// GetWindowRect from user32 for anything that knows the monitor's size [static, the exe's import
// table]. So the mod tells the game, through those system DLLs only, that the monitor also has the
// size we want: extra display modes (DXGI), a larger desktop (DXGI output and desktop window) and
// larger screen metrics (user32). Only to calls made from the game's own code.
//
// The switch: rubiconvr_render_size.txt next to the game's exe. One setting per line, '#' starts a
// comment; an empty file is all defaults:
//   aspect 16:9       the launcher's size: 16:9 at the eye's height x scale (default; the image the
//                     stereo layer draws today is 16:9), "eye" (the eye's own size x scale, for a
//                     lens drawn at the eye's shape), "width" (as without the switch: 16:9 at the
//                     eye's width)
//   size 2688 2880    a fixed size instead (launcher and mod); else the mod reads the size the
//                     launcher wrote into GraphicsConfig.xml
//   lies modes desktop metrics   which of the three to tell the game (default all; "lies none")
//   swapchain         also make the swap chain's buffers that size whatever the game asks (a test:
//                     the game's own targets may not follow; off by default)
//   anycaller         lie to every caller, not just the game's own code (a test; off by default)

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "launcher/GameResolution.h"
#include "launcher/GraphicsConfig.h"

namespace rv::rendersize {

inline constexpr const wchar_t* kSwitchFile = L"rubiconvr_render_size.txt";

// The event the launcher makes before loading the mod and waits for before resuming the game; the
// mod sets it once its early hooks are in (loader/AsiMain.cpp). Per process, in the session's names.
inline std::wstring ReadyEventName(unsigned long pid) { return L"Local\\RubiconVR_ready_" + std::to_wstring(pid); }

enum Lie : uint32_t {
    kLieModes = 1,    // IDXGIOutput(1)::GetDisplayModeList(1) and FindClosestMatchingMode(1)
    kLieDesktop = 2,  // IDXGIOutput::GetDesc / IDXGIOutput6::GetDesc1 desktop coordinates; the desktop window's rect
    kLieMetrics = 4,  // GetSystemMetrics: the screen's, full screen's, largest window's and virtual screen's size
};
inline constexpr uint32_t kLieAll = kLieModes | kLieDesktop | kLieMetrics;

enum class Aspect { SixteenNineHeight, Eye, Width };

struct Config {
    Aspect aspect = Aspect::SixteenNineHeight;
    res::Size size;  // "size W H"; invalid: from GraphicsConfig.xml (mod) or the headset (launcher)
    uint32_t lies = kLieAll;
    bool swapchain = false;
    bool anyCaller = false;
};

struct ParseResult {
    Config config;
    std::vector<std::string> errors;  // "line 3: ..." for the log
    std::vector<std::string> notes;   // what was understood
};

namespace detail {

inline std::vector<std::string> Words(std::string_view line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        size_t j = i;
        while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
        if (j > i) out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

inline std::string Lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool Whole(const std::string& s, int lo, int hi, int* out) {
    if (s.empty() || s.size() > 6) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    const int v = std::atoi(s.c_str());
    if (v < lo || v > hi) return false;
    *out = v;
    return true;
}

}  // namespace detail

inline ParseResult Parse(std::string_view text) {
    using namespace detail;
    ParseResult r;
    Config& c = r.config;
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);  // Notepad's BOM
    int lineNo = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        const std::vector<std::string> w = Words(line);
        if (w.empty()) {
            if (end == text.size()) break;
            continue;
        }
        const std::string key = Lower(w[0]);
        auto error = [&](const std::string& what) { r.errors.push_back("line " + std::to_string(lineNo) + ": " + what); };
        if (key == "aspect") {
            const std::string v = w.size() == 2 ? Lower(w[1]) : "";
            if (v == "16:9") {
                c.aspect = Aspect::SixteenNineHeight;
            } else if (v == "eye") {
                c.aspect = Aspect::Eye;
            } else if (v == "width") {
                c.aspect = Aspect::Width;
            } else {
                error("aspect takes 16:9, eye or width");
                continue;
            }
            r.notes.push_back("aspect " + v);
        } else if (key == "size") {
            int width = 0, height = 0;
            if (w.size() == 3 && Whole(w[1], res::kMinWidth, res::kMaxSide, &width) &&
                Whole(w[2], 360, res::kMaxSide, &height)) {
                c.size = {width, height};
                r.notes.push_back("size " + w[1] + " x " + w[2]);
            } else {
                error("size takes a width (640..16384) and a height (360..16384)");
            }
        } else if (key == "lies") {
            uint32_t lies = 0;
            bool ok = w.size() >= 2;
            for (size_t i = 1; ok && i < w.size(); ++i) {
                const std::string v = Lower(w[i]);
                if (v == "modes") {
                    lies |= kLieModes;
                } else if (v == "desktop") {
                    lies |= kLieDesktop;
                } else if (v == "metrics") {
                    lies |= kLieMetrics;
                } else if (v == "none" && w.size() == 2) {
                    lies = 0;
                } else {
                    ok = false;
                }
            }
            if (ok) {
                c.lies = lies;
                r.notes.push_back("lies mask " + std::to_string(lies));
            } else {
                error("lies takes modes, desktop and metrics, or none");
            }
        } else if (key == "swapchain" && w.size() == 1) {
            c.swapchain = true;
            r.notes.push_back("swapchain");
        } else if (key == "anycaller" && w.size() == 1) {
            c.anyCaller = true;
            r.notes.push_back("anycaller");
        } else {
            error("unknown setting \"" + w[0] + "\"");
        }
        if (end == text.size()) break;
    }
    return r;
}

// The launcher's size for this switch: a fixed "size", else the headset's eye size by the aspect.
inline res::Size LauncherSize(const Config& c, int eyeWidth, int eyeHeight, int percent) {
    if (c.size.Valid()) return c.size;
    const res::RenderMode mode = c.aspect == Aspect::Eye     ? res::RenderMode::PerEye
                                 : c.aspect == Aspect::Width ? res::RenderMode::FlatScreen
                                                             : res::RenderMode::FullHeight;
    return res::ChooseGameResolution(eyeWidth, eyeHeight, percent, mode);
}

// ---- The sizes the mod advertises ---------------------------------------------------------------

inline void AddSize(std::vector<res::Size>& sizes, res::Size s) {
    if (!s.Valid() || s.width > res::kMaxSide || s.height > res::kMaxSide) return;
    for (const res::Size& t : sizes) {
        if (t.width == s.width && t.height == s.height) return;
    }
    sizes.push_back(s);
}

// The window, full-screen and borderless sizes in GraphicsConfig.xml (its bytes, as on disk).
inline std::vector<res::Size> ConfiguredSizes(std::string_view fileBytes) {
    std::vector<res::Size> sizes;
    const gfx::XmlText x = gfx::Decode(fileBytes);
    if (x.oddByte) return sizes;
    for (size_t i = 0; i + 1 < std::size(gfx::kResolutionElements); i += 2) {
        const auto w = gfx::ElementValue(x.text, gfx::kResolutionElements[i]);
        const auto h = gfx::ElementValue(x.text, gfx::kResolutionElements[i + 1]);
        if (!w || !h || w->empty() || h->empty() || w->size() > 6 || h->size() > 6) continue;
        bool digits = true;
        for (wchar_t c : *w + *h) digits = digits && c >= L'0' && c <= L'9';
        if (!digits) continue;
        AddSize(sizes, {std::stoi(*w), std::stoi(*h)});
    }
    return sizes;
}

// The targets: the switch's size, else the file's. Each at least the smallest the game takes.
inline std::vector<res::Size> Targets(const Config& c, const std::vector<res::Size>& configured) {
    std::vector<res::Size> out;
    if (c.size.Valid()) {
        AddSize(out, c.size);
    } else {
        for (const res::Size& s : configured) {
            if (s.width >= res::kMinWidth) AddSize(out, s);
        }
    }
    return out;
}

// The largest width and largest height among the targets (each side on its own).
inline res::Size Bounds(const std::vector<res::Size>& targets) {
    res::Size b;
    for (const res::Size& s : targets) {
        b.width = std::max(b.width, s.width);
        b.height = std::max(b.height, s.height);
    }
    return b;
}

// ---- Display modes (DXGI_MODE_DESC without the Windows types) -----------------------------------

struct Mode {
    uint32_t width = 0, height = 0;
    uint32_t refreshNum = 0, refreshDen = 0;
    int format = 0;
    int scanline = 0;
    int scaling = 0;
};

inline double Hz(const Mode& m) { return m.refreshDen ? static_cast<double>(m.refreshNum) / m.refreshDen : 0.0; }

inline bool ModeLess(const Mode& a, const Mode& b) {
    if (a.width != b.width) return a.width < b.width;
    if (a.height != b.height) return a.height < b.height;
    return Hz(a) < Hz(b);
}

// The list the game sees: the real one plus each target size the real list lacks, once per
// refresh rate of the real list's largest size (with that mode's format, scan-line order and
// scaling), sorted as DXGI sorts (width, height, refresh rate; a stable sort keeps DXGI's order
// among equals). An empty real list (a format the monitor doesn't take) stays empty.
inline std::vector<Mode> AddModes(const std::vector<Mode>& real, const std::vector<res::Size>& targets) {
    std::vector<Mode> out = real;
    if (real.empty()) return out;
    uint64_t bestArea = 0;
    for (const Mode& m : real) bestArea = std::max<uint64_t>(bestArea, static_cast<uint64_t>(m.width) * m.height);
    std::vector<Mode> templates;  // the largest size's modes, one per refresh rate
    for (const Mode& m : real) {
        if (static_cast<uint64_t>(m.width) * m.height != bestArea) continue;
        bool seen = false;
        for (const Mode& t : templates) seen = seen || (t.refreshNum == m.refreshNum && t.refreshDen == m.refreshDen);
        if (!seen) templates.push_back(m);
    }
    for (const res::Size& s : targets) {
        bool present = false;
        for (const Mode& m : real) {
            present = present || (m.width == static_cast<uint32_t>(s.width) && m.height == static_cast<uint32_t>(s.height));
        }
        if (present) continue;
        for (Mode m : templates) {
            m.width = static_cast<uint32_t>(s.width);
            m.height = static_cast<uint32_t>(s.height);
            out.push_back(m);
        }
    }
    std::stable_sort(out.begin(), out.end(), ModeLess);
    return out;
}

// FindClosestMatchingMode: when the game asks for a target size exactly and DXGI answered with
// another size, the answer becomes the target size (DXGI's refresh rate and the rest kept).
inline bool FixClosest(uint32_t askedWidth, uint32_t askedHeight, const std::vector<res::Size>& targets, Mode* answer) {
    if (!answer || (answer->width == askedWidth && answer->height == askedHeight)) return false;
    for (const res::Size& s : targets) {
        if (static_cast<uint32_t>(s.width) == askedWidth && static_cast<uint32_t>(s.height) == askedHeight) {
            answer->width = askedWidth;
            answer->height = askedHeight;
            return true;
        }
    }
    return false;
}

// ---- The desktop and the screen metrics ---------------------------------------------------------

struct Rect {
    long left = 0, top = 0, right = 0, bottom = 0;
};

// The monitor's desktop rectangle, grown from its top-left to at least `bounds` (never shrunk).
inline Rect GrowDesktop(Rect r, res::Size bounds) {
    if (r.right - r.left < bounds.width) r.right = r.left + bounds.width;
    if (r.bottom - r.top < bounds.height) r.bottom = r.top + bounds.height;
    return r;
}

// GetSystemMetrics indices (winuser.h) whose answer is a screen size.
enum Metric : int {
    kCxScreen = 0, kCyScreen = 1,
    kCxFullScreen = 16, kCyFullScreen = 17,
    kCxMaxTrack = 59, kCyMaxTrack = 60,
    kCxMaximized = 61, kCyMaximized = 62,
    kCxVirtualScreen = 78, kCyVirtualScreen = 79,
};

// Whether `index` is one of those, and the width (true) or height (false) side.
inline bool ScreenMetric(int index, bool* isWidth) {
    switch (index) {
        case kCxScreen: case kCxFullScreen: case kCxMaxTrack: case kCxMaximized: case kCxVirtualScreen:
            *isWidth = true;
            return true;
        case kCyScreen: case kCyFullScreen: case kCyMaxTrack: case kCyMaximized: case kCyVirtualScreen:
            *isWidth = false;
            return true;
        default:
            return false;
    }
}

// The answer the game gets: the real one, or the target side when larger. The work-area and
// window-frame metrics (full screen, maximised, largest track) keep their margin over the screen:
// target + (real - real screen).
inline int GrowMetric(int index, int real, int realScreen, res::Size bounds) {
    bool isWidth = false;
    if (!ScreenMetric(index, &isWidth)) return real;
    const int want = isWidth ? bounds.width : bounds.height;
    if (want <= 0) return real;
    const int margin = (index == kCxScreen || index == kCyScreen || index == kCxVirtualScreen || index == kCyVirtualScreen)
                           ? 0
                           : real - realScreen;
    const int grown = want + margin;
    return grown > real ? grown : real;
}

// ---- What the log calls the swap chain and the scene ----------------------------------------------

// The size to give the swap chain with "swapchain": the largest target (by area); invalid: leave it.
inline res::Size SwapchainSize(const std::vector<res::Size>& targets) {
    res::Size best;
    for (const res::Size& s : targets) {
        if (static_cast<int64_t>(s.width) * s.height > static_cast<int64_t>(best.width) * best.height) best = s;
    }
    return best;
}

}  // namespace rv::rendersize
