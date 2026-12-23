#pragma once

// The game's graphics settings, %APPDATA%\ArmoredCore6\GraphicsConfig.xml, changed byte for byte
// only where needed: the six resolution elements' values (window, full screen, borderless) and
// ScreenMode FULLSCREEN -> WINDOW. Everything else (the encoding, a BOM or none, line endings,
// every other element) is kept exactly. No Windows code: tests/launcher_selftest.cpp covers it.
//
// The file on this PC (2026-12-21) is UTF-16 LE *without* a BOM, CRLF lines, one element per line:
//   <?xml version="1.0" encoding="UTF-16" ?>
//   <config>
//   <ScreenMode>WINDOW</ScreenMode>
//   <Resolution-WindowScreenWidth>1280</Resolution-WindowScreenWidth> ...
// UTF-16 LE with a BOM and 8-bit files are read too. The text is held as wchar_t, one per UTF-16
// unit (or one per byte for an 8-bit file), so writing it back gives the same bytes.

#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/GameResolution.h"

namespace rv::gfx {

enum class Encoding { Utf16Le, Bytes };

struct XmlText {
    Encoding encoding = Encoding::Bytes;
    std::string bom;    // the bytes before the text ("\xFF\xFE", "\xEF\xBB\xBF" or none)
    std::wstring text;  // UTF-16 units, or bytes widened one to one
    bool oddByte = false;  // a UTF-16 file with an odd length: refused
};

inline XmlText Decode(std::string_view bytes) {
    XmlText x;
    if (bytes.size() >= 2 && bytes[0] == '\xFF' && bytes[1] == '\xFE') {
        x.encoding = Encoding::Utf16Le;
        x.bom = std::string(bytes.substr(0, 2));
        bytes.remove_prefix(2);
    } else if (bytes.size() >= 2 && bytes[0] != '\0' && bytes[1] == '\0') {
        x.encoding = Encoding::Utf16Le;  // "<\0?\0": UTF-16 LE without a BOM (the game's)
    } else if (bytes.substr(0, 3) == "\xEF\xBB\xBF") {
        x.bom = std::string(bytes.substr(0, 3));
        bytes.remove_prefix(3);
    }
    if (x.encoding == Encoding::Utf16Le) {
        x.oddByte = bytes.size() % 2 != 0;
        x.text.reserve(bytes.size() / 2);
        for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
            x.text += static_cast<wchar_t>(static_cast<unsigned char>(bytes[i]) |
                                           (static_cast<unsigned char>(bytes[i + 1]) << 8));
        }
    } else {
        for (char c : bytes) x.text += static_cast<wchar_t>(static_cast<unsigned char>(c));
    }
    return x;
}

inline std::string Encode(const XmlText& x) {
    std::string out = x.bom;
    for (wchar_t c : x.text) {
        const unsigned u = static_cast<unsigned>(c) & 0xFFFF;
        out += static_cast<char>(u & 0xFF);
        if (x.encoding == Encoding::Utf16Le) out += static_cast<char>(u >> 8);
    }
    return out;
}

// Where an element's value is: [begin, end) between "<name>" and "</name>". Empty when the
// element is missing, has attributes, or appears more than once (then nothing is touched).
struct Span {
    size_t begin = 0, end = 0;
    bool found = false;
};

inline Span FindElement(std::wstring_view text, std::wstring_view name) {
    const std::wstring open = L"<" + std::wstring(name) + L">";
    const std::wstring close = L"</" + std::wstring(name) + L">";
    Span span;
    const size_t at = text.find(open);
    if (at == std::wstring_view::npos) return span;
    if (text.find(open, at + open.size()) != std::wstring_view::npos) return span;  // twice: ambiguous
    const size_t begin = at + open.size();
    const size_t end = text.find(close, begin);
    if (end == std::wstring_view::npos || text.substr(begin, end - begin).find(L'<') != std::wstring_view::npos) {
        return span;
    }
    span.begin = begin;
    span.end = end;
    span.found = true;
    return span;
}

inline std::optional<std::wstring> ElementValue(std::wstring_view text, std::wstring_view name) {
    const Span s = FindElement(text, name);
    if (!s.found) return std::nullopt;
    return std::wstring(text.substr(s.begin, s.end - s.begin));
}

// Replaces one element's value; false (text unchanged) when the element is not found once.
inline bool SetElementValue(std::wstring& text, std::wstring_view name, std::wstring_view value) {
    const Span s = FindElement(text, name);
    if (!s.found) return false;
    text.replace(s.begin, s.end - s.begin, value);
    return true;
}

constexpr const wchar_t* kResolutionElements[] = {
    L"Resolution-WindowScreenWidth",     L"Resolution-WindowScreenHeight",
    L"Resolution-FullScreenWidth",       L"Resolution-FullScreenHeight",
    L"Resolution-BorderlessScreenWidth", L"Resolution-BorderlessScreenHeight",
};

struct Edit {
    bool ok = false;            // the file was read and every resolution element was found
    bool changed = false;       // `bytes` differ from the file's
    std::string bytes;          // the new file (only meaningful when ok)
    std::wstring screenModeWas; // as the game had it
    std::wstring screenMode;    // as written
    std::wstring quality;       // QualitySetting, logged only
    std::wstring oldSize;       // "1280 x 720" (the window's)
    std::vector<std::wstring> missing;  // elements not found once
    std::wstring why;           // when !ok
};

// The file with the window, full-screen and borderless resolutions set to `size`, and ScreenMode
// FULLSCREEN changed to WINDOW (the VR screen shows the game's window; a full-screen game would take
// the monitor's mode). Other modes stay. Refuses (ok = false, nothing to write) when an element is
// missing or ambiguous, the file is not UTF-16 or plain, or the size is invalid.
inline Edit SetResolution(std::string_view fileBytes, res::Size size) {
    Edit edit;
    if (!size.Valid()) {
        edit.why = L"no resolution to set";
        return edit;
    }
    XmlText x = Decode(fileBytes);
    if (x.oddByte) {
        edit.why = L"the file is UTF-16 with an odd number of bytes";
        return edit;
    }
    if (x.text.find(L"<config>") == std::wstring::npos) {
        edit.why = L"no <config> element: not the game's settings file";
        return edit;
    }
    edit.quality = ElementValue(x.text, L"QualitySetting").value_or(L"");
    edit.screenModeWas = ElementValue(x.text, L"ScreenMode").value_or(L"");
    const auto w = ElementValue(x.text, L"Resolution-WindowScreenWidth");
    const auto h = ElementValue(x.text, L"Resolution-WindowScreenHeight");
    edit.oldSize = w.value_or(L"?") + L" x " + h.value_or(L"?");
    for (size_t i = 0; i < std::size(kResolutionElements); ++i) {
        const std::wstring value = std::to_wstring(i % 2 == 0 ? size.width : size.height);
        if (!SetElementValue(x.text, kResolutionElements[i], value)) edit.missing.push_back(kResolutionElements[i]);
    }
    if (!edit.missing.empty()) {
        edit.why = L"an element is missing or appears twice: " + edit.missing.front();
        return edit;
    }
    edit.screenMode = edit.screenModeWas;
    if (edit.screenModeWas == L"FULLSCREEN") {
        SetElementValue(x.text, L"ScreenMode", L"WINDOW");
        edit.screenMode = L"WINDOW";
    }
    edit.bytes = Encode(x);
    edit.ok = true;
    edit.changed = edit.bytes != fileBytes;
    return edit;
}

// M2 P3's test switch (rubiconvr_stereo.txt `gamesetting Name VALUE`, camwrite/StereoConfig.h): other
// elements set to given values, e.g. Antialiasing OFF (the game's TAA) and MotionBlur OFF while the eyes
// alternate. Elements that are missing or appear twice are skipped (listed); the rest is byte for byte.
struct ValuesEdit {
    bool ok = false;                    // the file is the game's settings file and was read
    bool changed = false;
    std::string bytes;
    std::vector<std::wstring> set;      // "Name OLD -> NEW" for each element changed
    std::vector<std::wstring> missing;  // elements not found once
    std::wstring why;                   // when !ok
};

inline ValuesEdit SetValues(std::string_view fileBytes,
                            const std::vector<std::pair<std::wstring, std::wstring>>& values) {
    ValuesEdit edit;
    XmlText x = Decode(fileBytes);
    if (x.oddByte) {
        edit.why = L"the file is UTF-16 with an odd number of bytes";
        return edit;
    }
    if (x.text.find(L"<config>") == std::wstring::npos) {
        edit.why = L"no <config> element: not the game's settings file";
        return edit;
    }
    for (const auto& [name, value] : values) {
        const auto old = ElementValue(x.text, name);
        if (!old) {
            edit.missing.push_back(name);
            continue;
        }
        if (*old == value) continue;
        SetElementValue(x.text, name, value);
        edit.set.push_back(name + L" " + *old + L" -> " + value);
    }
    edit.bytes = Encode(x);
    edit.ok = true;
    edit.changed = edit.bytes != fileBytes;
    return edit;
}

}  // namespace rv::gfx
