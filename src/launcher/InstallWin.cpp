// The real files behind Install.h, and what an install asks of Windows (InstallWin.h). The reading, writing and removing
// of files is adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/launcher/InstallerWin.h
// at commit b6a942f47.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "launcher/InstallWin.h"

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwchar>
#include <utility>

namespace rv::install {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) out = path;
    CoTaskMemFree(path);
    if (!out.empty() && out.back() != L'\\') out += L'\\';
    return out;
}

std::wstring Bare(const std::wstring& dir) { return !dir.empty() && dir.back() == L'\\' ? dir.substr(0, dir.size() - 1) : dir; }

void ClearReadOnly(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(path.c_str(), a & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
}

template <typename F>
void Each(const std::wstring& dir, F&& f) {
    WIN32_FIND_DATAW found{};
    HANDLE find = FindFirstFileW((Bare(dir) + L"\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = found.cFileName;
        if (name != L"." && name != L"..") f(name, found.dwFileAttributes);
    } while (FindNextFileW(find, &found));
    FindClose(find);
}

struct Com {
    HRESULT up = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Com() {
        if (SUCCEEDED(up)) CoUninitialize();
    }
};

constexpr wchar_t kAfter[] = L"--after";

}  // namespace

bool WinFiles::Exists(const std::wstring& path) { return GetFileAttributesW(Bare(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

bool WinFiles::Read(const std::wstring& path, std::string* data) {
    data->clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart <= (256ll << 20);
    if (ok) {
        data->resize(static_cast<size_t>(size.QuadPart));
        for (size_t at = 0; ok && at < data->size();) {
            DWORD read = 0;
            ok = ReadFile(file, data->data() + at, static_cast<DWORD>(std::min<size_t>(data->size() - at, 1u << 24)), &read, nullptr) && read > 0;
            at += read;
        }
    }
    CloseHandle(file);
    if (!ok) data->clear();
    return ok;
}

bool WinFiles::Write(const std::wstring& path, const std::string& data) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    for (size_t at = 0; ok && at < data.size();) {
        DWORD written = 0;
        ok = WriteFile(file, data.data() + at, static_cast<DWORD>(std::min<size_t>(data.size() - at, 1u << 24)), &written, nullptr) && written > 0;
        at += written;
    }
    ok = FlushFileBuffers(file) && ok;
    CloseHandle(file);
    return ok;
}

bool WinFiles::MakeDirs(const std::wstring& dir) {
    if (dir.empty()) return true;
    const std::wstring d = Bare(dir) + L"\\";
    size_t start = 3;  // after the drive ("D:\") or the share ("\\server\share\")
    if (d.starts_with(L"\\\\")) {
        start = d.find(L'\\', 2);
        start = start == std::wstring::npos ? start : d.find(L'\\', start + 1);
        if (start == std::wstring::npos) return false;
        ++start;
    }
    for (size_t at = d.find(L'\\', start); at != std::wstring::npos; at = d.find(L'\\', at + 1)) {
        if (!CreateDirectoryW(d.substr(0, at).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    const DWORD a = GetFileAttributesW(Bare(d).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool WinFiles::Move(const std::wstring& from, const std::wstring& to) {
    // A virus scanner may hold a file for a moment after it was written.
    for (int i = 0; i < 20; ++i) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD error = GetLastError();
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) return false;
        Sleep(100);
    }
    return false;
}

bool WinFiles::Replace(const std::wstring& from, const std::wstring& to) {
    ClearReadOnly(to);
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool WinFiles::Remove(const std::wstring& path) {
    for (int i = 0; i < 10; ++i) {
        const DWORD a = GetFileAttributesW(path.c_str());
        if (a == INVALID_FILE_ATTRIBUTES) return true;
        if (a & FILE_ATTRIBUTE_DIRECTORY) return false;
        ClearReadOnly(path);
        if (DeleteFileW(path.c_str())) return true;
        if (GetLastError() != ERROR_SHARING_VIOLATION) return false;
        Sleep(100);
    }
    return false;
}

bool WinFiles::RemoveEmptyDir(const std::wstring& dir) {
    const std::wstring d = Bare(dir);
    const DWORD a = GetFileAttributesW(d.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (!(a & FILE_ATTRIBUTE_DIRECTORY) || (a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    return RemoveDirectoryW(d.c_str()) != 0;
}

bool WinFiles::RemoveTree(const std::wstring& dir) {
    const std::wstring d = Bare(dir);
    const DWORD a = GetFileAttributesW(d.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return true;
    if (d.size() < 4 || !(a & FILE_ATTRIBUTE_DIRECTORY)) return false;  // never a drive
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return RemoveDirectoryW(d.c_str()) != 0;
    std::vector<std::pair<std::wstring, DWORD>> in;
    Each(d, [&](const std::wstring& name, DWORD attributes) { in.emplace_back(name, attributes); });
    bool all = true;
    for (const auto& [name, attributes] : in) {
        const std::wstring path = d + L"\\" + name;
        all = ((attributes & FILE_ATTRIBUTE_DIRECTORY) ? RemoveTree(path) : Remove(path)) && all;
    }
    return all && RemoveDirectoryW(d.c_str()) != 0;
}

std::vector<std::wstring> WinFiles::Names(const std::wstring& dir) {
    std::vector<std::wstring> names;
    Each(dir, [&](const std::wstring& name, DWORD a) {
        if (!(a & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(name);
    });
    return names;
}

std::vector<std::wstring> WinFiles::Folders(const std::wstring& dir) {
    std::vector<std::wstring> names;
    Each(dir, [&](const std::wstring& name, DWORD a) {
        if ((a & FILE_ATTRIBUTE_DIRECTORY) && !(a & FILE_ATTRIBUTE_REPARSE_POINT)) names.push_back(name);
    });
    return names;
}

std::wstring ModFolder() {
    const std::wstring local = Known(FOLDERID_LocalAppData);
    return local.empty() ? local : local + L"Programs\\RubiconVR\\";
}
std::wstring SavesFolder() {
    const std::wstring roaming = Known(FOLDERID_RoamingAppData);
    return roaming.empty() ? roaming : roaming + L"ArmoredCore6\\";
}
std::wstring ShortcutPath() {
    const std::wstring menu = Known(FOLDERID_Programs);
    return menu.empty() ? menu : menu + L"Rubicon Eyes.lnk";
}

std::wstring StampNow() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return launch::BackupName(now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
}

bool MakeShortcut(const std::wstring& exe, const std::wstring& link) {
    const Com com;
    ComPtr<IShellLinkW> shell;
    ComPtr<IPersistFile> file;
    return !link.empty() && SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))) &&
           SUCCEEDED(shell->SetPath(exe.c_str())) && SUCCEEDED(shell->SetWorkingDirectory(Bare(ParentOf(exe)).c_str())) &&
           SUCCEEDED(shell->SetDescription(L"Armored Core VI in VR")) && SUCCEEDED(shell.As(&file)) && SUCCEEDED(file->Save(link.c_str(), TRUE));
}

bool StartAfterThis(const std::wstring& exe) {
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring line = L"\"" + exe + L"\" " + kAfter + L" " + std::to_wstring(GetCurrentProcessId());
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, ParentOf(exe).c_str(), &si, &pi)) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool WaitForOld() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    unsigned long old = 0;
    bool so = false;
    for (int i = 1; argv && i + 1 < argc; ++i) {
        if (launch::IEquals(argv[i], kAfter)) {
            so = true;
            old = std::wcstoul(argv[i + 1], nullptr, 10);
        }
    }
    LocalFree(argv);
    if (HANDLE process = old ? OpenProcess(SYNCHRONIZE, FALSE, old) : nullptr) {
        WaitForSingleObject(process, 15000);
        CloseHandle(process);
    }
    return so;
}

bool PutAway(const std::wstring& exe) {
    const Com com;
    ComPtr<IFileOperation> operation;
    ComPtr<IShellItem> item;
    BOOL stopped = TRUE;
    const bool done = SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation))) &&
                      SUCCEEDED(operation->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOFX_RECYCLEONDELETE)) &&
                      SUCCEEDED(SHCreateItemFromParsingName(exe.c_str(), nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(operation->DeleteItem(item.Get(), nullptr)) &&
                      SUCCEEDED(operation->PerformOperations()) && SUCCEEDED(operation->GetAnyOperationsAborted(&stopped));
    return done && !stopped && GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES;
}

}  // namespace rv::install
