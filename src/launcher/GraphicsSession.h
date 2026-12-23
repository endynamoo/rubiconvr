#pragma once

// The player's own graphics settings back after a session (docs/GPU-COST.md "The player's own settings"). The launcher
// changes %APPDATA%\ArmoredCore6\GraphicsConfig.xml for the headset: the resolution, the screen mode, some quality
// values. A ledger in the launcher's data folder keeps, for each value changed, what the player had and what we wrote.
// Pure (no Windows code): tests/graphics_session_selftest.cpp.
//
//   before every write to the game's file:  text = Record(ledger, file as it is, file to be, monitor); write the ledger, THEN the file
//   when the game has closed, at the next start before anything else, and at uninstall:
//                                            back = PutBack(file, ledger); write back.bytes if changed, THEN delete the ledger
//
// Never while the game runs: it writes the file itself when it closes.
//
// Only a value that still holds our word goes back: whatever the player changed meanwhile stays. A second start before a
// put-back keeps what the player had, never our own value. One change is the game's: a resolution larger than the monitor
// it makes as large as the monitor, and writes that down when it closes (2026-12-22: 2688 x 1512 written, 2560 x 1440 found
// after each run). The ledger keeps the monitor's size to know it by. The one thing this cannot see: a word the game does not know
// (`OFF` for a quality), which it replaces with its own default; that looks like a change of the player's and stays.

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "launcher/GraphicsConfig.h"

namespace rv::gfx {

inline constexpr const wchar_t* kLedgerFile = L"graphics-ledger.txt";  // in %LOCALAPPDATA%\RubiconVR

struct LedgerLine {
    std::wstring name, was, ours;
};

// One line per value: the name, what the player had, what we wrote, with tabs between. Anything but plain ASCII is written
// as %XXXX, so the file is ASCII whatever is in the game's.
// The monitor's size is in a line of its own that begins with '#'.
inline constexpr std::string_view kMonitorLine = "# monitor ";
inline std::string LedgerText(const std::vector<LedgerLine>& lines, res::Size monitor = {}) {
    auto put = [](std::string& out, const std::wstring& s) {
        static const char* const kHex = "0123456789ABCDEF";
        for (const wchar_t c : s) {
            const unsigned u = static_cast<unsigned>(c) & 0xFFFF;
            if (u >= 0x20 && u < 0x7F && u != '%') {
                out += static_cast<char>(u);
                continue;
            }
            out += '%';
            for (int shift = 12; shift >= 0; shift -= 4) out += kHex[u >> shift & 15];
        }
    };
    if (lines.empty()) return "";
    std::string out = "# Rubicon Eyes: your own graphics settings, to put back after the game (the name, yours, ours)\n";
    if (monitor.width > 0 && monitor.height > 0) {
        out += std::string(kMonitorLine) + std::to_string(monitor.width) + ' ' + std::to_string(monitor.height) + '\n';
    }
    for (const LedgerLine& l : lines) {
        put(out, l.name);
        out += '\t';
        put(out, l.was);
        out += '\t';
        put(out, l.ours);
        out += '\n';
    }
    return out;
}

// A line that is not whole (a write cut short, an edit by hand) is left out: its value is then left alone.
inline std::vector<LedgerLine> ReadLedger(std::string_view text) {
    auto take = [](std::string_view s, std::wstring* out) {
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '%') {
                *out += static_cast<wchar_t>(static_cast<unsigned char>(s[i]));
                continue;
            }
            if (i + 4 >= s.size()) return false;
            unsigned u = 0;
            for (size_t k = 1; k <= 4; ++k) {
                const char c = s[i + k];
                if (c >= '0' && c <= '9') u = u * 16 + static_cast<unsigned>(c - '0');
                else if (c >= 'A' && c <= 'F') u = u * 16 + static_cast<unsigned>(c - 'A' + 10);
                else return false;
            }
            *out += static_cast<wchar_t>(u);
            i += 4;
        }
        return true;
    };
    std::vector<LedgerLine> lines;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        if (end == std::string_view::npos) break;  // no line end: cut short
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        const size_t a = line.find('\t'), b = a == std::string_view::npos ? a : line.find('\t', a + 1);
        if (b == std::string_view::npos || line.find('\t', b + 1) != std::string_view::npos) continue;
        LedgerLine l;
        if (!take(line.substr(0, a), &l.name) || !take(line.substr(a + 1, b - a - 1), &l.was) || !take(line.substr(b + 1), &l.ours) ||
            l.name.empty() || std::any_of(lines.begin(), lines.end(), [&](const LedgerLine& have) { return have.name == l.name; }))
            continue;
        lines.push_back(std::move(l));
    }
    return lines;
}

// A size in pixels, or 0 when it is none.
template <class Char>
int Pixels(std::basic_string_view<Char> s) {
    int n = 0;
    if (s.empty() || s.size() > 5) return 0;
    for (const Char c : s) {
        if (c < '0' || c > '9') return 0;
        n = n * 10 + static_cast<int>(c - '0');
    }
    return n;
}

inline res::Size LedgerMonitor(std::string_view text) {
    const size_t at = text.find(kMonitorLine);
    if (at == std::string_view::npos || (at > 0 && text[at - 1] != '\n')) return {};
    std::string_view line = text.substr(at + kMonitorLine.size());
    line = line.substr(0, line.find_first_of("\r\n"));
    const size_t gap = line.find(' ');
    if (gap == std::string_view::npos) return {};
    const res::Size size{Pixels(line.substr(0, gap)), Pixels(line.substr(gap + 1))};
    return size.width > 0 && size.height > 0 ? size : res::Size{};
}

// Whether `name`, one of the file's six sizes, now has what the game made of ours: ours was larger than the monitor, and
// width and height together are now the largest that fits on it.
inline bool GameShrank(std::wstring_view text, const std::vector<LedgerLine>& lines, res::Size monitor, std::wstring_view name) {
    constexpr std::wstring_view kWidth = L"Width", kHeight = L"Height";
    if (monitor.width <= 0 || !name.starts_with(L"Resolution-")) return false;
    if (name.ends_with(kWidth)) name.remove_suffix(kWidth.size());
    else if (name.ends_with(kHeight)) name.remove_suffix(kHeight.size());
    else return false;
    const auto now = [&](std::wstring_view which) { return Pixels(std::wstring_view(ElementValue(text, std::wstring(name) + std::wstring(which)).value_or(L""))); };
    const auto ours = [&](std::wstring_view which) {
        for (const LedgerLine& l : lines)
            if (l.name == std::wstring(name) + std::wstring(which)) return Pixels(std::wstring_view(l.ours));
        return 0;  // the player had the same: not in the ledger
    };
    const int width = now(kWidth), height = now(kHeight);
    return (ours(kWidth) > monitor.width || ours(kHeight) > monitor.height) && width > 0 && height > 0 && width <= monitor.width &&
           height <= monitor.height && (width == monitor.width || height == monitor.height);
}

// Every element with a plain value, in the file's order: `<Name>value</Name>`, once in the file.
inline std::vector<std::pair<std::wstring, std::wstring>> AllValues(std::wstring_view text) {
    std::vector<std::pair<std::wstring, std::wstring>> all;
    for (size_t at = text.find(L'<'); at != std::wstring_view::npos; at = text.find(L'<', at + 1)) {
        const size_t end = text.find(L'>', at);
        if (end == std::wstring_view::npos) break;
        const std::wstring_view name = text.substr(at + 1, end - at - 1);
        if (name.empty() || name.front() == L'/' || name.front() == L'?' || name.front() == L'!') continue;
        if (const auto value = ElementValue(text, name)) all.emplace_back(std::wstring(name), *value);
    }
    return all;
}

// The ledger for a file about to go from `now` to `next` (both the whole file's bytes), from the ledger there is (or ""). An
// empty text: nothing of ours will be in the file, no ledger is needed.
inline std::string Record(std::string_view ledger, std::string_view now, std::string_view next, res::Size monitor = {}) {
    const std::vector<LedgerLine> old = ReadLedger(ledger);
    const XmlText before = Decode(now), after = Decode(next);
    std::vector<LedgerLine> lines;
    for (const auto& [name, value] : AllValues(after.text)) {
        const auto had = ElementValue(before.text, name);
        if (!had) continue;  // not in the file before: nothing to go back to
        std::wstring was = *had;
        for (const LedgerLine& l : old)
            if (l.name == name && l.ours == *had) was = l.was;  // what is there is ours: the player's is the older one
        if (was != value) lines.push_back({name, was, value});
    }
    return LedgerText(lines, monitor);
}

struct Back {
    bool ok = false;               // the file is the game's settings file and was read
    bool changed = false;          // `bytes` differ from the file's: write them
    std::string bytes;             // meaningful when ok
    std::vector<std::wstring> put;   // "Name NOW -> WAS", put back
    std::vector<std::wstring> left;  // "Name VALUE", not ours any more: the player's, left alone
    std::wstring why;              // when !ok: write nothing and keep the ledger
};

inline Back PutBack(std::string_view fileBytes, std::string_view ledger) {
    Back back;
    XmlText x = Decode(fileBytes);
    if (x.oddByte) {
        back.why = L"the file is UTF-16 with an odd number of bytes";
        return back;
    }
    if (x.text.find(L"<config>") == std::wstring::npos) {
        back.why = L"no <config> element: not the game's settings file";
        return back;
    }
    const std::vector<LedgerLine> lines = ReadLedger(ledger);
    const res::Size monitor = LedgerMonitor(ledger);
    const std::wstring found = x.text;  // as the game left it: a width put back must not hide its height
    for (const LedgerLine& l : lines) {
        const auto value = ElementValue(x.text, l.name);
        if (value && (*value == l.ours || GameShrank(found, lines, monitor, l.name)) && l.was.find_first_of(L"<>&") == std::wstring::npos) {
            SetElementValue(x.text, l.name, l.was);
            back.put.push_back(l.name + L" " + *value + L" -> " + l.was);
        } else {
            back.left.push_back(l.name + L" " + value.value_or(L"(not there)"));
        }
    }
    back.bytes = Encode(x);
    back.ok = true;
    back.changed = back.bytes != fileBytes;
    return back;
}

}  // namespace rv::gfx
