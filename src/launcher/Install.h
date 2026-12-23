#pragma once

// Installing, checking, repairing, replacing and removing Rubicon Eyes' files (docs/INSTALL.md). Rules kept here,
// each with a check in tests/install_selftest.cpp:
// - Nothing is written before the zip matches its release's SHA-256 and every file in it matches the
//   zip's own FILES.txt, with nothing missing and nothing extra.
// - New files go into a folder of their own first and are read back. Then each old file is moved into a dated folder and
//   the new one into its place; the launcher itself last. If anything fails, everything is put back.
// - Only files that are ours are ever moved or removed (InstallFiles.h). A file that has the name of
//   one of ours in the mod's folder but other contents is left, unless the name can only be ours.
// - Never an older version over a newer one, never into a development build's folder (it has no FILES.txt).
// - The game's own files are never touched. Of the player's, only the game's graphics settings, and
//   those only to put back what they were before Rubicon Eyes.
// No Windows code: the files and the log are behind small interfaces (InstallWin.h has the real ones).
//
// The order of an install (stage, set aside, place, roll back) is adapted from Genkō: Fallen Tsushima
// (endynamoo/tsushimavr, MIT, same author), src/launcher/Installer.h at commit b6a942f47.

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "launcher/Archive.h"
#include "launcher/GraphicsSession.h"
#include "launcher/InstallFiles.h"

namespace rv::install {

struct Log {
    virtual ~Log() = default;
    virtual void Line(const std::string& text) = 0;
};

// Whole paths; a folder's ends in a backslash. Move never replaces a file that is there.
struct Files {
    virtual ~Files() = default;
    virtual bool Exists(const std::wstring& path) = 0;
    virtual bool Read(const std::wstring& path, std::string* data) = 0;
    virtual bool Write(const std::wstring& path, const std::string& data) = 0;
    virtual bool MakeDirs(const std::wstring& dir) = 0;
    virtual bool Move(const std::wstring& from, const std::wstring& to) = 0;
    virtual bool Replace(const std::wstring& from, const std::wstring& to) = 0;  // in one step, over a file that is there
    virtual bool Remove(const std::wstring& path) = 0;          // a file; true if it is gone (or never was)
    virtual bool RemoveEmptyDir(const std::wstring& dir) = 0;   // false when something is in it
    virtual bool RemoveTree(const std::wstring& dir) = 0;       // never follows a link; true if it is gone
    virtual std::vector<std::wstring> Names(const std::wstring& dir) = 0;    // the files in it, not in its folders
    virtual std::vector<std::wstring> Folders(const std::wstring& dir) = 0;  // the folders in it, links left out
};

// --- Are our files whole? ----------------------------------------------------------------------

enum class State { Whole, Missing, Changed };

struct Checked {
    std::wstring path;
    State state = State::Whole;
};

struct Report {
    bool list = false;      // FILES.txt is there and reads
    std::string listError;  // it is there and does not
    std::string version;    // FILES.txt's
    std::vector<Checked> files;
    bool modThere = false;       // rubiconvr.asi
    State sounds = State::Missing;  // the recorded sounds, by their hash
    bool soundsListed = false;      // this release came with them

    std::vector<std::wstring> Bad() const {
        std::vector<std::wstring> bad;
        for (const Checked& f : files) {
            if (f.state != State::Whole) bad.push_back(f.path);
        }
        return bad;
    }
};

inline State StateOf(Files& fs, const std::wstring& path, const std::string& sha256) {
    std::string data;
    if (!fs.Exists(path)) return State::Missing;
    if (!fs.Read(path, &data)) return State::Changed;
    return archive::Sha256Hex(data) == sha256 ? State::Whole : State::Changed;
}

// Reads every file of ours in `dir`, the unpacked folder (a few MB: well under a second).
inline Report Verify(Files& fs, const std::wstring& dir) {
    Report r;
    r.modThere = fs.Exists(dir + launch::kModFile);
    r.sounds = StateOf(fs, dir + kSoundsFile, kSoundsSha256);
    std::string text;
    if (!fs.Read(dir + kListFile, &text)) return r;
    const FileList list = ParseFileList(text);
    if (!list.ok) {
        r.listError = list.error;
        return r;
    }
    r.list = true;
    r.version = list.version;
    for (const ListedFile& f : list.files) {
        r.files.push_back({f.path, StateOf(fs, dir + f.path, f.sha256)});
        if (Lower(f.path) == kSoundsFile) r.soundsListed = true;
    }
    return r;
}

// --- A release's zip ------------------------------------------------------------------------------

struct Package {
    bool ok = false;
    std::string error;
    FileList list;
    std::map<std::wstring, std::string> bytes;  // by the lower-case path, FILES.txt too
    std::map<std::wstring, std::wstring> names; // the same key -> as written
};

// Unpacks `zip` in memory and checks it: its hash, its FILES.txt, every file against it.
inline Package OpenPackage(const std::string& zip, const std::string& expectSha256, const std::string& expectVersion) {
    Package p;
    const auto fail = [&](const std::string& why) {
        p = {};
        p.error = why;
        return p;
    };
    if (!IsHex64(expectSha256)) return fail("the release gives no SHA-256");
    if (archive::Sha256Hex(zip) != expectSha256) return fail("the zip's SHA-256 is not the release's");
    const archive::Zip read = archive::ReadZip(zip);
    if (!read.error.empty()) return fail(read.error);
    for (const archive::Entry& e : read.entries) {
        if (e.directory) continue;
        const std::wstring path = SafeRelative(e.name);
        if (path.empty()) return fail("a name in the zip that is not allowed: " + e.name);
        const std::wstring key = Lower(path);
        if (p.bytes.count(key)) return fail("a file twice in the zip: " + e.name);
        std::string data, error;
        if (!archive::ExtractEntry(zip, e, &data, &error)) return fail(error);
        p.bytes[key] = std::move(data);
        p.names[key] = path;
    }
    const auto list = p.bytes.find(Lower(kListFile));
    if (list == p.bytes.end()) return fail("the zip has no FILES.txt");
    p.list = ParseFileList(list->second);
    if (!p.list.ok) return fail(p.list.error);
    if (p.list.version != expectVersion) return fail("the zip is version " + p.list.version + ", not " + expectVersion);
    for (const ListedFile& f : p.list.files) {
        const auto found = p.bytes.find(Lower(f.path));
        if (found == p.bytes.end()) return fail("the zip lacks a file its list names: " + NarrowAscii(f.path));
        if (archive::Sha256Hex(found->second) != f.sha256) return fail("a file in the zip does not match its list: " + NarrowAscii(f.path));
    }
    if (p.bytes.size() != p.list.files.size() + 1) return fail("the zip holds a file its list does not name");
    if (!p.list.Find(kLauncherFile) || !p.list.Find(launch::kModFile)) {
        return fail("the zip is not Rubicon Eyes (no RubiconVR.exe or rubiconvr.asi)");
    }
    p.ok = true;
    return p;
}

// The same from an unpacked zip: every file FILES.txt names, each as it says. What else lies in the folder is not looked at.
inline Package OpenFolder(Files& fs, const std::wstring& dir) {
    Package p;
    const auto fail = [&](const std::string& why) {
        p = {};
        p.error = why;
        return p;
    };
    std::string text;
    if (!fs.Read(dir + kListFile, &text)) return fail("there is no FILES.txt");
    p.list = ParseFileList(text);
    if (!p.list.ok) return fail(p.list.error);
    for (const ListedFile& f : p.list.files) {
        const std::wstring key = Lower(f.path);
        std::string data;
        if (!fs.Read(dir + f.path, &data)) return fail("missing: " + NarrowAscii(f.path));
        if (archive::Sha256Hex(data) != f.sha256) return fail("not as released: " + NarrowAscii(f.path));
        p.bytes[key] = std::move(data);
        p.names[key] = f.path;
    }
    p.bytes[Lower(kListFile)] = text;
    p.names[Lower(kListFile)] = kListFile;
    if (!p.list.Find(kLauncherFile) || !p.list.Find(launch::kModFile)) return fail("it is not Rubicon Eyes (no RubiconVR.exe or rubiconvr.asi)");
    p.ok = true;
    return p;
}

struct Placed {
    bool ok = false;
    std::string error;
    bool cannotWrite = false;        // the folder refused the very first write
    size_t written = 0, setAside = 0, same = 0;
    bool launcherReplaced = false;   // start the new one
    std::wstring backup;             // where the old files are; empty when there were none
};

// Puts a package into `dir`, the mod's folder: the first install, an update (all that differs, and old files that are no
// longer in the list go) or a repair (the same version). `first`: the folder may be missing, empty or without a list that
// reads; else it must be a release's. `stamp`: "20261224-120000".
inline Placed Place(Files& fs, Log& log, const Package& package, const std::wstring& dir, const std::wstring& stamp, bool first = false) {
    Placed r;
    const auto fail = [&](const std::string& why) {
        r.ok = false;
        r.error = why;
        log.Line("install: failed: " + why);
        return r;
    };
    if (!package.ok) return fail("no checked package");
    if (dir.empty() || dir.back() != L'\\' || !launch::IsBackupName(stamp)) return fail("no folder or no time");

    std::string oldText;
    FileList old;
    if (fs.Read(dir + kListFile, &oldText)) old = ParseFileList(oldText);
    if (!old.ok && !first) return fail("this folder is not a release (no FILES.txt that reads)");

    // What is to be written: what is missing or not the same. The list first (after a crash in the middle it says what
    // should be there, and Repair finishes it), the launcher last.
    std::vector<std::wstring> keys;
    for (const auto& [key, data] : package.bytes) {
        std::string there;
        if (fs.Read(dir + package.names.at(key), &there) && there == data) {
            ++r.same;
        } else {
            keys.push_back(key);
        }
    }
    const auto rank = [](const std::wstring& key) { return key == Lower(kListFile) ? 0 : key == Lower(kLauncherFile) ? 2 : 1; };
    std::stable_sort(keys.begin(), keys.end(), [&](const std::wstring& a, const std::wstring& b) { return rank(a) < rank(b); });
    // Old files the new list no longer has: only those still as they were released.
    std::vector<std::wstring> stale;
    for (const ListedFile& f : old.files) {
        if (!package.bytes.count(Lower(f.path)) && StateOf(fs, dir + f.path, f.sha256) == State::Whole) stale.push_back(f.path);
    }
    log.Line("install: version " + package.list.version + (old.ok ? " over " + old.version : std::string(", the first here")) + ": " + std::to_string(keys.size()) + " file(s) to write, " +
             std::to_string(r.same) + " the same, " + std::to_string(stale.size()) + " no longer used");
    if (keys.empty() && stale.empty()) {
        r.ok = true;
        return r;
    }

    const std::wstring staging = dir + kStagingDir;
    if (!fs.RemoveTree(staging) || !fs.MakeDirs(staging)) {
        r.cannotWrite = true;
        return fail("the folder cannot be written to");
    }
    for (const std::wstring& key : keys) {
        const std::wstring to = staging + package.names.at(key);
        std::string back;
        if (!fs.MakeDirs(ParentOf(to)) || !fs.Write(to, package.bytes.at(key)) || !fs.Read(to, &back) || back != package.bytes.at(key)) {
            fs.RemoveTree(staging);
            return fail("could not write " + NarrowAscii(package.names.at(key)) + " (is the disk full?)");
        }
    }

    const std::wstring backup = dir + BackupFolderName(old.version, stamp) + L"\\";
    std::vector<std::wstring> aside, placed;
    const auto rollBack = [&](const std::string& why) {
        log.Line("install: putting everything back: " + why);
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            if (!fs.Remove(dir + *it)) log.Line("install: COULD NOT REMOVE " + NarrowAscii(*it));
        }
        bool all = true;
        for (auto it = aside.rbegin(); it != aside.rend(); ++it) {
            if (!fs.Move(backup + *it, dir + *it)) {
                all = false;
                log.Line("install: COULD NOT PUT BACK " + NarrowAscii(*it) + ": it is in the folder " + NarrowAscii(NameOf(backup.substr(0, backup.size() - 1))));
            }
        }
        fs.RemoveTree(staging);
        if (all) fs.RemoveTree(backup);
        return fail(why);
    };
    const auto setAside = [&](const std::wstring& path) {
        if (!fs.Exists(dir + path)) return true;
        if (!fs.MakeDirs(ParentOf(backup + path)) || !fs.Move(dir + path, backup + path)) return false;
        aside.push_back(path);
        return true;
    };
    for (const std::wstring& path : stale) {
        if (!setAside(path)) return rollBack("could not set aside " + NarrowAscii(path));
    }
    for (const std::wstring& key : keys) {
        const std::wstring& path = package.names.at(key);
        const bool launcher = key == Lower(kLauncherFile);
        if (!setAside(path)) return rollBack("could not set aside " + NarrowAscii(path) + " (is it in use?)");
        if (!fs.MakeDirs(ParentOf(dir + path)) || !fs.Move(staging + path, dir + path)) return rollBack("could not put in " + NarrowAscii(path));
        placed.push_back(path);
        r.launcherReplaced = r.launcherReplaced || launcher;
        log.Line("install: " + NarrowAscii(path));
    }
    // Looked at once more where they lie now: a virus scanner may have taken one at once.
    for (const std::wstring& path : placed) {
        std::string back;
        if (!fs.Read(dir + path, &back) || back != package.bytes.at(Lower(path))) {
            return rollBack(NarrowAscii(path) + " was gone or changed right after it was put in (a virus scanner?)");
        }
    }
    fs.RemoveTree(staging);
    for (const std::wstring& path : stale) {
        if (const std::wstring parent = ParentOf(path); !parent.empty()) fs.RemoveEmptyDir(dir + parent);
    }
    r.written = placed.size();
    r.setAside = aside.size();
    if (!aside.empty()) r.backup = backup;
    r.ok = true;
    // One folder of old files is kept, this one (the launcher that is running may lie in it).
    for (const std::wstring& name : fs.Folders(dir)) {
        if (IsBackupFolder(name) && !r.backup.empty() && dir + name + L"\\" != backup) {
            log.Line(std::string(fs.RemoveTree(dir + name + L"\\") ? "install: removed " : "install: could not remove ") + NarrowAscii(name));
        }
    }
    log.Line("install: done: " + std::to_string(r.written) + " file(s) in, " + std::to_string(r.setAside) + " set aside");
    return r;
}

// --- Taking it off ----------------------------------------------------------------------------------

struct Places {
    std::wstring mod;       // the folder with the mod
    std::wstring game;      // beside the game's program; empty when the game was not found
    std::wstring data;      // %LOCALAPPDATA%\RubiconVR
    std::wstring saves;     // %APPDATA%\ArmoredCore6: only GraphicsConfig.xml in it is ever written
    std::wstring shortcut;  // "Rubicon Eyes.lnk" in the Start menu, a whole path; empty: none was made
};

struct Keep {
    bool recordings = false;  // recordings, logs and reports
    bool saves = true;        // the backups of the player's saves
};

struct Removal {
    std::vector<std::wstring> files;       // whole paths, to be removed
    std::vector<std::wstring> trees;       // folders of ours with everything in them
    std::vector<std::wstring> emptied;     // folders that go when nothing is left in them, inner ones first
    std::vector<std::wstring> kept;        // ours, but the player keeps them
    std::vector<std::wstring> notOurs;     // looked like ours and is not: left
    std::vector<std::wstring> written;     // of `files`: settings somebody wrote by hand, named before the yes
    std::wstring ledger, graphicsTo;       // what was changed in the game's settings, and their file; empty: nothing to put back
    std::wstring launcher;                 // RubiconVR.exe, which cannot remove itself while it runs; empty: a development build
    size_t beside = 0;                     // how many of the files lie beside the game
    bool gameUnknown = false;              // the game was not found, so nobody looked beside it
};

// What would go and what would stay. Reads, changes nothing.
inline Removal PlanRemoval(Files& fs, const Places& at, const Keep& keep) {
    Removal r;
    // Beside the game's program.
    if (!at.game.empty()) {
        for (const std::wstring& name : fs.Names(at.game)) {
            if (const auto kind = ModFileKind(name)) {
                if (keep.recordings && *kind != Kind::Setting) {
                    r.kept.push_back(at.game + name);
                } else {
                    r.files.push_back(at.game + name);
                    if (HandWritten(name)) r.written.push_back(name);
                }
            } else if (Lower(name).starts_with(L"rubiconvr") && Lower(at.game) != Lower(at.mod)) {
                r.notOurs.push_back(at.game + name);
            }
        }
        const std::wstring pictures = at.game + kFlickerFolder;
        for (const std::wstring& name : fs.Names(pictures)) {
            (!IsFlickerPicture(name) ? r.notOurs : keep.recordings ? r.kept : r.files).push_back(pictures + name);
        }
        if (fs.Exists(pictures)) r.emptied.push_back(pictures);
        r.beside = r.files.size();
    } else {
        r.gameUnknown = true;
    }
    // The mod's own folder, and the way to it.
    if (!at.shortcut.empty() && fs.Exists(at.shortcut)) r.files.push_back(at.shortcut);
    std::string text;
    FileList list;
    if (fs.Read(at.mod + kListFile, &text)) list = ParseFileList(text);
    if (list.ok) {
        r.launcher = at.mod + kLauncherFile;
        std::vector<std::wstring> parents;
        for (const ListedFile& f : list.files) {
            if (Lower(f.path) == Lower(kLauncherFile)) continue;
            const State state = StateOf(fs, at.mod + f.path, f.sha256);
            if (state == State::Missing) continue;
            const bool oursByName = Lower(f.path) == launch::kModFile || Lower(f.path) == kSoundsFile;
            (state == State::Whole || oursByName ? r.files : r.notOurs).push_back(at.mod + f.path);
            if (const std::wstring parent = ParentOf(f.path); !parent.empty() && std::find(parents.begin(), parents.end(), parent) == parents.end()) {
                parents.push_back(parent);
            }
        }
        r.files.push_back(at.mod + kListFile);
        // The DLSS add-on, fetched after the install: it has no line in that list.
        for (const wchar_t* const name : kDlssFiles) {
            if (!fs.Exists(at.mod + name) || std::find(r.files.begin(), r.files.end(), at.mod + name) != r.files.end()) continue;
            r.files.push_back(at.mod + name);
            if (const std::wstring parent = ParentOf(name); !parent.empty() && std::find(parents.begin(), parents.end(), parent) == parents.end()) parents.push_back(parent);
        }
        if (fs.Exists(at.mod + kDlssRecord)) r.files.push_back(at.mod + kDlssRecord);
        for (const wchar_t* const folder : {kDlssStaging, kDlssAside}) {
            if (fs.Exists(at.mod + folder)) r.trees.push_back(at.mod + folder);
        }
        std::sort(parents.begin(), parents.end(), [](const std::wstring& a, const std::wstring& b) { return a.size() > b.size(); });
        for (const std::wstring& p : parents) r.emptied.push_back(at.mod + p);
        if (fs.Exists(at.mod + kStagingDir)) r.trees.push_back(at.mod + kStagingDir);
        for (const std::wstring& name : fs.Folders(at.mod)) {
            if (IsBackupFolder(name)) r.trees.push_back(at.mod + name + L"\\");
        }
    }
    if (!at.data.empty()) {
        // The game's graphics settings: the ledger says what was changed and not given back yet.
        std::string ledger;
        if (!at.saves.empty() && fs.Read(at.data + kLedger, &ledger) && !gfx::ReadLedger(ledger).empty() && fs.Exists(at.saves + L"GraphicsConfig.xml")) {
            r.ledger = at.data + kLedger;
            r.graphicsTo = at.saves + L"GraphicsConfig.xml";
        }
        // Our own folder.
        for (const std::wstring& name : fs.Names(at.data)) {
            const auto kind = DataFileKind(name);
            if (!kind) {
                r.notOurs.push_back(at.data + name);
            } else {
                (keep.recordings && *kind == DataKind::Log ? r.kept : r.files).push_back(at.data + name);
            }
        }
        for (const wchar_t* const folder : {kRuns, kReports}) {
            const std::wstring dir = at.data + folder;
            for (const std::wstring& name : fs.Names(dir)) {
                const bool ours = folder == kRuns ? IsRunFile(name) : IsReportFile(name);
                (!ours ? r.notOurs : keep.recordings ? r.kept : r.files).push_back(dir + name);
            }
            if (fs.Exists(dir)) r.emptied.push_back(dir);
        }
        for (const std::wstring& name : fs.Folders(at.data + kGraphicsBackups)) {
            if (launch::IsBackupName(name)) r.trees.push_back(at.data + kGraphicsBackups + name + L"\\");
        }
        if (fs.Exists(at.data + kGraphicsBackups)) r.emptied.push_back(at.data + kGraphicsBackups);
        for (const std::wstring& name : fs.Folders(at.data + kSaveBackups)) {
            if (launch::IsBackupName(name)) (keep.saves ? r.kept : r.trees).push_back(at.data + kSaveBackups + name + L"\\");
        }
        if (fs.Exists(at.data + kSaveBackups)) r.emptied.push_back(at.data + kSaveBackups);
        if (fs.Exists(at.data + kNgx)) r.trees.push_back(at.data + kNgx);
        if (fs.Exists(at.data)) r.emptied.push_back(at.data);
    }
    return r;
}

struct Removed {
    bool ok = false;                  // everything planned is gone, and the settings are back
    bool graphicsBack = false;        // put back (or never changed)
    size_t files = 0;
    std::vector<std::wstring> stuck;  // could not be removed (in use?)
    bool folderIsOurs = false;        // nothing but the launcher is left in the mod's folder: all of it can go
};

// Does what the plan says, the graphics settings first (GraphicsSession.h: only values that are still ours go back). If they
// cannot be put back, the ledger and the backups stay. The game must not run: it writes that file when it closes.
// The log must not write into `data` any more once this begins (the caller's Log sees to it).
inline Removed Remove(Files& fs, Log& log, const Removal& plan, const Places& at) {
    Removed r;
    r.graphicsBack = true;
    if (!plan.ledger.empty()) {
        std::string ledger, now, written;
        const std::wstring temp = plan.graphicsTo + L".new";
        r.graphicsBack = fs.Read(plan.ledger, &ledger) && fs.Read(plan.graphicsTo, &now);
        if (r.graphicsBack) {
            const gfx::Back back = gfx::PutBack(now, ledger);
            r.graphicsBack = back.ok;
            if (back.ok && back.changed) {
                r.graphicsBack = fs.Write(temp, back.bytes) && fs.Read(temp, &written) && written == back.bytes && fs.Replace(temp, plan.graphicsTo);
                if (!r.graphicsBack) fs.Remove(temp);
            }
            if (r.graphicsBack) log.Line("remove: the game's graphics settings: " + std::to_string(back.put.size()) + " put back, " + std::to_string(back.left.size()) + " changed since and left");
        }
        if (!r.graphicsBack) log.Line("remove: the game's graphics settings COULD NOT be put back: their list and the backups stay");
    }
    const auto spared = [&](const std::wstring& path) {
        return !r.graphicsBack && (Lower(path).starts_with(Lower(at.data + kGraphicsBackups)) || Lower(path) == Lower(plan.ledger));
    };
    for (const std::wstring& f : plan.files) {
        if (spared(f)) continue;
        if (fs.Remove(f)) {
            ++r.files;
        } else {
            r.stuck.push_back(f);
        }
    }
    for (const std::wstring& t : plan.trees) {
        if (spared(t)) continue;
        if (!fs.RemoveTree(t)) r.stuck.push_back(t);
    }
    for (const std::wstring& d : plan.emptied) fs.RemoveEmptyDir(d);
    if (!plan.launcher.empty()) {
        const std::vector<std::wstring> left = fs.Names(at.mod);
        r.folderIsOurs = fs.Folders(at.mod).empty() &&
                         std::all_of(left.begin(), left.end(), [](const std::wstring& n) { return Lower(n) == Lower(kLauncherFile); });
    }
    for (const std::wstring& s : r.stuck) log.Line("remove: could not remove " + NarrowAscii(s));
    log.Line("remove: " + std::to_string(r.files) + " file(s) removed, " + std::to_string(r.stuck.size()) + " could not be, " +
             std::to_string(plan.kept.size()) + " kept, " + std::to_string(plan.notOurs.size()) + " not ours");
    r.ok = r.graphicsBack && r.stuck.empty();
    return r;
}

// --- What the player reads ----------------------------------------------------------------------------

inline std::wstring Count(size_t n, const wchar_t* one, const wchar_t* many) {
    return std::to_wstring(n) + L" " + (n == 1 ? one : many);
}

// Before the yes.
inline std::wstring RemovalLine(const Removal& r) {
    std::wstring line = L"Your save games are not touched. ";
    line += r.ledger.empty() ? L"The game is as it was. " : L"The game's own graphics settings come back. ";
    line += L"Goes: " + Count(r.files.size() + r.trees.size(), L"item", L"items") + L" of Rubicon Eyes";
    if (r.beside) line += L", " + std::to_wstring(r.beside) + L" of them beside the game";
    line += L".";
    if (!r.kept.empty()) line += L" Stays: " + Count(r.kept.size(), L"recording, log or save backup", L"recordings, logs and save backups") + L".";
    if (!r.written.empty()) {
        line += L" Settings written by hand go too: ";
        for (size_t i = 0; i < r.written.size() && i < 3; ++i) line += (i ? L", " : L"") + r.written[i];
        line += r.written.size() > 3 ? L" and " + std::to_wstring(r.written.size() - 3) + L" more." : std::wstring(L".");
    }
    if (r.gameUnknown) line += L" The game was not found: the mod's files beside it stay.";
    return line;
}

// After it. The running launcher is what is left: it cannot delete itself.
inline std::wstring RemovedLine(const Removed& r, const Removal& plan) {
    std::wstring line = r.ok ? L"Rubicon Eyes is off your PC." : L"Not everything could be removed.";
    if (!r.graphicsBack) line += L" The game's graphics settings could not be put back: set them in the game.";
    if (!r.stuck.empty()) {
        const std::wstring& first = r.stuck.front();
        line += L" Still there: " + NameOf(first.back() == L'\\' ? first.substr(0, first.size() - 1) : first);
        line += r.stuck.size() > 1 ? L" and " + std::to_wstring(r.stuck.size() - 1) + L" more." : std::wstring(L".");
    }
    if (plan.launcher.empty()) return line + L" This is a development build: its own folder was left alone.";
    line += L" One step is yours, because a running program cannot delete itself: press Close, then delete ";
    return line + (r.folderIsOurs ? L"the folder RubiconVR that is shown to you." : L"RubiconVR.exe in the folder that is shown to you.");
}

}  // namespace rv::install
