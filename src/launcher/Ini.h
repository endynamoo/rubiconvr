#pragma once

// The launcher's settings file, %LOCALAPPDATA%\RubiconVR\launcher.ini: "key=value" lines, keys
// without case, ';' or '#' comments, [sections] ignored (one flat list). Writing a value keeps every
// other line as it was. No Windows code: tests/launcher_selftest.cpp covers it.
//
//   ; Rubicon Eyes launcher
//   scale=100

#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace rv::ini {

inline std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

inline bool KeyEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// One line's key and value, if it is a "key=value" line.
inline bool SplitLine(std::string_view line, std::string_view& key, std::string_view& value) {
    line = Trim(line);
    if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') return false;
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) return false;
    key = Trim(line.substr(0, eq));
    value = Trim(line.substr(eq + 1));
    return !key.empty();
}

// The last value given for `key` (a UTF-8 BOM at the start is skipped).
inline std::optional<std::string> Get(std::string_view text, std::string_view key) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    std::optional<std::string> found;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        std::string_view k, v;
        if (SplitLine(line, k, v) && KeyEquals(k, key)) found = std::string(v);
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return found;
}

// An integer value, or `fallback` when it is missing or not a whole number.
inline int GetInt(std::string_view text, std::string_view key, int fallback) {
    const auto value = Get(text, key);
    if (!value || value->empty()) return fallback;
    size_t i = (*value)[0] == '-' || (*value)[0] == '+' ? 1 : 0;
    if (i == value->size() || value->size() > 9) return fallback;
    for (size_t j = i; j < value->size(); ++j) {
        if (!std::isdigit(static_cast<unsigned char>((*value)[j]))) return fallback;
    }
    return std::stoi(*value);
}

// `text` with `key` set to `value`: every line giving the key is replaced (the first keeps its
// place, later ones are dropped), or "key=value" is added at the end. Line endings follow the
// file's first line ending ("\r\n" for a new file).
inline std::string Set(std::string_view text, std::string_view key, std::string_view value) {
    const size_t firstNl = text.find('\n');
    const std::string_view eol = firstNl != std::string_view::npos && firstNl > 0 && text[firstNl - 1] == '\r'
                                     ? std::string_view("\r\n")
                                     : (firstNl != std::string_view::npos ? std::string_view("\n")
                                                                          : std::string_view("\r\n"));
    std::string out;
    bool written = false;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end == std::string_view::npos ? text.size() : end + 1);
        std::string_view k, v;
        const std::string_view bare = out.empty() && line.substr(0, 3) == "\xEF\xBB\xBF" ? line.substr(3) : line;
        if (SplitLine(bare.substr(0, bare.find('\n')), k, v) && KeyEquals(k, key)) {
            if (!written) {
                if (bare.size() != line.size()) out += "\xEF\xBB\xBF";
                out += std::string(key) + "=" + std::string(value);
                out += end == std::string_view::npos ? std::string() : std::string(eol);
                written = true;
            }
        } else {
            out += line;
        }
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    if (!written) {
        if (!out.empty() && out.back() != '\n') out += eol;
        out += std::string(key) + "=" + std::string(value) + std::string(eol);
    }
    return out;
}

// `text` without `key`; every other line as it was.
inline std::string Unset(std::string_view text, std::string_view key) {
    std::string out;
    if (text.substr(0, 3) == "\xEF\xBB\xBF") out = "\xEF\xBB\xBF", text.remove_prefix(3);
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end == std::string_view::npos ? text.size() : end + 1);
        text.remove_prefix(line.size());
        std::string_view k, v;
        if (SplitLine(line.substr(0, line.find('\n')), k, v) && KeyEquals(k, key)) continue;
        out += line;
    }
    return out;
}

}  // namespace rv::ini
