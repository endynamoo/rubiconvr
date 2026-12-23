#pragma once

// Where the game keeps its pictures of the Xbox buttons, and what stands there instead (docs/BUTTON-ICONS.md): the pure half.
//
//   Table      the places: in which texture (its size and format), which rectangle, which button, and a number worked out from the bytes the
//              game has there. A number, never a picture of the game's. A place whose number does not match is left alone, so a changed
//              game file, another language's or a texture mod's picture is never drawn over.
//   Settings   the words of rubiconvr_icons.txt, places among them.
//   Paint      our picture for a place, as the blocks the game's texture is made of.
//   States     in which state Direct3D has a texture of the game's, followed from its own barriers.
//
// Pure (no Windows or D3D code): icon_find_selftest.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ui/BlockCode.h"
#include "ui/ButtonArt.h"

namespace rv::icons {

inline constexpr const wchar_t* kFile = L"rubiconvr_icons.txt";

using buttonart::Button;

// ---- Formats (DXGI_FORMAT's numbers) -----------------------------------------------------------------------------------------------------

enum class Code : uint8_t { None, Rgba8, Bgra8, Bc1, Bc3, Bc7 };  // what we can write

struct Format {
    const char* name = "?";
    uint8_t block = 0;  // texels a side (0: a format not known here)
    uint8_t bytes = 0;  // a block's
    Code code = Code::None;
    uint8_t family = 0;  // the same for a typeless format and its views
};

inline Format FormatOf(uint32_t dxgi) {
    switch (dxgi) {
        case 27: case 28: case 29: return {"RGBA8", 1, 4, Code::Rgba8, 1};
        case 87: case 90: case 91: return {"BGRA8", 1, 4, Code::Bgra8, 2};
        case 70: case 71: case 72: return {"BC1", 4, 8, Code::Bc1, 3};
        case 73: case 74: case 75: return {"BC2", 4, 16, Code::None, 4};
        case 76: case 77: case 78: return {"BC3", 4, 16, Code::Bc3, 5};
        case 79: case 80: case 81: return {"BC4", 4, 8, Code::None, 6};
        case 82: case 83: case 84: return {"BC5", 4, 16, Code::None, 7};
        case 94: case 95: case 96: return {"BC6H", 4, 16, Code::None, 8};
        case 97: case 98: case 99: return {"BC7", 4, 16, Code::Bc7, 9};
        case 60: case 61: return {"R8", 1, 1, Code::None, 10};
        case 65: return {"A8", 1, 1, Code::None, 11};
        case 48: case 49: return {"RG8", 1, 2, Code::None, 12};
        case 23: case 24: return {"RGB10A2", 1, 4, Code::None, 13};
        case 9: case 10: return {"RGBA16F", 1, 8, Code::None, 14};
        default: return {};
    }
}

// ---- The number of some bytes: FNV-1a, 64 bits (tools/icon_sheet.py works out the same) ---------------------------------------------------

inline constexpr uint64_t kHashStart = 14695981039346656037ull;
inline uint64_t Hash(const uint8_t* p, size_t n, uint64_t h = kHashStart) {
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
// Rows that stand `pitch` bytes apart, without what is between them.
inline uint64_t HashRows(const uint8_t* p, size_t pitch, size_t rowBytes, size_t rows) {
    uint64_t h = kHashStart;
    for (size_t y = 0; y < rows; ++y) h = Hash(p + y * pitch, rowBytes, h);
    return h;
}

// ---- The places --------------------------------------------------------------------------------------------------------------------------

struct Rect {
    uint32_t x = 0, y = 0, w = 0, h = 0;
};

// The rectangle grown to whole blocks: what is read, compared and written.
inline Rect Whole(const Rect& r, uint32_t block) {
    const uint32_t x = r.x / block * block, y = r.y / block * block;
    return {x, y, (r.x + r.w + block - 1) / block * block - x, (r.y + r.h + block - 1) / block * block - y};
}

enum class Side : uint8_t { Auto, Menu, Play };  // whose meaning: as the game is now, or always one

struct Place {
    Button button = Button::A;
    Rect at;
    uint64_t hash = 0;  // of the whole blocks' bytes, row after row
    Side side = Side::Auto;
    bool bare = false;  // without the dark hem: the game tints these or adds them to what is behind
};

struct Atlas {
    uint32_t width = 0, height = 0;
    uint32_t format = 0;  // DXGI_FORMAT; its family counts
    std::vector<Place> places;
};

inline bool Fits(const Atlas& a, uint64_t width, uint32_t height, uint32_t format) {
    const uint8_t family = FormatOf(format).family;
    return family && a.width == width && a.height == height && FormatOf(a.format).family == family;
}

inline bool ButtonOf(const std::string& name, Button* out) {
    for (int i = 0; i < buttonart::kButtons; ++i) {
        const Button b = static_cast<Button>(i);
        if (name == buttonart::Name(b)) return *out = b, true;
    }
    return false;
}

// ---- The words ---------------------------------------------------------------------------------------------------------------------------

struct Settings {
    bool on = false;     // our pictures stand in the game's textures
    bool probe = false;  // read only: what the UI draws with
    bool dump = false;   // ... and the textures and screens into `folder`
    Side side = Side::Auto;
    int family = -1;     // `buttons`: whose pictures, a buttonart::Family; -1: those of the controllers OpenXR names
    std::string folder;  // empty: rubiconvr_icons next to the game
    std::vector<Atlas> atlases;
    std::vector<std::string> unknown;  // lines that say nothing
};

// Lines of words; # starts a comment. The places' lines:
//   atlas <width> <height> <format's number>
//   place <button> <x> <y> <w> <h> <hash, 16 hex digits> [menu|play] [bare]
// Whose buttons are drawn (the launcher's Controllers): buttons auto | touch | index | frame. Only the pictures: which buttons there are, and what
// they do, stays with OpenXR and xr/XrBindings.h.
inline Settings ParseSettings(const std::string& text) {
    Settings s;
    size_t at = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (const size_t c = line.find('#'); c != std::string::npos) line.resize(c);
        while (!line.empty() && static_cast<unsigned char>(line.back()) <= ' ') line.pop_back();
        std::vector<std::string> w;
        for (size_t i = 0; i < line.size();) {
            while (i < line.size() && static_cast<unsigned char>(line[i]) <= ' ') ++i;
            size_t j = i;
            while (j < line.size() && static_cast<unsigned char>(line[j]) > ' ') ++j;
            if (j > i) w.push_back(line.substr(i, j - i));
            i = j;
        }
        if (w.empty()) continue;
        const auto number = [&](size_t i, uint32_t most, uint32_t* out) {
            if (i >= w.size()) return false;
            char* stop = nullptr;
            const unsigned long v = std::strtoul(w[i].c_str(), &stop, 10);
            if (stop == w[i].c_str() || *stop || v > most || w[i][0] == '-') return false;
            *out = static_cast<uint32_t>(v);
            return true;
        };
        bool good = true;
        if (w[0] == "folder") {
            const size_t from = line.find("folder") + 6;
            size_t i = from;
            while (i < line.size() && line[i] == ' ') ++i;
            s.folder = line.substr(i);
            good = !s.folder.empty();
        } else if (w[0] == "buttons") {
            using buttonart::Family;
            const std::string who = w.size() == 2 ? w[1] : std::string();
            good = who == "auto" || who == "touch" || who == "index" || who == "frame";
            if (good) s.family = who == "auto" ? -1 : static_cast<int>(who == "index" ? Family::Index : who == "frame" ? Family::Frame : Family::Touch);
        } else if (w[0] == "atlas") {
            Atlas a;
            good = w.size() == 4 && number(1, 16384, &a.width) && number(2, 16384, &a.height) && number(3, 255, &a.format) && a.width && a.height &&
                   FormatOf(a.format).block;
            if (good) s.atlases.push_back(a);
        } else if (w[0] == "place") {
            Place p;
            char* stop = nullptr;
            good = w.size() >= 7 && !s.atlases.empty() && ButtonOf(w[1], &p.button) && number(2, 16383, &p.at.x) && number(3, 16383, &p.at.y) &&
                   number(4, 1024, &p.at.w) && number(5, 1024, &p.at.h) && p.at.w && p.at.h && w[6].size() == 16;
            if (good) p.hash = std::strtoull(w[6].c_str(), &stop, 16);
            good = good && stop && !*stop;
            for (size_t i = 7; good && i < w.size(); ++i) {
                if (w[i] == "menu") p.side = Side::Menu;
                else if (w[i] == "play") p.side = Side::Play;
                else if (w[i] == "bare") p.bare = true;
                else good = false;
            }
            if (good) {
                Atlas& a = s.atlases.back();
                const Rect whole = Whole(p.at, FormatOf(a.format).block);
                good = whole.x + whole.w <= a.width && whole.y + whole.h <= a.height;
                if (good) a.places.push_back(p);
            }
        } else {
            for (const std::string& x : w) {
                if (x == "on") s.on = true;
                else if (x == "off") s.on = s.probe = s.dump = false;
                else if (x == "probe") s.probe = true;
                else if (x == "dump") s.probe = s.dump = true;
                else if (x == "menu") s.side = Side::Menu;
                else if (x == "play") s.side = Side::Play;
                else good = false;
            }
        }
        if (!good) s.unknown.push_back(line);
    }
    return s;
}

// ---- Our picture for a place -------------------------------------------------------------------------------------------------------------

// Clear texels take the colour of the nearest one that is not: neither the filter nor a block's line of colours pulls anything else in.
inline void Spread(std::vector<uint8_t>* rgba, uint32_t w, uint32_t h) {
    std::vector<uint8_t> done(static_cast<size_t>(w) * h);
    bool any = false, open = false;
    for (size_t i = 0; i < done.size(); ++i) {
        done[i] = (*rgba)[i * 4 + 3] != 0;
        any |= done[i] != 0;
        open |= !done[i];
    }
    for (uint32_t round = 0; any && open && round < w + h; ++round) {
        std::vector<uint8_t> next = done;
        open = false;
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(y) * w + x;
                if (done[i]) continue;
                const size_t from = x && done[i - 1] ? i - 1 : x + 1 < w && done[i + 1] ? i + 1 : y && done[i - w] ? i - w : y + 1 < h && done[i + w] ? i + w : i;
                if (from == i) {
                    open = true;
                    continue;
                }
                std::memcpy(&(*rgba)[i * 4], &(*rgba)[from * 4], 3);
                next[i] = 1;
            }
        }
        done.swap(next);
    }
}

// RGBA8, tight, whole blocks -> the texture's own bytes, row of blocks after row of blocks.
inline std::vector<uint8_t> Encode(Code code, const std::vector<uint8_t>& rgba, uint32_t w, uint32_t h) {
    if (code == Code::Rgba8) return rgba;
    std::vector<uint8_t> out;
    if (code == Code::Bgra8) {
        out = rgba;
        for (size_t i = 0; i + 3 < out.size(); i += 4) std::swap(out[i], out[i + 2]);
        return out;
    }
    const size_t bytes = code == Code::Bc1 ? 8 : 16;
    if (code == Code::None || w % 4 || h % 4) return out;
    out.resize(static_cast<size_t>(w / 4) * (h / 4) * bytes);
    uint8_t* to = out.data();
    for (uint32_t y = 0; y < h; y += 4) {
        for (uint32_t x = 0; x < w; x += 4, to += bytes) {
            uint8_t t[16][4];
            for (uint32_t k = 0; k < 4; ++k) std::memcpy(t[k * 4], &rgba[(static_cast<size_t>(y + k) * w + x) * 4], 16);
            if (code == Code::Bc7) blockcode::Bc7(t, to);
            else if (code == Code::Bc3) blockcode::Bc3(t, to);
            else blockcode::Bc1(t, to, true);
        }
    }
    return out;
}

// The place's whole blocks with our picture in its rectangle, clear round it. Empty: no picture for this button (the game's stays).
inline std::vector<uint8_t> Paint(const Place& p, uint32_t format, buttonart::Context context, buttonart::Family family) {
    const Format f = FormatOf(format);
    if (f.code == Code::None) return {};
    const Rect whole = Whole(p.at, f.block);
    std::vector<uint8_t> rgba(static_cast<size_t>(whole.w) * whole.h * 4);
    const size_t pitch = static_cast<size_t>(whole.w) * 4;
    uint8_t* const first = rgba.data() + (p.at.y - whole.y) * pitch + static_cast<size_t>(p.at.x - whole.x) * 4;
    if (!buttonart::Render(p.button, context, family, static_cast<int>(p.at.w), static_cast<int>(p.at.h), first, pitch, !p.bare)) return {};
    Spread(&rgba, whole.w, whole.h);
    return Encode(f.code, rgba, whole.w, whole.h);
}

// ---- The state of a texture --------------------------------------------------------------------------------------------------------------

inline constexpr uint32_t kReadStates = 0x1 | 0x2 | 0x20 | 0x40 | 0x80 | 0x200 | 0x800 | 0x2000;  // D3D12_RESOURCE_STATES that only read
inline constexpr uint32_t kCopyDest = 0x400, kCopySource = 0x800;

// As the game's own barriers left it. Microsoft's rules (learn.microsoft.com, "Using Resource Barriers to Synchronize Resource States"): a
// texture nobody turned with a barrier goes back to COMMON after each submission, and so does everything a copy queue wrote. So a texture
// that shaders read while its last barrier says "being written" is in COMMON.
class States {
public:
    static constexpr uint32_t kMost = 16;
    explicit States(uint32_t first = 0) { std::fill(sub_, sub_ + kMost, first); }
    void Set(uint32_t sub, uint32_t state) {  // `sub` beyond kMost: all of them
        if (sub < kMost) sub_[sub] = state;
        else if (sub == 0xFFFFFFFFu) std::fill(sub_, sub_ + kMost, state);
    }
    // What a barrier of ours must call it, between the game's submissions.
    uint32_t Resting(uint32_t sub = 0) const {
        const uint32_t s = sub_[sub < kMost ? sub : 0];
        return s & ~kReadStates ? 0 : s;
    }
    uint32_t Last(uint32_t sub = 0) const { return sub_[sub < kMost ? sub : 0]; }

private:
    uint32_t sub_[kMost];
};

}  // namespace rv::icons
