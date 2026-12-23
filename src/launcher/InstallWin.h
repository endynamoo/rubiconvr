#pragma once

// The real files behind Install.h, and the few things an install asks of Windows: the Start menu's shortcut, starting the
// installed launcher, putting the launcher's own file away at the end of an uninstall. tests/install_disk_selftest.cpp
// runs all of it in a made-up folder under the temp directory.

#include <string>
#include <vector>

#include "launcher/Install.h"

namespace rv::install {

// Links (junctions, symbolic links) are never followed: a link in a folder of ours goes itself, what it points to stays.
class WinFiles final : public Files {
public:
    bool Exists(const std::wstring& path) override;
    bool Read(const std::wstring& path, std::string* data) override;
    bool Write(const std::wstring& path, const std::string& data) override;
    bool MakeDirs(const std::wstring& dir) override;
    bool Move(const std::wstring& from, const std::wstring& to) override;
    bool Replace(const std::wstring& from, const std::wstring& to) override;
    bool Remove(const std::wstring& path) override;
    bool RemoveEmptyDir(const std::wstring& dir) override;
    bool RemoveTree(const std::wstring& dir) override;
    std::vector<std::wstring> Names(const std::wstring& dir) override;
    std::vector<std::wstring> Folders(const std::wstring& dir) override;
};

// Where the mod is installed, for this Windows user alone, so no administrator is needed:
// %LOCALAPPDATA%\Programs\RubiconVR\. Empty when Windows does not tell.
std::wstring ModFolder();
std::wstring SavesFolder();   // %APPDATA%\ArmoredCore6\ .
std::wstring ShortcutPath();  // "Rubicon Eyes.lnk" in this user's Start menu

std::wstring StampNow();  // "20261224-120000"

// `exe` in a shortcut at `link`. COM must be up on this thread, or it is brought up for the call.
bool MakeShortcut(const std::wstring& exe, const std::wstring& link);

// Starts `exe` in its own folder; it waits until this program has ended (WaitForOld) before it shows its window.
bool StartAfterThis(const std::wstring& exe);
// In the program that was started so: waits up to 15 s for the old one. False when it was not started so.
bool WaitForOld();

// The running launcher cannot delete itself, but Windows lets it be moved: into the Recycle Bin. False: it stays.
bool PutAway(const std::wstring& exe);

}  // namespace rv::install
