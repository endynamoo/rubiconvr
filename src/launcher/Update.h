#pragma once

// Newer versions (docs/INSTALL.md): what GitHub's public list of releases says, what is new in it, and
// the download with its checks. Rules, each with a check in tests/update_selftest.cpp:
// - Nothing is asked of the network unless the player pressed the button or ticked the box.
// - The one source is this project's releases on GitHub, over https. The address of the download is made
//   here from the tag and the file's name, never taken from the answer.
// - The zip's SHA-256 is taken from the release's own SHA256SUMS.txt; GitHub's own hash of the file must
//   say the same when it gives one, and the size must be the one GitHub names.
// - Never an older version, never the same one again (that is Repair).
// - No network, or no answer: one line that says so, and everything else goes on.
// No Windows code: the network is behind an interface (UpdateWin.h has the real one).
//
// The versions' order, the list of releases and the check of the hosts are adapted from Genkō: Fallen Tsushima
// (endynamoo/tsushimavr, MIT, same author), src/launcher/Installer.h at commit b6a942f47.

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "launcher/Archive.h"
#include "launcher/Install.h"
#include "launcher/Json.h"

namespace rv::update {

inline constexpr const char* kApiHost = "api.github.com";
inline constexpr const char* kDownloadHost = "github.com";
inline constexpr const char* kReleasesPath = "/repos/endynamoo/rubiconvr/releases?per_page=30";
inline constexpr const char* kDownloadPath = "/endynamoo/rubiconvr/releases/download/";
inline constexpr const wchar_t* kReleasesPage = L"https://github.com/endynamoo/rubiconvr/releases";
// Who asks: the program's name and nothing else (no version, no PC, no person).
inline constexpr const wchar_t* kUserAgent = L"RubiconVR-Launcher";
inline constexpr const char* kSumsFile = "SHA256SUMS.txt";
inline constexpr size_t kMaxAnswer = 4u << 20;
inline constexpr size_t kMaxZip = 64u << 20;
// launcher.ini: look for a newer version each time the launcher opens. Off until the player ticks it.
inline constexpr const char* kCheckKey = "update_check";

// --- Names that may go into an address ------------------------------------------------------------

inline bool SafeName(std::string_view s, size_t most = 100) {
    if (s.empty() || s.size() > most || s == "." || s == "..") return false;
    return std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
    });
}

// GitHub's own hosts: the list, the download page, and where it sends a release's file.
inline bool HostAllowed(std::string host) {
    for (char& c : host) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return host == kApiHost || host == kDownloadHost || host == "objects.githubusercontent.com" ||
           host == "release-assets.githubusercontent.com";
}

// "https://host/..." -> host; empty for anything else, also when a name or a port comes with the host.
inline std::string HttpsHost(const std::string& url) {
    constexpr std::string_view scheme = "https://";
    if (!url.starts_with(scheme)) return {};
    const size_t end = url.find('/', scheme.size());
    const std::string host = url.substr(scheme.size(), end == std::string::npos ? std::string::npos : end - scheme.size());
    return host.find_first_of("@:?#\\ ") == std::string::npos ? host : std::string{};
}

// --- Versions -----------------------------------------------------------------------------------------

struct Version {
    bool ok = false;
    int part[3] = {};
    std::string pre;  // "rc1", or empty for a final one
};

// "v0.1.0", "0.1.0", "v0.1.0-rc1".
inline Version ParseVersion(std::string_view tag) {
    Version v;
    size_t at = !tag.empty() && (tag[0] == 'v' || tag[0] == 'V') ? 1 : 0;
    for (int i = 0; i < 3; ++i) {
        int digits = 0;
        while (at < tag.size() && tag[at] >= '0' && tag[at] <= '9') {
            v.part[i] = v.part[i] * 10 + (tag[at++] - '0');
            if (++digits > 6) return {};
        }
        if (!digits) return {};
        if (i < 2 && (at >= tag.size() || tag[at++] != '.')) return {};
    }
    if (at < tag.size()) {
        if (tag[at] != '-' || at + 1 == tag.size() || !SafeName(tag.substr(at + 1), 40)) return {};
        v.pre = std::string(tag.substr(at + 1));
    }
    v.ok = true;
    return v;
}

// "0.1.0-rc1" as FILES.txt and the launcher write it: the tag without its v.
inline std::string Plain(std::string_view tag) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.remove_prefix(1);
    return std::string(tag);
}

// How far the mod is, out of the version, so that it cannot say another number: "0.1.0-rc2" is "Alpha release candidate 2".
inline std::wstring StageOf(std::string_view version) {
    const Version v = ParseVersion(version);
    std::wstring s = L"Alpha";
    if (v.pre.size() > 2 && v.pre.starts_with("rc")) s += L" release candidate " + std::wstring(v.pre.begin() + 2, v.pre.end());
    return s;
}

// The releases' names, as the owner gives them: the Alpha was "Another Fried Merc", and 0.1.2 is where Coral Eyes and Coral Vision came together. A later 0.1 keeps
// the last one, and 0.2 has none until it gets its own here.
inline std::wstring ReleaseName(std::string_view version) {
    const Version v = ParseVersion(version);
    if (v.ok && v.part[0] == 0 && v.part[1] == 1) return v.part[2] >= 2 ? L"Coral Convergence" : L"Another Fried Merc";
    return {};
}
// "v0.1.0: Another Fried Merc", for the front page (the owner, 2026-12-24)
inline std::wstring TitleOf(std::string_view version) {
    std::wstring s;
    for (const char c : Plain(version)) s += static_cast<wchar_t>(static_cast<unsigned char>(c));
    if (ParseVersion(version).ok) s = L"v" + s;
    const std::wstring name = ReleaseName(version);
    return name.empty() ? s : s + L": " + name;
}

// -1, 0 or 1. A final version comes after its candidates; "rc10" after "rc9".
inline int Compare(const Version& a, const Version& b) {
    for (int i = 0; i < 3; ++i) {
        if (a.part[i] != b.part[i]) return a.part[i] < b.part[i] ? -1 : 1;
    }
    if (a.pre.empty() != b.pre.empty()) return a.pre.empty() ? 1 : -1;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto number = [&](const std::string& s, size_t& k) {
        while (k < s.size() && s[k] == '0') ++k;
        const size_t from = k;
        while (k < s.size() && digit(s[k])) ++k;
        return s.substr(from, k - from);
    };
    size_t i = 0, j = 0;
    while (i < a.pre.size() && j < b.pre.size()) {
        if (digit(a.pre[i]) && digit(b.pre[j])) {
            const std::string x = number(a.pre, i), y = number(b.pre, j);
            if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
            if (x != y) return x < y ? -1 : 1;
            continue;
        }
        if (a.pre[i] != b.pre[j]) return a.pre[i] < b.pre[j] ? -1 : 1;
        ++i;
        ++j;
    }
    return i < a.pre.size() ? 1 : j < b.pre.size() ? -1 : 0;
}

// --- The list of releases -------------------------------------------------------------------------------

struct Release {
    std::string tag;      // "v0.2.0"
    std::string notes;    // what the maintainer wrote (Markdown)
    std::string zip;      // "RubiconVR-v0.2.0.zip"; empty: this release has none
    long long size = -1;  // the zip's
    std::string digest;   // GitHub's own SHA-256 of the zip, when it gives one
    bool sums = false;    // SHA256SUMS.txt is there
    bool draft = false;
    // The DLSS add-on (Addon.h), "RubiconVR-v0.2.0-DLSS.zip"; empty: this release has none.
    std::string dlss, dlssDigest;
    long long dlssSize = -1;
};

// "sha256:<hex>" -> the hex in lower case, or empty.
inline std::string DigestSha256(const std::string& digest) {
    if (!digest.starts_with("sha256:")) return {};
    std::string hex = digest.substr(7);
    for (char& c : hex) c = static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
    return install::IsHex64(hex) ? hex : std::string{};
}

inline std::vector<Release> ParseReleases(const std::string& text, std::string* error) {
    std::vector<Release> out;
    json::Value root;
    if (!json::Parse(text, &root, error)) return out;
    if (!root.IsArray()) {
        *error = "the answer is not a list of releases";
        return out;
    }
    for (const json::Value& r : root.items) {
        Release rel;
        rel.tag = r["tag_name"].text;
        if (!SafeName(rel.tag, 64) || !ParseVersion(rel.tag).ok) continue;
        rel.notes = r["body"].text;
        rel.draft = r["draft"].IsTrue();
        const std::string wanted = "RubiconVR-" + rel.tag + ".zip", addon = "RubiconVR-" + rel.tag + "-DLSS.zip";
        for (const json::Value& a : r["assets"].items) {
            const std::string& name = a["name"].text;
            if (name == kSumsFile) rel.sums = true;
            if (name == addon) rel.dlss = name, rel.dlssSize = a["size"].Integer(), rel.dlssDigest = DigestSha256(a["digest"].text);
            if (name != wanted) continue;
            rel.zip = name;
            rel.size = a["size"].Integer();
            rel.digest = DigestSha256(a["digest"].text);
        }
        out.push_back(std::move(rel));
    }
    return out;
}

inline bool Installable(const Release& r) {
    return !r.draft && !r.zip.empty() && r.sums && r.size > 0 && r.size <= static_cast<long long>(kMaxZip);
}

// The installable releases after `version`, newest first.
inline std::vector<Release> Newer(const std::vector<Release>& releases, const std::string& version) {
    std::vector<Release> out;
    const Version have = ParseVersion(version);
    if (!have.ok) return out;
    for (const Release& r : releases) {
        if (Installable(r) && Compare(ParseVersion(r.tag), have) > 0) out.push_back(r);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Release& a, const Release& b) { return Compare(ParseVersion(a.tag), ParseVersion(b.tag)) > 0; });
    return out;
}

// The very version that is installed (for Repair), or nothing.
inline const Release* Same(const std::vector<Release>& releases, const std::string& version) {
    for (const Release& r : releases) {
        if (Installable(r) && Plain(r.tag) == version) return &r;
    }
    return nullptr;
}

// --- What is new, for reading ----------------------------------------------------------------------------

// At most `most` bytes, never cut inside a letter (UTF-8).
inline std::string Cut(std::string s, size_t most) {
    if (s.size() <= most) return s;
    while (most > 0 && (static_cast<unsigned char>(s[most]) & 0xC0) == 0x80) --most;
    s.resize(most);
    return s;
}

// The maintainer's notes as plain lines (UTF-8): Markdown's marks go, a link keeps its words, pictures and HTML go, an
// item of a list begins with "- ". At most `most` lines; "..." says that there is more.
inline std::vector<std::string> NoteLines(const std::string& markdown, size_t most) {
    std::vector<std::string> lines;
    bool code = false;
    for (size_t at = 0; at < markdown.size();) {
        size_t end = markdown.find('\n', at);
        if (end == std::string::npos) end = markdown.size();
        std::string line = markdown.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        const size_t start = line.find_first_not_of(" \t");
        line = start == std::string::npos ? std::string{} : line.substr(start);
        if (line.starts_with("```")) {
            code = !code;
            continue;
        }
        std::string out;
        if (code) {
            out = line;
        } else {
            if (line.find_first_not_of("-=*_|: ") == std::string::npos) continue;  // empty, a rule, a table's rule
            const size_t head = line.find_first_not_of('#');
            if (head != std::string::npos && head > 0 && line[head] == ' ') line = line.substr(head + 1);
            while (line.starts_with("> ")) line = line.substr(2);
            const bool item = line.starts_with("- ") || line.starts_with("* ") || line.starts_with("+ ");
            if (item) line = line.substr(2);
            for (size_t i = 0; i < line.size();) {
                const char c = line[i];
                const bool picture = c == '!' && i + 1 < line.size() && line[i + 1] == '[';
                if (c == '[' || picture) {
                    const size_t open = i + (picture ? 1 : 0);
                    const size_t close = line.find("](", open);
                    const size_t last = close == std::string::npos ? close : line.find(')', close);
                    if (last != std::string::npos) {
                        if (!picture) out += line.substr(open + 1, close - open - 1);
                        i = last + 1;
                        continue;
                    }
                }
                if (c == '<') {
                    if (const size_t close = line.find('>', i); close != std::string::npos) {
                        i = close + 1;
                        continue;
                    }
                }
                if (c != '*' && c != '`') out += c;
                ++i;
            }
            if (out.find_first_not_of(' ') == std::string::npos) continue;
            if (item) out = "- " + out;
        }
        if (out.empty()) continue;
        if (lines.size() == most) {
            lines.push_back("...");
            break;
        }
        lines.push_back(Cut(std::move(out), 400));
    }
    return lines;
}

// --- The network ------------------------------------------------------------------------------------------

struct Http {
    virtual ~Http() = default;
    // GET https://host/path. False with `error` on any failure, an answer other than 200, more than `limit` bytes, or a
    // redirect to a host HostAllowed refuses. `progress` gets the bytes so far and all of them (0: unknown); false from it stops.
    virtual bool Get(const std::string& host, const std::string& path, size_t limit, std::string* body, std::string* error,
                     bool (*progress)(void* context, size_t done, size_t total) = nullptr, void* context = nullptr) = 0;
};

struct Found {
    bool ok = false;                // GitHub answered
    std::string error;              // for the log
    std::vector<Release> newer;     // newest first; empty: this is the newest
    bool hasSame = false;
    Release same;                   // the installed version's own release
};

inline Found Look(Http& http, install::Log& log, const std::string& version) {
    Found f;
    std::string body;
    log.Line("update: asking https://" + std::string(kApiHost) + kReleasesPath);
    if (!http.Get(kApiHost, kReleasesPath, kMaxAnswer, &body, &f.error)) {
        log.Line("update: no answer: " + f.error);
        return f;
    }
    const std::vector<Release> all = ParseReleases(body, &f.error);
    if (!f.error.empty()) {
        log.Line("update: the answer does not read: " + f.error);
        return f;
    }
    f.ok = true;
    f.newer = Newer(all, version);
    if (const Release* same = Same(all, version)) {
        f.hasSame = true;
        f.same = *same;
    }
    log.Line("update: " + std::to_string(all.size()) + " release(s); this is " + version + "; " +
             (f.newer.empty() ? "nothing newer" : "newest " + f.newer.front().tag));
    return f;
}

// SHA256SUMS.txt: "<hex>  <name>" lines. The hash of `name`, or empty when it is not there exactly once.
inline std::string SumOf(std::string_view text, std::string_view name) {
    std::string found;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*') || line.substr(66) != name) continue;
        std::string hex(line.substr(0, 64));
        for (char& c : hex) c = static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
        if (!install::IsHex64(hex) || !found.empty()) return {};
        found = hex;
    }
    return found;
}

// One file of a release, whole and with the hash the release's own list gives it. Into memory: nothing is on the disk yet.
struct GotFile {
    bool ok = false;
    std::string error, bytes, sha;
};
inline GotFile GetWhole(Http& http, install::Log& log, const std::string& tag, const std::string& name, long long size, const std::string& digest, size_t most,
                      bool (*progress)(void*, size_t, size_t) = nullptr, void* context = nullptr) {
    GotFile a;
    const auto fail = [&](const std::string& why) {
        a = {};
        a.error = why;
        return a;
    };
    if (!SafeName(tag, 64) || !SafeName(name) || size <= 0) return fail("this release has no zip with hashes");
    if (size > static_cast<long long>(most)) return fail("it is larger than allowed");
    const std::string folder = kDownloadPath + tag + "/";
    std::string sums, error;
    if (!http.Get(kDownloadHost, folder + kSumsFile, 64u << 10, &sums, &error)) return fail("its list of hashes: " + error);
    const std::string sha = SumOf(sums, name);
    if (sha.empty()) return fail("its list of hashes does not name " + name);
    if (!digest.empty() && digest != sha) return fail("its list of hashes and GitHub's own hash are not the same");
    log.Line("update: getting https://" + std::string(kDownloadHost) + folder + name);
    if (!http.Get(kDownloadHost, folder + name, most, &a.bytes, &error, progress, context)) return fail(error);
    if (static_cast<long long>(a.bytes.size()) != size) return fail("it is " + std::to_string(a.bytes.size()) + " bytes, not " + std::to_string(size));
    a.sha = sha;
    a.ok = true;
    return a;
}

struct Download {
    bool ok = false;
    std::string error;
    install::Package package;  // unpacked and checked, in memory; nothing on the disk yet
};

inline Download Fetch(Http& http, install::Log& log, const Release& release, bool (*progress)(void*, size_t, size_t) = nullptr,
                      void* context = nullptr) {
    Download d;
    const auto fail = [&](std::string why) {  // a copy: it may be the package's own, which goes
        d.ok = false;
        d.package = {};
        d.error = why;
        log.Line("update: the download is not used: " + why);
        return d;
    };
    if (!Installable(release)) return fail("this release has no zip with hashes");
    const GotFile zip = GetWhole(http, log, release.tag, release.zip, release.size, release.digest, kMaxZip, progress, context);
    if (!zip.ok) return fail(zip.error);
    d.package = install::OpenPackage(zip.bytes, zip.sha, Plain(release.tag));
    if (!d.package.ok) return fail(d.package.error);
    d.ok = true;
    log.Line("update: " + release.zip + ": " + std::to_string(zip.bytes.size()) + " bytes, SHA-256 " + zip.sha + ", " +
             std::to_string(d.package.list.files.size()) + " files, all as listed");
    return d;
}

}  // namespace rv::update
