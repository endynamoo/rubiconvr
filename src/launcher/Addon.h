#pragma once

// The DLSS add-on (docs/INSTALL.md): the one part of the mod that is not in the download, because NVIDIA's files in it are not ours to give out
// with our own. The player picks DLSS on Home, and it is fetched from the release of the very version that is installed:
// RubiconVR-v<version>-DLSS.zip. Rules, each with a check in tests/addon_selftest.cpp:
// - The network is Update.h's, nothing new: https, GitHub's hosts, our own repository, the SHA-256 out of the release's SHA256SUMS.txt,
//   GitHub's own hash when it gives one, the size GitHub names, and a limit.
// - Nothing is written before the zip is right. It must hold exactly the files of install::kDlssFiles, each once and nothing else, under these very names.
// - They go into a new folder of ours first and are read back. Then the old ones are set aside, the new ones moved in, and all is put back if one
//   of them fails. rubiconvr_dlss.dll goes last: it is what the mod looks for, so half an add-on is never used.
// - DLSS-FILES.txt, written here, says which version it is of and each file's hash: that is how a damaged one and one of an older version are known.
// - Files that were put there by hand (no DLSS-FILES.txt) are used as they are, and nothing is fetched.
// No Windows code: the files, the log and the network are behind Install.h's and Update.h's interfaces.

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "launcher/Archive.h"
#include "launcher/Install.h"
#include "launcher/InstallFiles.h"
#include "launcher/Update.h"

namespace rv::addon {

// NVIDIA's DLL alone is 59 MB (v310.9.16) and hardly gets smaller in a zip.
inline constexpr size_t kMaxZip = 96u << 20;
inline constexpr archive::Limits kLimits = {kMaxZip, 16, 96u << 20, 128u << 20};

// --- Is it there? ------------------------------------------------------------------------------------------

enum class State {
    Absent,
    Whole,
    Damaged,  // a file is missing or changed
    Other,    // of another version of the mod
};
struct Seen {
    State state = State::Absent;
    bool byHand = false;   // no DLSS-FILES.txt: somebody put it there, or a test build came with it
    std::string version;   // DLSS-FILES.txt's
    std::vector<std::wstring> bad;
};

// In the folder of rubiconvr.asi. Reads every byte of it (60 MB: about a third of a second), so not on the window's thread.
inline Seen Look(install::Files& fs, const std::wstring& dir, const std::string& version) {
    Seen s;
    std::string text;
    if (fs.Read(dir + install::kDlssRecord, &text)) {
        const install::FileList list = install::ParseFileList(text);
        if (!list.ok) {
            s.state = State::Damaged;
            s.bad = {install::kDlssRecord};
            return s;
        }
        s.version = list.version;
        for (const wchar_t* const name : install::kDlssFiles) {
            const install::ListedFile* f = list.Find(name);
            if (!f || install::StateOf(fs, dir + name, f->sha256) != install::State::Whole) s.bad.push_back(name);
        }
        s.state = list.version != version ? State::Other : s.bad.empty() ? State::Whole : State::Damaged;
        return s;
    }
    if (!fs.Exists(dir + install::kDlssFile)) return s;
    // A test build has our part inside rubiconvr.asi; its own list of files names NVIDIA's.
    bool listed = false;
    if (fs.Read(dir + install::kListFile, &text)) listed = install::ParseFileList(text).Find(install::kDlssFile) != nullptr;
    s.byHand = listed || fs.Exists(dir + install::kDlssModFile);
    if (s.byHand) s.state = State::Whole;
    return s;
}

// --- Getting it ----------------------------------------------------------------------------------------------

struct Package {
    bool ok = false;
    std::string error, version;
    std::map<std::wstring, std::string> bytes;  // by the names in install::kDlssFiles
};

// Unpacks the zip in memory and holds it against the hash and the list of names.
inline Package Open(const std::string& zip, const std::string& expectSha256, const std::string& version) {
    Package p;
    const auto fail = [&](std::string why) {  // a copy: it may be p's own
        p = {};
        p.error = why;
        return p;
    };
    if (!install::IsHex64(expectSha256)) return fail("the release gives no SHA-256");
    if (archive::Sha256Hex(zip) != expectSha256) return fail("the zip's SHA-256 is not the release's");
    const archive::Zip read = archive::ReadZip(zip, kLimits);
    if (!read.error.empty()) return fail(read.error);
    for (const archive::Entry& e : read.entries) {
        if (e.directory) continue;
        const std::wstring path = install::SafeRelative(e.name);
        const auto ours = std::find_if(std::begin(install::kDlssFiles), std::end(install::kDlssFiles), [&](const wchar_t* name) { return !path.empty() && install::Lower(name) == install::Lower(path); });
        if (ours == std::end(install::kDlssFiles)) return fail("a file in the zip that does not belong to the add-on: " + e.name);
        if (p.bytes.count(*ours)) return fail("a file twice in the zip: " + e.name);
        std::string error;
        if (!archive::ExtractEntry(zip, e, &p.bytes[*ours], &error)) return fail(error);
        if (p.bytes[*ours].empty()) return fail("an empty file in the zip: " + e.name);
    }
    for (const wchar_t* const name : install::kDlssFiles) {
        if (!p.bytes.count(name)) return fail("the zip lacks " + install::NarrowAscii(name));
    }
    p.version = version;
    p.ok = true;
    return p;
}

inline Package Fetch(update::Http& http, install::Log& log, const update::Release& release, bool (*progress)(void*, size_t, size_t) = nullptr,
                     void* context = nullptr) {
    Package p;
    const auto fail = [&](std::string why) {  // a copy: it may be p's own
        p = {};
        p.error = why;
        log.Line("dlss: the download is not used: " + why);
        return p;
    };
    if (release.dlss.empty() || !release.sums || release.draft) return fail("this release has no DLSS add-on with a hash");
    const update::GotFile zip = update::GetWhole(http, log, release.tag, release.dlss, release.dlssSize, release.dlssDigest, kMaxZip, progress, context);
    if (!zip.ok) return fail(zip.error);
    p = Open(zip.bytes, zip.sha, update::Plain(release.tag));
    if (!p.ok) return fail(p.error);
    log.Line("dlss: " + release.dlss + ": " + std::to_string(zip.bytes.size()) + " bytes, SHA-256 " + zip.sha + ", its " + std::to_string(p.bytes.size()) + " files as they should be");
    return p;
}

// --- Putting it in, and taking it off ---------------------------------------------------------------------------

// As FILES.txt is written (tools/make_package.ps1), so that the same reader takes it.
inline std::string RecordText(const Package& p) {
    std::string t = "Rubicon Eyes " + p.version + " (https://github.com/endynamoo/rubiconvr): the DLSS add-on. RubiconVR.exe wrote this list when it put the files in.\r\n\r\n";
    for (const wchar_t* const name : install::kDlssFiles) t += install::NarrowAscii(name) + "\r\n    SHA-256   " + archive::Sha256Hex(p.bytes.at(name)) + "\r\n";
    return t;
}

struct Placed {
    bool ok = false;
    std::string error;
    bool cannotWrite = false;
};

// Into `dir`, the folder of rubiconvr.asi. Not while the game runs: it has these files open.
inline Placed Place(install::Files& fs, install::Log& log, const Package& package, const std::wstring& dir) {
    Placed r;
    const auto fail = [&](const std::string& why) {
        r.error = why;
        log.Line("dlss: failed: " + why);
        return r;
    };
    if (!package.ok) return fail("no checked add-on");
    if (dir.empty() || dir.back() != L'\\') return fail("no folder");
    const std::wstring staging = dir + install::kDlssStaging, aside = dir + install::kDlssAside;
    // The record first: with a part of the files in, it says what is still missing.
    std::vector<std::pair<std::wstring, std::string>> files = {{install::kDlssRecord, RecordText(package)}};
    for (const wchar_t* const name : install::kDlssFiles) files.emplace_back(name, package.bytes.at(name));

    // What a crash may have left there goes first: the folder is new.
    if (!fs.RemoveTree(staging) || !fs.RemoveTree(aside) || !fs.MakeDirs(staging)) {
        r.cannotWrite = true;
        return fail("the folder cannot be written to");
    }
    for (const auto& [name, data] : files) {
        std::string back;
        if (!fs.MakeDirs(install::ParentOf(staging + name)) || !fs.Write(staging + name, data) || !fs.Read(staging + name, &back) || back != data) {
            fs.RemoveTree(staging);
            return fail("could not write " + install::NarrowAscii(name) + " (is the disk full?)");
        }
    }

    std::vector<std::wstring> away, in;
    const auto rollBack = [&](const std::string& why) {
        log.Line("dlss: putting everything back: " + why);
        for (auto it = in.rbegin(); it != in.rend(); ++it) {
            if (!fs.Remove(dir + *it)) log.Line("dlss: COULD NOT REMOVE " + install::NarrowAscii(*it));
        }
        bool all = true;
        for (auto it = away.rbegin(); it != away.rend(); ++it) {
            if (!fs.Move(aside + *it, dir + *it)) {
                all = false;
                log.Line("dlss: COULD NOT PUT BACK " + install::NarrowAscii(*it) + ": it is in the folder rubiconvr-update-dlss-old");
            }
        }
        fs.RemoveTree(staging);
        if (all) fs.RemoveTree(aside);
        return fail(why);
    };
    // Out in the opposite order: the mod's part first, the record last.
    for (auto it = files.rbegin(); it != files.rend(); ++it) {
        if (!fs.Exists(dir + it->first)) continue;
        if (!fs.MakeDirs(install::ParentOf(aside + it->first)) || !fs.Move(dir + it->first, aside + it->first)) {
            return rollBack("could not set aside " + install::NarrowAscii(it->first) + " (is it in use?)");
        }
        away.push_back(it->first);
    }
    for (const auto& [name, data] : files) {
        if (!fs.MakeDirs(install::ParentOf(dir + name)) || !fs.Move(staging + name, dir + name)) return rollBack("could not put in " + install::NarrowAscii(name));
        in.push_back(name);
    }
    // Looked at once more where they lie now: a virus scanner may have taken one at once.
    for (const auto& [name, data] : files) {
        std::string back;
        if (!fs.Read(dir + name, &back) || back != data) return rollBack(install::NarrowAscii(name) + " was gone or changed right after it was put in (a virus scanner?)");
    }
    fs.RemoveTree(staging);
    fs.RemoveTree(aside);
    log.Line("dlss: version " + package.version + " is in, " + std::to_string(files.size()) + " files");
    r.ok = true;
    return r;
}

// Its files in `dir`, whole paths, also those put there by hand: the names can be nothing else's in the mod's own folder.
inline std::vector<std::wstring> There(install::Files& fs, const std::wstring& dir) {
    std::vector<std::wstring> out;
    for (auto it = std::rbegin(install::kDlssFiles); it != std::rend(install::kDlssFiles); ++it) {  // the mod's part first
        if (fs.Exists(dir + *it)) out.push_back(dir + *it);
    }
    if (fs.Exists(dir + install::kDlssRecord)) out.push_back(dir + install::kDlssRecord);
    return out;
}

// One of an older version goes with that version.
inline bool Remove(install::Files& fs, install::Log& log, const std::wstring& dir) {
    bool all = true;
    for (const std::wstring& path : There(fs, dir)) {
        if (!fs.Remove(path)) all = false, log.Line("dlss: could not remove " + install::NarrowAscii(install::NameOf(path)));
    }
    all = fs.RemoveTree(dir + install::kDlssStaging) && fs.RemoveTree(dir + install::kDlssAside) && all;
    if (all) log.Line("dlss: the add-on is off");
    return all;
}

}  // namespace rv::addon
