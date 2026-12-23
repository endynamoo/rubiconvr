#pragma once

// Takes what is private out of a report's texts (docs/CRASH-REPORT.md). Every text that goes into the zip passes
// Clean(), without exception (launcher/ReportMake.cpp Add).
//
//   the folders we know       "D:\Games\Steam\...\Game\x" -> "<game>\x"; whichever slashes, however often, whatever case
//   any other folder          "D:\Anna\VR\foo.dll" -> "D:\...\foo.dll"; Windows' and Program Files' own stay
//   names we know             the Windows user, this PC, the Steam account and its name
//   patterns                  Steam ids, network addresses (IPv4, IPv6, MAC), e-mail addresses, Windows account ids
//
// Where it cannot tell where a private part ends, it takes too much. Version numbers look like addresses: the ones we
// know ourselves (Keep), and one behind the word "version", stay.
//
// Pure, and on bytes: a log can hold a name in another code page. The caller gives such spellings as names of their
// own (ReportMake.cpp Spellings). scrub_selftest plants every one of these and looks for them.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rv::scrub {

inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
inline bool Digit(char c) { return c >= '0' && c <= '9'; }
inline bool Hex(char c) { return Digit(c) || (Lower(c) >= 'a' && Lower(c) <= 'f'); }
inline bool Letter(char c) { return (Lower(c) >= 'a' && Lower(c) <= 'z') || static_cast<unsigned char>(c) >= 0x80; }
inline bool Word(char c) { return Digit(c) || Letter(c); }
inline bool Slash(char c) { return c == '\\' || c == '/'; }

inline bool StartsWith(std::string_view text, std::string_view with) {
    if (text.size() < with.size()) return false;
    for (size_t i = 0; i < with.size(); ++i) {
        if (Lower(text[i]) != Lower(with[i])) return false;
    }
    return true;
}

// Words our own logs are full of: a player who is called one of them gives nothing away by them.
inline bool OurWord(std::string_view name) {
    static constexpr std::string_view kOurs[] = {
        "steam", "game", "user", "admin", "windows", "headset", "camera", "native", "stereo", "eye", "eyes", "arm", "arms", "left", "right", "hand", "hands",
        "body", "head", "sword", "blade", "aim", "pace", "frame", "frames", "loader", "bridge", "director", "play", "menu", "scene", "movie", "launcher",
        "virtual", "desktop", "quest", "meta", "oculus", "index", "nvidia", "amd", "intel", "radeon", "geforce", "the", "and", "off", "on", "to", "of", "in",
        "is", "it", "no", "yes", "ms", "xr", "vr", "ui", "ns", "cam", "exit", "reload", "holsters", "pilot", "player", "rubicon", "rubiconvr"};
    for (const std::string_view w : kOurs) {
        if (w.size() == name.size() && StartsWith(name, w)) return true;
    }
    return false;
}

class Scrubber {
public:
    // A folder and what stands for it. Give any slashes, a last one or none.
    void Folder(std::string path, std::string tag) {
        while (!path.empty() && Slash(path.back())) path.pop_back();
        if (path.size() < 3) return;  // a whole drive
        folders_.push_back({std::move(path), std::move(tag)});
        Longest(folders_);
    }
    // A private name. From 5 bytes on it goes wherever it stands, also inside another word; a shorter one as a word.
    void Name(std::string name, std::string tag) {
        while (!name.empty() && (name.back() == ' ' || name.back() == '\0')) name.pop_back();
        if (name.size() < 2 || OurWord(name)) return;
        for (const Pair& have : names_) {
            if (have.what == name) return;
        }
        names_.push_back({std::move(name), std::move(tag)});
        Longest(names_);
    }
    // A version number of ours that looks like a network address.
    void Keep(std::string version) {
        if (!version.empty()) keep_.push_back(std::move(version));
    }

    std::string Clean(std::string_view text) const {
        std::array<bool, 256> starts{};
        for (const Pair& f : folders_) Mark(starts, f.what[0]);
        for (const Pair& n : names_) Mark(starts, n.what[0]);
        std::string out;
        out.reserve(text.size() + text.size() / 16);
        for (size_t i = 0; i < text.size();) {
            const char c = text[i];
            size_t used = 0;
            if (starts[static_cast<unsigned char>(c)]) used = Known(text, i, out);
            if (!used && (Word(c) || c == '\\' || c == '[' || c == ':')) used = Pattern(text, i, out);
            if (!used) {
                out += c;
                used = 1;
            }
            i += used;
        }
        return out;
    }

private:
    struct Pair {
        std::string what, tag;
    };
    static void Longest(std::vector<Pair>& list) {
        std::stable_sort(list.begin(), list.end(), [](const Pair& a, const Pair& b) { return a.what.size() > b.what.size(); });
    }
    static void Mark(std::array<bool, 256>& starts, char c) {
        starts[static_cast<unsigned char>(Lower(c))] = true;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        starts[static_cast<unsigned char>(c)] = true;
    }

    // The folder at `i`: how much of the text it takes (0: it is not here).
    static size_t FolderAt(std::string_view text, size_t i, const std::string& folder) {
        const size_t from = i;
        for (size_t k = 0; k < folder.size(); ++k) {
            if (Slash(folder[k])) {
                if (i >= text.size() || !Slash(text[i])) return 0;
                while (i < text.size() && Slash(text[i])) ++i;
                while (k + 1 < folder.size() && Slash(folder[k + 1])) ++k;
            } else {
                if (i >= text.size() || Lower(text[i]) != Lower(folder[k])) return 0;
                ++i;
            }
        }
        return i < text.size() && Word(text[i]) ? 0 : i - from;  // "D:\Games" is not in "D:\GamesOld"
    }

    size_t Known(std::string_view text, size_t i, std::string& out) const {
        const bool inWord = i > 0 && Word(text[i - 1]);
        if (!inWord) {
            for (const Pair& f : folders_) {
                if (const size_t n = FolderAt(text, i, f.what)) {
                    out += f.tag;
                    return n;
                }
            }
        }
        const std::string_view rest = text.substr(i);
        for (const Pair& n : names_) {
            if (!StartsWith(rest, n.what)) continue;
            const size_t end = i + n.what.size();
            if (n.what.size() < 5 && (inWord || (end < text.size() && Word(text[end])))) continue;
            out += n.tag;
            return n.what.size();
        }
        return 0;
    }

    static bool Ends(char c) {  // what no Windows path holds
        return static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?' || c == ':';
    }

    // Behind "X:\" or "\\": the folders go, the name of a program file stays.
    static size_t Hide(std::string_view text, size_t from, std::string& out) {
        size_t end = from, last = from;
        while (end < text.size() && !Ends(text[end])) {
            if (Slash(text[end])) last = end + 1;
            ++end;
        }
        // Stopped at the ':' of a second path's drive: its letter is no part of this one, or that path would not be known as one.
        if (end + 1 < text.size() && text[end] == ':' && Slash(text[end + 1]) && end > from && Letter(text[end - 1]) && (end - 1 == from || !Word(text[end - 2]))) --end;
        out += "...";
        // The first program name in the last part, from its last space on; the text behind it stays.
        for (size_t k = last; k + 4 <= end; ++k) {
            const std::string_view kind = text.substr(k, 4);
            if (k + 4 < end && Word(text[k + 4])) continue;
            if (!StartsWith(kind, ".exe") && !StartsWith(kind, ".dll") && !StartsWith(kind, ".asi") && !StartsWith(kind, ".log")) continue;
            size_t name = k;
            while (name > last && text[name - 1] != ' ') --name;
            out += '\\';
            out += text.substr(name, k + 4 - name);
            return k + 4 - from;
        }
        return end - from;  // no telling where the path ends: up to the line's next sign that no path holds
    }

    size_t Pattern(std::string_view text, size_t i, std::string& out) const {
        const char before = i > 0 ? text[i - 1] : ' ';
        const char c = text[i];
        const size_t left = text.size() - i;
        // X:\folder
        if (left >= 3 && Letter(c) && text[i + 1] == ':' && Slash(text[i + 2]) && !Word(before)) {
            size_t at = i + 3;
            while (at < text.size() && Slash(text[at])) ++at;
            const std::string_view rest = text.substr(at);
            for (const std::string_view own : {"Windows", "Program Files (x86)", "Program Files", "ProgramData"}) {
                if (StartsWith(rest, own) && rest.size() > own.size() && Slash(rest[own.size()])) {
                    out += text.substr(i, at - i + own.size());
                    return at - i + own.size();
                }
            }
            if (at >= text.size() || Ends(text[at]) || text[at] == ' ' || text[at] == ',' || text[at] == ')') return 0;  // the drive alone
            out += text.substr(i, 3);
            return at - i + Hide(text, at, out);
        }
        // \\server\share
        if (c == '\\' && left >= 3 && text[i + 1] == '\\' && Word(text[i + 2]) && !Slash(before) && before != ':' && !Word(before)) {
            out += "\\\\";
            return 2 + Hide(text, i + 2, out);
        }
        // Users\name without a drive
        if (Lower(c) == 'u' && !Word(before) && StartsWith(text.substr(i), "users") && left > 6 && Slash(text[i + 5])) {
            size_t at = i + 5;
            while (at < text.size() && Slash(text[at])) ++at;
            size_t end = at;
            while (end < text.size() && !Slash(text[end]) && !Ends(text[end])) ++end;
            if (end < text.size() && Slash(text[end]) && end > at) {
                out += text.substr(i, at - i);
                out += "<user>";
                return end - i;
            }
        }
        if (c == '[' && StartsWith(text.substr(i), "[u:1:")) return Up(text, i, 5, "<steam id>", out, [](char k) { return Digit(k) || k == ']'; });
        if (Lower(c) == 's' && !Word(before)) {
            if (StartsWith(text.substr(i), "steam_") && left > 9 && Digit(text[i + 6]) && text[i + 7] == ':')
                return Up(text, i, 7, "<steam id>", out, [](char k) { return Digit(k) || k == ':'; });
            if (StartsWith(text.substr(i), "s-1-5-21-")) return Up(text, i, 9, "<account id>", out, [](char k) { return Digit(k) || k == '-'; });
        }
        if (!Word(before) && Word(c)) {
            if (const size_t n = Mail(text, i, out)) return n;
        }
        if ((Hex(c) || c == ':') && !Word(before) && before != ':' && before != '.') {
            if (const size_t n = Address(text, i, out)) return n;
        }
        if (Digit(c) && !Digit(before)) {
            size_t end = i;
            while (end < text.size() && Digit(text[end])) ++end;
            if (end - i == 17 && StartsWith(text.substr(i), "7656119")) {
                out += "<steam id>";
                return end - i;
            }
        }
        if (Hex(c) && !Hex(before)) {  // the same id in hex: 0110000112345678
            size_t end = i;
            while (end < text.size() && Hex(text[end])) ++end;
            const size_t n = end - i;
            if ((n == 16 && StartsWith(text.substr(i), "01100001")) || (n == 15 && StartsWith(text.substr(i), "1100001"))) {
                out += "<steam id>";
                return n;
            }
        }
        return 0;
    }

    template <class Of>
    static size_t Up(std::string_view text, size_t i, size_t skip, const char* tag, std::string& out, Of of) {
        size_t end = i + skip;
        while (end < text.size() && of(text[end])) ++end;
        if (end == i + skip) return 0;
        out += tag;
        return end - i;
    }

    static size_t Mail(std::string_view text, size_t i, std::string& out) {
        auto of = [](char k) { return Word(k) || k == '.' || k == '_' || k == '-' || k == '+' || k == '%'; };
        size_t at = i;
        while (at < text.size() && at - i < 65 && of(text[at])) ++at;
        if (at >= text.size() || text[at] != '@' || at == i) return 0;
        size_t end = at + 1, dot = 0;
        while (end < text.size() && (Word(text[end]) || text[end] == '.' || text[end] == '-')) {
            if (text[end] == '.') dot = end;
            ++end;
        }
        if (!dot || dot == at + 1) return 0;
        out += "<e-mail>";
        return end - i;
    }

    size_t Address(std::string_view text, size_t i, std::string& out) const {
        // IPv4
        size_t at = i;
        int parts = 0;
        for (; parts < 4; ++parts) {
            if (parts) {
                if (at >= text.size() || text[at] != '.') break;
                ++at;
            }
            const size_t from = at;
            unsigned v = 0;
            while (at < text.size() && Digit(text[at]) && at - from < 4) v = v * 10 + static_cast<unsigned>(text[at++] - '0');
            if (at == from || at - from > 3 || v > 255) break;
        }
        if (parts == 4 && !(at < text.size() && (Word(text[at]) || (text[at] == '.' && at + 1 < text.size() && Digit(text[at + 1]))))) {
            const std::string_view whole = text.substr(i, at - i);
            const std::string_view word = "version ";
            const bool version = i >= word.size() && StartsWith(text.substr(i - word.size()), word);
            if (version || std::find(keep_.begin(), keep_.end(), whole) != keep_.end()) {
                out += whole;
            } else {
                out += "<address>";
            }
            return at - i;
        }
        // MAC and IPv6: hex groups between colons (a clock has two colons, a MAC five, an IPv6 address seven or "::")
        at = i;
        int colons = 0, dashes = 0, group = 0;
        bool twice = false, pairs = true, any = false;
        for (; at < text.size(); ++at) {
            const char k = text[at];
            if (Hex(k)) {
                if (++group > 4) return 0;
                any = true;
            } else if (k == ':' || k == '-') {
                if (k == '-' && colons) break;
                pairs = pairs && group == 2;
                twice = twice || (k == ':' && at > i && text[at - 1] == ':');
                ++(k == ':' ? colons : dashes);
                group = 0;
            } else {
                break;
            }
        }
        if (at < text.size() && Letter(text[at])) return 0;
        pairs = pairs && group == 2;
        const bool mac = pairs && ((colons == 5 && !dashes) || (dashes == 5 && !colons));
        const bool six = !dashes && any && (colons == 7 || (twice && colons >= 2 && colons <= 7));
        if (!mac && !six) return 0;
        if (at < text.size() && text[at] == '%') {
            ++at;
            while (at < text.size() && Word(text[at])) ++at;
        }
        out += "<address>";
        return at - i;
    }

    std::vector<Pair> folders_, names_;
    std::vector<std::string> keep_;
};

}  // namespace rv::scrub
