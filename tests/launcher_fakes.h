#pragma once

// For the launcher's self-tests: files kept in memory (with failures on demand), a log, and a zip maker.

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "launcher/Install.h"

namespace rv::fakes {

struct FakeFiles : install::Files {
    std::map<std::wstring, std::pair<std::wstring, std::string>> files;  // lower-case path -> as written, contents
    std::set<std::wstring> dirs;                                         // lower case, with the backslash
    std::set<std::wstring> locked;      // lower case: cannot be moved, replaced or removed
    std::set<std::wstring> unwritable;  // lower-case beginnings: nothing can be written there
    std::set<std::wstring> eaten;       // lower case: vanishes as soon as it is moved in (a virus scanner)
    int movesUntilFailure = -1;         // this many moves work, then one fails
    std::vector<std::wstring> touched;  // every path written, moved, replaced or removed

    static std::wstring Key(const std::wstring& p) { return install::Lower(p); }
    bool Refused(const std::wstring& p) const {
        return std::any_of(unwritable.begin(), unwritable.end(), [&](const std::wstring& u) { return Key(p).starts_with(u); });
    }
    void Put(const std::wstring& path, const std::string& data) {
        files[Key(path)] = {path, data};
        for (std::wstring d = install::ParentOf(path); d.size() > 3; d = install::ParentOf(d.substr(0, d.size() - 1))) dirs.insert(Key(d));
    }
    std::string Text(const std::wstring& path) const {
        const auto it = files.find(Key(path));
        return it == files.end() ? "<none>" : it->second.second;
    }

    bool Exists(const std::wstring& path) override { return files.count(Key(path)) || dirs.count(Key(path)); }
    bool Read(const std::wstring& path, std::string* data) override {
        const auto it = files.find(Key(path));
        if (it == files.end()) return false;
        *data = it->second.second;
        return true;
    }
    bool Write(const std::wstring& path, const std::string& data) override {
        touched.push_back(path);
        if (Refused(path) || !dirs.count(Key(install::ParentOf(path)))) return false;
        files[Key(path)] = {path, data};
        return true;
    }
    bool MakeDirs(const std::wstring& dir) override {
        if (dirs.count(Key(dir))) return true;
        if (Refused(dir)) return false;
        for (std::wstring d = dir; d.size() > 3; d = install::ParentOf(d.substr(0, d.size() - 1))) dirs.insert(Key(d));
        return true;
    }
    bool Move(const std::wstring& from, const std::wstring& to) override {
        touched.push_back(from);
        touched.push_back(to);
        const auto it = files.find(Key(from));
        if (it == files.end() || files.count(Key(to)) || locked.count(Key(from)) || !dirs.count(Key(install::ParentOf(to)))) return false;
        if (movesUntilFailure == 0) {
            movesUntilFailure = -1;
            return false;
        }
        if (movesUntilFailure > 0) --movesUntilFailure;
        const std::string data = it->second.second;
        files.erase(it);
        if (!eaten.count(Key(to))) files[Key(to)] = {to, data};
        return true;
    }
    bool Replace(const std::wstring& from, const std::wstring& to) override {
        if (locked.count(Key(to))) return false;
        files.erase(Key(to));
        return Move(from, to);
    }
    bool Remove(const std::wstring& path) override {
        touched.push_back(path);
        if (locked.count(Key(path))) return false;
        files.erase(Key(path));
        return true;
    }
    bool Any(const std::wstring& dir) const {
        const std::wstring d = Key(dir);
        return std::any_of(files.begin(), files.end(), [&](const auto& f) { return f.first.starts_with(d); }) ||
               std::any_of(dirs.begin(), dirs.end(), [&](const std::wstring& o) { return o != d && o.starts_with(d); });
    }
    bool RemoveEmptyDir(const std::wstring& dir) override {
        if (Any(dir)) return false;
        dirs.erase(Key(dir));
        return true;
    }
    bool RemoveTree(const std::wstring& dir) override {
        const std::wstring d = Key(dir);
        for (const std::wstring& l : locked) {
            if (l.starts_with(d) && files.count(l)) return false;
        }
        for (const auto& f : files) {
            if (f.first.starts_with(d)) touched.push_back(f.second.first);
        }
        std::erase_if(files, [&](const auto& f) { return f.first.starts_with(d); });
        std::erase_if(dirs, [&](const std::wstring& o) { return o.starts_with(d); });
        return true;
    }
    std::vector<std::wstring> Names(const std::wstring& dir) override {
        std::vector<std::wstring> out;
        for (const auto& [key, f] : files) {
            if (install::ParentOf(key) == Key(dir)) out.push_back(install::NameOf(f.first));
        }
        return out;
    }
    std::vector<std::wstring> Folders(const std::wstring& dir) override {
        std::vector<std::wstring> out;
        for (const std::wstring& d : dirs) {
            const std::wstring bare = d.substr(0, d.size() - 1);
            if (install::ParentOf(bare) == Key(dir)) out.push_back(install::NameOf(bare));
        }
        return out;
    }
};

struct TextLog : install::Log {
    std::vector<std::string> lines;
    void Line(const std::string& text) override { lines.push_back(text); }
    bool Has(const std::string& part) const {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    }
};

// A release's FILES.txt as tools/make_package.ps1 writes it.
inline std::string ListText(const std::string& version, const std::vector<std::pair<std::string, std::string>>& files) {
    std::string t = "Rubicon Eyes " + version + " (https://github.com/endynamoo/rubiconvr): every file in this download.\r\nHow to check them: TRUST.md.\r\n\r\n";
    for (const auto& [name, data] : files) {
        t += name + "\r\n    SHA-256   " + archive::Sha256Hex(data) + "\r\n";
        if (name.ends_with(".exe")) t += "    what      Rubicon Eyes launcher, " + version + ", Rubicon Eyes\r\n    signature UNSIGNED\r\n";
    }
    return t;
}

// The files of a made-up release, FILES.txt last.
inline std::vector<std::pair<std::string, std::string>> Release(const std::string& version, std::vector<std::pair<std::string, std::string>> more = {}) {
    std::vector<std::pair<std::string, std::string>> files = {{"LICENSE.txt", "the licence"},
                                                              {"licences\\OpenXR-loader.txt", "its licence"},
                                                              {"rubiconvr.asi", "the mod " + version},
                                                              {"RubiconVR.exe", "the launcher " + version}};
    for (auto& m : more) files.push_back(std::move(m));
    files.push_back({"FILES.txt", ListText(version, files)});
    return files;
}

// A zip with the files stored as they are.
inline std::string MakeZip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, directory;
    const auto u16 = [](std::string& s, unsigned v) {
        s += static_cast<char>(v & 0xFF);
        s += static_cast<char>(v >> 8 & 0xFF);
    };
    const auto u32 = [&](std::string& s, unsigned v) {
        u16(s, v & 0xFFFF);
        u16(s, v >> 16);
    };
    for (const auto& [windows, data] : files) {
        std::string name = windows;
        std::replace(name.begin(), name.end(), '\\', '/');
        const unsigned at = static_cast<unsigned>(out.size()), size = static_cast<unsigned>(data.size()), crc = archive::Crc32(data);
        out += "PK\x03\x04";
        for (unsigned v : {20u, 0u, 0u, 0u, 0u}) u16(out, v);
        for (unsigned v : {crc, size, size}) u32(out, v);
        u16(out, static_cast<unsigned>(name.size()));
        u16(out, 0);
        out += name + data;
        directory += "PK\x01\x02";
        for (unsigned v : {20u, 20u, 0u, 0u, 0u, 0u}) u16(directory, v);
        for (unsigned v : {crc, size, size}) u32(directory, v);
        for (unsigned v : {static_cast<unsigned>(name.size()), 0u, 0u, 0u, 0u}) u16(directory, v);
        u32(directory, 0);
        u32(directory, at);
        directory += name;
    }
    const unsigned start = static_cast<unsigned>(out.size());
    out += directory;
    out += "PK\x05\x06";
    for (unsigned v : {0u, 0u, static_cast<unsigned>(files.size()), static_cast<unsigned>(files.size())}) u16(out, v);
    u32(out, static_cast<unsigned>(directory.size()));
    u32(out, start);
    u16(out, 0);
    return out;
}

}  // namespace rv::fakes
