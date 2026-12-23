// What Windows says about this PC and the game (SystemInfoWin.h). Reads only.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "launcher/SystemInfoWin.h"

#include <windows.h>

#include <tlhelp32.h>
#include <winver.h>

#include <cwchar>

namespace rv::sysinfo {
namespace {

std::wstring RegText(HKEY root, const std::wstring& key, const wchar_t* value) {
    wchar_t text[1024]{};
    DWORD bytes = sizeof(text);
    if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text, &bytes) != ERROR_SUCCESS) return {};
    return text;
}

uint64_t RegNumber(HKEY root, const std::wstring& key, const wchar_t* value) {
    // The card's memory is a QWORD, a DWORD or bare bytes, as its driver likes.
    unsigned char raw[8]{};
    DWORD bytes = sizeof(raw), type = 0;
    if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_QWORD | RRF_RT_REG_DWORD | RRF_RT_REG_BINARY, &type, raw, &bytes) != ERROR_SUCCESS) return 0;
    uint64_t n = 0;
    for (DWORD i = bytes; i > 0; --i) n = n << 8 | raw[i - 1];
    return n;
}

std::wstring Env(const wchar_t* name) {
    std::wstring text(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(name, text.data(), static_cast<DWORD>(text.size()));
    text.resize(n < text.size() ? n : 0);
    return text;
}

// The real cards: on the PCI bus. Virtual screens (Virtual Desktop, Meta) have entries of their own there.
std::vector<Gpu> Cards() {
    std::vector<Gpu> cards;
    const std::wstring base = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}\\";
    for (int i = 0; i < 32; ++i) {
        wchar_t number[8];
        std::swprintf(number, 8, L"%04d", i);
        const std::wstring key = base + number;
        const std::wstring device = LowerPath(RegText(HKEY_LOCAL_MACHINE, key, L"MatchingDeviceId"));
        if (!device.starts_with(L"pci\\")) continue;
        Gpu g;
        g.name = RegText(HKEY_LOCAL_MACHINE, key, L"DriverDesc");
        g.driver = RegText(HKEY_LOCAL_MACHINE, key, L"DriverVersion");
        g.memory = RegNumber(HKEY_LOCAL_MACHINE, key, L"HardwareInformation.qwMemorySize");
        if (!g.name.empty()) cards.push_back(std::move(g));
    }
    return cards;
}

}  // namespace

std::wstring ProfileFolder() { return Env(L"USERPROFILE"); }

std::vector<std::wstring> Programs() {
    std::vector<std::wstring> names;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return names;
    PROCESSENTRY32W p{};
    p.dwSize = sizeof(p);
    for (BOOL more = Process32FirstW(snapshot, &p); more; more = Process32NextW(snapshot, &p)) names.push_back(p.szExeFile);
    CloseHandle(snapshot);
    return names;
}

Lines Collect() {
    Lines lines;
    const std::wstring nt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    const std::wstring build = RegText(HKEY_LOCAL_MACHINE, nt, L"CurrentBuildNumber");
    lines.emplace_back(L"Windows", WindowsLine(static_cast<unsigned>(std::wcstoul(build.c_str(), nullptr, 10)), RegText(HKEY_LOCAL_MACHINE, nt, L"DisplayVersion")));
    std::wstring cpu = RegText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    while (!cpu.empty() && cpu.back() == L' ') cpu.pop_back();
    lines.emplace_back(L"Processor", cpu.empty() ? L"unknown" : cpu);
    MEMORYSTATUSEX memory{sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory)) {
        lines.emplace_back(L"Memory", std::to_wstring((memory.ullTotalPhys + (1ull << 29)) >> 30) + L" GB, " + std::to_wstring(memory.ullAvailPhys >> 30) + L" GB free");
    }
    for (const Gpu& g : Cards()) lines.emplace_back(L"Graphics card", GpuLine(g));
    const preflight::Runtime runtime = preflight::FindRuntime();
    lines.emplace_back(L"Headset program", runtime.json.empty() ? L"none set" : runtime.name + (runtime.Whole() ? L"" : L" (its files are gone)"));
    const std::vector<std::wstring> overlays = Overlays(Programs());
    lines.emplace_back(L"Overlays", overlays.empty() ? L"none known" : preflight::Join(overlays, 8));
    return lines;
}

}  // namespace rv::sysinfo

namespace rv::preflight {
namespace {

bool ReadHead(const std::wstring& path, size_t most, std::string* head) {
    head->assign(most, '\0');
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD read = 0;
    const bool ok = ReadFile(file, head->data(), static_cast<DWORD>(most), &read, nullptr) != 0;
    CloseHandle(file);
    head->resize(ok ? read : 0);
    return ok;
}

uint64_t SizeOf(const std::wstring& dir, int deep) {
    uint64_t bytes = 0;
    WIN32_FIND_DATAW found{};
    HANDLE find = dir.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((dir + L"*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L".." || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            bytes += static_cast<uint64_t>(found.nFileSizeHigh) << 32 | found.nFileSizeLow;
        } else if (deep > 0) {
            bytes += SizeOf(dir + name + L"\\", deep - 1);
        }
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return bytes;
}

bool MayWriteIn(const std::wstring& dir) {
    // Asks for the right to add a file, and adds none.
    HANDLE folder = CreateFileW(dir.c_str(), FILE_ADD_FILE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (folder == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;
    CloseHandle(folder);
    return true;
}

std::wstring FromUtf8(const std::string& text) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), n);
    return wide;
}

}  // namespace

Runtime FindRuntime() {
    Runtime r;
    std::wstring json(32768, L'\0');
    const DWORD n = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", json.data(), static_cast<DWORD>(json.size()));
    json.resize(n < json.size() ? n : 0);
    if (json.empty()) {
        wchar_t text[1024]{};
        DWORD bytes = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", L"ActiveRuntime", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, text, &bytes) == ERROR_SUCCESS) json = text;
    }
    r.json = json;
    r.name = RuntimeName(json);
    std::string body;
    r.jsonThere = !json.empty() && ReadHead(json, 1u << 16, &body);
    if (r.jsonThere) {
        const std::wstring library = LibraryPath(FromUtf8(body));
        const std::wstring file = LibraryFile(json, library);
        // A bare name is searched for by Windows; where, this cannot tell: it passes.
        r.libraryThere = !library.empty() && (file.empty() || GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES);
    }
    return r;
}

std::optional<Build> ReadGameBuild(const std::wstring& exe) {
    std::string head;
    Build b;
    if (!ReadHead(exe, 8192, &head) || !ReadBuild(head, &b)) return std::nullopt;
    DWORD unused = 0;
    const DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &unused);
    std::vector<unsigned char> info(size);
    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT length = 0;
    if (!size || !GetFileVersionInfoW(exe.c_str(), 0, size, info.data()) || !VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) ||
        !fixed || length < sizeof(*fixed)) {
        return std::nullopt;
    }
    b.versionMS = fixed->dwFileVersionMS;
    b.versionLS = fixed->dwFileVersionLS;
    return b;
}

void GatherPrograms(Facts* f) {
    const std::vector<std::wstring> programs = sysinfo::Programs();
    f->programs = launch::CheckProcesses(programs);
    f->overlays = sysinfo::Overlays(programs);
}

void Gather(install::Files& files, const Places& at, Facts* f) {
    GatherPrograms(f);
    f->steamFound = !sysinfo::RegText(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath").empty();
    f->gameFound = !at.game.empty();
    f->build.reset();
    f->steam = SteamState::Settled;
    f->otherMods.clear();
    f->gameWritable = true;
    f->settings = GameSettings::Fine;
    std::string text;
    if (f->gameFound) {
        f->build = ReadGameBuild(at.game + launch::kGameExe);
        // ...\steamapps\common\<the game>\Game\ -> ...\steamapps\appmanifest_1888160.acf
        std::wstring up = at.game;
        for (int i = 0; i < 3 && !up.empty(); ++i) up = install::ParentOf(up.substr(0, up.size() - 1));
        if (!up.empty() && files.Read(up + L"appmanifest_" + launch::kAppId + L".acf", &text)) f->steam = StateFromManifest(text);
        for (const std::wstring& name : files.Names(at.game)) {
            if (LoaderName(name)) f->otherMods.push_back(name);
        }
        f->gameWritable = MayWriteIn(at.game);
        files.Read(at.saves + L"GraphicsConfig.xml", &text);
        f->settings = ReadGameSettings(text);
    }
    f->runtime = FindRuntime();
    f->drive = at.data.substr(0, 2);
    f->neededBytes = 2 * SizeOf(at.saves, 3) + (64ull << 20);
    ULARGE_INTEGER free{};
    f->freeBytes = GetDiskFreeSpaceExW(install::ParentOf(at.data.substr(0, at.data.size() ? at.data.size() - 1 : 0)).c_str(), &free, nullptr, nullptr) ? free.QuadPart : ~0ull;
}

}  // namespace rv::preflight
