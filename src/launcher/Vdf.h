#pragma once

// Steam's text key-value files (KeyValues, ".vdf"/".acf"): libraryfolders.vdf lists the Steam
// libraries and the apps in each; appmanifest_<appid>.acf names an app's folder under
// steamapps\common. A small parser and the two lookups the launcher needs, with no Windows code so
// tests/launcher_selftest.cpp covers them. Strings stay UTF-8, as Steam writes them.
// Written for Rubicon Eyes; the search order (Steam's own folder, then every "path" of
// libraryfolders.vdf, then each library's appmanifest "installdir") follows Genkō: Fallen Tsushima's
// launcher (endynamoo/tsushimavr, MIT, same author), src/launcher/Launcher.cpp FindGame at
// commit 088f0ed6b.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rv::vdf {

struct Node {
    std::string key;
    std::string value;            // a string pair's value (empty for an object)
    bool object = false;          // "key" { ... }
    std::vector<Node> children;   // an object's pairs, in file order

    // The first child whose key matches, ignoring ASCII case (Steam's keys vary: "LibraryFolders",
    // "libraryfolders"). nullptr when none.
    const Node* Child(std::string_view name) const {
        for (const Node& child : children) {
            if (child.key.size() != name.size()) continue;
            bool same = true;
            for (size_t i = 0; i < name.size() && same; ++i) {
                same = Lower(child.key[i]) == Lower(name[i]);
            }
            if (same) return &child;
        }
        return nullptr;
    }

    static char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }
};

namespace detail {

enum class Token { End, String, Open, Close, Error };

struct Lexer {
    std::string_view text;
    size_t at = 0;

    void SkipSpaceAndComments() {
        if (at == 0 && text.starts_with("\xEF\xBB\xBF")) at = 3;  // a UTF-8 byte-order mark
        for (;;) {
            while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\r' ||
                                        text[at] == '\n')) {
                ++at;
            }
            if (at + 1 < text.size() && text[at] == '/' && text[at + 1] == '/') {
                while (at < text.size() && text[at] != '\n') ++at;
                continue;
            }
            return;
        }
    }

    // The next token; a String's text in `out`. Conditions ("[$WIN32]") after a token are skipped.
    Token Next(std::string& out) {
        SkipSpaceAndComments();
        if (at >= text.size()) return Token::End;
        const char c = text[at];
        if (c == '{') { ++at; return Token::Open; }
        if (c == '}') { ++at; return Token::Close; }
        out.clear();
        if (c == '"') {
            ++at;
            while (at < text.size() && text[at] != '"') {
                char ch = text[at++];
                if (ch == '\\' && at < text.size()) {
                    const char e = text[at++];
                    ch = e == 'n' ? '\n' : e == 't' ? '\t' : e;  // \\ \" and the rest as themselves
                }
                out += ch;
            }
            if (at >= text.size()) return Token::Error;  // no closing quote
            ++at;
        } else {
            while (at < text.size() && text[at] != ' ' && text[at] != '\t' && text[at] != '\r' &&
                   text[at] != '\n' && text[at] != '{' && text[at] != '}' && text[at] != '"') {
                out += text[at++];
            }
        }
        SkipCondition();
        return Token::String;
    }

    void SkipCondition() {
        const size_t save = at;
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) ++at;
        if (at < text.size() && text[at] == '[') {
            while (at < text.size() && text[at] != ']' && text[at] != '\n') ++at;
            if (at < text.size() && text[at] == ']') { ++at; return; }
        }
        at = save;
    }
};

// Reads pairs into `into` until '}' (inside an object) or the end (at the top). False on bad input.
inline bool ParsePairs(Lexer& lexer, Node& into, bool top, int depth) {
    if (depth > 64) return false;
    std::string key;
    std::string value;
    for (;;) {
        const Token t = lexer.Next(key);
        if (t == Token::End) return top;
        if (t == Token::Close) return !top;
        if (t != Token::String) return false;
        const Token v = lexer.Next(value);
        Node node;
        node.key = key;
        if (v == Token::String) {
            node.value = value;
        } else if (v == Token::Open) {
            node.object = true;
            if (!ParsePairs(lexer, node, false, depth + 1)) return false;
        } else {
            return false;
        }
        into.children.push_back(std::move(node));
    }
}

}  // namespace detail

// The whole file as one object node (its children are the top-level pairs); nullopt when malformed.
inline std::optional<Node> Parse(std::string_view text) {
    detail::Lexer lexer{text};
    Node root;
    root.object = true;
    if (!detail::ParsePairs(lexer, root, true, 0)) return std::nullopt;
    return root;
}

}  // namespace rv::vdf

namespace rv::steam {

// A folder path as Windows writes it: backslashes, one trailing backslash. Empty stays empty.
inline std::string NormalizeFolder(std::string path) {
    for (char& c : path) {
        if (c == '/') c = '\\';
    }
    if (!path.empty() && path.back() != '\\') path += '\\';
    return path;
}

inline bool SameFolder(const std::string& a, const std::string& b) {
    const std::string x = NormalizeFolder(a);
    const std::string y = NormalizeFolder(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i) {
        if (vdf::Node::Lower(x[i]) != vdf::Node::Lower(y[i])) return false;
    }
    return true;
}

// The Steam libraries to look in for `appId`, each normalized: those whose "apps" list names the
// app first, then the other libraries, then Steam's own folder (`steamRoot`) if not listed yet.
// Both the current format ("0" { "path" "..." "apps" {...} }) and the old one ("1" "D:\\Lib") are
// read; a malformed or missing file gives Steam's own folder alone.
inline std::vector<std::string> LibraryFolders(std::string_view libraryFoldersVdf, std::string_view appId,
                                               const std::string& steamRoot) {
    std::vector<std::string> withApp;
    std::vector<std::string> others;
    if (const std::optional<vdf::Node> root = vdf::Parse(libraryFoldersVdf)) {
        const vdf::Node* list = root->Child("libraryfolders");
        if (list && list->object) {
            for (const vdf::Node& entry : list->children) {
                if (entry.key.empty() || entry.key.find_first_not_of("0123456789") != std::string::npos) {
                    continue;  // "TimeNextStatsReport", "ContentStatsID" in the old format
                }
                std::string path;
                bool listsApp = false;
                if (entry.object) {
                    if (const vdf::Node* p = entry.Child("path"); p && !p->object) path = p->value;
                    if (const vdf::Node* apps = entry.Child("apps"); apps && apps->object) {
                        listsApp = apps->Child(appId) != nullptr;
                    }
                } else {
                    path = entry.value;
                }
                if (path.empty()) continue;
                (listsApp ? withApp : others).push_back(NormalizeFolder(path));
            }
        }
    }
    std::vector<std::string> out;
    auto add = [&out](const std::string& folder) {
        for (const std::string& have : out) {
            if (SameFolder(have, folder)) return;
        }
        out.push_back(NormalizeFolder(folder));
    };
    for (const std::string& f : withApp) add(f);
    for (const std::string& f : others) add(f);
    if (!steamRoot.empty()) add(steamRoot);
    return out;
}

// appmanifest_<id>.acf's AppState/installdir (the folder's name under steamapps\common), or empty.
// Names with a path separator or ".." are refused (a manifest is outside data).
inline std::string ManifestInstallDir(std::string_view acf) {
    const std::optional<vdf::Node> root = vdf::Parse(acf);
    if (!root) return {};
    const vdf::Node* state = root->Child("AppState");
    if (!state || !state->object) return {};
    const vdf::Node* dir = state->Child("installdir");
    if (!dir || dir->object) return {};
    const std::string& name = dir->value;
    if (name.empty() || name == "." || name.find("..") != std::string::npos ||
        name.find_first_of("\\/:") != std::string::npos) {
        return {};
    }
    return name;
}

}  // namespace rv::steam
